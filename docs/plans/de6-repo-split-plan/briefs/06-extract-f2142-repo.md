# Brief 06 — Extract Private `F2142` Repository (2D Ferret Game + Editor)

- **Repo:** New private `DarkenedGit/F2142` (local folder `E:/DarkDev/F2142`) (created by Travis first)
- **Branch:** `main` (initial extraction + setup PR `split/06-f2142-initial-setup`)
- **Prerequisite:** Briefs 01-04 merged to `DarkEngine6` `main`.
- **Goal:** Extract 2D game code, editor, tests, and 2D content with git history into `F2142/` using the confirmed lowercase layout (`content/`, `darkengine6/`, `source/`, `tests/`, `build/`, `third_party/`, `scripts/`, `docs/`).

## Travis-Only Prerequisites
1. Create empty private repo `DarkenedGit/F2142` on GitHub.

## Extraction & Layout Steps
1. **Extract history with `git filter-repo`** (on a fresh mirror clone of `DarkEngine6`):
   - Keep paths: `Sandbox2DGame/`, `Sandbox2D/`, `Sandbox2DEditor/`, `UnitTests/Sandbox2D/`, `content/scenes/level2d.json`, `content/scenes/forward_scroll.json`, `content/sprites/player.json`, `content/sandbox2d.input.json`, `content/loading/sandbox2d.json`.
   - Rename into the confirmed lowercase layout:
     - `--path-rename Sandbox2DGame/:source/F2142Game/`
     - `--path-rename Sandbox2D/:source/F2142/`
     - `--path-rename Sandbox2DEditor/:source/F2142Editor/`
     - `--path-rename UnitTests/Sandbox2D/:tests/F2142/`
   - Update quoted `#include` paths beginning with `Sandbox2DGame/`, `Sandbox2D/`, and `Sandbox2DEditor/` to `F2142Game/`, `F2142/`, and `F2142Editor/` in sources and tests.
2. **Add `darkengine6/` submodule:**
   - `git submodule add https://github.com/DarkenedGit/DarkEngine6.git darkengine6`
3. **Add top-level files & folders:**
   - `CMakeLists.txt`:
     - `project(F2142 LANGUAGES C CXX)`, C++23, `/EHs-c-`, `/D_HAS_EXCEPTIONS=0`, `/MD`/`/MDd`.
     - Optional override: `set(DE6_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/darkengine6" CACHE PATH "DarkEngine6 source dir")`.
     - `set(DE_BUILD_SANDBOX_APPS OFF CACHE BOOL "" FORCE)`, `set(DE_BUILD_TESTS OFF CACHE BOOL "" FORCE)`, `set(DE_ENABLE_BOX2D ON CACHE BOOL "" FORCE)`.
     - `add_subdirectory("${DE6_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/darkengine6" EXCLUDE_FROM_ALL)`.
     - Create the renamed CMake targets directly at extraction:
       - `F2142Game` (STATIC, formerly `Sandbox2DGame`; `source/F2142Game/**`, include dir `source/`, links `DarkEngine box2d::box2d`)
       - `F2142` (WIN32, formerly `Sandbox2D`; `source/F2142/**`, links `DarkEngine F2142Game`; keep this executable free of ImGui and RmlUi as it is today)
       - `F2142Editor` (WIN32, formerly `Sandbox2DEditor`; `source/F2142Editor/**`, links `DarkEditor DarkUi DarkEngine F2142Game comdlg32`)
       - `F2142Tests` (GTest; `tests/**`, links `DarkEngine F2142Game GTest::gtest_main`). Call `de_add_googletest()` and `enable_testing()` in the game repo, because engine tests are disabled.
     - Call `de_merge_content(<target> GAME_CONTENT "${CMAKE_CURRENT_SOURCE_DIR}/content")` and `de_host_exe(...)` on `F2142` (`BAKED_RELEASE`), `F2142Editor` (`RUNTIME`), and `F2142Tests` (`RUNTIME`).
   - `BuildProjectFiles.bat`, `.gitattributes` (Git LFS), `.gitignore` (`build/`, `Saves/`), `third_party/.gitkeep`, `scripts/`, `docs/`, `AGENTS.md`, proprietary `LICENSE` (`All Rights Reserved`).
   - Optional `scripts/linux-tests/run.sh` wrapper to run portable `tests/F2142/ForwardScrollTests.cpp` on Linux.

4. **User data and display names:**
   - At the beginning of both `F2142` and `F2142Editor` entry points, before any settings, saves, caches, or worker threads, call `Dark::setUserDataAppName(L"F2142")`. Both use `%LOCALAPPDATA%\F2142`. Leave existing `%LOCALAPPDATA%\DarkEngine6` data untouched.
   - Update window titles and network log messages (for example `source/F2142/Sandbox2DApp.cpp`) to `F2142` and `F2142.exe`.
   - Keep individual C++ class and file names and content paths such as `sandbox2d.input.json` and `loading/sandbox2d.json` for an optional later cleanup. `F2142Editor` passes game registrations to `EditorRegistry`.

This repository is the future home of dialogue-plan PR 13 (`ferret-2d`). CI is added in Brief 08.

## Verification
- **Box (Linux):**
  - Search moved sources and tests for remaining includes beginning with `Sandbox2D/`, `Sandbox2DGame/`, or `Sandbox2DEditor/`; expect zero.
  - If portable Linux test wrapper is included, run `./scripts/linux-tests/run.sh --gtest_brief=1 --gtest_color=no`.
- **Windows / MSVC (VS 2026, required):**
  - Fresh clone with `git clone --recurse-submodules` into `E:\DarkDev\F2142`.
  - Run `BuildProjectFiles.bat`; build Debug `F2142Tests`, `F2142`, `F2142Editor` and Release `F2142`.
  - Verify `build/bin/Debug/content/` has merged engine + 2D game content and `content.manifest.json`.
  - Run `./build/bin/Debug/F2142Tests.exe --gtest_brief=1 --gtest_color=no` -> 100% pass.
  - Launch `F2142.exe` and `F2142Editor.exe` from VS 2026 (F5); verify `level2d.json` loads, editor saves target `E:\DarkDev\F2142\content\`, and game saves/settings/caches go to `%LOCALAPPDATA%\F2142`.
