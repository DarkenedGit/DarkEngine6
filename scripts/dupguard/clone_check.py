"""Exact-token clone detection. Standard library only."""

from __future__ import annotations

import difflib
import hashlib
import json
import os
import re
import time
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

from common import (
    GuardError,
    changed_paths,
    ensure_parent,
    first_party_sources,
    is_excluded,
    list_git_files,
    posix,
    read_text,
    rename_map,
    write_text_lf,
)

TOKENIZER_VERSION = 1
MOD = (1 << 61) - 1
BASE = 257
CLONE_BASELINE = "scripts/dupguard/clone-baseline.json"


@dataclass
class Token:
    text: str
    line: int


class Tokenizer:
    def __init__(self, path: str, text: str, line: int = 1, allow_preprocessor: bool = True):
        self.path = path
        self.text = text.replace("\r\n", "\n").replace("\r", "\n")
        self.i = 0
        self.line = line
        self.n = len(self.text)
        self.allow_preprocessor = allow_preprocessor

    def error(self, message: str) -> None:
        raise GuardError(f"{self.path}:{self.line}: {message}")

    def peek(self, k: int = 0) -> str:
        j = self.i + k
        return self.text[j] if j < self.n else ""

    def advance(self) -> str:
        ch = self.peek()
        if not ch:
            return ""
        self.i += 1
        if ch == "\n":
            self.line += 1
        return ch

    def startswith(self, s: str) -> bool:
        return self.text.startswith(s, self.i)

    def tokenize(self) -> list[Token]:
        tokens: list[Token] = []
        text = self.text
        n = self.n
        i = self.i
        line = self.line
        allow_pp = self.allow_preprocessor
        while i < n:
            ch = text[i]
            if ch <= " " and ch in " \t\v\f\r":
                i += 1
                continue
            if ch == "\n":
                i += 1
                line += 1
                continue
            if ch == "#" and allow_pp:
                j = i - 1
                while j >= 0 and text[j] in " \t\v\f\r":
                    j -= 1
                if j < 0 or text[j] == "\n":
                    self.i = i
                    self.line = line
                    tokens.extend(self._preprocessor())
                    i = self.i
                    line = self.line
                    continue
            if ch == "/" and i + 1 < n and text[i + 1] == "/":
                i += 2
                nl = text.find("\n", i)
                i = n if nl < 0 else nl
                continue
            if ch == "/" and i + 1 < n and text[i + 1] == "*":
                end = text.find("*/", i + 2)
                if end < 0:
                    self.i = i
                    self.line = line
                    self.error("unterminated comment")
                line += text.count("\n", i, end + 2)
                i = end + 2
                continue
            self.i = i
            self.line = line
            if ch in "\"'" or self._prefixed_literal():
                tokens.append(self._literal())
            elif ch.isdigit() or (ch == "." and i + 1 < n and text[i + 1].isdigit()):
                tokens.append(self._number())
            elif ch.isalpha() or ch == "_":
                tokens.append(self._ident())
            else:
                tokens.append(self._punct())
            i = self.i
            line = self.line
        self.i = i
        self.line = line
        return tokens

    def _at_line_start(self) -> bool:
        j = self.i - 1
        text = self.text
        while j >= 0 and text[j] in " \t\v\f\r":
            j -= 1
        return j < 0 or text[j] == "\n"

    def _line_comment(self) -> None:
        nl = self.text.find("\n", self.i)
        self.i = self.n if nl < 0 else nl

    def _block_comment(self) -> None:
        end = self.text.find("*/", self.i + 2)
        if end < 0:
            self.error("unterminated comment")
        self.line += self.text.count("\n", self.i, end + 2)
        self.i = end + 2

    def _prefixed_literal(self) -> bool:
        rest = self.text[self.i :]
        for prefix in ("u8R", "u8", "LR", "UR", "uR", "u", "U", "L", "R"):
            if rest.startswith(prefix) and len(rest) > len(prefix) and rest[len(prefix)] in "\"'":
                return True
        return False

    def _literal(self) -> Token:
        line = self.line
        start = self.i
        # prefixes
        while self.peek() and (self.peek().isalnum() or self.peek() == "_"):
            if self.peek() in "\"'":
                break
            # stop if next is quote after prefix
            self.advance()
            if self.peek() in "\"'":
                break
        if self.peek() not in "\"'":
            self.error("unterminated literal")
        quote = self.advance()
        raw = "R" in self.text[start : self.i]
        if raw and quote == '"':
            delim = []
            while self.peek() and self.peek() != "(":
                delim.append(self.advance())
            if self.peek() != "(":
                self.error("unterminated raw string")
            self.advance()
            end = ")" + "".join(delim) + '"'
            while self.i < self.n:
                if self.startswith(end):
                    for _ in end:
                        self.advance()
                    return Token(self.text[start : self.i], line)
                self.advance()
            self.error("unterminated raw string")
        while self.i < self.n:
            ch = self.peek()
            if ch == "\\":
                self.advance()
                if self.peek():
                    self.advance()
                continue
            if ch == quote:
                self.advance()
                return Token(self.text[start : self.i], line)
            if ch == "\n" and quote == "'":
                self.error("unterminated character literal")
            self.advance()
        self.error("unterminated literal")
        raise AssertionError

    def _number(self) -> Token:
        line = self.line
        start = self.i
        if self.peek() == "0" and self.peek(1) in "xX":
            self.advance()
            self.advance()
            while self.peek() and (self.peek().isalnum() or self.peek() == "'"):
                self.advance()
        else:
            while self.peek() and (self.peek().isdigit() or self.peek() == "'"):
                self.advance()
            if self.peek() == ".":
                self.advance()
                while self.peek() and (self.peek().isdigit() or self.peek() == "'"):
                    self.advance()
            if self.peek() in "eEpP":
                self.advance()
                if self.peek() in "+-":
                    self.advance()
                while self.peek() and (self.peek().isdigit() or self.peek() == "'"):
                    self.advance()
        while self.peek() and self.peek().isalpha():
            self.advance()
        return Token(self.text[start : self.i], line)

    def _ident(self) -> Token:
        line = self.line
        start = self.i
        text = self.text
        i = self.i
        n = self.n
        while i < n and (text[i].isalnum() or text[i] == "_"):
            i += 1
        self.i = i
        return Token(text[start:i], line)

    def _punct(self) -> Token:
        line = self.line
        three = self.text[self.i : self.i + 3]
        two = self.text[self.i : self.i + 2]
        ops3 = {"<<=", ">>=", "->*"}
        ops2 = {
            "==",
            "!=",
            "<=",
            ">=",
            "&&",
            "||",
            "<<",
            ">>",
            "++",
            "--",
            "->",
            "+=",
            "-=",
            "*=",
            "/=",
            "%=",
            "&=",
            "|=",
            "^=",
            "::",
            ".*",
            "##",
        }
        if three in ops3:
            for _ in range(3):
                self.advance()
            return Token(three, line)
        if two in ops2:
            self.advance()
            self.advance()
            return Token(two, line)
        ch = self.advance()
        return Token(ch, line)

    def _preprocessor(self) -> list[Token]:
        tokens = []
        line = self.line
        buf = []
        while self.i < self.n:
            if self.peek() == "/" and self.peek(1) == "/":
                self._line_comment()
                break
            if self.peek() == "/" and self.peek(1) == "*":
                self._block_comment()
                continue
            if self.peek() == "\\" and self.peek(1) == "\n":
                self.advance()
                self.advance()
                continue
            if self.peek() == "\\" and self.peek(1) == "\r":
                self.advance()
                self.advance()
                if self.peek() == "\n":
                    self.advance()
                continue
            if self.peek() == "\n":
                break
            buf.append(self.advance())
        text = "".join(buf)
        # Tokenize the directive body with a nested tokenizer that shares line numbers poorly;
        # emit a hash token plus identifiers so windows still see the directive.
        nested = Tokenizer(self.path, text, line=line, allow_preprocessor=False)
        for tok in nested.tokenize():
            tokens.append(Token(tok.text, line))
        if self.peek() == "\n":
            self.advance()
        return tokens


