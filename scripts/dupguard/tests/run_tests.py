#!/usr/bin/env python3
"""Fixture tests for the duplicate-symbol guard."""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SCRIPTS = ROOT / "scripts"


def run(cmd, cwd, check=False):
    proc = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if check and proc.returncode != 0:
        raise AssertionError(f"{cmd} failed ({proc.returncode}): {proc.stderr or proc.stdout}")
    return proc


def write(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text.replace("\r\n", "\n"), encoding="utf-8")


def copy_tools(dst: Path) -> None:
    shutil.copytree(SCRIPTS / "dupguard", dst / "scripts" / "dupguard", dirs_exist_ok=True)
    for name in ("api-index.py", "check-duplicates.py", "check-clones.py"):
        shutil.copy2(SCRIPTS / name, dst / "scripts" / name)
    # Tests use a tiny owner map.
    cfg = json.loads((dst / "scripts" / "dupguard" / "dupguard-config.json").read_text(encoding="utf-8"))
    cfg["libraryMap"] = [
        {"glob": "Math/**", "owner": "DarkFoundation"},
        {"glob": "Core/**", "owner": "DarkFoundation"},
        {"glob": "Render/**", "owner": "DarkRender"},
        {"glob": "EditorCore/**", "owner": "DarkEditorCore"},
        {"glob": "EditorUi/**", "owner": "DarkEditor"},
        {"glob": "Editor/**", "owner": "app-SandboxEditor"},
        {"glob": "Sandbox/**", "owner": "app-Sandbox"},
    ]
    cfg["catalogOwners"] = [
        "DarkFoundation",
        "DarkRender",
        "DarkEditorCore",
        "DarkEditor",
        "app-SandboxEditor",
        "app-Sandbox",
    ]
    cfg["allow"] = []
    write(dst / "scripts" / "dupguard" / "dupguard-config.json", json.dumps(cfg, indent=2) + "\n")
    for name in ("duplicate-baseline.json", "clone-baseline.json"):
        path = dst / "scripts" / "dupguard" / name
        if path.exists():
            path.unlink()
    write(dst / "AGENTS.md", "test\n")
    write(dst / ".gitignore", "build/\n__pycache__/\n")


def init_repo(files: dict[str, str]) -> Path:
    tmp = Path(tempfile.mkdtemp(prefix="dupguard-test-"))
    copy_tools(tmp)
    for rel, text in files.items():
        write(tmp / rel, text)
    run(["git", "init"], tmp, check=True)
    run(["git", "config", "user.email", "test@example.com"], tmp, check=True)
    run(["git", "config", "user.name", "Test"], tmp, check=True)
    run(["git", "add", "."], tmp, check=True)
    run(["git", "commit", "-m", "init"], tmp, check=True)
    run(["git", "branch", "-M", "main"], tmp, check=True)
    run(["git", "update-ref", "refs/remotes/origin/main", "HEAD"], tmp, check=True)
    return tmp


def py(repo: Path, script: str, *args: str):
    return run([sys.executable, str(repo / "scripts" / script), "--root", str(repo), *args], repo)


class Failures(list):
    def check(self, cond, msg):
        if not cond:
            self.append(msg)


