# DarkEngine6: duplicate-symbol guard for AI coding agents (plan only)

**Baseline:** `DarkenedGit/DarkEngine6` `origin/main` at `cfcb2c3eefa0f242d79f164ac738174005e68bd7`, "Merge pull request #244 from DarkenedGit/docs/readme-refresh-dec29", committed Dec 29, 2026, 5:52 PM PT. Fetched read-only again on Dec 29, 2026 after Travis's decisions at 6:12 PM PT; main had not moved, and Travis's cleanup was not on main or on another remote branch.
**Scope:** plan and Grok Heavy briefs only. No tracked file was modified, and no commit, branch, PR, or GitHub comment was made.
**Revision:** this version follows Travis's decisions, recorded in section 14, including his clarification on methods and his 6:20 PM PT decision to make clone detection a hard error, and his 6:22 PM PT decision to implement it in Python 3.

---

## 1. Short answer

**No RAG is needed.** Embedding similarity is fuzzy and nondeterministic, so it is a poor basis for a check that fails. The plan is:

1. **A committed symbol catalog**, one file per library or executable under `docs/api-index/`. Agents search it, plus `rg`, before adding a type or function.
2. **A deterministic duplicate check that fails from day one** (exit 1) on duplicate free functions, namespace-scope types, and methods with the same fully qualified name and parameters.
3. **A hard clone check in Python 3** (exit 1), for new copies of at least 150 tokens that touch changed files, including copied bodies across different classes or under different names.

### Current duplicate counts at `cfcb2c3e`

Both counts come from a fresh export of live `origin/main`, excluding `third_party/`, `scripts/`, and `UnitTests/`.

| Check | Current groups |
|---|---:|
| Free functions: same normalized name and normalized parameter types, separate entities | **83** (67 of them only file-local helpers) |
| Methods: same fully qualified `namespace::Class::method` and normalized parameter types | **0** |
| Context only, not symbol errors: same short method name and parameters across different classes | 494 groups (454 distinct names) |
| Clone regions: exact token match, at least 150 tokens | **66** (Python prototype, section 10) |

The method measurement covered 9,172 method tags, forming 5,396 qualified method entities after merging each header declaration with its definition. Each entity had at most one definition and at most one declaration. The count is also 0 if const and non-const methods are grouped together; there are 52 const/non-const or ref-qualified groups, and those are kept distinct. Among inherited classes, 160 derived methods matched a base method, and all 160 were marked `override` or `final`.

| Free-function group | Copies | Where |
|---|---|---|
| `copyMatrix(float dst[16], const Matrix4f&)` / `CopyMatrix` | 19 | `Editor/EditorInternals.h`, `Sandbox/SandboxInternal.h`, `Terrain/Terrain.cpp`, `Water/Water.cpp`, and anonymous namespaces in `Render/*Pipeline.cpp`, `Game/CamouflagePipeline.cpp`, `Sandbox2D*`, ... |
| `jsonToFloat(const json&, float&)` | 12 | anonymous namespaces in `AI/`, `Physics/`, `Scene/Entity*.cpp`, `Terrain/TerrainGround.cpp`, `Media/LoadingScreenConfig.cpp` |
| `readString(const json&, const char*, std::string&)` | 12 | same pattern, plus `Character/SkillCatalog.cpp`, `Gameplay/ThrowableCatalog.cpp` |
| `unpackRgba8` | 3 | `Editor/EditorInternals`, `Sandbox/SandboxInternal`, `Sandbox2D/Sandbox2DApp.cpp` |
| `clamp01(float)` | 4 | `AI/Motive.cpp`, `Game/VisionModes.cpp`, `Render/FrameSetup.cpp`, `Terrain/TerrainGen.cpp` |
| `lowerCopy(std::string_view)` | 3 | `Scene/ControlGuide.cpp`, `Scene/EntityInput.cpp`, `Terrain/WorldEngineMap.cpp` |

The full snapshot is in `current-duplicates-cfcb2c3e.txt`. These are prototype counts; the finished tool may differ slightly. About 1,617 of roughly 3,780 free function definitions outside tests are in anonymous namespaces, so the catalog includes file-local helpers.

## Concerns

1. **The method check will rarely fail.** Two definitions of the same fully qualified method are already a compiler or linker error in most cases. It still catches duplicates before a full build, for example across `.cpp` files, and definitions that differ only in a way the compiler might not see on Linux. It does not catch the duplication between `EditorApp` and `SandboxApp`, which share 57 method names and parameter lists (including legitimate overrides), or other copied methods in different classes. Those copies are left to clone detection and review, as Travis decided. The plan follows his clarified rule.
2. **A hard clone check can flag legitimate repeated code.** Repeated descriptor, root-signature, and pipeline setup, serialization field lists, data tables, and parallel 2D/3D routines can be identical. The 150-token exact-match threshold limits this; approved exceptions need a reasoned allowlist entry. Meeting the 1–2 second target for a typical change depends on the local cache, because the uncached prototype took about 4.6–4.8 seconds on the full tree.
3. **A hard gate on day one needs the existing 83 groups handled.** If Travis finishes the cleanup before PR 03, ship an empty baseline. If some remain, ship a one-time temporary baseline of only those groups, which can only shrink. Otherwise the first run fails on code the PR did not touch.
4. **A committed catalog adds churn and can be forgotten.** Splitting by library and removing volatile fields limits churn. Every PR that changes an indexed symbol must regenerate it, and `--check` fails when it is stale. With no pre-commit hook and no CI, this depends on agents and Travis running the check.

---

## 2. Current state on `cfcb2c3e`

