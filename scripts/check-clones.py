#!/usr/bin/env python3
"""Hard clone check for exact matches of at least 150 tokens."""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "dupguard"))

from clone_check import (
    CLONE_BASELINE,
    CloneCache,
    allow_clone,
    baseline_counts,
    clone_sources,
    count_regions,
    dump_clone_baseline,
    find_regions,
    load_clone_baseline,
    load_tokens,
    region_key,
)
from common import (
    GuardError,
    changed_paths,
    ensure_parent,
    file_at_rev,
    first_party_sources,
    load_config,
    rename_map,
    repo_root_from,
    resolve_base,
    write_text_lf,
)


def scan_tree(root: Path, config: dict, changed: set[str] | None, use_cache: bool, timings: dict):
    width = int(config.get("clone", {}).get("minTokens", 150))
    cache_dir = config.get("clone", {}).get("cacheDir", "build/dupguard/clone-cache")
    files = clone_sources(root, config)
    cache = CloneCache(root, cache_dir, width, use_cache)
    t0 = time.perf_counter()
    tokens = load_tokens(root, files, cache, width, timings)
    timings["read"] = timings.get("tokenize", 0)
    regions = find_regions(tokens, width, changed, timings)
    timings["files"] = len(files)
    timings["tokens"] = sum(len(tokens[p][0]) for p in files)
    timings["total_scan"] = time.perf_counter() - t0
    return regions, files


def status_for(region, counts_base, allow) -> str:
    if allow_clone(region, allow):
        return "allowed"
    key = region_key(region)
    if counts_base.get(key, 0) > 0:
        return "baseline"
    return "uncovered"


def format_region(region, status: str) -> str:
    return (
        f"{status} {region.tokens} tokens {region.token_hash}\n"
        f"  {region.file_a}:{region.line_a0}-{region.line_a1}\n"
        f"  {region.file_b}:{region.line_b0}-{region.line_b1}"
    )


def write_report(path: Path, lines: list[str]) -> None:
    ensure_parent(path)
    write_text_lf(path, "\n".join(lines) + ("\n" if lines else ""))


def list_current(root: Path, config: dict, as_json: bool, use_cache: bool, timings_on: bool) -> int:
    timings = {}
    regions, files = scan_tree(root, config, None, use_cache, timings)
    baseline = load_clone_baseline(root)
    counts = baseline_counts(baseline)
    allow = config.get("allow", [])
    seen = defaultdict(int)
    rows = []
    for region in regions:
        key = region_key(region)
        seen[key] += 1
        status = "allowed" if allow_clone(region, allow) else ("baseline" if seen[key] <= counts.get(key, 0) else "uncovered")
        rows.append((region, status))
    if as_json:
        print(
            json.dumps(
                {
                    "regions": [
                        {
                            "status": status,
                            "files": [r.file_a, r.file_b],
                            "lines": [[r.line_a0, r.line_a1], [r.line_b0, r.line_b1]],
                            "tokens": r.tokens,
                            "tokenHash": r.token_hash,
                        }
                        for r, status in rows
                    ]
                },
                indent=2,
            )
        )
    else:
        totals = defaultdict(int)
        for region, status in rows:
            print(format_region(region, status))
            totals[status] += 1
        print("totals:")
        for key, count in sorted(totals.items()):
            print(f"  {key}: {count}")
        print(f"  regions: {len(rows)}")
        print(f"  files: {len(files)}")
    if timings_on:
        print_timings(timings)
    return 0


def print_timings(timings: dict) -> None:
    print(
        "timings: "
        + " ".join(f"{k}={v:.3f}s" if isinstance(v, float) else f"{k}={v}" for k, v in timings.items())
    )


