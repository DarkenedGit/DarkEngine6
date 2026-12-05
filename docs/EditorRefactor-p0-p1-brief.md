# DE6 editor split: P0 and P1 implementation brief

**For:** a coding agent (CodingBot, or a Grok Heavy / cloud coding agent) working directly in `DarkenedGit/DarkEngine6`.
**Self-contained:** you do not need the conversation that produced this. Background reading, optional: [de6-editor-split-course.md](de6-editor-split-course.md) and [de6-editor-split-cheatsheet.md](de6-editor-split-cheatsheet.md).
**Written:** Dec 4 2026; **updated** the same day after Travis answered the five open questions, re-verified against `main` @ [`e75f095`](https://github.com/DarkenedGit/DarkEngine6/tree/e75f095caae39d6bf7f36b01c13ef3904b08cf5d) ("Merge pull request #147", Dec 4 2026 8:02 PM PST). The previous revision of this brief was written against `8edfc8d` (PR #148). Since then the only relevant-tree change is PR #147 (`render/hdr-ping-pong`): new `Game/CamouflageCopyRect.{h,cpp}` and camouflage/echo edits, all **CR**. CMake, Editor, Ui, AGENTS.md, Scene and ContentDb line refs are unchanged. Nothing here was compiled or run: the author had no Windows toolchain.
**Do not:** push to `main`, open PRs unprompted, or message anyone. Do the work on a branch per PR and hand the branch over for review. If the task that launched you says to open PRs, open them as **drafts**.

---

## 0. Ground rules (apply to every step)

These come from [`AGENTS.md`](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/AGENTS.md) and the CMake files. Read `AGENTS.md` fully first.

- **Platform and toolchain:** Windows, MSVC, C++23 (`CMAKE_CXX_STANDARD 23`, [CMakeLists.txt L4](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/CMakeLists.txt#L4)), D3D12, CMake 3.22+. `/W4 /WX /MP /permissive-` is on ([cmake/CompilerOptions.cmake L7](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/cmake/CompilerOptions.cmake#L7)), so **any new warning fails the build**. `/MD` is forced for every target ([CMakeLists.txt L10](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/CMakeLists.txt#L10)); keep it.
- **No C++ exceptions** in engine, Sandbox, Editor (and so in `EditorCore/`): no `try`/`catch`/`throw`, no `std::exception` types. Use the `Core/Json.h` helpers (`jsonStringOr`, `jsonFloatOr`, ...) instead of nlohmann `value()`. `scripts/check-no-exceptions.ps1` scans every top-level folder except a skip list, so a new `EditorCore/` folder is scanned automatically. Run it.
- **Style:** `.clang-format` (Allman braces, 4-space indent). `scripts/format-all.ps1` exists.
- **"Editor and Sandbox are wrappers"** (AGENTS.md L5-11): shared behavior lives in the engine. Do not create a second copy of anything.
- **Includes follow types.** Include paths are repo-root relative (`"Editor/Foo.h"`; root is a public include dir of every engine target through `de_engine_target_common`, [cmake/DarkEngineTargets.cmake L50-58](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/cmake/DarkEngineTargets.cmake#L50)).
- **Build dir:** `cmake -S . -B ./build` (`BuildProjectFiles.bat`). Tests: `cmake --build build --config Debug --target UnitTests` then `ctest --test-dir build -C Debug --output-on-failure` ([UnitTests/CMakeLists.txt L1-5](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/UnitTests/CMakeLists.txt#L1)).
- **There is no CI** (no `.github/`). Local scripts are the only gate. `scripts/nightly-quality.ps1` runs the exception scan, a Debug build, unit tests, clang-tidy and clang analyzer, with baseline files in `scripts/quality/`.
- **Commit message style on main:** short area prefix, for example `ContentDb: move engine C++ out of content/ (DE6-046)`, `Render: ...`. Use `Editor: ...`, `Scripts: ...`, `Docs: ...`, `UnitTests: ...`.

### If you run on Linux (cloud agent)

You cannot build or run MSVC/D3D12. Then:
1. Do all the work that does not need the build: file moves, CMake edits, scripts, doc edits, test source. Run the PowerShell lint with `pwsh` if it is installed (the scripts target Windows PowerShell 5.1 style but should run on PowerShell 7; if `pwsh` is not available, say so).
2. Mark every PR **draft**, and put a **"Needs Windows verification"** checklist in the PR body listing exactly which acceptance items are unverified: build `Editor`, build `Sandbox`, build `UnitTests`, run `ctest`, run the smoke test, run the timings.
3. **Never write measured numbers you did not measure.** Baseline timing tables stay as `TBD (Travis to measure)` placeholders with the exact commands to run.

### Re-verify first (10 minutes, before any edit)

The line refs below are from `e75f095`. Run this and read what moved:

```
git fetch origin
git log --oneline e75f095..origin/main
git diff --stat e75f095..origin/main -- CMakeLists.txt cmake/ Editor/ Ui/ UnitTests/CMakeLists.txt AGENTS.md README.md scripts/ Scene/SceneFile.cpp Scene/SceneTypes.h ContentDb/ Game/
```

If any file you are about to touch changed, re-read it and adjust. Record "base commit: <sha>" in every PR description. History already landed: PR #143 moved content-database C++ from `content/` to `ContentDb/`; PR #147 added `Game/CamouflageCopyRect.*` (tag **CR** with the rest of `Game/`).

---

## 1. Goal of the whole split (3-4 sentences)

The Editor today is one monolith (`Editor/EditorApp` and the 16k lines around it) that is linked against `DarkEngine`, which in turn contains the Crisper game. The target is a **generic editor core in the engine tree (`EditorCore/`, library `DarkEditorCore`)** and a **per-game editor** (`<Game>Editor.exe` = `DarkEditorCore` + `<Game>EditorExt` + `<Game>Game`, all static libs) so each game places its own traps, quests and objectives without the core knowing about any game. Game-specific code gets out of the engine and the core into `Games/<Game>/`, and games plug in through explicit `registerRuntime()`/`registerEditor()` calls and registries, not through `#include`s from the core. This brief covers only **P0 (classify, guardrails, baselines)** and **P1 (carve out `DarkEditorCore`, move-only)**; P2 and later (registry, undo, reflection, Crisper move, scene v4) are out of scope.

## 2. Decisions already made (Travis, Dec 4 2026)

Treat these as fixed. Do not re-litigate them.

| Thing | Decision |
|---|---|
| `Play/Crow*`, behavior `ai.crow`, behavior `ai.wolf` (and `AI/WolfApproach.*`) | **Crisper game code** (tag **CR**) |
| `ai.hunter`, `player.controller` | **Generic engine code, configured per game** (tag **GG**). Eventually: Crisper specifics (power-system hooks, Crisper action names) get stripped out of the generic pieces and games register their own HSM actions, guards and tuning. **That stripping is P4, not P0/P1.** In P0 you only record the couplings you find |
| Scene JSON top-level `stealth`, `quest`, `buildings` | **Engine-level features**, part of the engine scene schema. They stay top-level in `SceneFileData`. Games may later add *extra* sections through a registry (namespaced `extensions`). No move of these three into `extensions` |
| `Gameplay/Power*`, `Play/Facility*`, `Save/PersistFacility.*`, `AI/PowerCheck.h` | **Crisper** (confirmed). Tag **CR**. Move in P4, not P0/P1 |
| `Game/*` (echo, camouflage, vision modes, including `Game/CamouflageCopyRect.*`) and `content/game/shaders` | **Crisper** (confirmed). Tag **CR**. Move in P4 |
| `Particles/LeafRenderer.*`, `Terrain/LeafField.*`, `Terrain/LeafRustle.*` | **Engine** (confirmed). Tag **E**. A case-insensitive `crow` grep had flagged them; a re-check found only tree-**crown** identifiers (`Crown`, `crownId`, `gatherLeafCrowns`, `kMaxCrowns`). There are no references to `Play/Crow` or the bird, so there is nothing to strip or abstract |
| `Weapons/*`, `Combat/*` | **Engine**, generic wholesale (confirmed). Tag **GG**. No per-file Crisper split |
| `Ui/` ImGui sources and the `imgui_editor` target | **Engine-level** (confirmed). ImGui is used for in-game profiling (Sandbox profiler / Dev Tools), not only the editor. Do **not** compile `Ui/` into `DarkEditorCore`. See P1-C |
| `Gameplay/Quest*`, `Scene/Building*` | Engine (the scene schema has `quest` and `buildings` at top level). `Scene/Building*` has power references: tag `E+CR` (needs a hook seam later) |

---

## 3. Repo context you need

Verified on `e75f095` (line refs match `8edfc8d` for the files below). File/line refs are to that commit.

### 3.1 Target graph today

All STATIC, one DLL-free world. Defined in [cmake/DarkEngineTargets.cmake](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/cmake/DarkEngineTargets.cmake):

| Target | Defined | Sources |
|---|---|---|
| `DarkFoundation` | L264 | `Math Collision ECS` + foundation `Core` files |
| `DarkAssets` | L272 | `Assets` |
| `DarkRender` | L283 | `Render` |
| `DarkNet` | L313 | `Network` |
| `DarkGameplay` | L326 | `DE_GAMEPLAY_FOLDERS` = `Weapons Gameplay Combat Game` (L128-133) |
| `DarkEngine` | L335 | `DE_ENGINE_REST_FOLDERS` (L138-154: `AI Animation Audio Media Character Debug Input Particles Physics Scene Sky Sprite Terrain Water Save Play`) + `ContentDb/*` (glob L167-172) + `MainMenu/RmlPaths/RmlUploadPool` from `Ui/` (L202-211) |
| `imgui_editor` | [CMakeLists.txt L253](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/CMakeLists.txt#L253) | Dear ImGui (STATIC), public include dirs and `IMGUI_DEFINE_MATH_OPERATORS` |
| `Sandbox` (exe) | CMakeLists.txt L192; Ui sources added at L359 | `Sandbox/` + `${DE_UI_SOURCES}` |
| `Editor` (exe) | CMakeLists.txt L367; link L371; `de_copy_content`/`de_host_exe` at L387-388 | `${DE_EDITOR_SOURCES}` = glob of `Editor/` (cmake L191) **plus** `${DE_UI_SOURCES}` (cmake L213) |
| `VisualDebugger` (exe) | CMakeLists.txt L391 | `VisualDebugger/` + `${DE_UI_SOURCES}` (cmake L214) |
| `UnitTests` (exe) | [UnitTests/CMakeLists.txt L40](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/UnitTests/CMakeLists.txt#L40) | `GLOB_RECURSE` of `UnitTests/`; links `DarkEngine` + gtest only (no ImGui) |

Notes:
- `DE_UI_SOURCES` (the `Ui/` ImGui and RmlUi host code) is compiled **separately into three exes** today (Sandbox, Editor, VisualDebugger).
- `Editor` link line: `DarkEngine imgui_editor RmlUi::Core RmlUi::Debugger comdlg32` (CMakeLists.txt L371), plus include dirs `third_party`, imgui, imgui/backends (L373-377).
- `de_glob_folder` globs `*.h *.hpp *.hh *.inl *.c *.cc *.cpp *.cxx *.hlsl *.hlsli *.natvis` recursively (cmake L10-24). `.inl` files are included.
- `de_engine_target_common(target)` (cmake L50-68) adds the Agility include dir, repo root, generated dir, `third_party`, `DE_ENABLE_ASSERTS`/`NOMINMAX`/`WIN32_LEAN_AND_MEAN` and `de_set_compiler_options`. Use it for the new library.

### 3.2 The `Editor/` folder (L-counts from `wc -l`)

`EditorApp` ([Editor/EditorApp.h L100](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/Editor/EditorApp.h#L100), 647 lines) is a god class. These TUs are **its members** and stay: `EditorApp.cpp`, `EditorAppInit.cpp`, `EditorAssetBrowser.cpp`, `EditorInternals.cpp/.h`, `EditorModel.cpp`, `EditorNet.cpp`, `EditorPhysics.cpp`, `EditorPlay.cpp` (1,385), `EditorRender.cpp`, `EditorRender3D.cpp`, `EditorSave.cpp`, `EditorScene.cpp`, `EditorSceneFile.cpp`, `EditorSpawn.cpp`, `EditorTerrain.cpp` (2,112), `EditorTrails.cpp`, `EditorUi.cpp` (1,347), `EditorObject.h`, `main.cpp`.

These are **leaf files** (verified: none mention `EditorApp`; none include a Crisper-tagged header; each includes only engine headers, `imgui.h`, `Ui/*` and each other):

| File(s) | Notes |
|---|---|
| `TranslateGizmo.{h,cpp}` | `.h` is imgui-free and used by UnitTests (`UnitTests/Editor/TranslateGizmoTests.cpp:3`) |
| `AudioPreviewListing.h` | header-only, std only; used by UnitTests (`AudioPreviewListingTests.cpp:3`) |
| `LocalLightAuthoring.h` | header-only; includes `ContentDb/SceneObjectSpawn.h`, `ECS/Components.h`, `Scene/SceneTypes.h`; used by UnitTests (`LocalLightAuthoringTests.cpp:3`) and `Editor/EditorSpawn.cpp` |
| `EditorTypeIcon.h` | includes imgui and `Ui/Icons.h` |
| `EditorImGui.{h,cpp}` | includes `Ui/ImGuiHost.h` |
| `EditorFileDialog.{h,cpp}` | Win32 `commdlg` (needs `comdlg32`) |
| `HsmStatechart.{h,cpp}` | |
| `HsmEditorPanel.{h,cpp}`, `HsmEditorPanel_More.inl` | calls `makeHunterHsmGraph()`/`makePlayerHsmGraph()` from `AI/HsmGraph.h` (engine; L138-151) |
| `DialogueChart.{h,cpp}` | |
| `DialogueEditorPanel.{h,cpp}` | |
| `AnimEditorPanel.{h,cpp}`, `AnimEditorPanel_More.inl` | |
| `ParticleEditorPanel.{h,cpp}` | |
| `AudioPreviewPanel.{h,cpp}` | includes `Ui/ImGuiHost.h` |

**You must still re-verify leaf-ness with the script in P1-A step 1** before moving anything. Do not trust this table blindly.

Editor files that include CR-tagged (or inferred-CR) headers, found by `grep` (these are the first known violations the lint baseline will record): `Editor/EditorPlay.cpp` (`Gameplay/PowerComponents.h`, `PowerSystem.h`; also `Play/HunterCue.h` and `Play/HunterTick.h`, which are GG), `EditorSave.cpp` (`PowerSystem.h`), `EditorSceneFile.cpp` and `EditorSpawn.cpp` (`PowerComponents.h`), `EditorAppInit.cpp` (`Play/HunterTick.h`, GG).

### 3.3 Other facts you will rely on

- **Engine headers that include ImGui** (all are HUD headers, allowed by AGENTS.md L17: "A shared HUD is a header included only by the exes"): `Media/MovieHud.h`, `Play/DialogueHud.h`, `Play/LootHud.h`, `Play/MotiveHud.h`, `Play/CombatHud.h`. The lint must allowlist exactly these.
- **No engine file includes `Editor/`** today (verified: zero hits outside `Editor/` and `UnitTests/`).
- **UnitTests includes** from `Editor/`: `Editor/AudioPreviewListing.h`, `Editor/EditorObject.h` (`EditorNetReplicaTests.cpp:4`), `Editor/LocalLightAuthoring.h`, `Editor/TranslateGizmo.h`. `EditorObject.h` is **not** a leaf for P1's purposes (it is `Editor/`-internal editor data; it stays, and UnitTests keep including it by header only).
- **Behavior registration:** `registerBuiltinContent()` ([ContentDb/ContentBuiltin.cpp L780](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/ContentDb/ContentBuiltin.cpp#L780)); behaviors `ai.hunter`/`ai.wolf`/`ai.crow`/`player.controller` are at L804-808. **Do not touch in P0/P1.**
- **Scene schema:** `kSceneVersion = 3` ([Scene/SceneTypes.h L23](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/Scene/SceneTypes.h#L23); comment L21-22: a newer file is refused). `SceneFileData` has `stealth`, `quest`, `buildings` (L288-310). Writer builds the root from the struct: `root["quest"]` (SceneFile.cpp L462), `root["buildings"]` (L468), `root["stealth"]` (L636). Reader: `quest` L791, `buildings` L792, `stealth` L1181-1183. API: `saveSceneToJson(path, scene, &err)` and `loadSceneFromJson(path, outScene, &err)` ([Scene/SceneFile.h L19-22](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/Scene/SceneFile.h#L19)). Unknown archetypes load as placeholders (`sceneIsPlaceholder`, tested in `UnitTests/Scene/SceneFileTests.cpp` L391, L403, L3240, L3265). Existing scene tests: `UnitTests/Scene/SceneFileTests.cpp` (fixture `SceneFile` at L94-100 loads the content DB; helper `tempScenePath`), `CustomOverrideSurvivesRoundTrip` L3318, `EditorSaveKeepsDiffsAndUnknownKeys` L3361 (despite its name it tests override diffs, not unknown **top-level** keys).
- **Checked-in scenes** `content/scenes/`: `NPC.json` (v2), `canal_test.json` (v2), `level.json` (v3), `level2d.json` (v1, 2D), `parkour_test.json` (v2), `power_probe.json` (v2), `stealth_test.json` (v2; **the only one with `stealth` + `quest` + `buildings`**), `swimming.json` (v2), `viewmodel.json` (v2), plus `.height` terrain files. **Eight of nine are v1/v2**, and the writer emits the current version, so "load then save equals the file" is false by construction. The round-trip test must compare after the first save (see P0-C).
- **Test helper to reuse for finding content:** `contentRootCandidates()` in `Core/ContentRoots.h`, used by `UnitTests/Gameplay/ScenePlayChecks.cpp` L38-50 (`sceneFile(name)`), and the content DB bootstrap `if (!contentHasArchetype("core:cube")) loadContentDatabase(nullptr);`.
- **Baseline tooling already in the repo:** [scripts/capture-baselines.ps1](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/scripts/capture-baselines.ps1) runs `Sandbox.exe` and `Editor.exe` with `-capture-frame N -camera <preset> -capture-out <dir> -no-vsync -window WxH` and writes a PNG and a timing JSON per preset to `docs/perf/baselines/<date>-<sha>-fxc-<config>/`. **The captured PNG has no HUD or editor UI** ([docs/perf/README.md](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/docs/perf/README.md)). The Editor preset is `default` (host `editor`) in `content/perf/capture_cameras.json`. So it proves the 3D view is unchanged, **not** that the panels still work: that needs the manual smoke test.
- **AGENTS.md** and **README.md** places to update are in section 6.

---

## 4. P0: classify, guardrail, baseline (no code moves)

**Principle:** P0 changes **no runtime behavior and moves no source file**. It adds docs, a script, a test and measurements. Four PRs, in this order. P0-A, P0-B and P0-C are independent of each other (B reads A's manifest, so merge A first); P0-D (measurements) needs Windows and must be taken **before any P1 change lands**.

### P0-A. Classification manifest and doc (docs and data only)

**Scope.** Tag every relevant source file with one class. Deliver two things that agree with each other:
1. `scripts/layering/classification.csv`: machine-readable, first-match-wins glob rules, columns `pattern,tag,note`. The lint (P0-B) reads it.
2. `docs/plans/editor-split-classification.md`: the human summary: the tag legend, a table per folder, an **open questions** section, and the list of Crisper couplings found inside GG/E files.

**Tags**

| Tag | Meaning |
|---|---|
| **E** | Engine, game-agnostic |
| **GG** | Generic gameplay: lives in the engine, configured per game (hunter, player controller, combat, weapons, inventory, quests, dialogue, HSM) |
| **EC** | Editor core: generic authoring code, destined for `EditorCore/` |
| **EA** | Editor app glue: `EditorApp` and files that are `EditorApp` members. Stay in `Editor/` until P2-P5 |
| **CR** | Crisper game code |
| **CR?** | Reserved for a newly discovered file whose ownership is still unclear. Treated as CR by the lint. Do **not** use it for the items already decided in section 2 |
| **CW** | Crow-game code. **None exists yet.** Do not tag anything CW |
| **E+CR** | Engine file with an embedded Crisper coupling that needs a seam later |
| **?** | Unclear. Needs Travis's decision. Use sparingly and list each one with the question |

**Folders to cover:** `Editor/`, `Ui/`, `Game/`, `Gameplay/`, `Play/`, `AI/`, `Combat/`, `Weapons/`, `Character/`, `Scene/`, `Save/`, `ContentDb/`, `Media/`, `Particles/`, `Terrain/`, `Sandbox/`, `VisualDebugger/`, plus `content/game/` (data). Every other engine folder (`Math Collision ECS Core Assets Render Network Animation Audio Debug Input Physics Sky Sprite Water Sandbox2D`) can be one `E` line each.

**Seed table** (use these; fill in the rest by reading the code and `#include`s):

| Pattern | Tag | Basis |
|---|---|---|
| `Editor/Translate*`, `Editor/EditorImGui.*`, `Editor/EditorFileDialog.*`, `Editor/EditorTypeIcon.h`, `Editor/LocalLightAuthoring.h`, `Editor/AudioPreview*`, `Editor/Hsm*`, `Editor/Dialogue*`, `Editor/AnimEditorPanel*`, `Editor/ParticleEditorPanel*` | **EC** | leaf-file list in 3.2 |
| other `Editor/*` | **EA** | `EditorApp` members |
| `Ui/*` | **E** | ImGui/RmlUi host helpers, shared by the three host exes (in-game profiler included). Compiled into those exes, not into `DarkEngine` (except MainMenu/RmlPaths/RmlUploadPool) and **not** into `DarkEditorCore` |
| `Play/Crow*`, `AI/WolfApproach.*` | **CR** | decided |
| `Play/Hunter*`, `AI/Brain.*`, `AI/HunterJump.*`, `AI/Hsm*` | **GG** (`AI/Hsm*` = **E**) | decided (hunter generic) |
| `Play/Facility.*`, `Gameplay/Power*`, `AI/PowerCheck.h`, `Save/PersistFacility.*` | **CR** | confirmed |
| `Game/*`, `content/game/**` | **CR** | confirmed (includes `Game/CamouflageCopyRect.*`) |
| `Particles/LeafRenderer.*`, `Terrain/LeafField.*`, `Terrain/LeafRustle.*` | **E** | confirmed; tree crowns, not the bird |
| `Gameplay/Quest*`, `Gameplay/Inventory*`, `Gameplay/Item*`, `Combat/*`, `Weapons/*` | **GG** | engine gameplay; `Weapons/` and `Combat/` are generic wholesale, no per-file Crisper split |
| `Play/PlaySession.*` | **E+CR** | crow and facility fields; `PlaySession.h` L342 `onPowerClick` |
| `Play/Interaction.*` | **E+CR** | power interact kind (`Interaction.h` L20, L30; `Interaction.cpp` L8, L83-93) |
| `Scene/Building*` | **E+CR** | power references |
| `ContentDb/ContentBuiltin.cpp` | **E+CR** | registers `ai.wolf`/`ai.crow` next to generic entries (L780-821) |
| `ContentDb/ContentDb.h` (`ArchetypeSpawnHost`) | **E+CR** | `CrowModels* crows`, `crowTerrain`, `crowHomeX` (L35-62) |
| `Scene/SceneFile.*`, `Scene/SceneTypes.h` | **E** | `stealth`/`quest`/`buildings` are engine schema (decided) |

For each **E+CR** file, record in the doc one line: *which symbols are Crisper, and the likely seam* (data / hook / move). That list is the input to P4. Do **not** change those files.

**Files to touch.** New: `scripts/layering/classification.csv`, `docs/plans/editor-split-classification.md`. Nothing else.

**Do NOT change.** Any `.cpp`/`.h`/CMake/runtime file. Do not rename or move anything. Do not invent a Crisper/engine split for files you cannot read; tag them `?` and ask.

**Acceptance criteria**
- Every `*.h *.hpp *.inl *.cpp` under the folders above matches exactly one rule (the lint in P0-B has a `-Report` mode to prove it; until then check by a one-off script and say so).
- The five items in section 2 are tagged as decided, not listed as open questions. If the audit finds a **new** `?` or `CR?` file, list it under **Open questions for Travis** with one sentence. That section may be empty.
- `git diff --stat` shows only the two new files.

**Commit/PR.** One commit: `Docs: classify files for the editor split (P0)`. One PR (docs only; no build needed).

**Risks.** (1) Mis-tagging a file as CR makes the lint noisy later. If ownership is genuinely new and unclear, use `?` or `CR?` and list it; do not re-open decided items. (2) The tags go stale as main moves. Mitigate by making P0-B fail on **unclassified** files, so new files must be tagged.

---

### P0-B. Include-layering lint with a baseline

**Scope.** `scripts/check-layering.ps1`, in the style of [scripts/check-no-exceptions.ps1](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/scripts/check-no-exceptions.ps1) (`#Requires -Version 5.1`, `[CmdletBinding()]`, same skip dirs, strips comments and strings before matching, exit code 1 on failure). It parses `#include "..."` and `#include <imgui*.h>` lines per file, looks up the including file's tag in `scripts/layering/classification.csv` and the included file's tag, and applies the rules below. Existing violations go into `scripts/layering/layering-baseline.txt` so the script **passes today** and fails only on **new** ones.

**Rules**

| ID | Rule |
|---|---|
| R1 | No file outside `Editor/`, `EditorCore/` and `UnitTests/` may include `Editor/...` or `EditorCore/...`. Today: 0 violations |
| R2 | A file tagged **EC** (and, after P1, anything under `EditorCore/`) must not include `Editor/...`, `Sandbox/...`, `Games/...`, or any header tagged **CR**, **CR?**, **CW**, **E+CR**, or **EA** |
| R3 | A file tagged **E** or **GG** must not include `Editor/...`, `EditorCore/...` or `Games/...` (the last is vacuous until P4) |
| R4 | A file tagged **E** or **GG** must not include a header tagged **CR** or **CR?**. This is the rule that will drive P4. Expect **many** baseline entries (examples: `Play/PlaySession`, `Play/Interaction`, `Scene/Building`, `ContentDb/*`). Record them, do not fix them. **Leaf files stay E** and must not gain a `Play/Crow*` include later |
| R5 | **ImGui is engine-level (in-game profiler), but there is still only one Dear ImGui archive.** (a) Only the `imgui_editor` target may compile Dear ImGui sources (`imgui*.cpp`, Win32/DX12 backends). No other target may add those files or define a second imgui library. (b) `DarkEngine` and `UnitTests` still do not **link** `imgui_editor` (AGENTS.md L17). (c) `#include <imgui.h>` / `imgui_internal.h` / `"imgui*.h"` is allowed in `Editor/`, `EditorCore/`, `Ui/`, `Sandbox/`, `VisualDebugger/`, and in engine HUD/profiler headers included only by host exes. Today's allowlist is `Media/MovieHud.h`, `Play/DialogueHud.h`, `Play/LootHud.h`, `Play/MotiveHud.h`, `Play/CombatHud.h`. If P0-A finds another engine HUD or profiler header that includes imgui, **add it to this explicit allowlist** (do not make "any engine file" legal). (d) `UnitTests/` must not include imgui |
| R6 | Every source file must match a classification rule (no **unclassified** files) |
| R7 | `EditorCore/` / a file tagged **EC** must not compile or list `${DE_UI_SOURCES}` (or any `Ui/*.cpp`). It may include `Ui/*.h`; those symbols resolve at final exe link. Host exes (Editor, Sandbox, VisualDebugger, later `<Game>Editor.exe`) keep compiling `DE_UI_SOURCES` and each process has one `ImGuiHost` context |

**Behavior.**
- Output one line per violation: `R4 Play/PlaySession.cpp -> Gameplay/PowerSystem.h`.
- `-UpdateBaseline` rewrites the baseline file (sorted, one `rule|includer|included` per line), as the nightly script's baseline helpers do (`scripts/nightly-quality.ps1` L136-190). Without it: a violation not in the baseline **fails**; a baseline entry that no longer occurs **warns** ("remove it from the baseline") so the baseline shrinks as work lands.
- `-Report` prints per-folder counts of tags and the R6 list (used to prove P0-A is complete).
- Resolve `#include "X"` against the repo root first, then against the including file's directory (a few Editor files use `"EditorApp.h"` directly, e.g. `Editor/EditorAssetBrowser.cpp`). Ignore includes you can't resolve (third-party, generated `Core/Version.h`, system) and say how many in the summary.
- Hook it into `scripts/nightly-quality.ps1` as a step right after "Exception scan" (L263-267) using the same `Invoke-Step` pattern.

**Files to touch.** New: `scripts/check-layering.ps1`, `scripts/layering/layering-baseline.txt`. Edit: `scripts/nightly-quality.ps1` (one step). Optional: a 10-line "Layering" paragraph in `docs/plans/editor-split-classification.md`.

**Do NOT change.** No source file. Do not "fix" a baselined violation. Do not widen the skip list.

**Acceptance criteria**
- `.\scripts\check-layering.ps1` exits 0 on the branch, prints the baseline size and the unresolved-include count.
- **Proof the lint works:** in the PR description show it failing on a deliberate temporary violation (for example add `#include "Editor/TranslateGizmo.h"` to a scratch engine file, run, paste the failing line, revert). Include the output.
- R6 reports 0 unclassified files.
- `.\scripts\check-no-exceptions.ps1` still exits 0.

**Commit/PR.** `Scripts: add check-layering.ps1 with a baseline (P0)`. One PR, depends on P0-A.

**Risks.** (1) PowerShell regex performance over ~all sources: scan each file once, cache the tag lookups. (2) Include resolution mistakes create false positives: the baseline absorbs the existing ones, but check a sample by hand and write the sample into the PR. (3) Windows PowerShell 5.1 vs 7 differences (path separators): normalise to `/` internally.

---

### P0-C. Scene round-trip tests

**Scope.** New `UnitTests/Scene/SceneRoundTripTests.cpp` (UnitTests globs `*.cpp` recursively, so no CMake edit). It uses `saveSceneToJson`/`loadSceneFromJson`, the content-root lookup from `UnitTests/Gameplay/ScenePlayChecks.cpp` L38-50, and a fixture like `SceneFile` in `SceneFileTests.cpp` L94-100 (bootstrap `loadContentDatabase(nullptr)` if `core:cube` is missing). Use nlohmann json via the `Core/Json.h` helpers, no exceptions (parse with `json::parse(text, nullptr, false)` as the existing tests do).

**Tests**

1. **`ContentScenesReachAFixedPoint`** (parameterised over the files in `content/scenes/*.json` that `loadSceneFromJson` accepts; discover the list at run time with `std::filesystem`, skip `*.height`): for each file `f`: `A = load(f)`, `save(A) -> s1`, `B = load(s1)`, `save(B) -> s2`; assert parsed `s1 == s2`. A scene that fails to load in the first step is reported (not silently skipped) with the reason. **Why fixed point, not file equality:** eight of the nine scenes are v1/v2 and the writer emits v3.
2. **`EngineSectionsSurviveRoundTrip`** using `content/scenes/stealth_test.json` (the only scene with all three): after load and save, the saved JSON still contains top-level `stealth`, `quest` and `buildings` with the same content as the first save. This pins Travis's decision that they are engine schema. Reuse nothing from `StealthRoundTrip` (L2670) except style; do not duplicate its assertions.
3. **`CharacterizationUnknownTopLevelKey`**: write a minimal scene JSON with an extra top-level key (`"zzUnknown": {"a": 1}`) and some known fields, load, save, and **assert the observed current behavior**. Run it once, see whether the key is kept or dropped (the author believes dropped; **unverified**), and assert that. Name the test `Characterization...`, put a comment above it: *"This pins today's behavior. P6 (scene v4 `extensions`) will change it on purpose. Update this test then, not before."* In the PR description state which way it went.
4. **`SceneVersionIsPinned`**: `EXPECT_EQ(kSceneVersion, 3)` with the same comment style, so a bump is a deliberate act. The comment points at `Scene/SceneTypes.h` L21-23.
5. **`UnknownArchetypeAndOverrideSurvive`**: only add if not already covered. `SceneFileTests.cpp` L368-403 and L3210-3265 cover placeholders and `CustomOverrideSurvivesRoundTrip` L3318 covers overrides; read them first and **skip this test if redundant**, saying so in the PR.

**Files to touch.** New: `UnitTests/Scene/SceneRoundTripTests.cpp`. Nothing else.

**Do NOT change.** Scene reader or writer, `SceneFileTests.cpp`, any engine code. If a test reveals a bug (for example a scene that does not reach a fixed point), **do not fix it here**: mark that scene in a documented exclusion list inside the test with a `// KNOWN GAP:` comment and the observed diff, and report it.

**Acceptance criteria**
- `UnitTests` builds with `/WX`; the new tests pass under `ctest` (label `unit`).
- Every exclusion has a reason in the test and in the PR body.
- The PR body says whether unknown top-level keys survive.

**Commit/PR.** `UnitTests: scene round-trip characterization tests (P0)`. One PR.

**Risks.** (1) Scenes referencing missing assets or terrain files: `loadSceneFromJson` may log errors and still succeed; do not assert on logs. (2) Content discovery differs between a built exe's working directory and the source tree: use `contentRootCandidates()` exactly as `ScenePlayChecks.cpp` does. (3) Float formatting makes `s1 != s2` for a scene: if so, compare with a numeric tolerance helper rather than weakening to "loads without error", and report which scene and which field.

---

### P0-D. Baseline measurements (Windows; docs only)

**Scope.** Record numbers **before P1 lands** into `docs/plans/editor-split-baseline.md`. If you cannot run Windows tools, create the file with the table and exact commands below, every number `TBD`, and hand it over; **do not estimate**.

**What to record** (Debug and Release; machine: CPU, RAM, disk, OS, VS/MSVC version; commit sha; clean tree)

| # | Measure | How |
|---|---|---|
| 1 | Clean configure time | fresh dir: `Measure-Command { cmake -S . -B build-baseline }` |
| 2 | Clean build time of `Editor` | `Measure-Command { cmake --build build-baseline --config Release --target Editor }` (and `--config Debug`) |
| 3 | Clean build time of `Sandbox` | same with `--target Sandbox` in a **second** fresh dir so (2) and (3) are not sharing object files, or state that they share |
| 4 | Incremental relink after touching one `Editor/*.cpp` | `(Get-Item Editor/EditorUi.cpp).LastWriteTime = Get-Date`, then `Measure-Command { cmake --build ... --target Editor }`; repeat 3 times and record all three |
| 5 | Incremental relink after touching one `Ui/*.cpp` | same with `Ui/ImGuiWidgets.cpp`; repeat 3 times. P1 does **not** move `Ui/` into a library, so this number should stay in the same ballpark; still record it |
| 6 | `Editor.exe` and `Sandbox.exe` size | `(Get-Item build\bin\Release\Editor.exe).Length` |
| 7 | Editor start-to-first-capture proxy | wall time of `Editor.exe -capture-frame 2 -camera default -no-vsync -window 1280x720 -capture-out <dir>` via `Measure-Command { Start-Process ... -Wait }`, 3 runs. Label it **"proxy: process start to scene ready + 2 frames"**, not "startup time" |
| 8 | Reference images and frame timings | `scripts\capture-baselines.ps1 -Config Release -Hosts editor,sandbox` writes PNG + JSON into `docs/perf/baselines/<date>-<sha>-fxc-release/`. Commit that folder (it is the format `docs/perf/README.md` defines) and **copy the Editor PNG path** into the doc: P1 diffs against it |
| 9 | Code metrics | lines in `EditorApp::drawInspector3D()` (starts [Editor/EditorUi.cpp L718](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/Editor/EditorUi.cpp#L718), count to its closing brace); count of lines in `Editor/` that mention power, crow, wolf, hunter, quest, facility (`rg -i -c 'power\|crow\|wolf\|hunter\|quest\|facility' Editor`); `check-layering.ps1` baseline size; total lines in `Editor/` |
| 10 | `UnitTests` build time and `ctest` pass count | for completeness, because P1 touches three test includes |

Optional, if you want a breakdown: add `/Bt+` to a one-off compile or `/time+` to the Editor link and keep the output.

**Do NOT** change CMake, flags or sources to get the numbers. Do not average away variance: record each run.

**Acceptance criteria:** the doc has every row filled with a measured value **or** an explicit `TBD (no Windows toolchain)`; the exact commands and the machine description are in it; the reference Editor PNG exists in the repo.

**Commit/PR.** `Docs: editor split baseline (P0)`. Docs-and-artifacts PR.

**Risk.** Run-to-run noise on shared dev machines (other agents, IDE indexers). Record machine load and repeat.

### P0 done = checkpoint
Classification merged, `check-layering.ps1` green with a baseline, round-trip tests green, numbers in `docs/plans/editor-split-baseline.md`.

---

## 5. P1: extract `DarkEditorCore` (move only, no behavior change)

**Principle:** `git mv` plus include and CMake edits. **No logic edits.** No renames of symbols or namespaces. No signature changes. Anything that looks like it needs a code change is a signal to **stop and report**, not to fix.

**Hard constraint discovered in the study:** every `Editor/Editor*.cpp` is an `EditorApp` member, so only the **leaf** files (3.2) can move. `EditorApp` and its member TUs stay in `Editor/`. Dismantling it is P2-P5.

### P1-A. Create the library with the three header-only/test-facing leaves

**Step 1: re-verify leaf-ness** (paste the output in the PR):
```
for f in TranslateGizmo AudioPreviewListing LocalLightAuthoring EditorTypeIcon EditorImGui EditorFileDialog HsmStatechart HsmEditorPanel DialogueChart DialogueEditorPanel AnimEditorPanel ParticleEditorPanel AudioPreviewPanel; do
  echo "== $f"; git grep -n -E '#include "(Editor/(EditorApp|EditorInternals|EditorObject)|EditorApp)\.h"' -- "Editor/$f.*" "Editor/${f}_More.inl"
done
```
Expected: no hits. Also confirm none of the files include `Gameplay/Power*`, `Play/Facility*`, `Play/Crow*`, `AI/WolfApproach*`, `Game/`. If any does, **do not move that file**; list it under "left in Editor/ and why".

**Step 2: CMake.**
- [cmake/DarkEngineTargets.cmake](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/cmake/DarkEngineTargets.cmake): after L191 `de_glob_folder(DE_EDITOR_SOURCES Editor)` add `de_glob_folder(DE_EDITORCORE_SOURCES EditorCore)`. Add `${DE_EDITORCORE_SOURCES}` to the `de_mark_ide_only(...)` list (L216-227).
- [CMakeLists.txt](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/CMakeLists.txt) before the Editor block (L366):
```cmake
# --- DarkEditorCore: generic editor code shared by every per-game editor -------------
add_library(DarkEditorCore STATIC ${DE_EDITORCORE_SOURCES})  # do not add DE_UI_SOURCES (P1-C)
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${DE_EDITORCORE_SOURCES})
de_engine_target_common(DarkEditorCore)
target_link_libraries(DarkEditorCore PUBLIC DarkEngine imgui_editor comdlg32)  # link the one engine imgui target; do not compile imgui*.cpp here
target_include_directories(DarkEditorCore PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
set_target_properties(DarkEditorCore PROPERTIES FOLDER "Editor")
```
  and change the Editor link (L371) to `target_link_libraries(Editor PRIVATE DarkEditorCore DarkEngine imgui_editor RmlUi::Core RmlUi::Debugger comdlg32)`.
- CMake does not allow an empty `add_library(... STATIC)` with zero sources, so this PR must move at least one `.cpp`. Move `TranslateGizmo.cpp` here (it is a leaf with a `.cpp`).

**Step 3: moves.** `git mv Editor/TranslateGizmo.{h,cpp} Editor/AudioPreviewListing.h Editor/LocalLightAuthoring.h EditorCore/`. Update includes (`"Editor/TranslateGizmo.h"` becomes `"EditorCore/TranslateGizmo.h"`, and so on) in:
- `Editor/EditorApp.h` (TranslateGizmo), `Editor/EditorSpawn.cpp` (LocalLightAuthoring), `EditorCore/TranslateGizmo.cpp` (itself);
- `UnitTests/Editor/TranslateGizmoTests.cpp:3`, `AudioPreviewListingTests.cpp:3`, `LocalLightAuthoringTests.cpp:3`;
- `Editor/AudioPreviewPanel.h` (still in `Editor/` until P1-B; its include of `AudioPreviewListing.h` must follow).
Use `git grep -n '"Editor/<name>'` for each name to find every site, and re-grep to prove zero remaining references to the old path.

**Step 4: UnitTests.** `UnitTests` links `DarkEngine` only. The three moved headers it uses (`TranslateGizmo.h`, `AudioPreviewListing.h`, `LocalLightAuthoring.h`) must stay includable from `UnitTests` **without linking `DarkEditorCore` and without imgui**. `TranslateGizmo.h` and the other two are header-only for what the tests call (the tests compiled before without the Editor sources, which confirms this). **Do not add `DarkEditorCore` to the UnitTests link** in this PR. If a test now fails to link because `TranslateGizmo.h` needs `TranslateGizmo.cpp`, stop: that means the tests were relying on something else, report it.

**Do NOT change.** Any code inside the moved files. `EditorApp` members. `DE_UI_SOURCES` wiring (P1-C leaves it on the host exes). Sandbox/VisualDebugger targets.

**Acceptance criteria**
- `Editor`, `Sandbox`, `VisualDebugger`, `UnitTests` all build in Debug and Release with `/WX` (on Linux: say unverified).
- `ctest` count of passed tests equals the baseline count from P0-D row 10.
- `check-layering.ps1` passes. Update `scripts/layering/classification.csv` in the same PR: `EditorCore/*` is tagged **EC**; R2 now applies to the new folder.
- `check-no-exceptions.ps1` passes (it scans `EditorCore/` automatically).
- `git diff -M --stat` shows the moved files as renames with **0 content change** except the include lines (paste `git diff -M --stat` and `git diff -M --numstat` showing only 1-line edits).

**Commit/PR.** (1) `Editor: add DarkEditorCore target (P1)` with only the CMake edits. Do not commit a broken intermediate: if the library cannot be empty, squash 1 and 2. (2) `Editor: move TranslateGizmo, AudioPreviewListing, LocalLightAuthoring to EditorCore`. Squash to one commit if needed so every commit builds.

### P1-B. Move the panels and ImGui helpers

**Scope.** Move the remaining leaves, grouped so each commit builds:
1. Helpers: `EditorImGui.{h,cpp}`, `EditorFileDialog.{h,cpp}`, `EditorTypeIcon.h`.
2. Charts and panels: `HsmStatechart.{h,cpp}`, `HsmEditorPanel.{h,cpp}`, `HsmEditorPanel_More.inl`, `DialogueChart.{h,cpp}`, `DialogueEditorPanel.{h,cpp}`.
3. `AnimEditorPanel.{h,cpp}`, `AnimEditorPanel_More.inl`, `ParticleEditorPanel.{h,cpp}`, `AudioPreviewPanel.{h,cpp}`.

All with `git mv` into `EditorCore/`. Update every include, including the `.inl` includes (`"Editor/HsmEditorPanel_More.inl"` becomes `"EditorCore/HsmEditorPanel_More.inl"`, same for `AnimEditorPanel_More.inl`). Include sites outside the moved files, from `git grep`: `Editor/EditorApp.h` (AnimEditorPanel, AudioPreviewPanel, DialogueEditorPanel, EditorImGui, HsmEditorPanel, ParticleEditorPanel, TranslateGizmo), `Editor/EditorAssetBrowser.cpp` and `Editor/EditorUi.cpp` (`EditorTypeIcon.h`), and `Editor/EditorPhysics.cpp`, `EditorSceneFile.cpp`, `EditorTerrain.cpp` (`EditorFileDialog.h`). Re-grep afterwards.

**Do NOT change.**
- `HsmEditorPanel.cpp`'s hard-coded `makeHunterHsmGraph()`/`makePlayerHsmGraph()` templates (L138-151). They are engine functions (`AI/HsmGraph.cpp` L320) and hunter/player are generic by decision. Leave as-is for P2.
- Namespaces, class names, method names, behavior.
- `EditorApp`, `EditorObject.h`, `EditorInternals.*`, and every `Editor/Editor*.cpp` member TU.

**Acceptance criteria:** same as P1-A, plus the **smoke test** (below) after the last commit.

**Risks.** (1) A file you believed was a leaf includes `EditorApp.h` through a transitive include: the compiler will tell you (undefined type). Do not fix by copying code; leave that file in `Editor/` and record it. (2) `.inl` includes: missed ones fail at compile time. (3) Static-lib link order: nothing in `EditorCore/` may reference a symbol defined in an `Editor/` TU (R2 plus the link will catch it).

### P1-C. ImGui stays engine-level: do **not** move `Ui/` into `DarkEditorCore`

**Decision (Travis):** ImGui is used for in-game profiling (Sandbox profiler / Dev Tools), so it stays engine-level. The `Ui/` ImGui sources must not move into `DarkEditorCore`.

**What this PR is.** A small, mostly documentary CMake/docs change that locks the link graph, plus a check that there is still exactly one Dear ImGui archive and one context per exe. P1-A already has `DarkEditorCore` **link** `imgui_editor` (the engine-owned Dear ImGui STATIC at [CMakeLists.txt L253](https://github.com/DarkenedGit/DarkEngine6/blob/e75f095caae39d6bf7f36b01c13ef3904b08cf5d/CMakeLists.txt#L253)). Leave that. Do not add `${DE_UI_SOURCES}` to `DarkEditorCore`.

**Do this:**
- Leave cmake L213 (`list(APPEND DE_EDITOR_SOURCES ${DE_UI_SOURCES})`), L214 (`VisualDebugger`) and CMakeLists L359 (`Sandbox`) **unchanged**. Host exes keep compiling `Ui/` themselves.
- Add a short comment at cmake L213 and next to the `DarkEditorCore` `add_library` stating why: `Ui/` stays on the host exes because ImGui is the in-game profiler, not editor-only; `DarkEditorCore` links `imgui_editor` and must not compile `Ui/` or `imgui*.cpp`.
- `EditorCore` files may include `Ui/Icons.h` and `Ui/ImGuiHost.h`. Those TUs stay compiled into the Editor exe, and the symbols resolve at final link (the same "unresolved at lib, resolved at exe" pattern DarkEngine already uses). A future `<Game>Editor.exe` does the same: compile `${DE_UI_SOURCES}`, link `DarkEditorCore` (which PUBLIC-links `imgui_editor`) and `RmlUi::*`.
- Prove there is still **one** Dear ImGui archive: run `git grep -n IMGUI_SOURCES` and `git grep -n imgui_editor -- CMakeLists.txt cmake`. Only the `imgui_editor` target compiles Dear ImGui sources (`imgui.cpp` and the Win32/DX12 backends). If `Editor` also lists `imgui_editor` on its own `target_link_libraries` (L371) in addition to getting it PUBLIC from `DarkEditorCore`, that is the same CMake target — one copy. Do not add a second imgui library, and do not compile `imgui*.cpp` into `DarkEngine`, `DarkEditorCore`, or an exe.
- Prove **one ImGui context per process**: created and shut down by that exe's `ImGuiHost` (`Sandbox/SandboxHud.h` has `m_imgui`; the Editor has its own). `DarkEditorCore` must not call `ImGui::CreateContext` / `SetCurrentContext` / `SetAllocatorFunctions`.
- **Do not use `/WHOLEARCHIVE`** (or force-includes) to pull `Ui/` or imgui objects into `DarkEditorCore` or an exe. If a `Ui/*.cpp` symbol is missing at Editor link, the fix is to keep compiling `DE_UI_SOURCES` into the exe (already the case), not to wrap a lib with `/WHOLEARCHIVE`. Self-registering statics in a `.lib` are still forbidden; registration stays explicit.

**Do NOT change.** The sources in `Ui/`; `Sandbox` and `VisualDebugger` source lists; `DE_MAINMENU_SOURCES` handling (L202-211); `DarkEngine`'s link line (it still does not link `imgui_editor`, so UnitTests stay ImGui-free).

**Acceptance criteria:**
- `git diff` for this PR is comments / docs (and the classification/lint files if R5/R7 need a tweak). No `Ui/` file is in `DE_EDITORCORE_SOURCES`.
- `Editor`, `Sandbox`, `VisualDebugger`, `UnitTests` still build (on Linux: say unverified).
- The single-`imgui_editor` and single-context checks above are pasted in the PR.
- `check-layering.ps1` passes, including R5 and R7.
- Editor smoke test and the P0-D image comparison (see the P1 checkpoint). Relink timing row 5 is optional here because `Ui/` did not move; record it if measured, otherwise `TBD`.

**Risks.** (1) Someone later "helps" by compiling `Ui/` into `DarkEditorCore` as well as the exe, and the linker sees duplicate symbols or two `ImGuiHost` objects. R7 and the CMake comment are the guard. (2) A missing `Ui/` symbol at Editor link after P1-A/B (an EditorCore file called into a TU the exe no longer compiled). That would mean L213 was deleted by mistake — restore it, do not reach for `/WHOLEARCHIVE`.

### P1-D. Docs and the `AGENTS.md` note

Edit these in the same PR as P1-B (or one PR after):

- **`AGENTS.md` L18** says `| Authoring: gizmos, inspectors, asset browsers, graph editors, file dialogs | Editor/ |`. Change to: *generic authoring (gizmos, graph editors, panels, file dialogs, `EditorImGui` and similar editor-only helpers) goes in `EditorCore/`; editor-app glue that owns the `EditorApp` stays in `Editor/` for now; game-specific authoring will go in `Games/<Game>/Editor/` once that folder exists. The `Ui/` ImGui host used by the in-game profiler stays in `Ui/` and is compiled into host exes, not into `EditorCore/`. Do not put game-specific code in `EditorCore/`.* Keep the table's other rows (including L17: DarkEngine and UnitTests still do not link Dear ImGui).
- **`AGENTS.md` L97** (no-exceptions folder list): add `EditorCore/`.
- **`AGENTS.md` L121** ("Shells: `Sandbox` and `Editor`"): add that `DarkEditorCore` is the library the Editor links.
- **`README.md`**: target table (around L19, `| Editor | exe | ImGui editor ... |`) add a `DarkEditorCore | static lib | generic editor code` row; layout block (L387) add `EditorCore/       generic editor code (DarkEditorCore)`.
- **`docs/plans/editor-split-classification.md`**: mark the files that moved.
- **`scripts/layering/classification.csv`**: move patterns from `Editor/...` **EC** to `EditorCore/...` **EC**.

**Acceptance:** `git grep -n "Editor/" AGENTS.md README.md` shows no stale claim that authoring code lives only in `Editor/`.

### P1 done = checkpoint

- Editor behaves identically. **Smoke test (manual, Windows):** start `Editor.exe`; open `content/scenes/stealth_test.json` (it contains `stealth`, `quest`, `buildings`); place a local light (checks the `LocalLightAuthoring` move); open the HSM panel and load the hunter template (checks `HsmEditorPanel`); open the dialogue, animation, particle and audio panels once each; move an object with the translate gizmo; save the scene; enter Play; exit Play. Paste a short pass/fail list in the PR. On Linux write "not run".
- **Image check:** `scripts\capture-baselines.ps1 -Config Release -Hosts editor` before vs after. The new PNG must match the P0-D reference PNG. If your tooling cannot diff PNGs, compare SHA-256 of both files (`Get-FileHash`), and if they differ, say so rather than waving it through (GPU nondeterminism can differ across runs; run the **before** capture twice to see whether it is stable at all, and report that).
- `check-layering.ps1` passes, with `EditorCore/` clean for R2 (no baseline entry for any `EditorCore/` file).
- Timings re-measured with the P0-D procedure and appended as a second column in `docs/plans/editor-split-baseline.md` (measured or `TBD`).

---

## 6. Things deliberately NOT done in P0/P1

- No move of `Play/Crow*`, `ai.wolf`, `ai.crow`, power, facility or `Game/*` out of the engine (P4).
- No change to `ai.hunter`, `player.controller`, `Brain`, `HunterTick`, `PlaySession` (P4 strips the Crisper hooks).
- No `Games/` folder, no `CrisperGame`, no `CrisperEditor.exe`, no `CrowEditor`.
- No `EditorRegistry`, `UndoStack`, `FieldDesc` (P2, P3).
- No scene format change, no `extensions`, no archetype renames (P6).
- No change to `registerBuiltinContent()` or `ArchetypeSpawnHost`.
- No new warnings suppressions. No DLLs. No exceptions.

## 7. Report back (what to put in the final PR description or hand-off)

For each PR: base commit sha, exact commands run and their result, the list of acceptance items **verified** vs **not verified (no Windows)**, any file left behind in `Editor/` and why, any unexpected failure, and any **new** open questions the audit found (section 2 items are decided and must not be re-asked).

## 8. Ownership questions: resolved (Travis, Dec 4 2026)

These five answers are now in section 2. Do not list them as open in P0-A.

1. Power (`Gameplay/Power*`, `AI/PowerCheck.h`) and facility (`Play/Facility*`, `Save/PersistFacility.*`) → **Crisper**.
2. `Game/*` (echo, camouflage, vision modes) and `content/game/shaders` → **Crisper**.
3. `Particles/LeafRenderer.*`, `Terrain/LeafField.*`, `Terrain/LeafRustle.*` → **Engine**. Re-check: the `crow` hits are tree-**crown** identifiers, not the bird; nothing to strip.
4. `Weapons/` and `Combat/` → **Engine**, generic wholesale (**GG**).
5. ImGui stays engine-level (in-game profiling). `Ui/` ImGui sources stay on the host exes; `DarkEditorCore` links `imgui_editor` only. One archive, one context per exe. `/WHOLEARCHIVE` stays banned.

**Remaining open questions:** none from this list. P0-A may add new ones if the file-by-file audit surfaces a file that is not covered by section 2. A later, non-blocking question already noted in the course: whether a `Shipping` config of the game exe drops `imgui_editor`.