| Item | What is there |
|---|---|
| Build system | CMake 3.22+ (`CMakeLists.txt`, `cmake/*.cmake`), `BuildProjectFiles.bat` for Visual Studio 2026. `CMAKE_CXX_STANDARD 23`. No presets. `CMAKE_EXPORT_COMPILE_COMMANDS ON`, but the README notes Visual Studio generators do not write `compile_commands.json`; `scripts/setup-sourcetrail.ps1` makes a Ninja tree in `build-sourcetrail/` for it. |
| Libraries (10 first-party static libs) | `DarkFoundation` (Math, Collision, ECS, foundation `Core`), `DarkAssets` (Assets), `DarkRender` (Render), `DarkNet` (Network), `DarkGameplay` (Weapons, Gameplay, Combat), `DarkEngine` (umbrella: AI, Animation, Audio, Media, Character, Debug, Input, Particles, Physics, Scene, Sky, Sprite, Terrain, Water, Save, Play, ContentDb, engine `Core` files, `Ui/MainMenu`, `Ui/RmlPaths`, `Ui/RmlUploadPool`), `SandboxGame` (Game, SandboxPlay), `Sandbox2DGame`, `DarkEditorCore` (`EditorCore/*`), `DarkEditor` (`EditorUi/*`). `imgui_editor` is third-party. |
| Executables (not libraries) | `Sandbox`, `Sandbox2D`, `SandboxEditor` (`Editor/` + most `Ui/`), `Sandbox2DEditor`, `VisualDebugger`, `UnitTests`. |
| Editor split | `cmake/DarkEngineTargets.cmake`: "DarkEditorCore links DarkFoundation only and must not see imgui. DarkEditor links DarkEditorCore and imgui_editor. Only editor exes link DarkEditor. UnitTests does not link DarkEditor." `EditorCore/EditorRegistry.h` is where editor executables register game panels and inspectors. |
| Agent rules | `AGENTS.md` (126 lines) and `.grok/rules/no-exceptions.md`. No `CLAUDE.md`, no `.cursor/rules`. `AGENTS.md` still says "Engine library target: `DarkEngine`" and lists `Geometry/` and `Shaders/`, which no longer match the layered layout. |
| Check scripts | `scripts/check-no-exceptions.ps1`, `check-layering.ps1` (+ `scripts/layering/layering-baseline.txt`, `classification.csv`), `check-path-string.ps1` (+ baseline), `check-committed-resource.ps1`, `check-content.ps1`, `format-all.ps1`, `code-hygiene.ps1`, `nightly-quality.ps1`. All PowerShell (`#Requires -Version 5.1`), runnable on Linux with `pwsh`. |
| Nightly | `scripts/nightly-quality.ps1` is a local scheduled task: exception scan, layering, Debug build, UnitTests, clang-tidy, analyzer. Baselines can be report-only or gated. |
| Lint config | `.clang-format`, `.clang-tidy` (LLVM 18+). |
| CI | **None.** No `.github/` directory. `docs/ci/windows-ci-proposal.md` is "proposal only. Nothing here runs" and keeps its YAML under `docs/` so Actions does not pick it up. |
| PR template | None in first-party files (only inside `third_party/box2d` and `third_party/box3d`). |
| Pre-commit hooks | None committed. |
| Python | `scripts/*.py` asset generators exist, so Python is already an accepted script language. |
| Linux harness | `scripts/linux-tests/run.sh`, g++ 13+, C++23, `-fno-exceptions`. `scripts/linux-tests/Stubs.cpp` defines stand-ins such as `AssetManager::registerAsset` and `writeFileAtomic`. |
| Platform branches | 27 first-party files use `_WIN32` / `_MSC_VER` / `__linux__`. In the files checked (`Core/PathText.cpp`, `Audio/SpeechSynth.cpp`, `Core/ConfinedPath.cpp`) the branches are inside one function body, not two definitions of the same function. |
| Third-party | `third_party/` (box2d, box3d, cgltf, nlohmann, nvtx), 223 C++ files. Travis said third-party code should not be considered. |

---

## 3. Symbol extraction tool


### Candidates

| | Universal Ctags | clang (`-ast-dump=json`, libclang, clangd index) |
|---|---|---|
| Needs a build or compile database | No | Yes. On Windows that means the Ninja `build-sourcetrail/` configure, which Travis would otherwise not need. |
| Works on the Linux box for D3D12/Win32 files | Yes, it is a parser and does not need Windows headers | Only with the MSVC compile flags and Windows SDK headers, which the box does not have. `clang++ -std=c++23 -fsyntax-only Render/Renderer.cpp` fails there. |
| Speed on this tree | About **0.7 s** for all first-party C++ (measured, Universal Ctags 5.9.0, Linux box) | Seconds per translation unit; a full index is minutes. |
| Handles | Names, scopes, signatures, access, `end` line, anonymous namespaces (`scope` contains `__anon`) | Exact types, overloads, templates, resolved qualified names |
| Weak at | Macros that declare functions, template-heavy declarations, telling a declaration from a definition by kind alone in some cases, occasional misparse | Nothing relevant, but cost and platform |
| Install | One binary on Windows (release zip or winget/scoop) and Linux (apt `universal-ctags`) | LLVM, plus compile database |

### Recommendation

**Use Universal Ctags 5.9+ for both the catalog and the gate**, driven by Python 3 scripts that use only the standard library. Travis approved both dependencies. The gate must run on Windows and on the Linux box without a build, in about a second. Clang cannot parse renderer code on the box and would tie a small PR check to a compile database.

Ctags behavior the tool must handle:

- Run **without** `--extras=+q`. With `+q`, ctags emits a second tag whose `name` is qualified, which doubles counts.
- A declaration and its definition differ in default arguments: `Core/Json.h` has `std::string * error=nullptr`, `Core/Json.cpp` has `std::string * error`. Strip default arguments before comparing.
- Anonymous namespaces appear as `scope: Dark::__anon5f79ea7a0111`. The hash-like name is not stored in the committed catalog; replace it with `{anon}` and use the file path.
- Enable C++ properties and templates: `--fields-C++=+{properties}{template}`. On the live tree this reported `static`, `const`, `virtual`, `override`, `final`, `default`, and `delete`. Enable inheritance with `--fields=+i`.
- Map `.inl` files to C++ with `--map-C++=+.inl`.
- Resolve unqualified out-of-line scopes to the declared class. 20 tags were reported under `AssetManager` rather than its qualified namespace.
- Command: `ctags --languages=C++ --map-C++=+.inl --kinds-C++=cdefgmnpstuv --fields=+neKStpzai --fields-C++=+{properties}{template} --output-format=json -f - -L <file list>`. Use a file list to avoid the Windows command-line length limit, and split it if needed.

