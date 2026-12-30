"""Universal Ctags extractor and logical-symbol builder."""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import tempfile
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path

from common import GuardError, first_party_sources, owner_for, posix, read_text, require_owners
from normalize import (
    display_params,
    method_qualifiers,
    normalize_free_name,
    normalize_params,
    replace_anon,
    template_key,
)

CTAGS_ARGS = [
    "--languages=C++",
    "--map-C++=+.inl",
    "--kinds-C++=cdefgmnpstuv",
    "--fields=+neKStpzai",
    "--fields-C++=+{properties}{template}",
    "--output-format=json",
    "-f",
    "-",
]

HEADER_EXTS = {".h", ".hpp", ".inl", ".hh"}
OPERATOR_RE = re.compile(r"^operator")
ANON_NAME_RE = re.compile(r"^__anon")


@dataclass
class Tag:
    name: str
    kind: str
    path: str
    line: int
    end: int
    scope: str
    scope_kind: str
    access: str
    signature: str
    typeref: str
    inherits: str
    properties: str
    template: str
    file_local: bool


@dataclass
class Entity:
    kind: str
    name: str
    qualified: str
    signature: str
    display_sig: str
    visibility: str
    file: str
    line: int
    description: str
    owner: str
    file_local: bool
    scope: str
    params: str
    norm_name: str
    method_key: str
    properties: str
    template: str
    inherits: str
    definitions: list[tuple[str, int]] = field(default_factory=list)
    declarations: list[tuple[str, int]] = field(default_factory=list)
    nested: bool = False