def test_catalog(fails: Failures) -> None:
    repo = init_repo(
        {
            "Math/A.h": "namespace Dark { namespace Math {\n// Box type.\nclass Box { public: int Size() const; };\ninline int helper(int x) { return x; }\n}}\n",
            "Math/A.cpp": '#include "Math/A.h"\nnamespace { int localAdd(int a, int b) { return a + b; } }\nnamespace Dark { namespace Math { int Box::Size() const { return 1; } }}\n',
            "Math/B.inl": "namespace Dark { namespace Math { inline int fromInl() { return 2; } }}\n",
            "Core/Log.h": "namespace Dark { inline int logOnly() { return 0; } }\n",
            "UnitTests/T.cpp": "int testOnly() { return 0; }\n",
            "third_party/x.cpp": "int vendor() { return 0; }\n",
        }
    )
    try:
        gen = py(repo, "api-index.py")
        fails.check(gen.returncode == 0, f"catalog generate failed: {gen.stderr}")
        again = py(repo, "api-index.py")
        fails.check(again.returncode == 0, "second generate failed")
        cat = (repo / "docs" / "api-index" / "DarkFoundation.md").read_text(encoding="utf-8")
        fails.check("helper" in cat, "catalog missing header helper")
        fails.check("localAdd" in cat, "catalog missing anonymous helper")
        fails.check("fromInl" in cat, "catalog missing .inl symbol")
        fails.check("testOnly" not in cat, "catalog included UnitTests")
        fails.check("vendor" not in cat, "catalog included third_party")
        fails.check("{anon}" in cat, "catalog did not rewrite anonymous namespace")
        check = py(repo, "api-index.py", "--check")
        fails.check(check.returncode == 0, f"--check failed: {check.stdout} {check.stderr}")
        # Unrelated blank line should not change the catalog.
        p = repo / "Math" / "A.cpp"
        p.write_text(p.read_text(encoding="utf-8") + "\n", encoding="utf-8")
        gen2 = py(repo, "api-index.py")
        fails.check(gen2.returncode == 0, "regen after blank line failed")
        cat2 = (repo / "docs" / "api-index" / "DarkFoundation.md").read_text(encoding="utf-8")
        fails.check(cat == cat2, "blank line changed the catalog")
        stale = repo / "docs" / "api-index" / "DarkFoundation.md"
        stale.write_text(stale.read_text(encoding="utf-8") + "- extra\n", encoding="utf-8")
        bad = py(repo, "api-index.py", "--check")
        fails.check(bad.returncode == 1, "stale catalog did not exit 1")
    finally:
        shutil.rmtree(repo, ignore_errors=True)


