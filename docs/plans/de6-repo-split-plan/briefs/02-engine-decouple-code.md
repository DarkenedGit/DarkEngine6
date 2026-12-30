# Brief 02 — Decouple Engine C++ from Sandbox / Editor & Add DarkUi

- **Repo:** `DarkenedGit/DarkEngine6`
- **Branch:** `split/02-engine-decouple-code` (stacked on `split/01-cmake-subproject-paths` or `main`)
- **Goal:** Remove the last hard `#include` from engine into `Editor/`, generalize hardcoded Sandbox helpers in `Scene/` and `Core/Paths`, and package `Ui/*.cpp` into the approved `DarkUi` static library.

## Files to Modify / Move
- Move `Editor/EditorTypeIcon.h` -> `EditorUi/EditorTypeIcon.h` (update `EditorUi/EditorAssetBrowser.cpp:5` and `Editor/*.cpp` includes).
- Move `Editor/LocalLightAuthoring.h` -> `EditorCore/LocalLightAuthoring.h` (already ImGui-free and classified `EC` in `scripts/layering/classification.csv`; update `Editor/EditorSpawn.cpp` and `UnitTests/Editor/LocalLightAuthoringTests.cpp`).
- `Scene/EntityInput.h`, `Scene/EntityInput.cpp`
- `Scene/ControlGuide.h`, `Scene/ControlGuide.cpp`
- `Ui/ImGuiGameChrome.h`, `Ui/ImGuiGameChrome.cpp`
- `Core/Paths.h`, `Core/Paths.cpp`
- `Save/SavePaths.cpp`, `UnitTests/Core/PathsTests.cpp`
- `CMakeLists.txt`, `cmake/DarkEngineTargets.cmake`
- `scripts/check-layering.ps1`, `scripts/layering/classification.csv`
- Callers in `Sandbox/`, `Sandbox2D/`, `Editor/`, `Sandbox2DEditor/`, `VisualDebugger/`

## Required Behavior
1. **Break engine -> Editor include:** Move `Editor/EditorTypeIcon.h` to `EditorUi/EditorTypeIcon.h`. It includes `imgui.h`, so it must not move into `EditorCore/` (`DarkEditorCore` stays ImGui-free). Move `Editor/LocalLightAuthoring.h` to `EditorCore/LocalLightAuthoring.h` (header-only, no ImGui). Do **not** move `Editor/EditorObject.h`. It is the 3D editor's live metadata and stays with that executable; `UnitTests/Editor/EditorNetReplicaTests.cpp` moves to Crisper in Brief 05 and stays behind `DE_BUILD_SANDBOX_APPS` until then. Verify zero engine headers or `.cpp` files include anything from `Editor/`, `Game/`, `Sandbox/`, `SandboxPlay/`, `Sandbox2D/`, `Sandbox2DGame/`, or `Sandbox2DEditor/`.
2. **Generalize input & control-guide loaders:**
   - Add `applyInputFile(ActionMap& actions, std::string_view virtualPath, std::string_view tag)` in `Scene/EntityInput.h/.cpp`. Keep `applySandboxInputFile` / `applySandbox2dInputFile` as thin inline wrappers or move them into `Sandbox/` and `Sandbox2D/`.
   - Add `loadControlGuide(ControlGuide& out, std::string_view playerPath, std::string_view appPath, std::string_view appTag)` in `Scene/ControlGuide.h/.cpp`. Update `Ui/ImGuiGameChrome.cpp` to take the app input path/tag instead of calling `loadSandboxControlGuide()` directly.
3. **Per-game user data directory (approved):** Add `setUserDataAppName(std::wstring_view appName)` in `Core/Paths.h/.cpp` (defaulting to `L"DarkEngine6"` when unset) so each game stores its `Saves/`, `settings.json`, and `ShaderCache/` under `%LOCALAPPDATA%\<AppName>`. Store an owned copy of the name, accept only a single safe folder name, and require the call at startup before any user-data access or worker threads start. Update the fallback in `Save/SavePaths.cpp` (used when `LOCALAPPDATA` is unset) to use the same app name. In the new repos, `Crisper` and `CrisperEditor` use `Crisper`; `F2142` and `F2142Editor` use `F2142`. Leave the in-tree apps on the default until extraction. `VisualDebugger` and engine tests keep `DarkEngine6`. Do not move or delete existing user data.
4. **`DarkUi` static library (approved):**
   - Compile the current `DE_UI_SOURCES` list once into a new `DarkUi` STATIC library (`PUBLIC DarkEngine imgui_editor RmlUi::Core RmlUi::Debugger`). That list is `Ui/ImGuiHost.cpp`, `ImGuiTheme.cpp`, `ImGuiWidgets.cpp`, `ImGuiGameChrome.cpp`, and the RmlUi host cpps. `Ui/MainMenu.cpp`, `Ui/RmlPaths.cpp`, and `Ui/RmlUploadPool.cpp` stay in `DarkEngine`. They are already removed from `DE_UI_SOURCES` so `UnitTests` can test them without ImGui or RmlUi.
   - Remove raw `target_sources(... ${DE_UI_SOURCES})` from `Sandbox`, `SandboxEditor`, `Sandbox2DEditor`, and `VisualDebugger`; have them link `DarkUi` instead.
   - Keep `DarkEngine`, `DarkEditorCore`, and `UnitTests` free of `DarkUi` and `imgui_editor`.
   - Update `scripts/check-layering.ps1` and `scripts/layering/classification.csv` to recognize `DarkUi` as the sole engine library compiling `Ui/*.cpp` (preserving the rule that `DarkEditor` and `DarkEditorCore` never compile `Ui/*.cpp`, and `DarkEngine`/`UnitTests` never link `imgui_editor`).

   - Ten first-party libraries is a goal, not a hard limit. This PR brings DE6 to 11 temporarily (9 engine + 2 game libraries); that is acceptable, and DE6 drops to 9 after step 07.

## Constraints
- Sandbox ImGui docking stays off.
- No C++ exceptions (`/EHs-c-`).

## Verification
- **Box (Linux):**
  - `rg '#include\s+"(Editor|Game|Sandbox|SandboxPlay|Sandbox2D|Sandbox2DGame|Sandbox2DEditor)/' AI Animation Assets Audio Character Collision Combat ContentDb Core Debug ECS EditorCore EditorUi Gameplay Input Math Media Network Particles Physics Play Render Save Scene Sky Sprite Terrain Ui VisualDebugger Water Weapons` returns zero hits.
  - `./scripts/linux-tests/run.sh --gtest_brief=1 --gtest_color=no` passes.
- **Windows / MSVC (VS 2026, required before merge):**
  - `./scripts/check-no-exceptions.ps1`, `./scripts/check-layering.ps1`, `./scripts/check-path-string.ps1` all pass.
  - Build Debug: `UnitTests`, `Sandbox`, `Sandbox2D`, `SandboxEditor`, `Sandbox2DEditor`, `VisualDebugger`.
  - Add a focused `UnitTests/Core/PathsTests.cpp` case checking the default `DarkEngine6` folder, switching to `Crisper` and `F2142`, and rejecting names containing path separators; restore the default afterward.
  - Run `./build/bin/Debug/UnitTests.exe --gtest_brief=1 --gtest_color=no`.