_TOKEN_RE = re.compile(
    r"""
    (?P<ws>[ \t\v\f\r\n]+)
  | (?P<line>//[^\n]*)
  | (?P<block>/\*.*?\*/)
  | (?P<raw>(?:u8|u|U|L)?R"(?P<delim>[^()\\\s]{0,16})\((?:.|\n)*?\)(?P=delim)")
  | (?P<str>(?:u8|u|U|L)?"(?:\\.|[^"\\\n])*")
  | (?P<chr>(?:u8|u|U|L)?'(?:\\.|[^'\\\n])*')
  | (?P<num>(?:0[xX][0-9A-Fa-f']+(?:\.[0-9A-Fa-f']*)?(?:[pP][+-]?[0-9']+)?|(?:\d[\d']*(?:\.[\d']*)?|\.[\d']+)(?:[eEpP][+-]?[\d']+)?)[A-Za-z]*)
  | (?P<id>[A-Za-z_][A-Za-z0-9_]*)
  | (?P<op><<=|>>=|==|!=|<=|>=|&&|\|\||<<|>>|\+\+|--|->\*|-\>|\+=|-=|\*=|/=|%=|&=|\|=|\^=|::|\.\*|\#\#)
  | (?P<other>.)
    """,
    re.DOTALL | re.VERBOSE,
)

