# Brief 05 — Extract Private `Crisper` Repository (3D Game + Editor)

- **Repo:** New private `DarkenedGit/Crisper` (local folder `E:/DarkDev/Crisper`) (created by Travis first)
- **Branch:** `main` (initial extraction + setup PR `split/05-crisper-initial-setup`)
- **Prerequisite:** Briefs 01-04 merged to `DarkEngine6` `main`.
- **Goal:** Extract 3D game code, editor, tests, and game content with git history into `Crisper/` using the confirmed lowercase layout (`content/`, `darkengine6/`, `source/`, `tests/`, `build/`, `third_party/`, `scripts/`, `docs/`).

## Travis-Only Prerequisites
1. Create empty private repo `DarkenedGit/Crisper` on GitHub (no README/license initialized so history push is clean).
2. Ensure `git-filter-repo` and `git-lfs` are installed on the machine performing the extraction.

## Extraction & Layout Steps
1. **Extract history with `git filter-repo`** (on a fresh mirror clone of `DarkEngine6`, never on `E:\DarkDev\DarkEngine6`):
   - Keep paths: `Game/`, `SandboxPlay/`, `Sandbox/`, `Editor/`, `UnitTests/Game/`, `UnitTests/Sandbox/`, `Pref/`, and 3D game `content/` paths (`content/game/`, `content/scenes/` excluding `level2d.json`/`forward_scroll.json`, `content/terrain/`, `content/models/`, `content/textures/`, `content/audio/`, `content/archetypes/`, `content/entities/`, `content/ai/`, `content/buildings/`, `content/combat/`, `content/dialogue/`, `content/items/`, `content/perf/`, `content/physics/`, `content/player/`, `content/quests/`, `content/skills/`, `content/weapons/`, `content/upgrades.json`, `content/sandbox.input.json`, `content/editor.input.json`, `content/loading/sandbox.json`, `content/loading/editor.json`, `content/ui/hud/`, `content/ui/menu/`, `content/ui/menus/crisper_*.rcss`, `content/external-content.txt`).
   - Rename into Travis's confirmed lowercase layout, using the new folder names during extraction so history is preserved:
     - `--path-rename Game/:source/Game/`
     - `--path-rename SandboxPlay/:source/CrisperPlay/`
     - `--path-rename Sandbox/:source/Crisper/`
     - `--path-rename Editor/:source/Editor/`
     - `--path-rename UnitTests/Game/:tests/Game/`
     - `--path-rename UnitTests/Sandbox/:tests/Crisper/`
   - Update every quoted `#include` beginning with `SandboxPlay/` or `Sandbox/` in the moved code and tests to `CrisperPlay/` or `Crisper/`. Keep extracted `Pref/` at the game repo root and update `Pref/Pref.ngfx-proj` to `E:/DarkDev/Crisper/build/bin/RelWithDebInfo/Crisper.exe`.
2. **Add `darkengine6/` submodule:**
   - `git submodule add https://github.com/DarkenedGit/DarkEngine6.git darkengine6`