Do not add a clang pass.

---

## 4. Where each check runs

Travis's rule: CI stays in docs. No `.github/workflows` files. Nothing posts to GitHub. No pre-commit hook.

| Check | Manual | Build (MSVC) | Nightly script |
|---|---|---|---|
| Generate committed catalog | `python scripts/api-index.py`, before committing a change that adds, removes, moves, or renames a symbol | No | No; nightly never rewrites tracked files |
| Catalog freshness | `python scripts/api-index.py --check` | No | Yes, fails if stale |
| Duplicate gate | `python scripts/check-duplicates.py` | No | Yes, fails on duplicates |
| List current duplicate groups | `python scripts/check-duplicates.py --list-current` | No | No |
| Clone detection | `python scripts/check-clones.py --base origin/main` | No | Yes, `--all`; fails on uncovered clones |
| List current clones | `python scripts/check-clones.py --list-current` | No | No |

The gate has its own scan of the current tree, so it also works in the nightly run on `main`, where the merge base and HEAD may be the same commit. The merge base is used to report which side is new and to verify that the baseline did not grow.

Run manually before opening or merging a PR:

```powershell
py -3 scripts/api-index.py
py -3 scripts/api-index.py --check
py -3 scripts/check-duplicates.py --base origin/main
py -3 scripts/check-clones.py --base origin/main
```

On Linux use `python3` in place of `py -3`. Do not fetch automatically; pass `--base <parent-branch>` for a stacked PR.

**Later wiring**, documented in `docs/duplicate-guard.md` only:
- The required commands are `api-index.py --check`, `check-duplicates.py`, and `check-clones.py`. All are added to `scripts/nightly-quality.ps1` in PR 04.
- A future opt-in local hook can run the same pair at pre-push, or at pre-commit against staged content. Do not install one now.
- If Travis later enables CI, add the same two commands to the documented proposal in `docs/ci/windows-ci-proposal.md`. Do not edit that proposal into an active workflow.
- Do not add the checks to the normal MSVC build, so incremental builds stay fast.

---

## 5. Library cap and editor split

- **No new library.** Everything is scripts and config under `scripts/` and `scripts/dupguard/`, plus `AGENTS.md`, `.grok/rules/`, `docs/`, and `.gitattributes`. No CMake target is added, so the 10 first-party libraries stay at 10.
- **The catalog groups every symbol by owning library or executable**, using a folder map in `scripts/dupguard/dupguard-config.json` copied from `cmake/DarkEngineTargets.cmake`. `Core/` is split file by file between `DarkFoundation` and `DarkEngine`, and `Ui/` is split between `DarkEngine` and the host executables, so the map lists those files explicitly. Executables get separate catalog files; this adds no library.
- **Layering hint in every finding:**
  - Existing symbol in `DarkEditorCore` or `DarkEditor`, new symbol in engine, game, or app code: "editor code cannot be included here; if both need it, move it down to the engine".
  - Existing symbol in `DarkEditor`, new symbol in `DarkEditorCore`: "DarkEditorCore must not see ImGui or DarkEditor".
  - Existing symbol in `SandboxGame` or `Sandbox2DGame`, new symbol in engine code: "engine libraries do not link game libraries".
  - Existing symbol is file-local: "reuse means moving it to a shared header in a library both files can use, not including the .cpp".
  - Otherwise: "reuse <qualified name> from <file>".
- The hint uses a small reachability table in the config. `scripts/check-layering.ps1` remains the authority on includes. Game libraries must not include editor code; editor executables pass game registrations to `EditorRegistry`.

---

## 6. Committed catalog format

`python scripts/api-index.py` writes one committed file per owner:

- `docs/api-index/DarkFoundation.md`, `DarkAssets.md`, `DarkRender.md`, `DarkNet.md`, `DarkGameplay.md`, `DarkEngine.md`, `SandboxGame.md`, `Sandbox2DGame.md`, `DarkEditorCore.md`, `DarkEditor.md`
- `docs/api-index/app-Sandbox.md`, `app-Sandbox2D.md`, `app-SandboxEditor.md`, `app-Sandbox2DEditor.md`, `app-VisualDebugger.md`

Only write files whose content changed. Delete a generated catalog file that no longer has an owner or any symbols, but only files matching the known catalog ownership. A first-party source file with no owner is an error, so nothing is silently dropped.

Each file is a flat list, one symbol per line, with a fixed one-line header:

```markdown
<!-- Generated by scripts/api-index.py. Do not edit by hand. -->

- free-function | Dark::jsonFloatOr(const nlohmann::json&, ...) -> bool | public | Core/Json.h | ...
- free-function | Dark::{anon}::copyMatrix(float[], Matrix4f&) -> void | file-local | Render/DecalPool.cpp |
- method | Dark::Math::AABox2f::Intersects(AABox2f&) -> bool | public | Math/AABox2f.h |
- type | Dark::Math::AABox2f | public | Math/AABox2f.h |
```

The fields are `kind | qualified signature | visibility | file | description`. The examples above are illustrative; the generator emits the full parameter types.

Rules that limit churn:
- One catalog file per library, plus one per executable. A change usually touches one or two files.
- One line per logical symbol. Merge a declaration and its definition; use the header path and the header's comment when there is a header declaration.
- Canonical signatures omit parameter names, so renaming a parameter does not change the catalog. Keep template parameters by position in the matching key; display them as declared.
- Sort by Unicode code point, case-sensitive, on qualified name, then kind, signature, visibility, file, description. No alignment padding.
- No line numbers, timestamps, commit SHAs, symbol counts, or absolute paths. Use forward slashes.
- UTF-8 without BOM, LF endings, final newline. Replace `|` in descriptions with `/` and collapse newlines.
- Descriptions come from the first sentence of the comment directly above the declaration, skipping `template <...>` lines, trimmed to about 160 characters. Many declarations have no comment; leave the field empty.
- Include public, protected, private, and file-local symbols that the gate checks, with their visibility, so agents can find file-local helpers. Exclude data members, enumerators, constructors, destructors, and operators from the committed catalog to reduce size.
- Exclude `UnitTests/`, `third_party/`, `scripts/`, `build*/`, and `content/` always. There is no option to include tests.

