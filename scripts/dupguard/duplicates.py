"""Hard duplicate detection for free functions, types, and methods."""

from __future__ import annotations

import json
import re
from collections import defaultdict
from pathlib import Path

from common import (
    GuardError,
    changed_paths,
    file_at_rev,
    load_config,
    owner_for,
    posix,
    read_text,
    rename_map,
    resolve_base,
    write_text_lf,
)
from normalize import normalize_free_name, normalize_params
from symbols import Entity, load_index

BASELINE_PATH = "scripts/dupguard/duplicate-baseline.json"


def member_id(ent: Entity, path: str | None = None) -> str:
    path = path or ent.file
    if ent.kind == "free-function" and ent.file_local:
        return f"file:{path}::{ent.name}"
    if ent.kind == "free-function":
        scope = ent.scope or ""
        ident = f"external:{scope}::{ent.name}"
        if len({p for p, _ in ent.definitions}) > 1:
            ident += f"@{path}"
        return ident
    if ent.kind == "method":
        return f"method:{ent.qualified}@{path}"
    return f"type:{ent.qualified}@{path}"


def group_key(kind: str, name: str, params: str) -> tuple[str, str, str]:
    return (kind, name, params)


def parse_ifdef_guards(root: Path, path: str) -> list[tuple[int, str]]:
    """Return (line, guard-id) for each line. Guard-id is empty at file scope."""
    full = root / path
    if not full.is_file():
        return []
    lines = read_text(full).splitlines()
    stack: list[str] = []
    out = []
    counter = 0
    for i, line in enumerate(lines, 1):
        stripped = line.strip()
        if stripped.startswith("#"):
            directive = stripped[1:].strip()
            if directive.startswith("ifdef ") or directive.startswith("ifndef ") or directive.startswith("if "):
                counter += 1
                stack.append(f"{path}:{counter}:{directive}")
            elif directive.startswith("elif ") or directive.startswith("else"):
                if stack:
                    base = stack[-1].rsplit(":", 1)[0]
                    stack[-1] = f"{base}:{directive}"
            elif directive.startswith("endif"):
                if stack:
                    stack.pop()
        out.append((i, "|".join(stack)))
    return out


def mutually_exclusive(root: Path, defs: list[tuple[str, int]]) -> bool:
    if len(defs) < 2:
        return False
    files = {p for p, _ in defs}
    if len(files) == 1:
        path = defs[0][0]
        guards = dict(parse_ifdef_guards(root, path))
        ids = [guards.get(line, "") for _, line in defs]
        if all(ids) and len(set(ids)) == len(ids):
            # Same #if chain if they share a prefix before the last branch.
            prefixes = [i.rsplit(":", 1)[0] if ":" in i else i for i in ids]
            return len(set(prefixes)) == 1
        return False
    # Cross-file complementary _WIN32 guards.
    texts = []
    for path, _ in defs:
        full = root / path
        texts.append(read_text(full) if full.is_file() else "")
    has_ifdef = any(re.search(r"#\s*ifdef\s+_WIN32", t) or re.search(r"#\s*if\s+defined\s*\(\s*_WIN32\s*\)", t) for t in texts)
    has_ifndef = any(re.search(r"#\s*ifndef\s+_WIN32", t) or re.search(r"#\s*if\s+!\s*defined\s*\(\s*_WIN32\s*\)", t) for t in texts)
    return has_ifdef and has_ifndef and len(files) == len(defs)


def class_bases(index) -> dict[str, list[str]]:
    out = {}
    for qname, info in index.class_info.items():
        bases = []
        for base in info.get("inherits", []):
            base = re.sub(r"<.*>", "", base).strip()
            bases.append(base)
        out[qname] = bases
    return out


def resolve_base_name(name: str, class_info: dict) -> str | None:
    if name in class_info:
        return name
    matches = [q for q in class_info if q.endswith("::" + name) or q == name]
    if len(matches) == 1:
        return matches[0]
    return None


def is_override(ent: Entity, index, methods_by_class: dict) -> bool:
    props = set((ent.properties or "").split(",")) if ent.properties else set()
    if "override" in props or "final" in props:
        return True
    bases = class_bases(index)
    start = ent.scope
    seen = set()
    stack = list(bases.get(start, []))
    while stack:
        base = stack.pop()
        resolved = resolve_base_name(base, index.class_info) or base
        if resolved in seen:
            continue
        seen.add(resolved)
        for other in methods_by_class.get(resolved, []):
            if other.name != ent.name:
                continue
            if other.params != ent.params:
                continue
            oprops = set((other.properties or "").split(",")) if other.properties else set()
            if "virtual" in oprops or other.signature.endswith("= 0") or "override" in oprops:
                return True
        stack.extend(bases.get(resolved, []))
        # Also try short name lookup
        short = resolved.split("::")[-1]
        for qname in bases:
            if qname.endswith("::" + short) or qname == short:
                stack.extend(bases.get(qname, []))
    return False


