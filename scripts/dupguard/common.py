"""Shared helpers for the duplicate-symbol guard. Standard library only."""

from __future__ import annotations

import fnmatch
import json
import os
import re
import subprocess
import sys
from pathlib import Path


class GuardError(Exception):
    """Tool, config, or git failure. Callers exit 2."""


def repo_root_from(start: Path | None = None) -> Path:
    here = (start or Path(__file__)).resolve()
    if here.is_file():
        here = here.parent
    for candidate in [here, *here.parents]:
        if (candidate / "scripts" / "dupguard" / "dupguard-config.json").is_file():
            return candidate
        if (candidate / ".git").exists() and (candidate / "AGENTS.md").is_file():
            return candidate
    raise GuardError("cannot find the DarkEngine6 repository root")


def load_config(root: Path) -> dict:
    path = root / "scripts" / "dupguard" / "dupguard-config.json"
    if not path.is_file():
        raise GuardError(f"missing config: {path.as_posix()}")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise GuardError(f"invalid JSON in {path.as_posix()}: {exc}") from exc
    if not isinstance(data, dict) or data.get("version") != 1:
        raise GuardError("dupguard-config.json must be an object with version 1")
    validate_allowlist(data.get("allow", []))
    return data


def validate_allowlist(entries) -> None:
    if not isinstance(entries, list):
        raise GuardError("allow must be an array")
    allowed_kinds = {"type", "free-function", "method", "nested-type", "clone"}
    required = {"kind", "name", "files", "reason"}
    optional = {"params", "cloneHash"}
    for i, entry in enumerate(entries):
        if not isinstance(entry, dict):
            raise GuardError(f"allow[{i}] must be an object")
        unknown = set(entry) - required - optional
        if unknown:
            raise GuardError(f"allow[{i}] has unknown fields: {sorted(unknown)}")
        missing = required - set(entry)
        if missing:
            raise GuardError(f"allow[{i}] missing fields: {sorted(missing)}")
        if entry["kind"] not in allowed_kinds:
            raise GuardError(f"allow[{i}] has invalid kind {entry['kind']!r}")
        if not isinstance(entry["reason"], str) or not entry["reason"].strip():
            raise GuardError(f"allow[{i}] needs a nonempty reason")
        if not isinstance(entry["files"], list) or not entry["files"]:
            raise GuardError(f"allow[{i}] needs a nonempty files list")
        if not all(isinstance(p, str) and p for p in entry["files"]):
            raise GuardError(f"allow[{i}] files must be nonempty strings")
        if entry["kind"] == "clone":
            if entry.get("name", None) != "":
                raise GuardError(f"allow[{i}] clone entries use an empty name")
            clone_hash = entry.get("cloneHash")
            if not isinstance(clone_hash, str) or not clone_hash:
                raise GuardError(f"allow[{i}] clone entries require cloneHash")
        elif "cloneHash" in entry:
            raise GuardError(f"allow[{i}] cloneHash is only valid for clone entries")
        if "params" in entry and not isinstance(entry["params"], str):
            raise GuardError(f"allow[{i}] params must be a string")


def posix(path: str | Path) -> str:
    return str(path).replace("\\", "/")


def glob_match(path: str, pattern: str) -> bool:
    path = posix(path)
    pattern = posix(pattern)
    if pattern.endswith("/**"):
        prefix = pattern[:-3]
        return path == prefix or path.startswith(prefix + "/")
    if "**" in pattern:
        regex = "^" + re.escape(pattern).replace(r"\*\*", ".*").replace(r"\*", "[^/]*") + "$"
        return re.match(regex, path) is not None
    return fnmatch.fnmatch(path, pattern)


def is_excluded(path: str, config: dict) -> bool:
    path = posix(path)
    for pattern in config.get("excludePaths", []):
        if glob_match(path, pattern):
            return True
    return False


def owner_for(path: str, config: dict) -> str | None:
    path = posix(path)
    for entry in config.get("libraryMap", []):
        if glob_match(path, entry["glob"]):
            return entry["owner"]
    return None