Search: `python scripts/api-index.py --find <text>` reads the committed files without rewriting them. `rg -i '<text>' docs/api-index` also works.

**Freshness:** `python scripts/api-index.py --check` generates the expected catalog in memory and compares it with the committed files. It exits 0 if current, 1 if a file is missing, stale, or extra, and 2 on tool errors. It prints the differing file names and never writes. Ignore CRLF/LF differences when comparing.

**Merge conflicts:**
- Add to `.gitattributes`: `docs/api-index/*.md text eol=lf linguist-generated=true`.
- Do **not** set `merge=union` by default. Union merges silently combine both sides: they can restore a symbol one side deleted, keep an old and a new version of the same line, and hide a conflict that needs regeneration.
- On a conflict, take either side of the catalog files, resolve the source conflicts, then run `python scripts/api-index.py` and `python scripts/api-index.py --check`, and stage the regenerated catalog. Run the same regeneration after any clean merge that changed symbols on both sides.

---

## 7. Duplicate rules and normalization

### What counts as a symbol

| Class | Included in | Notes |
|---|---|---|
| Namespace-scope `class`, `struct`, `enum`, `enum class` | Hard check | Rare duplicates today: `Brain` (`Dark::AI` vs global in `Character/HumanHead.h`), `StreamDesc` (`Dark` vs `Dark::Audio`). |
| Nested types | Warning | 33 nested names repeated across files (`Slot`, `Entry`, `Impl`, `Job`, `State`), mostly private implementation types. |
| `using` / `typedef` aliases | Ignored | `using json = nlohmann::json;` is intentional in several .cpp files. |
| Free functions: external, `static`, anonymous namespace, header `inline` | Hard check | Includes file-local helpers. |
| Member functions, including static methods | Hard check | Only the same fully qualified method and parameter types collide. |
| Constructors, destructors, copy/move operators, other operators, conversion operators | Ignored | |
| `main`, `WinMain`, `wWinMain`, `DllMain`, macros | Ignored | |
| `UnitTests/`, `third_party/`, `scripts/linux-tests/` | Excluded | Always excluded. |

### Free functions and types

- **External free function entity:** (normalized scope, declared name, normalized parameter types). The header declaration and the .cpp definition collapse into one entity. If two separate definitions exist for the same external free function, count them as separate definitions unless they are mutually exclusive platform variants.
- **File-local free function entity:** (file, declared name, normalized parameter types).
- A forward declaration or repeated declaration is not an additional definition.
- **Duplicate free function:** two or more entities with the same normalized name and the same normalized parameter types, across all first-party libraries and namespaces.
- **Duplicate type:** two or more namespace-scope types with the same normalized name in different scopes, or two definitions of the same type. Collapse a forward declaration with its definition.
- **Warning:** same free-function name with different parameter types; a free-function name whose trailing `Helper`, `Helpers`, `Util`, `Utils`, `Ex`, or `2` removed equals an existing name.
- A file move or rename that removes the old location and adds one new location keeps the same entity, if the entity is otherwise identical.

### Methods

Travis's rule: same-named methods in different classes, such as `Get` or `Size`, must not collide. Methods match only on **fully qualified name plus normalized parameter types**. An override of a base virtual is never a duplicate. Copy-pasted method bodies across classes fail the clone check when they meet its threshold.

- Method key: `namespace::Class::method(normalized parameter types) const/ref/template qualifier`. Keep the exact spelling and case of every component of the fully qualified name. Do not strip underscores, prefixes, or suffixes from it.
- Resolve nested classes: `Dark::Outer::Inner::method`. Resolve out-of-line definitions to the class that declares them. For a class in an anonymous namespace, add the file path to its internal identity so equal private class names in two .cpp files do not collide.
- Merge one declaration and one definition into one entity. A pure virtual declaration (`= 0`) and its out-of-line body also merge.
- **Error:** two or more independent definitions of the same method key, or two conflicting declarations of that key. Repeated `friend` declarations are not definitions.
- Static and non-static methods with the same key collide; static-ness does not create a separate key.

| Case | Rule |
|---|---|
| Same-named methods in different classes | Never collide. `Dark::Math::AABox2f::Size()` and `Dark::MeshData::Size()` have different keys. |
| Free function duplicating a method | No hard error between a method and a free function, because their fully qualified names differ. The clone checker can report copied bodies. |
| Accessors and conventions: `Get`, `Size`, `Begin`, `End`, `Count`, `Empty`, `begin`, `end`, `clear`, `reset`, `tick`, `draw`, `serialize`, `load`, `save` | No special exemption and no global allowlist. They are naturally distinct across classes. A real second definition of `Get()` in the same class still fails. |
| Overrides and interface implementations | Exempt a derived method marked `override` or `final`. Also exempt an unmarked derived method when ctags `inherits`, followed transitively, reaches a base that declares a matching `virtual` method. This includes multiple inheritance and implementations of external interfaces such as `ID3DBlob` when the method is marked `override`. An override cannot exempt two copies of that same override definition within the derived class itself. |
| Derived method hiding a non-virtual base method | Different fully qualified names, so no error. |
| Const / non-const pairs | Distinct. Keep the method's trailing `const`, `volatile`, `&`, and `&&` qualifiers in the method key. Top-level `const` on by-value parameters is still dropped. |
| Special members | Ignore constructors, destructors, copy assignment, move assignment, operators, conversion operators, and implicit members. |
| Templates | Include template parameter count and kinds, and normalize template parameter names to positional names (`$0`, `$1`, ...) for pairing declarations and definitions. Keep `requires` clauses and SFINAE default template arguments as part of the key. Do not normalize unrelated template types into one another. |
| Template specializations | A specialization with explicit template arguments is distinct from the primary template. Two definitions of the same specialization are an error. |
| CRTP | `Derived<...>` and `Base<Derived>` are different classes. Their methods do not collide. Resolve a base recorded as `Base<Derived>` by removing template arguments for inheritance lookup. |
| Platform `#ifdef` variants | Exempt definitions placed in mutually exclusive branches of the same `#if` / `#elif` / `#else` chain in one file. Definitions in separate Windows and Linux files are exempt only through an allowlist entry naming those files, or when the Python scanner can prove the guards are exact complements (`#ifdef _WIN32` and `#ifndef _WIN32`). `scripts/linux-tests/Stubs.cpp` and `LogStub.cpp` are excluded. |
| Pimpl wrappers | The outer class and its `Impl` have different qualified names, for example `Render/TransientHeap.h` and its `Impl`. Forwarding from `Outer::method` to `m_impl->method` is not an error. |
| 2D/3D parallel types | Different classes, so their methods do not collide. Preserve dimension suffixes in parameter types: `Vector2f`, `Vector3f`, `AABox2f`, `AABox3f` remain distinct for free functions as well. |