def collect_groups(index) -> tuple[list[dict], list[str]]:
    warnings: list[str] = []
    free_groups: dict[tuple[str, str], list[Entity]] = defaultdict(list)
    type_groups: dict[str, list[Entity]] = defaultdict(list)
    method_groups: dict[str, list[Entity]] = defaultdict(list)
    methods_by_class: dict[str, list[Entity]] = defaultdict(list)
    free_by_norm_name: dict[str, set[str]] = defaultdict(set)
    nested_names: dict[str, list[Entity]] = defaultdict(list)

    for ent in index.entities:
        if ent.kind == "free-function":
            free_groups[(ent.norm_name, ent.params)].append(ent)
            free_by_norm_name[ent.norm_name].add(ent.params)
        elif ent.kind == "type":
            type_groups[ent.norm_name].append(ent)
        elif ent.kind == "nested-type":
            nested_names[ent.norm_name].append(ent)
        elif ent.kind == "method":
            method_groups[ent.method_key].append(ent)
            methods_by_class[ent.scope].append(ent)

    groups = []
    for (norm, params), ents in sorted(free_groups.items()):
        # Unique entities; a merged declaration/definition is one entity.
        uniq = []
        seen = set()
        for ent in ents:
            ident = member_id(ent)
            if ident in seen:
                continue
            seen.add(ident)
            uniq.append(ent)
        if len(uniq) >= 2:
            groups.append(
                {
                    "kind": "free-function",
                    "name": norm,
                    "params": params,
                    "entities": uniq,
                    "members": sorted(member_id(e) for e in uniq),
                }
            )
        if len(free_by_norm_name[norm]) > 1:
            warnings.append(f"warning: free function {norm} has overloads with different parameters")

    suffixes = index.config.get("warningSuffixes", [])
    names = set(free_by_norm_name)
    for name in sorted(names):
        for suffix in suffixes:
            if name.endswith(suffix) and name[: -len(suffix)] in names and name[: -len(suffix)]:
                warnings.append(f"warning: free function {name} looks like a suffix variant of {name[: -len(suffix)]}")

    for norm, ents in sorted(type_groups.items()):
        # Distinct qualified names or distinct definitions.
        uniq = []
        seen = set()
        for ent in ents:
            ident = (ent.qualified, ent.file)
            if ident in seen:
                continue
            seen.add(ident)
            uniq.append(ent)
        scopes = {e.qualified for e in uniq}
        files = {e.file for e in uniq}
        if len(scopes) >= 2 or (len(uniq) >= 2 and len(files) >= 2 and len(scopes) == 1):
            # Two definitions of the same type in different files also count.
            if len(scopes) >= 2 or len(files) >= 2:
                groups.append(
                    {
                        "kind": "type",
                        "name": norm,
                        "params": "",
                        "entities": uniq,
                        "members": sorted(member_id(e) for e in uniq),
                    }
                )

    for key, ents in sorted(method_groups.items()):
        defs = []
        for ent in ents:
            defs.extend(ent.definitions or [])
        # One entity per method key after merge; extra independent definitions are the error.
        independent = []
        for ent in ents:
            unique_defs = sorted(set(ent.definitions))
            if len(unique_defs) >= 2 and not mutually_exclusive(index.root, unique_defs):
                if is_override(ent, index, methods_by_class) and len(unique_defs) == 1:
                    continue
                independent.append(ent)
            elif len(ents) >= 2:
                independent.append(ent)
        live = [e for e in ents if not is_override(e, index, methods_by_class)]
        def_count = sum(len(set(e.definitions)) for e in ents)
        if def_count >= 2:
            all_defs = []
            for e in ents:
                all_defs.extend(e.definitions)
            if mutually_exclusive(index.root, all_defs):
                continue
            if all(is_override(e, index, methods_by_class) for e in ents) and def_count == len(ents):
                # Each derived class has one override definition.
                continue
            groups.append(
                {
                    "kind": "method",
                    "name": ents[0].qualified,
                    "params": ents[0].params,
                    "entities": ents,
                    "members": sorted({member_id(e, path) for e in ents for path, _ in (e.definitions or [(e.file, e.line)])}),
                }
            )

    for norm, ents in sorted(nested_names.items()):
        files = {e.file for e in ents}
        if len(files) >= 2:
            warnings.append(f"warning: nested type {ents[0].name} appears in {len(files)} files")

    # Deduplicate warnings
    warnings = sorted(set(warnings))
    return groups, warnings


def load_baseline(root: Path) -> list[dict] | None:
    path = root / BASELINE_PATH
    if not path.is_file():
        return None
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise GuardError(f"invalid baseline JSON: {exc}") from exc
    if not isinstance(data, list):
        raise GuardError("duplicate baseline must be a JSON array")
    return data


def dump_baseline(entries: list[dict]) -> str:
    lines = ["["]
    for i, entry in enumerate(entries):
        comma = "," if i + 1 < len(entries) else ""
        lines.append(json.dumps(entry, separators=(",", ":"), ensure_ascii=True) + comma)
    lines.append("]")
    return "\n".join(lines) + "\n"