3. **Add top-level files & folders:**
   - `CMakeLists.txt`:
     - `cmake_minimum_required(VERSION 3.22)`, `project(Crisper LANGUAGES C CXX)`, C++23, `/EHs-c-`, `/D_HAS_EXCEPTIONS=0`, `/MD`/`/MDd`.
     - Optional override: `set(DE6_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/darkengine6" CACHE PATH "DarkEngine6 source dir")`.
     - `set(DE_BUILD_SANDBOX_APPS OFF CACHE BOOL "" FORCE)`, `set(DE_BUILD_TESTS OFF CACHE BOOL "" FORCE)`, `set(DE_ENABLE_BOX2D OFF CACHE BOOL "" FORCE)`.
     - `add_subdirectory("${DE6_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/darkengine6" EXCLUDE_FROM_ALL)`.
     - Call `de_add_shader_root("${CMAKE_CURRENT_SOURCE_DIR}/content/game/shaders")`.
     - Create the renamed CMake targets directly at extraction:
       - `CrisperGame` (STATIC, formerly `SandboxGame`; `source/Game/**` + `source/CrisperPlay/**`, include dir `source/`, links `DarkEngine`)
       - `Crisper` (WIN32, formerly `Sandbox`; `source/Crisper/**`, links `DarkEngine DarkUi CrisperGame`)
       - `CrisperEditor` (WIN32, formerly `SandboxEditor`; `source/Editor/**`, links `DarkEditor DarkUi DarkEngine CrisperGame comdlg32`)
       - `CrisperTests` (GTest; `tests/**`, links `DarkEditorCore DarkEngine CrisperGame GTest::gtest_main`). Call `de_add_googletest()` and `enable_testing()` in the game repo, because engine tests are disabled.
     - Call `de_merge_content(<target> GAME_CONTENT "${CMAKE_CURRENT_SOURCE_DIR}/content")` and `de_host_exe(...)` on `Crisper` (`BAKED_RELEASE`), `CrisperEditor` (`RUNTIME`), and `CrisperTests` (`RUNTIME`).
   - `BuildProjectFiles.bat`: VS 2026 generator into `build\` (matching DE6's `vswhere` script), with optional `-EngineDir <path>` flag to pass `-DDE6_SOURCE_DIR=<path>`.
   - `.gitattributes`: Git LFS rules for `*.png`, `*.jpg`, `*.wav`, `*.ogg`, `*.mp4`, `*.glb`, `*.bin`, `*.height`, `*.ttf`, `*.otf`.
   - `.gitignore`: `build/`, `Saves/`, external pack exclusions from `content/external-content.txt`, VS/profiler files.
   - `third_party/.gitkeep`, `scripts/` (thin wrappers calling `darkengine6/scripts/*`), `docs/`, `AGENTS.md`, proprietary `LICENSE` (`All Rights Reserved`).
4. **User data and display names:**
   - At the beginning of both `Crisper` and `CrisperEditor` entry points, before any settings, saves, caches, or worker threads, call `Dark::setUserDataAppName(L"Crisper")`. Both use `%LOCALAPPDATA%\Crisper`. Leave existing `%LOCALAPPDATA%\DarkEngine6` data untouched.
   - Update window titles, startup/network log messages (for example `source/Crisper/SandboxBoot.cpp`), and game-specific scripts to `Crisper`, `Crisper.exe`, and `CrisperEditor.exe`. Copy `scripts/capture-baselines.ps1` into `Crisper/scripts/` and point it at the renamed executables.
   - Keep individual C++ class and file names such as `SandboxApp`, and content paths such as `sandbox.input.json` and `loading/sandbox.json`, for an optional later cleanup. `CrisperEditor` passes game registrations to `EditorRegistry`. Keep ImGui docking off.
5. **Update `content/override-allowlist.txt`** for any intentional game overrides of engine content files.
6. **Copy gitignored external packs** (per `content/external-content.txt`) from `E:\DarkDev\DarkEngine6\content` to `E:\DarkDev\Crisper\content` locally on `DESKTOP-GE6JRVV`.

This repository is the future home of dialogue-plan PR 12 (`crisper-integration`). CI is added in Brief 08.

## Verification
- **Box (Linux):**
  - Search moved sources and tests for remaining includes beginning with `Sandbox/` or `SandboxPlay/`; expect zero.
  - Run `git submodule status` and confirm `darkengine6` is pinned to the intended DE6 commit.
- **Windows / MSVC (VS 2026, required):**
  - Fresh clone with `git clone --recurse-submodules` into `E:\DarkDev\Crisper`.
  - Run `BuildProjectFiles.bat`; in a clean build directory, build Debug `CrisperTests`, `Crisper`, `CrisperEditor` and Release `Crisper` (verifies game shader bake). Confirm no `Sandbox.exe` or `SandboxEditor.exe` is produced.
  - Verify `build/bin/Debug/content/content.manifest.json` contains both `engine` and `game` entries, with zero unexpected conflict warnings.
  - Run `./build/bin/Debug/CrisperTests.exe --gtest_brief=1 --gtest_color=no` -> 100% pass.
  - Launch `Crisper.exe` and `CrisperEditor.exe` from VS 2026 (F5); confirm scenes load, editor saves write to `E:\DarkDev\Crisper\content\` (not `build\`), and game saves/settings/caches go to `%LOCALAPPDATA%\Crisper`.