### Normalization

- **Free-function and type names:** lowercase, remove underscores. `CopyMatrix` = `copyMatrix` = `copy_matrix`. Strip only a literal leading `DE_` or `de_`. Never strip a bare `de`: `destroyPart` must remain `destroypart`.
- **Method names:** preserve the exact fully qualified name, as above.
- **Parameter types, for both:** split on commas outside parentheses, brackets, braces, and template angle brackets. Drop parameter names and default arguments. Handle array parameters by removing the name before the brackets: `float dst[16]` becomes `float[16]`. Drop `const`, `volatile`, `struct`, and `class` from parameter types; drop namespace qualifiers `std::`, `Dark::`, `Math::`, `AI::`, `Terrain::`, `Physics::`, `Combat::`, `Audio::`, `Save::`. Normalize spacing around `*`, `&`, and `&&`. Treat `unsigned int` as `uint32_t`. Keep template arguments, array brackets, and 2D/3D suffixes.
- Method-level qualifiers after the closing parenthesis are separate from parameter normalization and remain in the method key.
- Suffix stripping applies only to free-function warnings.

### What the check fails on

The check evaluates the current working tree, including uncommitted and untracked first-party files. It exits 1 if any hard duplicate group is not covered by the baseline or the allowlist.

The merge base (`git merge-base origin/main HEAD`, overridable with `--base <rev>`) marks which members are new and is used to verify that the baseline did not grow. Read base data with a single `git cat-file --batch` process; do not check out anything.

Exit codes: **0** clean, **1** duplicate, stale catalog (from `api-index.py --check`), or baseline growth, **2** tool, config, or git error. Missing ctags is exit 2, never a pass.

---

## 8. Baseline, listing mode, allowlist, and config

### Baseline

Travis is cleaning up the existing free-function groups on Dec 29. When PR 03 starts, run the real tool on the then-current main.

- **Preferred: an empty baseline**, if no duplicate groups remain. This is strict and simple.
- **Fallback: a one-time temporary baseline of whatever remains.** I recommend accepting this fallback rather than delaying the gate. Record only the groups and members that still exist. Intentional pairs that Travis decided to keep should go into the allowlist with a reason, approved by Travis; accidental duplicates go into the temporary baseline.
- The baseline file is `scripts/dupguard/duplicate-baseline.json`, a JSON array with one sorted entry per line. An empty baseline is `[]`.

```json
[
{"kind":"free-function","name":"clamp01","params":"float","members":["file:AI/Motive.cpp::clamp01","file:Game/VisionModes.cpp::clamp01","file:Render/FrameSetup.cpp::clamp01","file:Terrain/TerrainGen.cpp::clamp01"]}
]
```

Member identifiers contain no line numbers:
- file-local free function: `file:<path>::<declared name>`
- external free function: `external:<scope>::<declared name>`, plus `@<path>` if the same external function has multiple definitions
- method: `method:<fully qualified name>@<path>`
- type: `type:<fully qualified name>@<path>`

A current group passes if every member is covered by a baseline entry with the same kind, name, and parameters. A group that shrinks passes. Adding one more copy fails.

**Shrink-only rules:**
- `--init-baseline` works only in PR 03's initial creation, when the baseline file does not exist and the merge base does not contain it. Afterwards it exits 2.
- `--prune-baseline` removes members and groups that no longer exist. It never adds anything.
- There is no general `-UpdateBaseline` that rewrites and accepts all current duplicates.
- Every normal run compares the working baseline with the baseline at the merge base. Any added entry or member exits 1. The only exception is the initial creation of the baseline, when the merge base has no baseline file.
- Stale baseline entries fail with exit 1 and print the command `--prune-baseline`. The change that removes duplicates must prune the baseline in that same change, so a removed duplicate cannot later be reintroduced under an old entry.
- Deleting the baseline file after it has been introduced is exit 2.
- Moving a file that contains a baselined duplicate: recognize a move only through `git diff -M` rename detection. Map the old path to the new one for that baseline member. This is a remap, not growth.

The allowlist can still suppress a new intentional case, but adding an entry must show in the PR diff with a reason, and agents must not add entries without Travis's approval.

### Listing current groups

`python scripts/check-duplicates.py --list-current [--kind free-function|method|type] [--json]`

- Read-only. Lists every current hard duplicate group in the working tree, including baselined and allowed ones.
- Each group shows its status: `unresolved`, `baseline`, or `allowed`, and each member's file and line.
- Prints totals by kind and status, and the change in counts versus the merge base when available.
- Exits 0 after listing, even if groups exist; exits 2 on tool errors.
- Ship this mode in PR 03, sharing the gate's extractor and matching rules.

### Config and allowlist

One file, `scripts/dupguard/dupguard-config.json`, holds thresholds, paths, the library map, and the allowlist. The example library map is partial.