def test_duplicates(fails: Failures) -> None:
    repo = init_repo(
        {
            "Math/A.h": "namespace Dark { inline int copyMatrix(int x) { return x; } }\n",
            "Math/B.h": "namespace Dark { inline int CopyMatrix(int x) { return x; } }\n",
            "Math/C.h": "namespace Dark { inline int destroyPart(int x) { return x; } }\n",
            "Math/D.h": "struct One { int Get() const; int Size() const; void tick(); void tick() const; };\nstruct Two { int Get() const; int Size() const; };\n",
            "Math/D.cpp": "int One::Get() const { return 1; }\nint One::Size() const { return 1; }\nvoid One::tick() {}\nvoid One::tick() const {}\nint Two::Get() const { return 2; }\nint Two::Size() const { return 2; }\n",
            "Math/E.h": "struct Base { virtual void Draw(); };\nstruct Derived : Base { void Draw() override; };\nstruct Other : Base { void Draw(); };\n",
            "Math/E.cpp": "void Base::Draw() {}\nvoid Derived::Draw() {}\nvoid Other::Draw() {}\n",
            "Math/F.h": "struct Box2 { int Size() const; };\nstruct Box3 { int Size() const; };\nstruct Outer { struct Impl; void go(); };\n",
            "Math/F.cpp": "int Box2::Size() const { return 2; }\nint Box3::Size() const { return 3; }\nstruct Outer::Impl { void go(); };\nvoid Outer::go() {}\nvoid Outer::Impl::go() {}\n",
            "Math/G.cpp": "#ifdef _WIN32\nint platformOnly() { return 1; }\n#else\nint platformOnly() { return 2; }\n#endif\n",
            "UnitTests/T.cpp": "int copyMatrix(int x) { return x; }\n",
            "third_party/x.cpp": "int copyMatrix(int x) { return x; }\n",
        }
    )
    try:
        listed = py(repo, "check-duplicates.py", "--list-current", "--json")
        fails.check(listed.returncode == 0, f"--list-current failed: {listed.stderr}")
        data = json.loads(listed.stdout)
        names = {(g["kind"], g["name"]) for g in data["groups"]}
        fails.check(("free-function", "copymatrix") in names, "CopyMatrix did not match copyMatrix")
        fails.check(("free-function", "destroypart") not in names, "destroyPart was treated as a duplicate")
        fails.check(not any(g["kind"] == "method" and g["name"].endswith("::Get") for g in data["groups"]), "Get in different classes collided")
        fails.check(not any(g["kind"] == "method" and "Draw" in g["name"] for g in data["groups"]), "overrides were treated as duplicates")
        fails.check(not any(g["kind"] == "method" and g["name"].endswith("::tick") for g in data["groups"]), "const pair collided")
        fails.check(not any(g["kind"] == "method" and "Size" in g["name"] for g in data["groups"]), "2D/3D Size collided")
        fails.check(not any(g["kind"] == "free-function" and g["name"] == "platformonly" for g in data["groups"]), "ifdef variants collided")
        # Declaration plus definition of One::Get should pass.
        fails.check(not any(g["kind"] == "method" and g["name"] == "One::Get" for g in data["groups"]), "declaration plus definition failed")

        # New copy exits 1 once a baseline exists.
        init = py(repo, "check-duplicates.py", "--init-baseline")
        fails.check(init.returncode == 0, f"init baseline failed: {init.stderr} {init.stdout}")
        write(repo / "Math" / "H.h", "namespace Dark { inline int copyMatrix(int x) { return x + 1; } }\n")
        bad = py(repo, "check-duplicates.py", "--base", "HEAD")
        fails.check(bad.returncode == 1, "new free-function copy did not exit 1")
        (repo / "Math" / "H.h").unlink()

        # Duplicate exact qualified method.
        write(repo / "Math" / "D2.cpp", "int One::Get() const { return 9; }\n")
        listed = py(repo, "check-duplicates.py", "--list-current", "--json")
        data = json.loads(listed.stdout)
        fails.check(any(g["kind"] == "method" and g["name"] == "One::Get" for g in data["groups"]), "duplicate method was not listed")
        (repo / "Math" / "D2.cpp").unlink()

        # Allowlist without reason exits 2.
        cfg_path = repo / "scripts" / "dupguard" / "dupguard-config.json"
        cfg = json.loads(cfg_path.read_text(encoding="utf-8"))
        cfg["allow"] = [{"kind": "free-function", "name": "copyMatrix", "files": ["Math/A.h", "Math/B.h"], "reason": ""}]
        write(cfg_path, json.dumps(cfg))
        bad = py(repo, "check-duplicates.py", "--list-current")
        fails.check(bad.returncode == 2, "allowlist without reason did not exit 2")
        cfg["allow"] = []
        write(cfg_path, json.dumps(cfg, indent=2) + "\n")

        # Prune after removing a duplicate.
        (repo / "Math" / "B.h").unlink()
        prune = py(repo, "check-duplicates.py", "--prune-baseline")
        fails.check(prune.returncode == 0, f"prune failed: {prune.stderr}")
        ok = py(repo, "check-duplicates.py", "--base", "HEAD")
        fails.check(ok.returncode == 0, f"check after prune failed: {ok.stdout} {ok.stderr}")

        # Stale baseline fails if we restore the file without pruning? After prune, reintroducing should fail.
        write(repo / "Math" / "B.h", "namespace Dark { inline int CopyMatrix(int x) { return x; } }\n")
        reintro = py(repo, "check-duplicates.py", "--base", "HEAD")
        fails.check(reintro.returncode == 1, "reintroduced duplicate did not fail")
    finally:
        shutil.rmtree(repo, ignore_errors=True)


def _block(n: int, tag: str) -> str:
    sys.path.insert(0, str(SCRIPTS / "dupguard"))
    from clone_check import tokenize_file

    parts = [f"int {tag}() {{"]
    i = 0
    while True:
        parts.append(f"  int v{i} = {i} + {i + 1};")
        body = "\n".join(parts) + "\n  return v0;\n}\n"
        if len(tokenize_file(f"{tag}.cpp", body)) >= n:
            return body
        i += 1