_HASH_CACHE: dict[str, int] = {}


def _unterminated(path: str, text: str) -> None:
    # Fall back to the strict scanner so the error names the file and line.
    Tokenizer(path, text).tokenize()
    raise GuardError(f"{path}: unterminated comment or literal")


def _consume_matches(path: str, text: str, start: int, end: int, line: int, tokens: list[Token], emit_line: int | None) -> int:
    chunk = text if start == 0 and end == len(text) else text[start:end]
    pos = 0
    limit = len(chunk)
    for m in _TOKEN_RE.finditer(chunk):
        if m.start() != pos:
            _unterminated(path, text)
        kind = m.lastgroup
        value = m.group(0)
        if kind in {"ws", "line", "block"}:
            if kind == "block" and not value.endswith("*/"):
                _unterminated(path, text)
            line += value.count("\n")
        else:
            tokens.append(Token(value, emit_line if emit_line is not None else line))
            line += value.count("\n")
        pos = m.end()
    if pos != limit:
        _unterminated(path, text)
    return line


def _fast_tokens(path: str, text: str, start_line: int = 1, allow_preprocessor: bool = True) -> list[Token]:
    tokens: list[Token] = []
    if not allow_preprocessor:
        _consume_matches(path, text, 0, len(text), start_line, tokens, None)
        return tokens
    line = start_line
    i = 0
    n = len(text)
    while i < n:
        # Find the next preprocessor line, then tokenize the span before it with finditer.
        next_pp = -1
        search = i
        while True:
            hash_at = text.find("#", search)
            if hash_at < 0 or hash_at >= n:
                break
            j = hash_at - 1
            while j >= i and text[j] in " \t\v\f\r":
                j -= 1
            if j < i or text[j] == "\n":
                next_pp = hash_at
                break
            search = hash_at + 1
        span_end = n if next_pp < 0 else next_pp
        line = _consume_matches(path, text, i, span_end, line, tokens, None)
        if next_pp < 0:
            break
        k = next_pp
        buf = []
        start_line = line
        while k < n:
            if text.startswith("//", k):
                nl = text.find("\n", k)
                k = n if nl < 0 else nl
                break
            if text.startswith("/*", k):
                end = text.find("*/", k + 2)
                if end < 0:
                    _unterminated(path, text)
                buf.append(" ")
                line += text.count("\n", k, end + 2)
                k = end + 2
                continue
            if text[k] == "\\" and k + 1 < n and text[k + 1] == "\n":
                line += 1
                k += 2
                continue
            if text[k] == "\n":
                break
            buf.append(text[k])
            k += 1
        _consume_matches(path, "".join(buf), 0, len(buf), start_line, tokens, start_line)
        if k < n and text[k] == "\n":
            line += 1
            k += 1
        i = k
    return tokens


def tokenize_file(path: str, text: str) -> list[Token]:
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    # Detect obvious unterminated comments/strings with a cheap scan, then use the regex tokenizer.
    if "/*" in text and text.count("/*") != text.count("*/"):
        # Counts can disagree when markers appear in strings; fall back only if the strict scanner fails.
        try:
            return Tokenizer(path, text).tokenize()
        except GuardError:
            raise
    try:
        return _fast_tokens(path, text)
    except GuardError:
        raise
    except Exception:
        return Tokenizer(path, text).tokenize()


def token_hash_value(text: str) -> int:
    cached = _HASH_CACHE.get(text)
    if cached is not None:
        return cached
    h = 1469598103934665603
    for b in text.encode("utf-8"):
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    value = h % MOD
    _HASH_CACHE[text] = value
    return value