```json
{
  "version": 1,
  "ctagsMinVersion": "5.9.0",
  "excludePaths": ["third_party/**", "build*/**", "content/**", "docs/**", "scripts/**", "cmake/**", "UnitTests/**"],
  "sourceExtensions": [".h", ".hpp", ".inl", ".cpp", ".cc", ".cxx"],
  "ignoreNames": ["main", "WinMain", "wWinMain", "DllMain"],
  "warningSuffixes": ["helper", "helpers", "util", "utils", "ex", "2"],
  "clone": {"minTokens": 150, "cacheDir": "build/dupguard/clone-cache"},
  "libraryMap": [
    {"glob": "Math/**", "owner": "DarkFoundation"},
    {"glob": "Core/Log.*", "owner": "DarkFoundation"},
    {"glob": "Core/Application.*", "owner": "DarkEngine"},
    {"glob": "Render/**", "owner": "DarkRender"},
    {"glob": "EditorCore/**", "owner": "DarkEditorCore"},
    {"glob": "EditorUi/**", "owner": "DarkEditor"},
    {"glob": "Editor/**", "owner": "SandboxEditor (exe)"}
  ],
  "allow": [
    {
      "kind": "type",
      "name": "StreamDesc",
      "files": ["Audio/AudioSystem.h", "Water/WaterStream.h"],
      "reason": "Dark::Audio::StreamDesc and Dark::StreamDesc describe different audio and water data."
    },
    {
      "kind": "free-function",
      "name": "platformClock",
      "files": ["Core/ClockWin32.cpp", "Core/ClockPortable.cpp"],
      "reason": "Illustrative: separate Windows and portable builds each compile only one definition."
    },
    {
      "kind": "method",
      "name": "Dark::SpeechSynth::start",
      "files": ["Audio/SpeechSynthWin32.cpp", "Audio/SpeechSynthLinux.cpp"],
      "reason": "Illustrative: platform-specific translation units define the same method for mutually exclusive builds."
    },
    {
      "kind": "method",
      "name": "Dark::ComponentPool::get",
      "files": ["ECS/Components.h"],
      "params": ["size_t"],
      "reason": "Illustrative: constrained template accessors that ctags cannot distinguish; the compiler selects them by requires clauses."
    },
    {
      "kind": "clone",
      "name": "",
      "files": ["Math/Capsule2f.cpp", "Math/Capsule3f.cpp"],
      "cloneHash": "<sha256 of the normalized token sequence>",
      "reason": "Illustrative: parallel 2D and 3D geometry routines kept together only if Travis approves this exception."
    }
  ]
}
```

Only the `StreamDesc` pair exists in the current tree; the other entries illustrate the format and must not be committed as-is.

Overrides, different classes with `Get`/`Size`, const pairs, Pimpl forwarding, CRTP, and 2D/3D parallel methods are handled automatically and need no allowlist entries.

Allowlist rules:
- Required fields: `kind`, `name`, `files`, `reason`. `reason` must be a nonempty string. Missing or empty reason is exit 2.
- `kind`: `type`, `free-function`, `method`, `nested-type`, or `clone`.
- `name` is the exact fully qualified name for methods. For free functions and types it is matched after normalization. No wildcard names.
- `files` lists every file involved. The allowance applies only when all locations are in that list, so a new copy elsewhere still fails.
- `params`, if present: normalized parameter list, to limit the entry to one overload.
- Clone entries require `cloneHash`, computed from the duplicated token sequence, with an empty `name`.
- Reject unknown fields so a typo cannot widen an exemption.
- Warn about allowlist entries that no longer match anything.

---

## 9. Keeping false positives low

| Source | Handling |
|---|---|
| Overloads | Compare parameter types. Different parameter types produce a warning for free functions and ignored for methods. |
| Declaration plus definition | Collapse into one entity, with default arguments stripped. |
| Special members and operators | Ignored. |
| Methods in different classes | Never hard errors under the fully qualified rule. |
| Overrides | Exempt, including unmarked overrides found through `inherits`. |
| Platform variants | Mutually exclusive branches exempt; Linux test stubs excluded; other split implementations need a reasoned allowlist entry. |
| Tests and third-party | `UnitTests/`, `third_party/`, fetched dependencies, and build folders always excluded. |
| Nested private types | Warning only. |
| Moves | A move that removes the old location is not a new copy. |
| Existing duplicates | Empty or one-time shrink-only baseline. |
| Short common free-function names | Parameter types separate most; remaining intentional cases use the allowlist. |
| ctags misparses | Report both locations. A confirmed misparse can get a narrow allowlist entry. |

---

## 10. Clone detection

The clone check is a hard error. **`python scripts/check-clones.py` exits 1 on new clones that touch changed files.** It is implemented in Python 3 using only the standard library, in `scripts/dupguard/clone_check.py`, with `scripts/check-clones.py` as the command-line entry point. It needs no additional tools.

### Tokenizer

Each token records its text and source line. Process files independently; windows never cross file boundaries.

- Normalize CRLF to LF. Ignore whitespace between tokens.
- Drop `//` comments through the end of the line and `/* ... */` comments, including multiline comments.
- Keep string literals and character literals as single tokens, including `u8`, `u`, `U`, and `L` prefixes and escaped quotes. Comment markers inside literals are literal content.
- Keep raw-string literals, such as `R"delim(...)delim"` and prefixed forms, as one token through the matching delimiter. Preserve newlines inside raw strings.
- Handle numeric digit separators such as `1'000` as part of one number, not as character literals.
- Recognize preprocessor lines when the first non-whitespace character on a line is `#`. Join lines continued with a trailing backslash, including comments and literals within the directive, and keep source line numbers correct. Emit the directive's tokens, without the continuation backslashes.
- Compare identifiers, keywords, literals, and operators exactly. No lowercasing or anonymization.
- An unterminated comment or literal exits 2 and names the file and line.

### Matching and regions

- Use rolling windows of **150 tokens** (config `clone.minTokens`). Compute the first window's polynomial hash, then update it in constant time as the window advances.
- Use a fixed modulus and arithmetic so results are stable across Python processes and operating systems. Verify hash matches by comparing the token sequences.
- A changed file, including an untracked file, is a clone source when any of its windows matches another window in first-party code. The other occurrence may be in an unchanged file or elsewhere in the same changed file.
- Ignore two windows in the same file that overlap each other, which would otherwise make a long periodic sequence match itself.
- Group matching windows by ordered file pair and offset between the two occurrences. Merge windows that overlap or touch along the same offset into one region.
- For each file pair, also merge adjacent or overlapping regions when both sides overlap or touch and both advance in the same order.
- A region is a pair of intervals: file A token range and file B token range, with source lines used only for reporting.

