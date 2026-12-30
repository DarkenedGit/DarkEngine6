#!/usr/bin/env python3
"""Fail on uncovered duplicate free functions, types, and methods."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "dupguard"))

from common import GuardError, ensure_parent, file_at_rev, load_config, rename_map, repo_root_from, resolve_base, write_text_lf
from duplicates import (
    BASELINE_PATH,
    baseline_grew,
    baseline_index,
    dump_baseline,
    format_group,
    group_status,
    groups_to_baseline,
    load_baseline,
    scan,
    stale_baseline,
)


def write_report(path: Path, text: str) -> None:
    ensure_parent(path)
    write_text_lf(path, text)


def list_current(root: Path, config: dict, kind: str | None, as_json: bool, base: str | None) -> int:
    _, groups, warnings = scan(root, config)
    baseline_entries = load_baseline(root) or []
    allow = config.get("allow", [])
    try:
        resolved = resolve_base(root, base)
        renames = rename_map(root, resolved)
    except GuardError:
        resolved = None
        renames = {}
    bindex = baseline_index(baseline_entries)
    rows = []
    for group in groups:
        if kind and group["kind"] != kind:
            continue
        status = group_status(group, bindex, allow, renames)
        rows.append((group, status))
    if as_json:
        payload = []
        for group, status in rows:
            payload.append(
                {
                    "kind": group["kind"],
                    "name": group["name"],
                    "params": group["params"],
                    "status": status,
                    "members": [
                        {"file": e.file, "line": e.line, "qualified": e.qualified, "owner": e.owner} for e in group["entities"]
                    ],
                }
            )
        print(json.dumps({"groups": payload, "warnings": warnings}, indent=2))
    else:
        totals = {}
        for group, status in rows:
            print(format_group(group, status, config))
            totals[(group["kind"], status)] = totals.get((group["kind"], status), 0) + 1
        print("totals:")
        for key, count in sorted(totals.items()):
            print(f"  {key[0]} {key[1]}: {count}")
        print(f"  groups: {len(rows)}")
        for warning in warnings:
            print(warning)
        if resolved:
            print(f"merge base: {resolved}")
    return 0


def init_baseline(root: Path, config: dict, base: str | None) -> int:
    path = root / BASELINE_PATH
    resolved = resolve_base(root, base)
    if path.is_file() or file_at_rev(root, resolved, BASELINE_PATH) is not None:
        raise GuardError("--init-baseline works only when the baseline does not exist in the working tree or at the merge base")
    _, groups, _ = scan(root, config)
    entries = groups_to_baseline(groups)
    write_text_lf(path, dump_baseline(entries))
    print(f"wrote {BASELINE_PATH} with {len(entries)} group(s)")
    return 0


def prune_baseline(root: Path, config: dict, base: str | None) -> int:
    entries = load_baseline(root)
    if entries is None:
        raise GuardError("duplicate baseline is missing")
    resolved = resolve_base(root, base)
    renames = rename_map(root, resolved)
    _, groups, _ = scan(root, config)
    current = {(g["kind"], g["name"], g["params"]): set(g["members"]) for g in groups}
    pruned = []
    for entry in entries:
        key = (entry.get("kind", ""), entry.get("name", ""), entry.get("params", ""))
        members = []
        for member in entry.get("members", []):
            mapped = member
            for old, new in renames.items():
                mapped = mapped.replace(old, new)
            members.append(mapped)
        have = current.get(key, set())
        kept = [m for m in members if m in have]
        if len(kept) >= 2:
            pruned.append({"kind": key[0], "name": key[1], "params": key[2], "members": sorted(kept)})
    pruned.sort(key=lambda e: (e["kind"], e["name"], e["params"], ",".join(e["members"])))
    write_text_lf(root / BASELINE_PATH, dump_baseline(pruned))
    print(f"pruned {BASELINE_PATH} to {len(pruned)} group(s)")
    return 0


def run_check(root: Path, config: dict, base: str | None, report: Path) -> int:
    resolved = resolve_base(root, base)
    baseline_entries = load_baseline(root)
    base_text = file_at_rev(root, resolved, BASELINE_PATH)
    if baseline_entries is None:
        if base_text is not None:
            raise GuardError("duplicate baseline was deleted after it was introduced")
        # No baseline yet: every current group is uncovered.
        baseline_entries = []
    _, groups, warnings = scan(root, config)
    allow = config.get("allow", [])
    renames = rename_map(root, resolved)
    bindex = baseline_index(baseline_entries)
    uncovered = []
    report_lines = []
    for group in groups:
        status = group_status(group, bindex, allow, renames)
        report_lines.append(format_group(group, status, config))
        if status == "unresolved":
            uncovered.append(group)
    stale = stale_baseline(groups, baseline_entries, renames) if baseline_entries else []
    grew = baseline_grew(baseline_entries, base_text)
    unused = []
    for entry in allow:
        if entry.get("kind") == "clone":
            continue
        matched = False
        for group in groups:
            if group_status(group, {}, [entry], renames) == "allowed":
                matched = True
                break
        if not matched:
            unused.append(entry)
    for warning in warnings:
        report_lines.append(warning)
    for entry in unused:
        report_lines.append(f"warning: unused allowlist entry {entry.get('kind')} {entry.get('name')}")
    write_report(report, "\n".join(report_lines) + ("\n" if report_lines else ""))
    code = 0
    if uncovered:
        print(f"uncovered duplicate groups: {len(uncovered)}")
        for group in uncovered[:40]:
            print(format_group(group, "unresolved", config))
        if len(uncovered) > 40:
            print(f"... {len(uncovered) - 40} more")
        code = 1
    if stale:
        print("stale baseline entries; run: python scripts/check-duplicates.py --prune-baseline")
        for item in stale:
            print(f"  {item}")
        code = 1
    if grew:
        print("duplicate baseline grew versus the merge base")
        code = 1
    if code == 0:
        print(f"duplicate check passed ({len(groups)} baselined or allowed group(s))")
    return code


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Hard duplicate symbol check")
    parser.add_argument("--base")
    parser.add_argument("--report", default="build/dupguard/duplicates.txt")
    parser.add_argument("--list-current", action="store_true")
    parser.add_argument("--kind", choices=["free-function", "method", "type"])
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--init-baseline", action="store_true")
    parser.add_argument("--prune-baseline", action="store_true")
    parser.add_argument("--root", type=Path)
    args = parser.parse_args(argv)
    try:
        root = args.root.resolve() if args.root else repo_root_from()
        config = load_config(root)
        if args.list_current:
            return list_current(root, config, args.kind, args.json, args.base)
        if args.init_baseline:
            return init_baseline(root, config, args.base)
        if args.prune_baseline:
            return prune_baseline(root, config, args.base)
        report = Path(args.report)
        if not report.is_absolute():
            report = root / report
        return run_check(root, config, args.base, report)
    except GuardError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