def window_hashes(tokens: list[Token], width: int) -> list[int]:
    n = len(tokens)
    if n < width:
        return []
    cache = _HASH_CACHE
    values = [0] * n
    for i, tok in enumerate(tokens):
        text = tok.text
        cached = cache.get(text)
        if cached is None:
            cached = token_hash_value(text)
        values[i] = cached
    pow_base = pow(BASE, width - 1, MOD)
    mod = MOD
    base = BASE
    h = 0
    for i in range(width):
        h = (h * base + values[i]) % mod
    out = [h]
    append = out.append
    for i in range(width, n):
        h = (h - values[i - width] * pow_base) % mod
        h = (h * base + values[i]) % mod
        append(h)
    return out


def fragment_hash(tokens: list[Token]) -> str:
    blob = b"\0".join(t.text.encode("utf-8") for t in tokens)
    return "sha256:" + hashlib.sha256(blob).hexdigest()


def content_sha(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


class CloneCache:
    def __init__(self, root: Path, cache_dir: str, width: int, enabled: bool):
        self.root = root
        self.dir = root / cache_dir
        self.width = width
        self.enabled = enabled

    def key_path(self, sha: str) -> Path:
        return self.dir / f"{TOKENIZER_VERSION}-{self.width}-{sha}.json"

    def load(self, sha: str) -> tuple[list[Token], list[int]] | None:
        if not self.enabled:
            return None
        path = self.key_path(sha)
        if not path.is_file():
            return None
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
            tokens = [Token(t[0], int(t[1])) for t in data["tokens"]]
            hashes = [int(h) for h in data["hashes"]]
            return tokens, hashes
        except (OSError, json.JSONDecodeError, KeyError, TypeError, ValueError):
            return None

    def store(self, sha: str, tokens: list[Token], hashes: list[int]) -> None:
        if not self.enabled:
            return
        self.dir.mkdir(parents=True, exist_ok=True)
        path = self.key_path(sha)
        payload = {"tokens": [[t.text, t.line] for t in tokens], "hashes": hashes}
        path.write_text(json.dumps(payload, separators=(",", ":")), encoding="utf-8")


@dataclass
class Region:
    file_a: str
    file_b: str
    start_a: int
    end_a: int
    start_b: int
    end_b: int
    line_a0: int
    line_a1: int
    line_b0: int
    line_b1: int
    tokens: int
    token_hash: str


def clone_sources(root: Path, config: dict) -> list[str]:
    # first_party_sources already applies excludePaths, which include clone-only files.
    return first_party_sources(root, config, extra_exclude_clones=True)


def _tokenize_one(item: tuple[str, str, int]) -> tuple[str, str, list[tuple[str, int]], list[int]]:
    path, text, width = item
    tokens = tokenize_file(path, text)
    hashes = window_hashes(tokens, width)
    return path, content_sha(text), [(t.text, t.line) for t in tokens], hashes


def load_tokens(root: Path, files: list[str], cache: CloneCache, width: int, timings: dict) -> dict[str, tuple[list[Token], list[int]]]:
    out = {}
    t0 = time.perf_counter()
    pending: list[tuple[str, str, int]] = []
    for path in files:
        text = read_text(root / path)
        sha = content_sha(text)
        cached = cache.load(sha)
        if cached is not None:
            out[path] = cached
            continue
        pending.append((path, text, sha))
    hash_time = 0.0
    for path, text, sha in pending:
        tokens = tokenize_file(path, text)
        h0 = time.perf_counter()
        hashes = window_hashes(tokens, width)
        hash_time += time.perf_counter() - h0
        cache.store(sha, tokens, hashes)
        out[path] = (tokens, hashes)
    timings["tokenize"] = time.perf_counter() - t0 - hash_time
    timings["window"] = hash_time
    return out


def find_regions(file_tokens: dict[str, tuple[list[Token], list[int]]], width: int, changed: set[str] | None, timings: dict) -> list[Region]:
    t0 = time.perf_counter()
    index: dict[int, list[tuple[str, int]]] = {}
    files = sorted(file_tokens)
    for path in files:
        hashes = file_tokens[path][1]
        for i, h in enumerate(hashes):
            bucket = index.get(h)
            if bucket is None:
                index[h] = [(path, i)]
            else:
                bucket.append((path, i))
    timings["hash"] = time.perf_counter() - t0

    t1 = time.perf_counter()
    # Collect matching window pairs.
    pair_hits: dict[tuple[str, str, int], list[tuple[int, int]]] = defaultdict(list)
    seen_pairs = set()
    for h, occ in index.items():
        if len(occ) < 2:
            continue
        for a in range(len(occ)):
            for b in range(a + 1, len(occ)):
                fa, ia = occ[a]
                fb, ib = occ[b]
                if fa == fb and abs(ia - ib) < width:
                    continue
                ta = [t.text for t in file_tokens[fa][0][ia : ia + width]]
                tb = [t.text for t in file_tokens[fb][0][ib : ib + width]]
                if ta != tb:
                    continue
                if fa < fb or (fa == fb and ia < ib):
                    left, right = (fa, ia), (fb, ib)
                else:
                    left, right = (fb, ib), (fa, ia)
                if changed is not None and left[0] not in changed and right[0] not in changed:
                    continue
                offset = right[1] - left[1]
                pair_hits[(left[0], right[0], offset)].append((left[1], right[1]))
    regions: list[Region] = []
    for (fa, fb, offset), hits in pair_hits.items():
        hits = sorted(set(hits))
        merged = []
        for start_a, start_b in hits:
            if not merged:
                merged.append([start_a, start_a + width, start_b, start_b + width])
                continue
            last = merged[-1]
            if start_a <= last[1] and start_b <= last[3]:
                last[1] = max(last[1], start_a + width)
                last[3] = max(last[3], start_b + width)
            else:
                merged.append([start_a, start_a + width, start_b, start_b + width])
        # Merge adjacent regions that advance together.
        compact = []
        for item in merged:
            if compact and item[0] <= compact[-1][1] and item[2] <= compact[-1][3]:
                compact[-1][1] = max(compact[-1][1], item[1])
                compact[-1][3] = max(compact[-1][3], item[3])
            else:
                compact.append(item)
        tokens_a = file_tokens[fa][0]
        tokens_b = file_tokens[fb][0]
        for start_a, end_a, start_b, end_b in compact:
            frag = tokens_a[start_a:end_a]
            regions.append(
                Region(
                    file_a=fa,
                    file_b=fb,
                    start_a=start_a,
                    end_a=end_a,
                    start_b=start_b,
                    end_b=end_b,
                    line_a0=tokens_a[start_a].line,
                    line_a1=tokens_a[end_a - 1].line,
                    line_b0=tokens_b[start_b].line,
                    line_b1=tokens_b[end_b - 1].line,
                    tokens=end_a - start_a,
                    token_hash=fragment_hash(frag),
                )
            )
    regions.sort(key=lambda r: (r.file_a, r.file_b, r.start_a, r.start_b))
    timings["merge"] = time.perf_counter() - t1
    return regions


def region_key(region: Region) -> tuple[str, str, str]:
    files = tuple(sorted([region.file_a, region.file_b]))
    if region.file_a == region.file_b:
        files = (region.file_a, region.file_b)
    return (files[0], files[1], region.token_hash)


def load_clone_baseline(root: Path) -> dict | None:
    path = root / CLONE_BASELINE
    if not path.is_file():
        return None
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise GuardError(f"invalid clone baseline: {exc}") from exc
    if not isinstance(data, dict) or "entries" not in data:
        raise GuardError("clone baseline must be an object with entries")
    return data


def dump_clone_baseline(entries: list[dict], min_tokens: int) -> str:
    entries = sorted(entries, key=lambda e: (e["files"][0], e["files"][1], e["tokenHash"]))
    lines = ["{", f'  "version": 1,', f'  "minTokens": {min_tokens},', '  "entries": [']
    for i, entry in enumerate(entries):
        comma = "," if i + 1 < len(entries) else ""
        lines.append("    " + json.dumps(entry, separators=(",", ":"), ensure_ascii=True) + comma)
    lines.append("  ]")
    lines.append("}")
    return "\n".join(lines) + "\n"


def baseline_counts(data: dict | None) -> dict[tuple[str, str, str], int]:
    out = {}
    if not data:
        return out
    for entry in data.get("entries", []):
        files = entry.get("files") or ["", ""]
        key = (files[0], files[1], entry.get("tokenHash", ""))
        out[key] = int(entry.get("pairs", 1))
    return out


def allow_clone(region: Region, allow: list[dict]) -> bool:
    files = sorted([region.file_a, region.file_b])
    for entry in allow:
        if entry.get("kind") != "clone":
            continue
        if entry.get("cloneHash") != region.token_hash:
            continue
        allowed = sorted(entry.get("files", []))
        if files == allowed or set(files) <= set(entry.get("files", [])):
            return True
    return False


def count_regions(regions: list[Region]) -> dict[tuple[str, str, str], int]:
    counts: dict[tuple[str, str, str], int] = defaultdict(int)
    for region in regions:
        counts[region_key(region)] += 1
    return counts


def mapped_line_span(old_text: str, new_text: str, line0: int, line1: int) -> tuple[int, int]:
    """Map a 1-based inclusive line span from old_text onto new_text."""
    old_lines = old_text.splitlines()
    new_lines = new_text.splitlines()
    if not old_lines or not new_lines or line1 < line0:
        return (line0, line1)
    matcher = difflib.SequenceMatcher(a=old_lines, b=new_lines, autojunk=False)
    mapped: list[int] = []
    for tag, i1, i2, j1, j2 in matcher.get_opcodes():
        for old_idx in range(i1, i2):
            old_line = old_idx + 1
            if old_line < line0 or old_line > line1:
                continue
            if tag == "equal":
                mapped.append(j1 + (old_idx - i1) + 1)
            elif tag == "replace" and j2 > j1:
                mapped.append(j1 + 1)
                mapped.append(j2)
            else:
                mapped.append(max(1, j1 if j1 > 0 else 1))
    if not mapped:
        return (line0, line1)
    return (min(mapped), max(mapped))


def spans_overlap(a0: int, a1: int, b0: int, b1: int) -> bool:
    return a0 <= b1 and b0 <= a1


def renamed_path(path: str, renames: dict[str, str]) -> str:
    return renames.get(path, path)


def region_corresponds(current: Region, base: Region, renames: dict[str, str], base_text, current_text) -> bool:
    """True when current is the same clone region as base after edits that changed the token hash."""
    base_a = renamed_path(base.file_a, renames)
    base_b = renamed_path(base.file_b, renames)
    if current.file_a == current.file_b:
        if base_a != current.file_a or base_b != current.file_b:
            return False
        sides = ((base.line_a0, base.line_a1, current.line_a0, current.line_a1, base.file_a, current.file_a),
                 (base.line_b0, base.line_b1, current.line_b0, current.line_b1, base.file_b, current.file_b))
    else:
        current_files = {current.file_a, current.file_b}
        if {base_a, base_b} != current_files:
            return False
        if base_a == current.file_a:
            sides = ((base.line_a0, base.line_a1, current.line_a0, current.line_a1, base.file_a, current.file_a),
                     (base.line_b0, base.line_b1, current.line_b0, current.line_b1, base.file_b, current.file_b))
        else:
            sides = ((base.line_a0, base.line_a1, current.line_b0, current.line_b1, base.file_a, current.file_b),
                     (base.line_b0, base.line_b1, current.line_a0, current.line_a1, base.file_b, current.file_a))
    for old0, old1, new0, new1, old_path, new_path in sides:
        old = base_text(old_path)
        new = current_text(new_path)
        if old is None or new is None:
            return False
        mapped0, mapped1 = mapped_line_span(old, new, old0, old1)
        if not spans_overlap(mapped0, mapped1, new0, new1):
            return False
    return True


def surviving_baseline_counts(baseline: dict | None, base_regions: list[Region], current_regions: list[Region], renames: dict[str, str], base_text, current_text) -> dict[tuple[str, str, str], int]:
    """Count baseline clones that still exist, including ones whose token hash changed in place."""
    counts = baseline_counts(baseline)
    current_hash = count_regions(current_regions)
    base_by_key: dict[tuple[str, str, str], list[Region]] = defaultdict(list)
    for region in base_regions:
        base_by_key[region_key(region)].append(region)
    surviving: dict[tuple[str, str, str], int] = {}
    used_current: set[int] = set()
    for key, want in counts.items():
        have = min(want, current_hash.get(key, 0))
        if have:
            matched = 0
            for idx, region in enumerate(current_regions):
                if matched >= have:
                    break
                if region_key(region) == key and idx not in used_current:
                    used_current.add(idx)
                    matched += 1
        if current_hash.get(key, 0) >= want:
            if have:
                surviving[key] = have
            continue
        for base_region in base_by_key.get(key, []):
            if have >= want:
                break
            for idx, region in enumerate(current_regions):
                if idx in used_current:
                    continue
                if region_corresponds(region, base_region, renames, base_text, current_text):
                    used_current.add(idx)
                    have += 1
                    break
        if have:
            surviving[key] = have
    return surviving