def baseline_index(entries: list[dict]) -> dict[tuple[str, str, str], set[str]]:
    out = {}
    for entry in entries:
        key = (entry.get("kind", ""), entry.get("name", ""), entry.get("params", ""))
        out[key] = set(entry.get("members", []))
    return out


def remap_member(member: str, renames: dict[str, str]) -> str:
    for old, new in renames.items():
        member = member.replace(old, new)
    return member


def allow_covers(group: dict, allow: list[dict]) -> bool:
    files = sorted({e.file for e in group["entities"]})
    for entry in allow:
        if entry.get("kind") != group["kind"]:
            continue
        name = entry.get("name", "")
        if group["kind"] == "method":
            if name != group["name"] and name != group["entities"][0].qualified:
                continue
        else:
            if normalize_free_name(name) != group["name"] and name != group["name"]:
                continue
        if "params" in entry and entry["params"] != group["params"]:
            continue
        allowed_files = set(entry.get("files", []))
        if set(files) <= allowed_files:
            return True
    return False


def group_status(group: dict, baseline: dict, allow: list[dict], renames: dict[str, str]) -> str:
    if allow_covers(group, allow):
        return "allowed"
    key = (group["kind"], group["name"], group["params"])
    covered = baseline.get(key)
    if covered is None:
        return "unresolved"
    members = {remap_member(m, renames) for m in group["members"]}
    covered_remap = {remap_member(m, renames) for m in covered}
    if members <= covered_remap:
        return "baseline"
    return "unresolved"


def stale_baseline(groups: list[dict], baseline_entries: list[dict], renames: dict[str, str]) -> list[str]:
    current = {}
    for group in groups:
        current[(group["kind"], group["name"], group["params"])] = {remap_member(m, renames) for m in group["members"]}
    stale = []
    for entry in baseline_entries:
        key = (entry.get("kind", ""), entry.get("name", ""), entry.get("params", ""))
        members = {remap_member(m, renames) for m in entry.get("members", [])}
        have = current.get(key, set())
        extra = members - have
        if extra or key not in current:
            stale.append(f"{key[0]} {key[1]}({key[2]})")
    return stale


def baseline_grew(working: list[dict], base_text: str | None) -> bool:
    if base_text is None:
        return False
    try:
        base_entries = json.loads(base_text)
    except json.JSONDecodeError as exc:
        raise GuardError(f"merge-base baseline is invalid JSON: {exc}") from exc
    base_idx = baseline_index(base_entries)
    for entry in working:
        key = (entry.get("kind", ""), entry.get("name", ""), entry.get("params", ""))
        members = set(entry.get("members", []))
        if key not in base_idx:
            return True
        if not members <= base_idx[key]:
            return True
    return False


def reuse_hint(group: dict, config: dict) -> str:
    ents = group["entities"]
    owners = [e.owner for e in ents]
    files = [e.file for e in ents]
    if any(e.file_local for e in ents):
        return "reuse means moving it to a shared header in a library both files can use, not including the .cpp"
    editor = {"DarkEditor", "DarkEditorCore"}
    engineish = {"DarkFoundation", "DarkAssets", "DarkRender", "DarkNet", "DarkGameplay", "DarkEngine", "SandboxGame", "Sandbox2DGame", "app-Sandbox", "app-Sandbox2D"}
    if any(o in editor for o in owners) and any(o in engineish for o in owners):
        return "editor code cannot be included here; if both need it, move it down to the engine"
    if "DarkEditor" in owners and "DarkEditorCore" in owners:
        return "DarkEditorCore must not see ImGui or DarkEditor"
    if any(o in {"SandboxGame", "Sandbox2DGame"} for o in owners) and any(
        o in {"DarkFoundation", "DarkAssets", "DarkRender", "DarkNet", "DarkGameplay", "DarkEngine"} for o in owners
    ):
        return "engine libraries do not link game libraries"
    first = ents[0]
    return f"reuse {first.qualified} from {first.file}"


def format_group(group: dict, status: str, config: dict) -> str:
    lines = [f"{group['kind']} {group['name']}({group['params']}) [{status}]"]
    for ent in group["entities"]:
        lines.append(f"  {ent.file}:{ent.line}  {ent.owner}  {ent.qualified}")
    lines.append(f"  hint: {reuse_hint(group, config)}")
    return "\n".join(lines)


def groups_to_baseline(groups: list[dict]) -> list[dict]:
    entries = []
    for group in groups:
        entries.append(
            {
                "kind": group["kind"],
                "name": group["name"],
                "params": group["params"],
                "members": group["members"],
            }
        )
    entries.sort(key=lambda e: (e["kind"], e["name"], e["params"], ",".join(e["members"])))
    return entries


def scan(root: Path, config: dict):
    index = load_index(root, config)
    groups, warnings = collect_groups(index)
    return index, groups, warnings