### Changed files and exit codes

- Changed files are committed differences from `git merge-base origin/main HEAD` (or `--base <rev>`), plus staged, unstaged, and untracked working-tree files.
- Exit **1** only for an uncovered clone region where at least one side is in a changed file. If only unchanged files contain a region, the normal PR check does not fail on that region.
- Docs-only or excluded-only changes exit 0 immediately.
- `--list-current` scans the whole tree without failing on findings.
- Exit codes: **0** pass, **1** new clone, clone-baseline growth, or stale clone-baseline entry, **2** tool, config, tokenizer, or git error.

**Current count at `cfcb2c3e`:** a scratch prototype found **66 clone regions** across 1,111 first-party files (about 1.53 million tokens), across 53 file pairs; 23 regions were within a single file. The full scan took **4.6–4.8 s** on the Linux box without a cache: about 2.0–2.3 s to tokenize and 2.5–2.6 s to match. The longest region was 431 tokens, between `Particles/BloodSplatPool.cpp` and `Render/DecalLibrary.cpp`, starting with similar setup code. The finished tool may differ slightly.

### Exclusions

| Reason | Paths and globs |
|---|---|
| Tests | `UnitTests/**` |
| Vendored third-party | `third_party/**`: `third_party/box2d/**`, `third_party/box3d/**`, `third_party/cgltf/**`, `third_party/nlohmann/**`, `third_party/nvtx/**`; also `Assets/cgltf_impl.cpp`, which compiles the vendored cgltf implementation |
| Fetched dependencies | `build*/**/_deps/**`, `build/_deps/**`, `build-sourcetrail/_deps/**`, `**/_deps/**` (Dear ImGui, RmlUi, FreeType, GoogleTest) |
| Generated build output | `build/**`, `build-sourcetrail/**`, `build*/**`, `linux-tests-out/**`; specifically `build/generated/Core/Version.h`, `build/generated/Media/LoadingScreenShaders.h`, and the same files under `build-sourcetrail/generated/**` |
| Committed generated catalog and non-source | `docs/api-index/**`, `docs/**`, `scripts/**`, `cmake/**`, `content/**` |
| Data table | `Media/LoadingScreenFont.inl`, a committed raster glyph table |

The implementation selects files from `git ls-files --cached --others --exclude-standard`, then applies the exclusions, so ignored build output is not scanned even if a build directory has another name. `AssetManager_More.inl` and the `EditorUi/*_More.inl` files contain handwritten first-party code and remain included. HLSL is outside this C++ gate.

### Clone baseline format

Store it in `scripts/dupguard/clone-baseline.json`, separate from `scripts/dupguard/duplicate-baseline.json`. The hash below is illustrative.

```json
{
  "version": 1,
  "minTokens": 150,
  "entries": [
    {"files": ["Editor/EditorInternals.cpp", "Sandbox/SandboxApp.cpp"], "tokenHash": "sha256:<64 lowercase hex digits>", "pairs": 1}
  ]
}
```

- Each merged clone region counts toward its file pair. Two occurrences in the same file produce a file pair containing that path twice.
- **Key:** `(files[0], files[1], tokenHash)`. `files` are repo-relative, forward-slash paths sorted by code point. An additional copy creates new pairs or, within one file, increases `pairs`.
- **`tokenHash`:** SHA-256 of the duplicated code fragment. Tokenize it, remove comments and whitespace between tokens, preserve every identifier, keyword, literal, and punctuation token exactly, and join tokens with a single NUL byte. This survives line insertions above the clone and changes to comments or whitespace.
- Sort entries by files and hash, one entry per line. Store no line numbers, timestamps, or commit SHAs.
- A current region is covered when its key exists and the current count of regions with that key is less than or equal to the recorded count.

### Seeding the clone baseline

1. When implementing the clone check, start from current main. To reproduce this plan's revision specifically, export `cfcb2c3eefa0f242d79f164ac738174005e68bd7` with `git archive` into a temporary directory.
2. Run `python scripts/check-clones.py --init-baseline --from-rev cfcb2c3eefa0f242d79f164ac738174005e68bd7`. `--from-rev` reads that revision through `git archive` into a temporary directory and does not check it out. Without `--from-rev`, initialization requires a clean working tree.
3. If main has moved when the PR starts, seed from the merge base of that PR instead, so the baseline matches the code being changed. Record the seeding SHA and clone count in the PR description.
4. Review the seeded entries. Move entries Travis explicitly approves as permanent exceptions to the allowlist. Commit `scripts/dupguard/clone-baseline.json` with the clone check. If there are no clones, commit an empty `entries` array.
5. Run `python scripts/check-clones.py --all` and confirm exit 0.

### Shrink-only rules

- `--init-baseline` exits 2 if the clone baseline already exists in the working tree or at the merge base.
- `--prune-baseline` only removes clone entries and reduces pair counts to match the current tree. It never adds entries or increases counts.
- Compare the working clone baseline with the merge-base clone baseline. Any added key or increased count exits 1, except during initial creation.
- Stale entries exit 1 and require `--prune-baseline` in the same change. Deleting an existing clone baseline exits 2. The normal run checks stale entries only for changed or deleted files; --all checks every entry.
- For a file renamed according to `git diff -M`, allow a one-for-one remapping of that path; update the clone baseline with `--prune-baseline`. A renamed file without other changes does not make its existing clones new.
- Approved permanent exceptions use clone allowlist entries with `files`, `cloneHash`, and a required `reason`. Agents add these only with Travis's approval.

### Listing current clones

- `python scripts/check-clones.py --list-current [--json]` is read-only.
- It lists every current clone region, including baselined and allowed ones, with status `uncovered`, `baseline`, or `allowed`, file paths and line ranges, token count, and `tokenHash`.
- It prints totals by status and exits 0 after a successful listing, or 2 on tool errors.

### Setup and cache