def test_clones(fails: Failures) -> None:
    shared = _block(160, "shared")
    short = _block(120, "shorty")
    # Keep the short pair under the 150-token threshold.
    sys.path.insert(0, str(SCRIPTS / "dupguard"))
    from clone_check import tokenize_file
    while len(tokenize_file("shorty.cpp", short)) >= 150:
        short = short.rsplit("\n", 3)[0] + "\n  return v0;\n}\n"
    repo = init_repo(
        {
            "Math/A.cpp": shared,
            "Math/B.cpp": shared,
            "Math/C.cpp": short,
            "Math/D.cpp": short,
            "UnitTests/T.cpp": shared,
            "third_party/x.cpp": shared,
            "Media/LoadingScreenFont.inl": shared,
        }
    )
    try:
        # Tokenizer cases
        sys.path.insert(0, str(repo / "scripts" / "dupguard"))
        from clone_check import tokenize_file

        toks = tokenize_file("t.cpp", 'int x = 1; // comment\n/* block\n */\nconst char* s = "// not comment";\n')
        texts = [t.text for t in toks]
        fails.check("// comment" not in texts and "comment" not in texts, "line comment was kept")
        fails.check('"// not comment"' in texts, "comment marker inside string was dropped")
        toks = tokenize_file("t.cpp", 'auto s = R"ab(hi " there)ab"; int n = 1\'000;\n')
        texts = [t.text for t in toks]
        fails.check(any(t.startswith('R"ab(') for t in texts), "raw string was not one token")
        fails.check("1'000" in texts, "digit separator split the number")
        toks = tokenize_file("t.cpp", "#define X \\\n  1\n")
        fails.check(any(t.text == "#" for t in toks), "preprocessor directive was dropped")

        listed = py(repo, "check-clones.py", "--list-current", "--json", "--no-cache")
        fails.check(listed.returncode == 0, f"clone list failed: {listed.stderr}")
        data = json.loads(listed.stdout)
        fails.check(len(data["regions"]) >= 1, "expected a clone region for the 160-token copy")
        # 149-token shared sequence should not appear as its own pair C/D if under threshold.
        pairs = {tuple(r["files"]) for r in data["regions"]}
        fails.check(("Math/C.cpp", "Math/D.cpp") not in pairs and ("Math/D.cpp", "Math/C.cpp") not in pairs, "short copy was reported")

        init = py(repo, "check-clones.py", "--init-baseline")
        fails.check(init.returncode == 0, f"clone init failed: {init.stderr} {init.stdout}")
        all_check = py(repo, "check-clones.py", "--all", "--base", "HEAD", "--no-cache")
        fails.check(all_check.returncode == 0, f"--all failed after baseline: {all_check.stdout} {all_check.stderr}")

        # A new copy in a changed file fails.
        write(repo / "Math" / "E.cpp", shared)
        fail = py(repo, "check-clones.py", "--base", "HEAD", "--no-cache")
        fails.check(fail.returncode == 1, "new clone touching a changed file did not exit 1")
        (repo / "Math" / "E.cpp").unlink()

        # Unchanged pair does not fail the normal check.
        write(repo / "Math" / "B.cpp", shared)
        write(repo / "docs" / "note.md", "docs only\n")
        docs = py(repo, "check-clones.py", "--base", "HEAD", "--no-cache")
        fails.check(docs.returncode == 0, f"docs-only change failed: {docs.stdout}")

        # Editing both copies of a baselined clone changes the hash. The same region stays covered.
        edited = shared.replace("int shared()", "int shared_edited()")
        write(repo / "Math" / "A.cpp", edited)
        write(repo / "Math" / "B.cpp", edited)
        edited_check = py(repo, "check-clones.py", "--base", "HEAD", "--no-cache")
        fails.check(edited_check.returncode == 0, f"edited baselined clone failed: {edited_check.stdout} {edited_check.stderr}")
        edited_all = py(repo, "check-clones.py", "--all", "--base", "HEAD", "--no-cache")
        fails.check(edited_all.returncode == 0, f"--all failed for edited baselined clone: {edited_all.stdout} {edited_all.stderr}")
        write(repo / "Math" / "A.cpp", shared)
        write(repo / "Math" / "B.cpp", shared)

        # A new copy still fails, even when an older clone is already baselined.
        write(repo / "Math" / "E.cpp", shared)
        fail_again = py(repo, "check-clones.py", "--base", "HEAD", "--no-cache")
        fails.check(fail_again.returncode == 1, "new clone stopped failing after the edit rule")
        (repo / "Math" / "E.cpp").unlink()
    finally:
        shutil.rmtree(repo, ignore_errors=True)
        if str(repo / "scripts" / "dupguard") in sys.path:
            sys.path.remove(str(repo / "scripts" / "dupguard"))


def main() -> int:
    fails = Failures()
    test_catalog(fails)
    test_duplicates(fails)
    test_clones(fails)
    if fails:
        print("FAILED:")
        for item in fails:
            print(" ", item)
        return 1
    print("all dupguard tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
