"""Name and parameter normalization for the duplicate check."""

from __future__ import annotations

import re

QUALIFIERS = (
    "std::",
    "Dark::",
    "Math::",
    "AI::",
    "Terrain::",
    "Physics::",
    "Combat::",
    "Audio::",
    "Save::",
)

ANON_RE = re.compile(r"__anon[0-9A-Za-z]+")
IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")


def replace_anon(scope: str) -> str:
    if not scope:
        return ""
    return ANON_RE.sub("{anon}", scope)


def strip_de_prefix(name: str) -> str:
    if name.startswith("DE_"):
        return name[3:]
    if name.startswith("de_"):
        return name[3:]
    return name


def normalize_free_name(name: str) -> str:
    return strip_de_prefix(name).replace("_", "").lower()


def split_top(text: str, sep: str) -> list[str]:
    parts: list[str] = []
    buf: list[str] = []
    depth_paren = depth_brack = depth_brace = depth_angle = 0
    for ch in text:
        if ch == sep and depth_paren == depth_brack == depth_brace == depth_angle == 0:
            parts.append("".join(buf).strip())
            buf = []
            continue
        buf.append(ch)
        if ch == "(":
            depth_paren += 1
        elif ch == ")":
            depth_paren = max(0, depth_paren - 1)
        elif ch == "[":
            depth_brack += 1
        elif ch == "]":
            depth_brack = max(0, depth_brack - 1)
        elif ch == "{":
            depth_brace += 1
        elif ch == "}":
            depth_brace = max(0, depth_brace - 1)
        elif ch == "<":
            depth_angle += 1
        elif ch == ">":
            depth_angle = max(0, depth_angle - 1)
    tail = "".join(buf).strip()
    if tail:
        parts.append(tail)
    return parts


def split_params(signature: str) -> list[str]:
    text = signature.strip()
    if "(" in text:
        start = text.find("(")
        depth = 0
        end = None
        for i, ch in enumerate(text[start:], start):
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
                if depth == 0:
                    end = i
                    break
        if end is not None:
            text = text[start + 1 : end]
        elif text.startswith("(") and text.endswith(")"):
            text = text[1:-1]
    parts = split_top(text, ",")
    if parts == ["void"]:
        return []
    return parts


def strip_default(param: str) -> str:
    depth_paren = depth_brack = depth_brace = depth_angle = 0
    for i, ch in enumerate(param):
        if ch == "=" and depth_paren == depth_brack == depth_brace == depth_angle == 0:
            return param[:i].strip()
        if ch == "(":
            depth_paren += 1
        elif ch == ")":
            depth_paren = max(0, depth_paren - 1)
        elif ch == "[":
            depth_brack += 1
        elif ch == "]":
            depth_brack = max(0, depth_brack - 1)
        elif ch == "{":
            depth_brace += 1
        elif ch == "}":
            depth_brace = max(0, depth_brace - 1)
        elif ch == "<":
            depth_angle += 1
        elif ch == ">":
            depth_angle = max(0, depth_angle - 1)
    return param.strip()


def drop_type_words(text: str) -> str:
    text = re.sub(r"\b(const|volatile|struct|class)\b", " ", text)
    changed = True
    while changed:
        changed = False
        for qual in QUALIFIERS:
            if qual in text:
                text = text.replace(qual, "")
                changed = True
    text = text.replace("unsigned int", "uint32_t")
    return text


def squeeze_ptr(text: str) -> str:
    text = re.sub(r"\s+", " ", text).strip()
    text = text.replace(" *", "*").replace("* ", "*")
    text = text.replace(" & &", "&&").replace("& &", "&&")
    text = text.replace(" &", "&").replace("& ", "&")
    text = text.replace(" &&", "&&")
    return text.strip()


def strip_param_name(param: str) -> str:
    param = param.strip()
    array_suffix = ""
    match = re.search(r"(\[[^\]]*\])+\s*$", param)
    if match:
        array_suffix = re.sub(r"\s+", "", match.group(0))
        param = param[: match.start()].rstrip()
    # Function-pointer parameters keep their full spelling after name removal attempts.
    if "(" in param:
        return squeeze_ptr(param) + array_suffix
    tokens = param.split()
    if len(tokens) >= 2:
        last = tokens[-1]
        if IDENT_RE.fullmatch(last) and last not in {
            "char",
            "short",
            "int",
            "long",
            "float",
            "double",
            "bool",
            "void",
            "wchar_t",
            "char8_t",
            "char16_t",
            "char32_t",
            "auto",
            "signed",
            "unsigned",
        }:
            # Drop a trailing identifier that is the parameter name.
            if not last.endswith("*") and not last.endswith("&"):
                tokens = tokens[:-1]
    text = " ".join(tokens).strip()
    # Names glued to pointers: float*dst, Matrix4f&m
    text = re.sub(r"([*&]+)([A-Za-z_][A-Za-z0-9_]*)$", r"\1", text)
    return squeeze_ptr(text) + array_suffix


def normalize_param(param: str) -> str:
    param = strip_default(param)
    param = drop_type_words(param)
    param = strip_param_name(param)
    param = squeeze_ptr(param)
    param = param.replace("unsigned int", "uint32_t")
    return param


def normalize_params(signature: str) -> str:
    return ",".join(normalize_param(p) for p in split_params(signature) if p)


def display_params(signature: str) -> str:
    shown = []
    for raw in split_params(signature):
        item = strip_default(raw)
        item = strip_param_name(item)
        item = squeeze_ptr(item)
        shown.append(item)
    return ", ".join(shown)


def method_qualifiers(signature: str, properties: str) -> str:
    quals = []
    sig = signature or ""
    props = set((properties or "").split(",")) if properties else set()
    # ctags often appends const after the parameter list.
    tail = ""
    if ")" in sig:
        tail = sig[sig.rfind(")") + 1 :].strip()
    if "const" in props or re.search(r"\bconst\b", tail):
        quals.append("const")
    if "volatile" in props or re.search(r"\bvolatile\b", tail):
        quals.append("volatile")
    if "&&" in tail:
        quals.append("&&")
    elif re.search(r"(^|[^&])&([^&]|$)", tail):
        quals.append("&")
    return "".join(quals)


def template_key(template_field: str) -> str:
    if not template_field:
        return ""
    text = template_field.strip()
    if text.startswith("<") and text.endswith(">"):
        text = text[1:-1]
    parts = split_top(text, ",")
    kinds = []
    requires = ""
    for i, part in enumerate(parts):
        piece = part.strip()
        if "requires" in piece:
            requires = piece[piece.find("requires") :]
            piece = piece[: piece.find("requires")].strip()
        kind = "type"
        if piece.startswith("template"):
            kind = "template"
        elif re.match(r"^(bool|char|int|unsigned|size_t|auto|decltype)", piece):
            kind = "nontype"
        kinds.append(f"${i}:{kind}")
    key = "<" + ",".join(kinds) + ">"
    if requires:
        key += " " + re.sub(r"\s+", " ", requires)
    return key
