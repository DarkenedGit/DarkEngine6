# DarkEngine6 Engine / Game Repository Split Plan

**Revised:** Dec 30, 2026, incorporating Travis's decisions (section 7). Sandbox becomes **Crisper** (3D); Sandbox2D becomes **F2142** (2D adventurer ferret game).

**Status:** Reviewed Dec 30, 2026 against `main` @ `fe623e6c`. Corrections are in section 9. Step 01 is the first code slice. Steps 05-08 still wait on the private GitHub repos.
**Verified against:** `DarkenedGit/DarkEngine6` `main` @ `fe623e6c3f5814720c14d1a852bedf09e49521bc` (drafted against `43c0bfd6`)
**Commit date:** `2026-12-29 08:51 PM PST` (PR #248: `Merge pull request #248 from DarkenedGit/cursor/prune-clamp-baseline-3a0a`)
**Target environment:** Windows, D3D12, MSVC (Visual Studio 2026), C++23, CMake, no exceptions (`/EHs-c-`), no Lua, no hot-reload.

---

## 1. Audit Inventory (Verified on `43c0bfd6`)

### 1.1 CMake Targets

**First-party STATIC libraries (10; the 10-library figure is a goal, not a hard limit):**

| # | Target | Role | Source Folders / Files | Links / Key Dependencies |
|---|--------|------|------------------------|--------------------------|
| 1 | `DarkFoundation` | Engine | `Math/`, `Collision/`, `ECS/`, foundation `Core/*.cpp` | `PRIVATE ole32 bcrypt` |
| 2 | `DarkAssets` | Engine | `Assets/` | `PUBLIC DarkFoundation windowscodecs ole32` |
| 3 | `DarkRender` | Engine | `Render/` | `PUBLIC DarkFoundation DarkAssets d3d12 dxgi dxguid d3dcompiler WinPixEventRuntime`; `PRIVATE D3D12MA`, DXC include, NVTX include |
| 4 | `DarkNet` | Engine | `Network/` | `PUBLIC DarkFoundation`; `PRIVATE ws2_32` |
| 5 | `DarkGameplay` | Engine | `Weapons/`, `Gameplay/`, `Combat/` | `PUBLIC DarkFoundation` |
| 6 | `DarkEngine` | Engine umbrella | `AI/`, `Animation/`, `Audio/`, `Media/`, `Character/`, `Debug/`, `Input/`, `Particles/`, `Physics/`, `Scene/`, `Sky/`, `Sprite/`, `Terrain/`, `Water/`, `Save/`, `Play/`, `ContentDb/`, engine `Core/*.cpp`, `Ui/{MainMenu,RmlPaths,RmlUploadPool}.cpp`, `content/shaders/*.hlsl` (IDE-only) | `PUBLIC DarkFoundation DarkRender DarkAssets DarkNet DarkGameplay xinput xaudio2 ole32`; `PRIVATE psapi mfplat mfreadwrite mfuuid d3d11 box3d::box3d` |
| 7 | `DarkEditorCore` | Engine (editor, ImGui-free) | `EditorCore/` | `PRIVATE DarkFoundation` |
| 8 | `DarkEditor` | Engine (editor UI) | `EditorUi/` | `PUBLIC DarkEditorCore imgui_editor`; `PRIVATE comdlg32` |
| 9 | `SandboxGame` | **Game (3D)** | `Game/`, `SandboxPlay/`, `content/game/shaders/*.hlsl` (IDE-only) | `PRIVATE DarkEngine` |
| 10 | `Sandbox2DGame` | **Game (2D)** | `Sandbox2DGame/` | `PRIVATE DarkEngine box2d`; `PUBLIC third_party/box2d/include` |

**Executables (6):**

| Target | Role | Sources | Links | Shader Policy |
|--------|------|---------|-------|---------------|
| `Sandbox` | **Game (3D)** | `Sandbox/` + `DE_UI_SOURCES` (`Ui/*.cpp`) | `DarkEngine SandboxGame imgui_editor RmlUi::Core RmlUi::Debugger` | `BAKED_RELEASE` |
| `SandboxEditor` | **Editor (3D)** | `Editor/` + `DE_UI_SOURCES` | `DarkEditor DarkEngine SandboxGame imgui_editor RmlUi::Core RmlUi::Debugger comdlg32` | `RUNTIME` |
| `Sandbox2D` | **Game (2D)** | `Sandbox2D/` | `DarkEngine Sandbox2DGame` | `BAKED_RELEASE` |
| `Sandbox2DEditor` | **Editor (2D)** | `Sandbox2DEditor/` + `Ui/{ImGuiHost,ImGuiTheme,ImGuiWidgets}.cpp` | `DarkEngine Sandbox2DGame DarkEditor comdlg32` | `RUNTIME` |
| `VisualDebugger` | Engine tool | `VisualDebugger/` + `DE_UI_SOURCES` | `DarkEngine imgui_editor RmlUi::Core RmlUi::Debugger` | `BAKED_RELEASE` |
| `UnitTests` | Tests (mixed) | `UnitTests/**` + `../Sandbox2DGame/Sandbox2DCamera.cpp` | `DarkEditorCore DarkEngine SandboxGame GTest::gtest_main` | `RUNTIME` |

**Third-party dependencies (all currently owned by DarkEngine6):**
- **In-tree (`third_party/`):** `box3d` (11 MB, `PRIVATE` to `DarkEngine`), `box2d` (4.1 MB, currently `PRIVATE` to `Sandbox2DGame` only), `nlohmann` (944 KB, header-only), `nvtx` (388 KB, header-only), `cgltf` (200 KB, header-only).
- **FetchContent (pinned by peeled commit SHA in `CMakeLists.txt`):** Dear ImGui `v1.91.8-docking` (`imgui_editor`), FreeType `VER-2-13-3` (`freetype`), RmlUi `6.3` (`RmlUi::Core`, `RmlUi::Debugger`), GoogleTest (in `UnitTests/CMakeLists.txt`).
- **NuGet (fetched by `cmake/NuGetPackage.cmake`):** DirectX Agility SDK, DXC `1.9.2609.5`, D3D12MA, WinPixEventRuntime.

---

### 1.2 Engine-to-Game Coupling Map

The engine is already well-layered, with **only 1 hard `#include`** from engine code into game/editor code, plus a small set of CMake, helper, test, and script couplings:

1. **Hard C++ `#include` from Engine into `Editor/` (1):**
   - `EditorUi/EditorAssetBrowser.cpp:5` -> `#include "Editor/EditorTypeIcon.h"` (breaks `DarkEditor` standalone build when `Editor/` moves out).
2. **Engine C++ helpers with hardcoded game names/paths (6 files):**
   - `Scene/EntityInput.h/.cpp:447,479`: `applySandboxInputFile(ActionMap&)` and `applySandbox2dInputFile(ActionMap&)` hardcode `sandbox.input.json` and `sandbox2d.input.json`.
   - `Scene/ControlGuide.h/.cpp:334,345`: `buildSandboxControlGuide` and `loadSandboxControlGuide` hardcode `sandbox.input.json`.
   - `Ui/ImGuiGameChrome.cpp:326`: calls `Dark::loadSandboxControlGuide(next)`.
   - `Core/Paths.cpp:47`: `userDataDirectory()` hardcodes `%LOCALAPPDATA%/DarkEngine6` (games should set their own app folder name so `Crisper` and `F2142` do not share `Saves/` and `settings.json`).
   - `Core/UiPalette.h` & `Play/DialogueHud.h`: `UiAccent::Sandbox` / `UiAccent::Sandbox2D` enum names (cosmetic; keep aliases or generalize).
   - `Ui/RmlUiMenus.cpp:685` & `VisualDebugger/DebuggerApp.cpp:224`: hardcoded `"Sandbox"` / `"Sandbox2D"` display strings.
3. **CMake subproject-unfriendly constructs (critical for `add_subdirectory(darkengine6)`):**
   - `CMAKE_SOURCE_DIR` is used in `CMakeLists.txt`, `cmake/CompilerOptions.cmake` (`/FI${CMAKE_SOURCE_DIR}/Core/JsonThrowConfig.h`), `cmake/HostExe.cmake`, `cmake/ShaderBake.cmake`, and `cmake/DarkEngineTargets.cmake`. When DE6 is added as a submodule at `darkengine6/` via `add_subdirectory()`, `CMAKE_SOURCE_DIR` points to the *game* repo, not DE6. All must switch to `DE_SOURCE_DIR` (`${CMAKE_CURRENT_SOURCE_DIR}` captured in DE6's root `CMakeLists.txt`).
   - `cmake/DarkEngineTargets.cmake:145,241`: hardcodes `DE_GAME_SHADER_ROOT` to `content/game/shaders` and calls `de_add_shader_root("${DE_GAME_SHADER_ROOT}")`.
   - `cmake/ShaderBake.cmake:68`: `de_add_shader_root()` rejects any directory not under `${CMAKE_SOURCE_DIR}/content/`.
   - `Ui/*.cpp` (`DE_UI_SOURCES`) are injected as raw `.cpp` files into `Sandbox`, `SandboxEditor`, `Sandbox2DEditor`, and `VisualDebugger` instead of being a static library. Note: `scripts/check-layering.ps1` explicitly forbids `DarkEditor` and `DarkEditorCore` from compiling `Ui/*.cpp`, so a dedicated `DarkUi` static library is the clean, compliant fix.
   - `Sandbox` and `SandboxEditor` do not set `VS_DEBUGGER_WORKING_DIRECTORY` (unlike `Sandbox2D`, `Sandbox2DEditor`, and `UnitTests`).
4. **UnitTests & Linux harness coupling (16 files + 42+ content-reading tests):**
   - `UnitTests/CMakeLists.txt`: links `SandboxGame` and directly compiles `../Sandbox2DGame/Sandbox2DCamera.cpp`.
   - `UnitTests/Game/*.cpp` (10 files): Camouflage, Echo, VisionModes, GameShaders -> move to `Crisper/tests/`.
   - `UnitTests/Sandbox/SandboxPlayFillTests.cpp` (1 file) -> move to `Crisper/tests/`.
   - `UnitTests/Sandbox2D/ForwardScrollTests.cpp` (1 file) -> move to `F2142/tests/` (also listed in `scripts/linux-tests/run.sh:89,114`).
   - `UnitTests/Editor/EditorNetReplicaTests.cpp` & `LocalLightAuthoringTests.cpp` (2 files): include `Editor/EditorObject.h` and `Editor/LocalLightAuthoring.h` (already classified `EC` in `scripts/layering/classification.csv`).
   - `UnitTests/Render/BonePaletteLimitTests.cpp` (1 file): includes `Game/GameShaders.h` to scan `content/game/shaders/` alongside `content/shaders/`.
   - **42+ engine `UnitTests`** read files under `content/` (e.g., `ShaderCompileTests`, `ThrowableCatalogTests`, `AnimatedAnimalGraphTests`, `HumanoidGltfTests`, `LoadingScreenConfigTests`, `AssetManagerTests`, `WolfGltfTests`, `PhysicsSurfaceTests`, `AttackPatternTests`). Engine tests must keep their fixtures in DE6 (`content/` or `UnitTests/Fixtures/`) before game content is removed.
5. **Scripts, Docs, CI & Related Plans:**
   - **16 files in `scripts/`** reference game paths: `check-layering.ps1`, `check-no-exceptions.ps1`, `check-path-string.ps1`, `code-hygiene.ps1`, `nightly-quality.ps1`, `capture-baselines.ps1`, `format-all.ps1`, `linux-tests/run.sh`, `layering/classification.csv`, `dupguard/dupguard-config.json`, `dupguard/duplicates.py`, `dupguard/duplicate-baseline.json`, `dupguard/clone-baseline.json`, `dupguard/tests/run_tests.py`, `gen_audio_wavs.py`, `gen_cube_texture.py`.
   - **CI already exists in DE6:** `.github/workflows/ci.yml` is live on `origin/main` (`windows-2025` with VS 2026 running 4 PowerShell checks + Debug `UnitTests`, plus `ubuntu-24.04` running `scripts/linux-tests/run.sh`).
   - **Other repo files:** `AGENTS.md`, `.grok/rules/no-exceptions.md`, `README.md`, `Pref/Pref.ngfx-proj` (references `E:/DarkDev/DarkEngine6/build/bin/RelWithDebInfo/Sandbox.exe`).
   - **Related plans on box:**
     - `/workspace/de6-duplicate-guard-plan/`: already partially landed in `scripts/dupguard/` and `docs/api-index/`. After split, DE6's `dupguard-config.json` covers engine targets only; each game repo runs `darkengine6/scripts/dupguard` with its own config.
     - `/workspace/de6-dialogue-editor-plan/`: PRs 01-11 stay in `DarkEngine6`; PR 12 (`crisper-integration`) moves to **`DarkenedGit/Crisper`** (`Crisper/source/`, `CrisperGame`, `Crisper`, `CrisperEditor`, `CrisperTests`) and PR 13 (`ferret-2d`) moves to **`DarkenedGit/F2142`** (`F2142/source/`, `F2142Game`, `F2142`, `F2142Editor`, `F2142Tests`). Update those dialogue briefs to the renamed targets and paths before starting them; each game's editor executable still passes its registrations to `EditorRegistry`. Keep ImGui docking off in Crisper.

---

### 1.3 Content & Git History Audit

**Working tree `content/`:** 17 MB total across 30 top-level entries. **No Git LFS** is currently configured (`.gitattributes` has no LFS rules).

| Owner | Paths | Size / Count |
|-------|-------|--------------|
| **Engine (`DarkEngine6/content/`)** | `shaders/` (74 files, 420 KB), `fonts/` (12 files, 1.8 MB), `env/` (2 files, 44 KB), `render/` (2 files, 12 KB), `loading/engine.json`, `ui/icons/` (22 icons), `ui/menus/` base engine RML/RCSS (`main_menu`, `pause`, `settings`, `credits`, `debug_levels`), `package.json` (`id: "core"`), plus minimal engine test fixtures | ~3-4 MB |
| **Crisper (current Sandbox, 3D game)** | `game/shaders/` (6 files, 44 KB), `scenes/` (3D scenes: `level.json`, `NPC.*`, `canal_test.json`, `parkour_test.json`, `power_probe.json`, `stealth_test.*`, `swimming.*`, `viewmodel.json`), `terrain/` (6.4 MB), `models/` (428 KB), `textures/` (3.9 MB), `audio/` (464 KB), `archetypes/`, `entities/`, `ai/`, `buildings/`, `combat/`, `dialogue/`, `items/`, `perf/`, `physics/`, `player/`, `quests/`, `skills/`, `weapons/`, `upgrades.json`, `sandbox.input.json`, `editor.input.json`, `loading/sandbox.json`, `loading/editor.json`, `ui/hud/stealth.rml`, `ui/menu/crisper_bg.jpg`, `ui/menus/crisper_*.rcss`, `external-content.txt` | ~13 MB (+ gitignored external packs) |
| **F2142 (current Sandbox2D, 2D ferret game)** | `scenes/level2d.json`, `scenes/forward_scroll.json`, `sprites/player.json`, `sandbox2d.input.json`, `loading/sandbox2d.json` | < 100 KB |

**Runtime content resolution (already favorable for the split):**
- `Core/ContentRoots.cpp`: `contentRootCandidates()` checks `<exeDir>/content` first, then `../../../content` and `../../content`.
- `authoringContentRoot()` intentionally skips `<exeDir>/content` and returns `../../../content`. In `D:\DarkDev\Crisper\build\bin\Debug\CrisperEditor.exe`, `../../../content` resolves directly to `D:\DarkDev\Crisper\content`.

**Git history size (`.git` = 52 MB total):**
- 3D game code (`Sandbox`, `SandboxPlay`, `Game`, `Editor`): **1,811 blobs, 85.39 MB uncompressed** (365-383 commits).
- 2D game code (`Sandbox2D`, `Sandbox2DGame`, `Sandbox2DEditor`): **67 blobs, 1.53 MB uncompressed** (4-31 commits).
- All `content/`: **702 blobs, 20.62 MB uncompressed** (engine-core `content/`: 294 blobs / 2.92 MB; game-leaning `content/`: 361 blobs / 16.43 MB).

---

## 2. Target Folder Layout (`D:\DarkDev`)

Confirmed lowercase top-level layout inside each game repository:

```text
D:\DarkDev\
├── DarkEngine6\                     # Public (MIT) — engine libraries + tools + engine tests
│   ├── AI\ ... Weapons\             # Engine subsystems (9 STATIC libs; 10 is a goal)
│   ├── EditorCore\                  # DarkEditorCore (ImGui-free)
│   ├── EditorUi\                    # DarkEditor (ImGui panels)
│   ├── Ui\                          # DarkUi (ImGuiHost, RmlUiHost, themes, chrome)
│   ├── VisualDebugger\              # Standalone engine debug exe
│   ├── UnitTests\                   # Engine unit tests + Fixtures/
│   ├── content\                     # Engine-only content (shaders, fonts, env, render, base UI)
│   ├── cmake\                       # DarkEngineTargets, MergeContent, ShaderBake, HostExe, ...
│   ├── scripts\                     # Engine checks, linux-tests, dupguard
│   ├── third_party\                 # Engine third-party (box3d, box2d, cgltf, nlohmann, nvtx)
│   ├── .github\workflows\ci.yml     # Engine CI (Windows + Linux)
│   ├── CMakeLists.txt
│   ├── BuildProjectFiles.bat
│   └── LICENSE                      # MIT
│
├── Crisper\                         # DarkenedGit/Crisper, private (Proprietary) — 3D game + editor + tests
│   ├── content\                     # Game content (including content\game\shaders\)
│   ├── darkengine6\                 # DarkEngine6 git submodule (default engine source)
│   ├── source\                      # Game + editor C++ source:
│   │   ├── Game\                    #   CrisperGame static lib
│   │   ├── CrisperPlay\             #   CrisperGame play helpers (formerly SandboxPlay)
│   │   ├── Crisper\                 #   Crisper.exe (WIN32)
│   │   └── Editor\                  #   CrisperEditor.exe (WIN32)
│   ├── tests\                       # Game tests (CrisperTests.exe: tests\Game\, tests\Crisper\)
│   ├── build\                       # Generated build output (git-ignored); merged content lands in build\bin\<Config>\content\
│   ├── third_party\                 # Game-only third-party deps (engine deps stay inside darkengine6\third_party\)
│   ├── scripts\                     # Recommended: thin wrappers calling darkengine6\scripts\* for game checks/tests
│   ├── docs\                        # Recommended: game design docs, architecture & CI notes
│   ├── .github\workflows\ci.yml     # Recommended: private Windows CI workflow
│   ├── .github\workflows\nightly.yml # Recommended: nightly Release build
│   ├── .gitattributes               # Git LFS rules for game art/audio/binary assets
│   ├── .gitignore
│   ├── AGENTS.md
│   ├── BuildProjectFiles.bat        # Generates VS 2026 solution in build\ (optional -EngineDir override)
│   ├── CMakeLists.txt
│   └── LICENSE                      # All Rights Reserved
│
├── F2142\                       # DarkenedGit/F2142, private (Proprietary) — 2D ferret game + editor + tests
│   ├── content\                     # 2D game content (scenes, sprites, input, loading)
│   ├── darkengine6\                 # DarkEngine6 git submodule
│   ├── source\                      # 2D game + editor C++ source:
│   │   ├── F2142Game\           #   F2142Game static lib (links DarkEngine + box2d::box2d)
│   │   ├── F2142\               #   F2142.exe (WIN32)
│   │   └── F2142Editor\         #   F2142Editor.exe (WIN32)
│   ├── tests\                       # 2D game tests (F2142Tests.exe: tests\F2142\)
│   ├── build\                       # Generated build output (git-ignored); merged content lands in build\bin\<Config>\content\
│   ├── third_party\                 # Game-only third-party deps
│   ├── scripts\                     # Thin check/test wrappers
│   ├── docs\                        # Game design & CI notes
│   ├── .github\workflows\ci.yml     # Private Windows CI (+ optional Linux portable test job)
│   ├── .github\workflows\nightly.yml # Nightly Release build
│   ├── .gitattributes               # Git LFS
│   ├── .gitignore
│   ├── AGENTS.md
│   ├── BuildProjectFiles.bat
│   ├── CMakeLists.txt
│   └── LICENSE                      # All Rights Reserved
│
└── DarkGameTemplate\                # Starter template matching the exact same lowercase layout (for future games)
    ├── content\, darkengine6\, source\, tests\, third_party\, scripts\, docs\
    └── .github\workflows\ci.yml, .github\workflows\nightly.yml, .gitattributes, .gitignore, AGENTS.md, BuildProjectFiles.bat, CMakeLists.txt, LICENSE
```

**Recommended `...` folders and conventions:**
- **Include:** `scripts/` (thin wrappers delegating to `darkengine6/scripts/*`), `docs/` (game-specific design/CI docs), `.github/workflows/` (`ci.yml` for Debug, `nightly.yml` for Release).
- **Keep game shaders under `content/game/shaders/`** (do **not** add a separate top-level `shaders/` folder): `ShaderBake.cmake` and `Render/ShaderCompile` already resolve shader roots relative to `content/`, so keeping game shaders under `content/game/shaders/` means they merge into `build/bin/<Config>/content/game/shaders/` and bake into `build/bin/<Config>/shaders/` with zero extra plumbing.
- **Linux box note on `build/`:** On the Grok Bot Linux box, any box update/replacement wipes directories named `build`. Because `build/` is strictly git-ignored generated output, keeping the name `build/` is completely fine—just never store durable notes or hand-edited files inside `build/`.

---

## 3. Design Decisions & Recommendations

### 3.1 Submodule Layout & Optional `DE6_SOURCE_DIR` Override
- **Primary layout (confirmed):** Each game repo includes `DarkEngine6` as a git submodule at `darkengine6/`. That is the default path for CMake, Visual Studio, CI, and fresh clones.
- **Optional dev convenience:** Expose a CMake cache variable `set(DE6_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/darkengine6" CACHE PATH "Path to DarkEngine6 source tree")`. By default it uses the submodule. Only if Travis explicitly wants to test an uncommitted engine change against a game without committing to `darkengine6/`, he can pass `-DDE6_SOURCE_DIR="E:/DarkDev/DarkEngine6"` (e.g. via `BuildProjectFiles.bat -EngineDir ..\DarkEngine6`).

### 3.2 How DarkEngine6 Is Consumed as a Library
- **Recommendation:** `add_subdirectory("${DE6_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/darkengine6" EXCLUDE_FROM_ALL)` with **STATIC libraries** (not DLLs, not `find_package`).
- **Why STATIC + `add_subdirectory`:**
  - Zero `__declspec(dllexport)` / ABI boundary churn across 30+ C++23 engine folders.
  - `/EHs-c-`, `/D_HAS_EXCEPTIONS=0`, `/MD`/`/MDd`, and `cxx_std_23` propagate cleanly from DE6's targets and `de_set_compiler_options()` to game targets.
  - Stepping into engine code from a game's VS 2026 solution works natively with full PDBs and zero install step.
  - `DarkUi` (approved static lib for `Ui/*.cpp`) replaces raw `DE_UI_SOURCES` injection so games simply link `DarkEngine`, `DarkUi`, and (for editors) `DarkEditor`.
  - `box2d` stays in `darkengine6/third_party/box2d` gated by `option(DE_ENABLE_BOX2D ... ON)` and exposed as `box2d::box2d` so `F2142` and future 2D games share one pinned version without duplicating it into `third_party/`. Game-only dependencies go in the game repo's own `third_party/`.

### 3.3 Repo Grouping, Target Names, User Data & Standalone DE6
- **Repos (decided):** One private repo per game holding the game library, game exe, game editor exe, and game tests:
  - **`DarkenedGit/Crisper`** at `D:\DarkDev\Crisper`: the current 3D `Sandbox`, `SandboxGame`, and `SandboxEditor`.
  - **`DarkenedGit/F2142`** at `D:\DarkDev\F2142`: the current 2D `Sandbox2D`, `Sandbox2DGame`, and `Sandbox2DEditor`, becoming the adventurer ferret game.
- **Rename CMake targets and source folders at extraction (recommended).** The new repos need new `CMakeLists.txt` files anyway, and `git filter-repo` can rename folders while preserving history. Doing it then means the first CI run, scripts, and docs use final names, and avoids a second round of edits. Leave existing target and folder names unchanged in DE6 during steps 01-04.

| Current target | Target in new repo | Source folder in new repo | User data |
|---|---|---|---|
| `SandboxGame` | `CrisperGame` | `Crisper/source/Game/` + `Crisper/source/CrisperPlay/` | — |
| `Sandbox` | `Crisper` | `Crisper/source/Crisper/` | `%LOCALAPPDATA%\Crisper` |
| `SandboxEditor` | `CrisperEditor` | `Crisper/source/Editor/` | `%LOCALAPPDATA%\Crisper` |
| New 3D tests | `CrisperTests` | `Crisper/tests/` | Test-isolated; do not touch existing saves |
| `Sandbox2DGame` | `F2142Game` | `F2142/source/F2142Game/` | — |
| `Sandbox2D` | `F2142` | `F2142/source/F2142/` | `%LOCALAPPDATA%\F2142` |
| `Sandbox2DEditor` | `F2142Editor` | `F2142/source/F2142Editor/` | `%LOCALAPPDATA%\F2142` |
| New 2D tests | `F2142Tests` | `F2142/tests/` | Test-isolated; do not touch existing saves |

- Update `#include` paths, CMake links, project name, window titles, startup messages, and each game's scripts as part of extraction. **Defer renaming individual C++ classes/files (for example `SandboxApp.cpp`) and content/data identifiers (for example `sandbox.input.json`, `loading/sandbox.json`, and the JSON tag `sandbox`) to optional follow-up PRs in each new repo.** Those renames touch saved or authored data and are not needed for the split. Do not rename engine palette identifiers just for cosmetics.
- **User data (decided):** Add per-game selection through `Core/Paths`. At the start of `WinMain`, before reading settings or saves or starting worker threads, both Crisper executables call `setUserDataAppName(L"Crisper")` and both F2142 executables call `setUserDataAppName(L"F2142")`. Each game and its editor share that folder. `VisualDebugger`, engine `UnitTests`, and the default remain `%LOCALAPPDATA%\DarkEngine6`. Make the fallback for an unset `LOCALAPPDATA` in `Save/SavePaths.cpp` use the same app name.
- Existing saves and settings under `%LOCALAPPDATA%\DarkEngine6` are shared by the old apps and may not identify which game owns them. Leave that folder untouched and do not automatically move or delete it; Travis can copy any saves or settings he wants into the new folders (section 8).
- **Standalone DE6 (decided):** `VisualDebugger` plus engine `UnitTests` is enough. Do not add or retain a sample executable.

### 3.4 Content & Shader Merge Pipeline
- **Recommendation:** Replace single-root `de_copy_content()` with `cmake/MergeContent.cmake` + `de_merge_content(<target> GAME_CONTENT <dir> [ENGINE_CONTENT <dir>])`:
  - **Destination:** `build/bin/<Config>/content/` (shared across all exes in the same output dir via one custom target, so parallel builds never race).
  - **Source roots:** `${DE6_SOURCE_DIR}/content` (engine base) overlaid by `${CMAKE_CURRENT_SOURCE_DIR}/content` (game overlay).
  - **Precedence:** **Game overrides engine** on relative-path conflict. Conflicts emit a CMake `WARNING` unless the relative path is listed in `content/override-allowlist.txt` (e.g., `ui/menus/front.rml`), catching accidental clashes while keeping intentional overrides quiet.
  - **Copy, not symlink:** Windows symlinks require Developer Mode or Admin privileges and fail on standard CI runners. Use incremental copy-if-different driven by a generated `build/bin/<Config>/content/content.manifest.json` (records each file's source `engine`|`game`, size, and mtime) + stale-file pruning (preserving `env/brdf_lut_*.bin`).
  - **Shaders:** Relax `de_add_shader_root()` in `darkengine6/cmake/ShaderBake.cmake` to accept any absolute directory (not just under `${CMAKE_SOURCE_DIR}/content`). Game `CMakeLists.txt` calls `de_add_shader_root("${CMAKE_CURRENT_SOURCE_DIR}/content/game/shaders")`, which bakes into `build/shaders/` alongside engine shaders with existing filename/baked-name collision checks, and `de_host_exe()` copies the merged `shaders/` folder to `build/bin/<Config>/shaders/`.
  - **VS Debugger Working Directory:** Set `VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"` on every exe. `authoringContentRoot()` walks up `../../../content` from `build/bin/<Config>` and automatically saves editor changes into `<GameRepo>/content/` rather than the merged build copy.

### 3.5 Git History Extraction
- **Recommendation:** Use `git filter-repo` to extract the 3D and 2D games with full commit history into `Crisper` and `F2142` into their new private repos (rewriting paths into `source/`, `tests/`, `content/` via `--path-rename`).
- **No engine history rewrite (decided Dec 30, 2026).** Travis decided not to rewrite `DarkEngine6` history. Delete the game folders in a normal commit on `DarkEngine6` `main`. Existing SHAs, tags, and clones remain valid, and the previously committed game code and content remain visible in DE6's public history.

### 3.6 CI Per Repo & Free-Tier Budget Math
- **Existing DE6 CI:** `DarkEngine6` **already has** `.github/workflows/ci.yml` (`windows-2025` + `ubuntu-24.04`). Because `DarkEngine6` is public, its Actions minutes are free on standard GitHub-hosted runners.
- **Private game repo CI outline for Crisper and F2142 (workflow design only — no workflow files written):**
  - **`.github/workflows/ci.yml`: Debug only**, triggered by `pull_request` to `main` and `push` to `main`, plus manual `workflow_dispatch`. Never build Release on a PR or on a push to `main`.
  - **`.github/workflows/nightly.yml`: Release only**, triggered by a nightly `schedule` cron on the default branch and `workflow_dispatch`. Suggested UTC cron: Crisper `17 10 * * *` (2:17 AM PST / 3:17 AM PDT), F2142 `17 11 * * *` (3:17 AM PST / 4:17 AM PDT). GitHub cron schedules are UTC, so local time shifts with daylight saving. Use a separate concurrency group so nightly runs do not cancel PR runs; do not cancel an in-progress nightly run.
  - Both workflows use `actions/checkout` with `submodules: recursive` and `lfs: true` (the public DE6 submodule needs no extra token), on `windows-2025` (Visual Studio 2026).
  - Debug steps:
    1. Restore `actions/cache` for `build/_deps` (ImGui, FreeType, RmlUi, GoogleTest) + NuGet packages (Agility, DXC, D3D12MA, WinPix), keyed on `darkengine6` submodule SHA + `CMakeLists.txt` hash.
    2. Run engine static checks against game trees: `darkengine6/scripts/check-no-exceptions.ps1 -Path source,tests`, `check-path-string.ps1`, plus game-scoped layering check.
    3. Configure: `cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DDE_BUILD_TESTS=OFF` (skips engine `UnitTests`; game tests use their own option).
    4. Build Debug `CrisperTests Crisper CrisperEditor`, or `F2142Tests F2142 F2142Editor`. Building runs the content merge.
    5. Run `./build/bin/Debug/CrisperTests.exe` or `./build/bin/Debug/F2142Tests.exe` with `--gtest_brief=1 --gtest_color=no`.
  - Nightly steps: configure, build Release game, editor, and tests (full DXC shader bake, baked shader copy, and content merge), run Release tests, and verify the merged content manifest and baked shaders.
  - Optional `ubuntu-24.04` job (1x multiplier) for portable F2142 logic tests, manual only.
- **Private-repo monthly budget (GitHub Free = 2,000 mins/month, shared across all private repos; Windows = 2x multiplier = 1,000 real Windows mins/month):**
  - Three successful public DE6 Windows CI jobs on Dec 29, 2026 (PST) took **14.9, 18.9 and 22.6 minutes** to build and run only Debug `UnitTests`. Caching downloaded dependencies saves download time, but a hosted runner still compiles the engine. The earlier estimate of 8-12 minutes was therefore too low.
  - Measured Dec 31, 2026 on `windows-2025` with engine pin `v0.1.0` (`880cd68f`). Billed minutes below are twice the real job time, rounded to the nearest minute. Public DarkEngine6 minutes are not part of this allowance.
    - Debug, cache miss: F2142 **18m57s** (38 billed, 6 tests), Crisper **31m39s** (63 billed, 64 tests).
    - Debug on `main` after the merge: F2142 **24m27s** (49 billed), Crisper **16m47s** (34 billed). The same workflow ranged from 16m47s to 31m39s on Crisper. The monthly example below uses the slower Debug job.
    - Debug, cache hit on that same pull request: F2142 **22m13s** (44 billed), Crisper **25m46s** (52 billed). The cache restores `build/_deps` only. F2142's hit run was slower. Crisper's hit saved about 6 minutes.
    - Release nightly, manual dispatch on `main`, cache miss: F2142 **27m22s** (55 billed, 126 `.dxil`, 6 tests), Crisper **44m20s** (89 billed, 134 `.dxil`, 64 tests). Both compare jobs logged `workflow_dispatch always builds`. A no-change scheduled skip has not been observed.
    - `main` did not see the cache saved by the pull request. A pull-request cache is not available to the default branch.
    - Public DarkEngine6: Debug Windows **20m12s** (3779 passed, 17 skipped) and Linux **3m37s** (375 passed). Release nightly Windows **29m02s** (3779 passed, 17 skipped).
  - The Dec 30 planning figures were 15 real minutes for Debug (30 billed) and 20 real minutes for Release (40 billed). The measured jobs are slower. A hosted runner still compiles the engine after a dependency-cache hit.
  - Same activity shape, using the slower measured Debug job and the measured Release job: 15 Debug runs per repo and 10 Release runs per repo.
    - Debug: 15 x 44 + 15 x 63 = **1,605 billed**.
    - Release: 10 x 55 + 10 x 89 = **1,440 billed**.
    - Total **3,045 billed**, about 1,000 over the 2,000 free minutes.
  - Release every night is further over: 30 x (55 + 89) = **4,320 billed** before any Debug run.
  - Decided Dec 30, 2026: the nightly Release build runs only when the game commit or its engine pin changed since the last successful Release build. That skip stays. The old example of about 10 Release builds per repo plus 30 Debug runs at **1,700 billed** does not survive the measured Crisper Release job.
  - Optional Linux jobs run only manually and are not included. DE6's public CI does not consume the private allowance. The template repo is not scheduled unless a generated game enables its workflows.
- **Controls:** cancel in-progress PR runs, `paths-ignore` for `docs/**` and `*.md` on PR and push triggers, Debug only on PRs and pushes to `main`, and Release only in the nightly workflow or by manual dispatch. Keep optional Linux jobs manual.
- **DarkEngine6 CI:** Trim the existing `.github/workflows/ci.yml` to engine targets plus `UnitTests`. Its Debug Windows job builds every engine library (including `DarkEditorCore`, `DarkEditor`, and `DarkUi`), `VisualDebugger`, and `UnitTests`, then runs `UnitTests`; the Linux job keeps running `scripts/linux-tests/run.sh`. **DE6 should match the same schedule** for consistency: Debug on PRs and pushes to `main`, and a separate nightly `.github/workflows/nightly.yml` (cron plus `workflow_dispatch`) that builds Release engine libraries, `VisualDebugger`, and `UnitTests` and runs the Release tests. DE6 is public, so these runs do not use the private-repo allowance.

### 3.7 Versioning, Licensing, Git LFS, Library Count, and Box Workflow
- **Versioning:** Tag `DarkEngine6` releases with SemVer (`v0.1.0`, `v0.2.0`, ...). Bump `darkengine6/` manually when pulling new engine features (`git submodule update --remote darkengine6`), or add a `workflow_dispatch` / weekly submodule-bump PR workflow later.
- **Licensing:** `DarkEngine6` stays **MIT**. Private game repos get a proprietary `LICENSE` (`All Rights Reserved`).
- **Git LFS:** Enable Git LFS in each private game repo's `.gitattributes` for `*.png`, `*.jpg`, `*.wav`, `*.ogg`, `*.mp4`, `*.glb`, `*.gltf`, `*.bin`, `*.height`, `*.ttf`, `*.otf`. Keep `DarkEngine6` LFS-free so public clones stay fast and never hit LFS bandwidth limits.
- **Library count (goal, not a hard limit):** Travis set the old 10-library cap as a goal on Dec 30, 2026. After moving `SandboxGame` and `Sandbox2DGame` out, `DarkEngine6` has **8 engine libraries** (9 with `DarkUi`). Adding `DarkUi` in step 02 briefly puts the repo at 11 while the games are still inside, which is acceptable. Keep library count low by default and justify any new library in its PR description; game repos typically need `<Game>Game` plus an optional `<Game>EditorCore`.
- **Grok Bot Box Workflow:** Clone private game repos to `/workspace/Crisper` and `/workspace/F2142` (separate from `/workspace/DarkEngine6`). Ensure `$GH_TOKEN` has read/write access to the new private repos. Weekly code reviews can target `DarkEngine6` plus whichever game repo is active.
- **Game Template (`DarkGameTemplate`):** Create a minimal starter repo matching the exact lowercase layout (`content/`, `darkengine6/`, `source/`, `tests/`, `third_party/`, `scripts/`, `docs/`, `.github/workflows/ci.yml`, `.github/workflows/nightly.yml`, `.gitattributes`) for future games. Crisper and F2142 are created by extraction, not from this template.

---

## 4. Phased Rollout

Every phase builds and passes tests before moving to the next. Stacked PRs are fine within Phase 1 (remember to retarget child PRs to `main` after a parent merges, since `DarkEngine6` keeps branches after merge).

| Step | Repo | Branch / Action | Brief | Summary |
|------|------|-----------------|-------|---------|
| **01** | `DarkEngine6` | `split/01-cmake-subproject-paths` | `briefs/01-cmake-subproject-paths.md` | Replace `CMAKE_SOURCE_DIR` with `DE_SOURCE_DIR`; add `DE_BUILD_SANDBOX_APPS` & `DE_ENABLE_BOX2D` options; allow external shader roots in `ShaderBake.cmake`; expose `box2d::box2d`. |
| **02** | `DarkEngine6` | `split/02-engine-decouple-code` | `briefs/02-engine-decouple-code.md` | Move `EditorTypeIcon.h` -> `EditorUi/` and `LocalLightAuthoring.h` -> `EditorCore/`; generalize `EntityInput`, `ControlGuide`, `Core/Paths` app name; introduce approved `DarkUi` static lib for `Ui/*.cpp` (temporarily 11 first-party libraries, acceptable) & update `check-layering.ps1`. |
| **03** | `DarkEngine6` | `split/03-content-merge-pipeline` | `briefs/03-content-merge-pipeline.md` | Add `cmake/MergeContent.cmake` + `de_merge_content()` (engine base + game overlay into `build/bin/<Config>/content/`, conflict warning, `content.manifest.json`, incremental prune); standardize `VS_DEBUGGER_WORKING_DIRECTORY`. |
| **04** | `DarkEngine6` | `split/04-test-fixtures-split` | `briefs/04-test-fixtures-split.md` | Split `BonePaletteLimitTests.cpp`; ensure engine `UnitTests` use engine content / `UnitTests/Fixtures/` only; gate game tests behind `DE_BUILD_SANDBOX_APPS`. |
| **05** | `Crisper` (new private) | Repo create + `git filter-repo` + `split/05-crisper-initial-setup` | `briefs/05-extract-crisper-repo.md` | Travis creates `DarkenedGit/Crisper`; extract 3D game code into `source/`, tests into `tests/`, content into `content/`; create renamed targets `CrisperGame`, `Crisper`, `CrisperEditor`, `CrisperTests`; use `%LOCALAPPDATA%\Crisper`; add `darkengine6/` submodule and repo files. |
| **06** | `F2142` (new private) | Repo create + `git filter-repo` + `split/06-f2142-initial-setup` | `briefs/06-extract-f2142-repo.md` | Travis creates `DarkenedGit/F2142`; extract 2D game code into `source/`, tests into `tests/`, content into `content/`; create renamed targets `F2142Game`, `F2142`, `F2142Editor`, `F2142Tests`; use `%LOCALAPPDATA%\F2142`; add `darkengine6/` submodule and link `box2d::box2d`. |
| **07** | `DarkEngine6` | `split/07-de6-remove-games-and-update-tooling` | `briefs/07-de6-remove-games-and-update-tooling.md` | Delete game folders/tests/content from DE6 in a normal commit without rewriting history; update scripts, `scripts/dupguard/*`, docs, and DE6 Debug CI to engine targets plus `UnitTests`; tag `v0.1.0` and bump pins in `Crisper` and `F2142`. |
| **08** | `Crisper`, `F2142`, `DarkEngine6`, `DarkGameTemplate` | `ci/08-workflows-and-template` | `briefs/08-ci-workflows-and-template.md` | Add Debug `ci.yml` and nightly Release `nightly.yml` to `Crisper` and `F2142`; add matching nightly Release to DE6; create optional `DarkGameTemplate` for future games. |

---

## 5. Risks & Mitigations

1. **Engine `UnitTests` breaking after game content removal:** 42+ test files read from `content/`. **Mitigation:** Brief 04 explicitly runs `UnitTests.exe` against an engine-only content tree *before* any content is deleted from DE6.
2. **CMake `FetchContent` / NuGet re-downloading on every game build:** Each game's `build/` folder is separate from DE6's `build/`. **Mitigation:** Support optional `FETCHCONTENT_BASE_DIR` / shared NuGet cache locally and `actions/cache` in CI.
3. **Submodule drift during active engine + game iteration:** Forgetting to push DE6 commits before pushing a game submodule bump breaks CI. **Mitigation:** Commit and push DE6 PRs to `main` first, then bump `darkengine6/` in the game repo; use `-DDE6_SOURCE_DIR=...` only for temporary local testing.
4. **Private Actions minute exhaustion:** Measured Dec 31, 2026, 15 Debug runs per repo plus 10 Release runs per repo is about **3,045 billed minutes**, over the free 2,000 (section 3.6). **Mitigation:** The unchanged-night skip in section 8 stays. A month that builds Release 10 times in each private repo does not fit beside that Debug load. Cancel in-progress PR runs, and set a GitHub Actions spending limit in account settings.
5. **`check-layering.ps1` CMake rules:** Moving `Ui/*.cpp` into `DarkUi` must stay compliant with `check-layering.ps1` (which forbids `DarkEditor`/`DarkEditorCore` from compiling `Ui/*.cpp` and forbids `DarkEngine`/`UnitTests` from linking `imgui_editor`). Brief 02 updates `check-layering.ps1` alongside the CMake change.

---

## 6. Steps Only Travis Can / Should Do Himself

1. **Create the private GitHub repositories** `DarkenedGit/Crisper` and `DarkenedGit/F2142` (and optionally `DarkGameTemplate` for future games). Verify both are private before pushing extracted content.
2. **Configure GitHub repo settings and LFS** for `Crisper` and `F2142`: branch protection on `main`, Actions permissions and spending limit, collaborator access, and Git LFS storage/bandwidth.
3. **Extend access for `$GH_TOKEN`** so the Grok Bot box can read and write the new private repos when requested.
4. **Run the initial Windows VS 2026 builds and F5 debugger checks** on `DESKTOP-GE6JRVV` (`D:\DarkDev\Crisper` and `D:\DarkDev\F2142`) after extraction, and copy any gitignored external asset packs (`content/external-content.txt`) into `D:\DarkDev\Crisper\content`.
5. If desired, **copy existing saves or settings** from `%LOCALAPPDATA%\DarkEngine6` into `%LOCALAPPDATA%\Crisper` or `%LOCALAPPDATA%\F2142`.

---

## 7. Decisions (Dec 30, 2026)

1. **Repo names:** Sandbox (3D) becomes `DarkenedGit/Crisper` at `D:\DarkDev\Crisper`. Sandbox2D (2D ferret game) becomes `DarkenedGit/F2142` at `D:\DarkDev\F2142`. The plan renames CMake targets at extraction in the new repos.
2. **History:** No rewrite of DarkEngine6 history.
3. **DarkEngine6 CI:** Trim it to engine targets plus `UnitTests`.
4. **Standalone engine verification:** `VisualDebugger` plus `UnitTests` is enough. No sample executable.
5. **`DarkUi`:** Approved. The 10-library figure remains a goal, not a hard limit; the temporary 11 libraries while the games are still in DE6 is acceptable.
6. **User data:** Each game gets its own `%LOCALAPPDATA%` folder through `Core/Paths`: `Crisper` and `F2142`.
7. **CI:** Debug only on PRs. Release runs in a scheduled nightly build (cron plus `workflow_dispatch`), not on every push to `main`.
8. **On-disk layout:** Each game repo uses `content\\`, `darkengine6\\`, `source\\`, `tests\\`, `build\\`, and `third_party\\`. `DE6_SOURCE_DIR` is only an optional override.

---

## 8. Decisions on follow-up questions (Dec 30, 2026)

1. **Nightly CI cost:** skip the nightly Release build when neither the game commit nor the engine pin changed since the last successful Release build. Briefs 05, 06, and 08 implement this skip check. The first manual dispatches on Dec 31, 2026 always built. A second scheduled run with no new commits has not been observed.
2. **Existing user data:** Travis copies any saves or settings from `%LOCALAPPDATA%\DarkEngine6` by hand. No automatic migration.
3. **Measured budget (Dec 31, 2026):** section 3.6 replaces the 15-minute Debug and 20-minute Release assumptions. The first private Release jobs were **27m22s** (F2142, 55 billed) and **44m20s** (Crisper, 89 billed).

---

## 9. Review corrections (Dec 30, 2026, `fe623e6c`)

Checked against the tree at `D:\DarkDev\DarkEngine6`. The target split still fits: game shells and game libraries move out, engine libraries stay, and Crisper and F2142 consume the engine with `add_subdirectory`. These details in the draft would mis-build or mis-place code. Briefs 01, 02, and 04 are updated to match.

1. **On-disk root is `D:\DarkDev`.** `E:\DarkDev` is not on this machine. `Crisper` and `F2142` are `D:\DarkDev\Crisper` and `D:\DarkDev\F2142`.
2. **`DE_SOURCE_DIR` is a cache variable.** Parent projects call `de_set_compiler_options`, `de_add_shader_root`, and `de_host_exe` after `add_subdirectory`. A directory-scope `set()` is invisible there. Publish the path variables those functions read. Do not send shaders, generated headers, or exes to the engine's `CMAKE_CURRENT_BINARY_DIR` (`build/darkengine6`). They stay on the top-level `CMAKE_BINARY_DIR`.
3. **Engine version comes from the engine `project()`.** `Version.h` must be filled from `PROJECT_VERSION`, and `git rev-parse` must run in `DE_SOURCE_DIR`. `CMAKE_PROJECT_VERSION` and `CMAKE_SOURCE_DIR` would stamp the game's version and commit once the engine is a subdirectory.
4. **`box2d::box2d` already exists.** Gate the current `add_subdirectory(third_party/box2d)`. Do not declare the alias again. Force `/MD` on the target. In-tree Sandbox apps require `DE_ENABLE_BOX2D`.
5. **`DE_BUILD_TESTS=ON` still requires `DE_BUILD_SANDBOX_APPS=ON` until Brief 04.** `UnitTests` links `SandboxGame`. The subproject smoke test turns both options off.
6. **`DarkUi` is today's `DE_UI_SOURCES` only.** `MainMenu`, `RmlPaths`, and `RmlUploadPool` stay in `DarkEngine`.
7. **`EditorTypeIcon.h` includes `imgui.h`.** It moves to `EditorUi/`. `LocalLightAuthoring.h` is the header that moves to `EditorCore/`. `EditorObject.h` stays with the 3D editor and its test moves to Crisper.
8. **This split does not pull Crisper systems out of the engine.** `scripts/layering/classification.csv` tags crow, wolf, facility, power, and several `Play/` / `ContentDb/` / `Scene/` seams as Crisper or mixed. They stay in `DarkEngine6` and keep reading game content through the content merge. Step 07 deletes `Sandbox/`, `SandboxPlay/`, `Game/`, `Editor/`, `Sandbox2D/`, `Sandbox2DGame/`, `Sandbox2DEditor/`, and game content. It does not delete those engine systems.
9. **Steps 05-08 are not started here.** Creating `DarkenedGit/Crisper` and `DarkenedGit/F2142`, `git filter-repo`, and the private CI workflows stay with section 6.