def find_ctags() -> str:
    env = os.environ.get("CTAGS")
    candidates = []
    if env:
        candidates.append(env)
    which = shutil.which("ctags")
    if which:
        candidates.append(which)
    for extra in ("ctags-universal", "/usr/bin/ctags-universal", "/usr/bin/ctags"):
        found = shutil.which(extra) if os.path.sep not in extra else (extra if os.path.isfile(extra) else None)
        if found:
            candidates.append(found)
    seen = set()
    for cand in candidates:
        if not cand or cand in seen:
            continue
        seen.add(cand)
        try:
            proc = subprocess.run([cand, "--version"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=False)
        except OSError:
            continue
        text = (proc.stdout or "") + (proc.stderr or "")
        if "Universal Ctags" in text:
            return cand
    raise GuardError(
        "Universal Ctags 5.9+ is required. Install universal-ctags and put it on PATH, or set CTAGS to the binary."
    )


def parse_version(text: str) -> tuple[int, int, int]:
    match = re.search(r"Universal Ctags\s+(\d+)\.(\d+)(?:\.(\d+))?", text)
    if not match:
        raise GuardError("ctags is not Universal Ctags 5.9+")
    return int(match.group(1)), int(match.group(2)), int(match.group(3) or 0)


def require_ctags_version(binary: str, minimum: str) -> None:
    proc = subprocess.run([binary, "--version"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=False)
    text = (proc.stdout or "") + (proc.stderr or "")
    got = parse_version(text)
    need_parts = [int(p) for p in minimum.split(".")]
    while len(need_parts) < 3:
        need_parts.append(0)
    if got < tuple(need_parts[:3]):
        raise GuardError(f"Universal Ctags {minimum}+ is required, found {got[0]}.{got[1]}.{got[2]}")


def run_ctags(root: Path, files: list[str], binary: str) -> list[Tag]:
    tags: list[Tag] = []
    if not files:
        return tags
    # Keep command lines short on Windows.
    chunk_size = 80
    for i in range(0, len(files), chunk_size):
        chunk = files[i : i + chunk_size]
        with tempfile.NamedTemporaryFile("w", encoding="utf-8", suffix=".txt", delete=False) as handle:
            handle.write("\n".join(chunk) + "\n")
            list_path = handle.name
        try:
            proc = subprocess.run(
                [binary, *CTAGS_ARGS, "-L", list_path],
                cwd=root,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                check=False,
            )
        finally:
            os.unlink(list_path)
        if proc.returncode != 0:
            err = proc.stderr.decode("utf-8", "replace").strip()
            raise GuardError(f"ctags failed: {err or proc.returncode}")
        for raw in proc.stdout.decode("utf-8", "replace").splitlines():
            raw = raw.strip()
            if not raw:
                continue
            try:
                obj = json.loads(raw)
            except json.JSONDecodeError as exc:
                raise GuardError(f"ctags emitted invalid JSON: {exc}") from exc
            if obj.get("_type") != "tag":
                continue
            tags.append(
                Tag(
                    name=obj.get("name") or "",
                    kind=obj.get("kind") or "",
                    path=posix(obj.get("path") or ""),
                    line=int(obj.get("line") or 0),
                    end=int(obj.get("end") or 0),
                    scope=obj.get("scope") or "",
                    scope_kind=obj.get("scopeKind") or "",
                    access=obj.get("access") or "",
                    signature=obj.get("signature") or "",
                    typeref=obj.get("typeref") or "",
                    inherits=obj.get("inherits") or "",
                    properties=obj.get("properties") or "",
                    template=obj.get("template") or "",
                    file_local=bool(obj.get("file")),
                )
            )
    return tags


def is_header(path: str) -> bool:
    return Path(path).suffix.lower() in HEADER_EXTS


def return_type(typeref: str) -> str:
    if typeref.startswith("typename:"):
        return typeref.split(":", 1)[1]
    return typeref


def comment_above(lines: list[str], line_no: int) -> str:
    if line_no <= 1 or line_no > len(lines) + 1:
        return ""
    i = line_no - 2
    while i >= 0 and re.match(r"^\s*template\s*<", lines[i]):
        i -= 1
    collected: list[str] = []
    while i >= 0:
        text = lines[i].rstrip()
        stripped = text.strip()
        if not stripped:
            break
        if stripped.startswith("//"):
            collected.append(stripped[2:].strip())
            i -= 1
            continue
        if stripped.endswith("*/"):
            block = [stripped]
            i -= 1
            while i >= 0:
                block.append(lines[i].rstrip())
                if "/*" in lines[i]:
                    break
                i -= 1
            blob = " ".join(reversed(block))
            blob = re.sub(r"/\*+|\*+/", " ", blob)
            blob = re.sub(r"^\s*\*\s?", " ", blob, flags=re.M)
            collected.append(re.sub(r"\s+", " ", blob).strip())
            break
        break
    if not collected:
        return ""
    text = " ".join(reversed(collected)).strip()
    sentence = re.split(r"(?<=[.!?])\s+", text, maxsplit=1)[0]
    sentence = sentence.replace("|", "/").replace("\n", " ")
    if len(sentence) > 160:
        sentence = sentence[:160].rstrip()
    return sentence


class SymbolIndex:
    def __init__(self, root: Path, config: dict):
        self.root = root
        self.config = config
        self.files = first_party_sources(root, config)
        require_owners(self.files, config)
        self.ctags = find_ctags()
        require_ctags_version(self.ctags, config.get("ctagsMinVersion", "5.9.0"))
        self.tags = run_ctags(root, self.files, self.ctags)
        self.file_lines: dict[str, list[str]] = {}
        self.classes_by_short: dict[str, list[tuple[str, str]]] = defaultdict(list)
        self.class_info: dict[str, dict] = {}
        self.entities: list[Entity] = []
        self._build()

    def lines_for(self, path: str) -> list[str]:
        if path not in self.file_lines:
            full = self.root / path
            self.file_lines[path] = read_text(full).splitlines() if full.is_file() else []
        return self.file_lines[path]

    def resolve_scope(self, tag: Tag) -> str:
        scope = replace_anon(tag.scope)
        if not scope:
            return ""
        if tag.scope_kind in {"class", "struct", "union"} and "::" not in scope.replace("{anon}", ""):
            short = tag.scope.split("::")[-1]
            candidates = self.classes_by_short.get(short, [])
            qualified = []
            for qname, path in candidates:
                if qname not in qualified:
                    qualified.append(qname)
            if len(qualified) == 1:
                return qualified[0]
            same_file = [q for q, p in candidates if p == tag.path]
            if len(set(same_file)) == 1:
                return same_file[0]
            same_dir = [q for q, p in candidates if Path(p).parent == Path(tag.path).parent]
            if len(set(same_dir)) == 1:
                return same_dir[0]
        return scope

    def _index_types(self) -> None:
        for tag in self.tags:
            if tag.kind not in {"class", "struct", "enum", "union"}:
                continue
            scope = replace_anon(tag.scope)
            qname = f"{scope}::{tag.name}" if scope else tag.name
            self.classes_by_short[tag.name].append((qname, tag.path))
            info = self.class_info.setdefault(
                qname,
                {"inherits": [], "file": tag.path, "line": tag.line, "kind": tag.kind, "scope": scope, "name": tag.name},
            )
            if tag.inherits:
                for base in tag.inherits.split(","):
                    base = base.strip()
                    if base:
                        info["inherits"].append(base)
            if is_header(tag.path) and not is_header(info["file"]):
                info["file"] = tag.path
                info["line"] = tag.line

    def _build(self) -> None:
        self._index_types()
        grouped: dict[tuple, Entity] = {}
        ignore = set(self.config.get("ignoreNames", []))
        for tag in self.tags:
            if tag.kind in {"class", "struct", "enum"}:
                if tag.scope_kind == "function":
                    continue
                self._add_type(grouped, tag)
                continue
            if tag.kind not in {"function", "prototype"}:
                continue
            if tag.name in ignore or ANON_NAME_RE.match(tag.name) or tag.name.startswith("~") or OPERATOR_RE.match(tag.name):
                continue
            if tag.scope_kind == "function":
                continue
            scope = self.resolve_scope(tag)
            if tag.scope_kind in {"class", "struct", "union"}:
                class_short = scope.split("::")[-1] if scope else ""
                if tag.name == class_short:
                    continue
                self._add_method(grouped, tag, scope)
            else:
                self._add_free(grouped, tag, scope)
        self.entities = list(grouped.values())

    def _visibility(self, tag: Tag, file_local: bool) -> str:
        props = (tag.properties or "").split(",")
        if file_local or "{anon}" in replace_anon(tag.scope) or "static" in props:
            if tag.scope_kind not in {"class", "struct", "union"}:
                return "file-local"
        return tag.access or "public"

    def _prefer_file(self, current: str, incoming: str) -> str:
        if is_header(incoming) and not is_header(current):
            return incoming
        return current

    def _add_type(self, grouped: dict, tag: Tag) -> None:
        scope = replace_anon(tag.scope)
        if tag.scope and tag.scope_kind in {"class", "struct", "union"} and "::" not in tag.scope:
            matches = [q for q, _ in self.classes_by_short.get(tag.scope, [])]
            if len(set(matches)) == 1:
                scope = matches[0]
        parent_is_type = tag.scope_kind in {"class", "struct", "union"}
        qname = f"{scope}::{tag.name}" if scope else tag.name
        key = ("type", qname, tag.path if parent_is_type or "{anon}" in scope else qname)
        # Namespace-scope types merge by qualified name. Nested types stay per parent.
        if not parent_is_type and "{anon}" not in scope:
            key = ("type", qname)
        else:
            key = ("type", qname, tag.path)
        ent = grouped.get(key)
        desc = comment_above(self.lines_for(tag.path), tag.line)
        owner = owner_for(tag.path, self.config) or ""
        file_local = tag.file_local or "{anon}" in scope
        if ent is None:
            grouped[key] = Entity(
                kind="nested-type" if parent_is_type else "type",
                name=tag.name,
                qualified=qname,
                signature="",
                display_sig=qname,
                visibility="file-local" if file_local else (tag.access or "public"),
                file=tag.path,
                line=tag.line,
                description=desc,
                owner=owner,
                file_local=file_local,
                scope=scope,
                params="",
                norm_name=normalize_free_name(tag.name),
                method_key="",
                properties=tag.properties,
                template=tag.template,
                inherits=tag.inherits,
                definitions=[(tag.path, tag.line)],
                nested=parent_is_type,
            )
            return
        ent.definitions.append((tag.path, tag.line))
        preferred = self._prefer_file(ent.file, tag.path)
        if preferred != ent.file:
            ent.file = preferred
            ent.line = tag.line
            if desc:
                ent.description = desc
        elif desc and not ent.description:
            ent.description = desc

    def _add_free(self, grouped: dict, tag: Tag, scope: str) -> None:
        props = set((tag.properties or "").split(",")) if tag.properties else set()
        # ctags marks a .cpp-only forward declaration as file-local even when the
        # definition has external linkage. Static and anonymous-namespace helpers
        # are the file-local entities.
        file_local = "{anon}" in scope or "static" in props
        params = normalize_params(tag.signature)
        tkey = template_key(tag.template)
        if file_local:
            key = ("free-local", tag.path, tag.name, params, tkey)
            qualified_scope = f"{scope}" if scope else ""
        else:
            key = ("free-ext", scope, tag.name, params, tkey)
            qualified_scope = scope
        display_scope = replace_anon(qualified_scope)
        qname = f"{display_scope}::{tag.name}" if display_scope else tag.name
        ret = return_type(tag.typeref) or "void"
        display = f"{qname}({display_params(tag.signature)}) -> {ret}"
        desc = comment_above(self.lines_for(tag.path), tag.line)
        owner = owner_for(tag.path, self.config) or ""
        is_def = tag.kind == "function"
        ent = grouped.get(key)
        if ent is None:
            grouped[key] = Entity(
                kind="free-function",
                name=tag.name,
                qualified=qname,
                signature=tag.signature,
                display_sig=display,
                visibility=self._visibility(tag, file_local),
                file=tag.path,
                line=tag.line,
                description=desc,
                owner=owner,
                file_local=file_local,
                scope=scope,
                params=params,
                norm_name=normalize_free_name(tag.name),
                method_key="",
                properties=tag.properties,
                template=tag.template,
                inherits="",
                definitions=[(tag.path, tag.line)] if is_def else [],
                declarations=[] if is_def else [(tag.path, tag.line)],
            )
            return
        if is_def:
            ent.definitions.append((tag.path, tag.line))
        else:
            ent.declarations.append((tag.path, tag.line))
        preferred = self._prefer_file(ent.file, tag.path)
        if preferred != ent.file or (is_header(tag.path) and tag.kind == "prototype"):
            if is_header(tag.path):
                ent.file = tag.path
                ent.line = tag.line
                ent.display_sig = display
                if desc:
                    ent.description = desc
        elif desc and not ent.description:
            ent.description = desc

    def _add_method(self, grouped: dict, tag: Tag, scope: str) -> None:
        params = normalize_params(tag.signature)
        quals = method_qualifiers(tag.signature, tag.properties)
        tkey = template_key(tag.template)
        qname = f"{scope}::{tag.name}" if scope else tag.name
        method_key = f"{qname}({params}){quals}{tkey}"
        # Anonymous-namespace classes include the file in identity.
        ident_file = tag.path if "{anon}" in scope else ""
        key = ("method", method_key, ident_file)
        ret = return_type(tag.typeref) or "void"
        display = f"{qname}({display_params(tag.signature)}) -> {ret}"
        if quals:
            display = f"{qname}({display_params(tag.signature)}) {quals} -> {ret}"
        desc = comment_above(self.lines_for(tag.path), tag.line)
        owner = owner_for(tag.path, self.config) or ""
        is_def = tag.kind == "function"
        ent = grouped.get(key)
        if ent is None:
            grouped[key] = Entity(
                kind="method",
                name=tag.name,
                qualified=qname,
                signature=tag.signature,
                display_sig=display,
                visibility=tag.access or "public",
                file=tag.path,
                line=tag.line,
                description=desc,
                owner=owner,
                file_local="{anon}" in scope,
                scope=scope,
                params=params,
                norm_name=tag.name,
                method_key=method_key,
                properties=tag.properties,
                template=tag.template,
                inherits="",
                definitions=[(tag.path, tag.line)] if is_def else [],
                declarations=[] if is_def else [(tag.path, tag.line)],
            )
            return
        if is_def:
            ent.definitions.append((tag.path, tag.line))
        else:
            ent.declarations.append((tag.path, tag.line))
        if tag.properties:
            merged = set((ent.properties or "").split(",")) | set(tag.properties.split(","))
            ent.properties = ",".join(sorted(p for p in merged if p))
        preferred = self._prefer_file(ent.file, tag.path)
        if is_header(tag.path):
            ent.file = tag.path
            ent.line = tag.line
            if desc:
                ent.description = desc
            ent.display_sig = display
            if tag.access:
                ent.visibility = tag.access
        elif desc and not ent.description:
            ent.description = desc

    def catalog_entities(self) -> list[Entity]:
        out = []
        for ent in self.entities:
            if ent.kind == "nested-type":
                continue
            out.append(ent)
        return out


def load_index(root: Path, config: dict) -> SymbolIndex:
    return SymbolIndex(root, config)