- **Windows:** Python 3.10 or later is enough for the clone check; use `py -3`. Universal Ctags 5.9+ remains required only for the symbol catalog and symbol check.
- **Linux box:** Python 3.10 or later, using `python3`, plus Universal Ctags 5.9+ for symbols.
- No additional packages or external programs are used for clone detection.
- Cache each file's tokens and window hashes under `build/dupguard/clone-cache/`, which is git-ignored. Key cache entries by the file's content SHA-256, tokenizer version, and window size. Use a data format such as JSON; do not commit the cache.
- On a typical change, retokenize only changed files. Load cached tokens and hashes for unchanged files, build the lookup from changed-file windows, and compare unchanged-file windows against it. Expand and merge only regions touching changed files.
- A missing or corrupt cache is rebuilt automatically. `--no-cache` forces a fresh full computation.
- The nightly command runs a full scan, `--all`, to check the whole tree against the clone baseline even when the checked-out main branch has no local changes.

### Performance targets and measurement

| Run | Target on Travis's Windows PC |
|---|---|
| Full first-party tree, cold cache or `--all --no-cache` | About **5 seconds** or less |
| Typical change touching one to three C++ files, warm cache | About **1–2 seconds** or less |
| Change touching only docs or excluded files | Under **1 second** |

Measure wall-clock time around the whole command, including Python startup and git calls, using `--timings`, which also prints separate times for reading/tokenizing, hashing, merging, and cache I/O.

- On Windows PowerShell: `1..3 | ForEach-Object { (Measure-Command { py -3 scripts/check-clones.py --all --no-cache --timings }).TotalSeconds }`.
- On Linux: `for i in 1 2 3; do /usr/bin/time -p python3 scripts/check-clones.py --all --no-cache --timings; done`, or use Python's `time.perf_counter()` around `subprocess.run`.
- For a typical change, first populate the cache, then in a disposable copy add one line to a first-party `.cpp` file that does not create a clone, and run `python scripts/check-clones.py --base origin/main --timings` three times.
- Record the median and maximum of three runs, the number of files and tokens, and the machine. If a target is missed, report it and optimize before merging.

---

## 11. Review

When reviewing a PR, the reviewing agent runs `python scripts/api-index.py --check`, `python scripts/check-duplicates.py --base origin/main --report build/dupguard/duplicates.txt`, and `python scripts/check-clones.py --base origin/main`. It answers: does this change add a function, method, or type that already exists? The answer goes in the review text Travis reads. Agents do not post GitHub comments.

Embeddings are not planned. Revisit only if renamed duplicates slip through both checks.

---

## 12. Rollout

| PR | Branch | What lands |
|---|---|---|
| 01 | `tools/dupguard-agent-rules` | Agent rule to search before adding a type or function; PR description line; docs page. |
| 02 | `tools/api-index` | Committed per-library catalog, shared extractor, config, `--find`, `--check`. |
| 03 | `tools/duplicate-check` | Hard duplicate check from day one for free functions, types, and methods; shrink-only baseline; `--list-current`; allowlist. |
| 05 | `tools/changed-clone-check` | Hard Python clone check for new clones touching changed files; separate shrink-only clone baseline; `--list-current`. |
| 04 | `tools/duplicate-check-nightly` | After PR 05: nightly runs catalog freshness, duplicate check, and full clone check, and fails on errors. |

Both the symbol check and the clone check fail from their first release. PR 03 and the former hard-gate PR are one PR. Land PR 05 before PR 04 so the nightly change wires in both checks.

Verification is scaled to the change. These PRs change scripts, generated docs, and docs, not engine C++. Run the script fixture tests on Windows and Linux and time the checks. No MSVC build is needed unless a PR touches CMake or C++, which none should.

---

## 13. What from ResearchBot's proposal does not fit this repo

| Proposal | Problem | Plan instead |
|---|---|---|
| Run checks in GitHub Actions | CI stays in docs. The repo has no `.github/`. | Manual local scripts and the local nightly script. |
| Post similarity results as a PR comment | Agents never post GitHub comments. | Local report read by the reviewer agent. |
| One committed `docs/api-index.md` rebuilt on each commit | One central file collects conflicts. | One committed file per library or executable, regenerated with the change, with `--check`. |
| Catalog of public types and functions only | Most duplication is in file-local helpers. | Include file-local helpers and methods. |
| clangd/libclang as an equal candidate | Needs a compile database and Windows headers. | Universal Ctags 5.9+. |
| Fail on any matching existing name | Hits overloads and same-named methods in unrelated classes. | Free functions: normalized name and parameters. Methods: exact fully qualified name and parameters. |
| Strip prefixes | Stripping `de` mangles `destroyPart`. | Strip only literal `DE_` / `de_`, for free functions and types. |
| Use an external clone detector | Adds tools and setup to Windows and Linux. | Use a Python 3 standard-library checker as a hard check for exact matches of at least 150 tokens touching changed files, with its own shrink-only baseline. |
| Embedding search | Extra dependency and nondeterministic. | Defer. |
| A new tool or library | 10/10 library cap. | Scripts under `scripts/`, no CMake target. |

---

## 14. Travis's decisions

1. Python 3, standard library only.
2. Commit the catalog, with a design that limits churn and merge conflicts.
3. Exclude `UnitTests/`.
4. Fail from day one; one PR for the duplicate check. At 6:20 PM PT, Travis also made clone detection a hard error on changed files for exact matches of at least 150 tokens. At 6:22 PM PT, he chose a Python 3 standard-library implementation.
5. No pre-commit hook yet; document manual and nightly use and later wiring.
6. Travis cleans up existing duplicate groups. Use an empty baseline if done, otherwise a one-time temporary shrink-only baseline, and provide `--list-current`.
7. Universal Ctags 5.9+ is required.
8. Duplicate methods are hard errors, scoped to the same fully qualified name and normalized parameters. Overrides never count as duplicates; copied bodies across classes go to clone detection.

No open decisions remain.

---

## 15. Files

- `PLAN.md`
- `current-duplicates-cfcb2c3e.txt`
- `briefs/01-agent-rules.md`
- `briefs/02-api-index.md`
- `briefs/03-duplicate-check.md`
- `briefs/04-nightly.md`
- `briefs/05-changed-clone-check.md`