def init_baseline(root: Path, config: dict, base: str | None, from_rev: str | None) -> int:
    path = root / CLONE_BASELINE
    resolved = resolve_base(root, base)
    if path.is_file() or file_at_rev(root, resolved, CLONE_BASELINE) is not None:
        raise GuardError("--init-baseline works only when the clone baseline does not exist")
    scan_root = root
    tmp = None
    if from_rev:
        tmp = tempfile.mkdtemp(prefix="dupguard-clone-")
        archive = subprocess.run(["git", "archive", from_rev], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
        if archive.returncode != 0:
            raise GuardError(f"git archive {from_rev} failed")
        subprocess.run(["tar", "-x", "-C", tmp], input=archive.stdout, check=False)
        scan_root = Path(tmp)
        # Config and sources come from the archive; scripts may be absent in old revs.
        if not (scan_root / "scripts" / "dupguard" / "dupguard-config.json").is_file():
            shutil.copytree(root / "scripts" / "dupguard", scan_root / "scripts" / "dupguard", dirs_exist_ok=True)
    else:
        dirty = subprocess.run(["git", "status", "--porcelain"], cwd=root, stdout=subprocess.PIPE, text=True, check=False)
        if dirty.returncode == 0 and dirty.stdout.strip():
            raise GuardError("--init-baseline requires a clean working tree unless --from-rev is set")
    try:
        timings = {}
        regions, _ = scan_tree(scan_root if from_rev else root, config, None, False, timings)
        counts = count_regions(regions)
        entries = []
        for (a, b, h), n in counts.items():
            entries.append({"files": [a, b], "tokenHash": h, "pairs": n})
        width = int(config.get("clone", {}).get("minTokens", 150))
        write_text_lf(path, dump_clone_baseline(entries, width))
        print(f"wrote {CLONE_BASELINE} with {len(entries)} entr(y/ies) covering {len(regions)} region(s)")
    finally:
        if tmp:
            shutil.rmtree(tmp, ignore_errors=True)
    return 0


def prune_baseline(root: Path, config: dict, base: str | None) -> int:
    data = load_clone_baseline(root)
    if data is None:
        raise GuardError("clone baseline is missing")
    resolved = resolve_base(root, base)
    renames = rename_map(root, resolved)
    timings = {}
    regions, _ = scan_tree(root, config, None, True, timings)
    current = count_regions(regions)
    pruned = []
    for entry in data.get("entries", []):
        files = list(entry.get("files") or [])
        files = [renames.get(f, f) for f in files]
        files = sorted(files) if files[0] != files[1] else files
        key = (files[0], files[1], entry.get("tokenHash", ""))
        have = current.get(key, 0)
        if have <= 0:
            continue
        pruned.append({"files": files, "tokenHash": key[2], "pairs": min(int(entry.get("pairs", 1)), have)})
    width = int(config.get("clone", {}).get("minTokens", 150))
    write_text_lf(root / CLONE_BASELINE, dump_clone_baseline(pruned, width))
    print(f"pruned {CLONE_BASELINE} to {len(pruned)} entr(y/ies)")
    return 0


def run_check(root: Path, config: dict, base: str | None, report: Path, scan_all: bool, use_cache: bool, timings_on: bool) -> int:
    resolved = resolve_base(root, base)
    baseline = load_clone_baseline(root)
    base_text = file_at_rev(root, resolved, CLONE_BASELINE)
    if baseline is None:
        if base_text is not None:
            raise GuardError("clone baseline was deleted after it was introduced")
        baseline = {"version": 1, "entries": []}
    changed = None if scan_all else changed_paths(root, resolved)
    source_exts = tuple(config.get("sourceExtensions", []))
    if not scan_all:
        relevant = [p for p in (changed or []) if p.endswith(source_exts)]
        if not relevant:
            write_report(report, ["no first-party source changes"])
            print("clone check passed (no source changes)")
            return 0
    timings = {}
    t0 = time.perf_counter()
    regions, files = scan_tree(root, config, None if scan_all else changed, use_cache, timings)
    counts_base = baseline_counts(baseline)
    allow = config.get("allow", [])
    current_counts = count_regions(regions)
    uncovered = []
    lines = []
    seen = defaultdict(int)
    for region in regions:
        key = region_key(region)
        seen[key] += 1
        allowed = allow_clone(region, allow)
        covered = allowed or seen[key] <= counts_base.get(key, 0)
        status = "allowed" if allowed else ("baseline" if covered else "uncovered")
        touches = scan_all or (region.file_a in (changed or set()) or region.file_b in (changed or set()))
        if not scan_all and not touches:
            continue
        lines.append(format_region(region, status))
        if status == "uncovered" and touches:
            uncovered.append(region)
    # growth
    grew = False
    if base_text is not None:
        try:
            base_data = json.loads(base_text)
        except json.JSONDecodeError as exc:
            raise GuardError(f"merge-base clone baseline is invalid: {exc}") from exc
        base_counts = baseline_counts(base_data)
        work_counts = baseline_counts(baseline)
        for key, n in work_counts.items():
            if n > base_counts.get(key, 0):
                grew = True
    stale = []
    check_keys = list(counts_base)
    if not scan_all:
        changed_or_deleted = set(changed or [])
        check_keys = [k for k in counts_base if k[0] in changed_or_deleted or k[1] in changed_or_deleted]
    for key in check_keys:
        if current_counts.get(key, 0) < counts_base.get(key, 0):
            stale.append(key)
    write_report(report, lines)
    timings["wall"] = time.perf_counter() - t0
    code = 0
    if uncovered:
        print(f"uncovered clone regions: {len(uncovered)}")
        for region in uncovered[:30]:
            print(format_region(region, "uncovered"))
        code = 1
    if grew:
        print("clone baseline grew versus the merge base")
        code = 1
    if stale:
        print("stale clone baseline entries; run: python scripts/check-clones.py --prune-baseline")
        code = 1
    if code == 0:
        print(f"clone check passed ({len(regions)} region(s) in scan)")
    if timings_on:
        print_timings(timings)
    return code


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Hard clone check")
    parser.add_argument("--base")
    parser.add_argument("--all", action="store_true")
    parser.add_argument("--list-current", action="store_true")
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--init-baseline", action="store_true")
    parser.add_argument("--from-rev")
    parser.add_argument("--prune-baseline", action="store_true")
    parser.add_argument("--no-cache", action="store_true")
    parser.add_argument("--timings", action="store_true")
    parser.add_argument("--report", default="build/dupguard/clones.txt")
    parser.add_argument("--root", type=Path)
    args = parser.parse_args(argv)
    try:
        root = args.root.resolve() if args.root else repo_root_from()
        config = load_config(root)
        use_cache = not args.no_cache
        if args.list_current:
            return list_current(root, config, args.json, use_cache, args.timings)
        if args.init_baseline:
            return init_baseline(root, config, args.base, args.from_rev)
        if args.prune_baseline:
            return prune_baseline(root, config, args.base)
        report = Path(args.report)
        if not report.is_absolute():
            report = root / report
        return run_check(root, config, args.base, report, args.all, use_cache, args.timings)
    except GuardError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