def git(root: Path, args: list[str], check: bool = True, input_bytes: bytes | None = None) -> subprocess.CompletedProcess:
    try:
        proc = subprocess.run(
            ["git", *args],
            cwd=root,
            input=input_bytes,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
    except OSError as exc:
        raise GuardError(f"git failed to start: {exc}") from exc
    if check and proc.returncode != 0:
        err = proc.stderr.decode("utf-8", "replace").strip()
        raise GuardError(f"git {' '.join(args)} failed: {err or proc.returncode}")
    return proc


def git_text(root: Path, args: list[str]) -> str:
    return git(root, args).stdout.decode("utf-8", "replace")


def resolve_base(root: Path, base: str | None) -> str:
    if base:
        proc = git(root, ["rev-parse", "--verify", base], check=False)
        if proc.returncode != 0:
            raise GuardError(f"cannot resolve --base {base}")
        return proc.stdout.decode("utf-8", "replace").strip()
    proc = git(root, ["merge-base", "origin/main", "HEAD"], check=False)
    if proc.returncode != 0:
        proc = git(root, ["rev-parse", "--verify", "HEAD"], check=False)
        if proc.returncode != 0:
            raise GuardError("cannot resolve merge base or HEAD")
    return proc.stdout.decode("utf-8", "replace").strip()


def list_git_files(root: Path) -> list[str]:
    proc = git(root, ["ls-files", "--cached", "--others", "--exclude-standard", "-z"], check=False)
    if proc.returncode == 0:
        raw = proc.stdout.split(b"\0")
        files = []
        for item in raw:
            if not item:
                continue
            files.append(posix(item.decode("utf-8", "surrogateescape")))
        return files
    files = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in {".git", "build", "build-sourcetrail", "linux-tests-out"}]
        for name in filenames:
            full = Path(dirpath) / name
            files.append(posix(full.relative_to(root)))
    return files


def first_party_sources(root: Path, config: dict, extra_exclude_clones: bool = False) -> list[str]:
    exts = tuple(config.get("sourceExtensions", [".h", ".hpp", ".inl", ".cpp", ".cc", ".cxx"]))
    out = []
    for path in list_git_files(root):
        if not path.endswith(exts):
            continue
        if is_excluded(path, config):
            continue
        if extra_exclude_clones and path in ("Assets/cgltf_impl.cpp", "Media/LoadingScreenFont.inl"):
            continue
        full = root / path
        if not full.is_file():
            continue
        out.append(path)
    out.sort()
    return out


def require_owners(paths: list[str], config: dict) -> None:
    missing = [p for p in paths if owner_for(p, config) is None]
    if missing:
        preview = ", ".join(missing[:12])
        more = "" if len(missing) <= 12 else f" (+{len(missing) - 12} more)"
        raise GuardError(f"first-party source has no catalog owner: {preview}{more}")


def read_text(path: Path) -> str:
    data = path.read_bytes()
    if data.startswith(b"\xef\xbb\xbf"):
        data = data[3:]
    return data.decode("utf-8", "replace")


def write_text_lf(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if not text.endswith("\n"):
        text += "\n"
    path.write_bytes(text.replace("\r\n", "\n").replace("\r", "\n").encode("utf-8"))


def normalize_newlines(text: str) -> str:
    return text.replace("\r\n", "\n").replace("\r", "\n")


def eprint(*args) -> None:
    print(*args, file=sys.stderr)


def ensure_parent(path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)


def cat_file_batch(root: Path, specs: list[str]) -> dict[str, bytes | None]:
    """Read blobs named as '<rev>:<path>' through one git cat-file --batch process."""
    if not specs:
        return {}
    payload = "".join(spec + "\n" for spec in specs).encode("utf-8")
    proc = git(root, ["cat-file", "--batch"], input_bytes=payload)
    data = proc.stdout
    out: dict[str, bytes | None] = {}
    offset = 0
    for spec in specs:
        nl = data.find(b"\n", offset)
        if nl < 0:
            raise GuardError("truncated git cat-file --batch output")
        header = data[offset:nl].decode("utf-8", "replace")
        offset = nl + 1
        if header.endswith(" missing"):
            out[spec] = None
            continue
        parts = header.split()
        if len(parts) < 3:
            raise GuardError(f"unexpected cat-file header: {header}")
        size = int(parts[2])
        blob = data[offset : offset + size]
        offset += size
        if offset < len(data) and data[offset : offset + 1] == b"\n":
            offset += 1
        out[spec] = blob
    return out


def file_at_rev(root: Path, rev: str, path: str) -> str | None:
    blobs = cat_file_batch(root, [f"{rev}:{path}"])
    blob = blobs[f"{rev}:{path}"]
    if blob is None:
        return None
    return blob.decode("utf-8", "replace")


def changed_paths(root: Path, base: str) -> set[str]:
    names: set[str] = set()
    for args in (
        ["diff", "--name-only", "-M", base, "HEAD"],
        ["diff", "--name-only", "-M"],
        ["diff", "--name-only", "-M", "--cached"],
        ["ls-files", "--others", "--exclude-standard"],
    ):
        proc = git(root, args, check=False)
        if proc.returncode != 0:
            continue
        for line in proc.stdout.decode("utf-8", "replace").splitlines():
            if line.strip():
                names.add(posix(line.strip()))
    return names


def rename_map(root: Path, base: str) -> dict[str, str]:
    mapping: dict[str, str] = {}
    proc = git(root, ["diff", "-M", "--name-status", base], check=False)
    if proc.returncode != 0:
        return mapping
    for line in proc.stdout.decode("utf-8", "replace").splitlines():
        parts = line.split("\t")
        if len(parts) >= 3 and parts[0].startswith("R"):
            mapping[posix(parts[1])] = posix(parts[2])
    return mapping
