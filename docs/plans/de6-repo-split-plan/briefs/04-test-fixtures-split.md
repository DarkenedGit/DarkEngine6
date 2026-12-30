# Brief 04 — Split Game Unit Tests & Isolate Engine Test Fixtures

- **Repo:** `DarkenedGit/DarkEngine6`
- **Branch:** `split/04-test-fixtures-split` (stacked on `split/03-content-merge-pipeline` or `main`)
- **Goal:** Ensure `UnitTests` builds and passes with `DE_BUILD_SANDBOX_APPS=OFF` and against an engine-only `content/` tree, before any game code or game content is removed from `DarkEngine6`.

## Files to Modify / Add
- `UnitTests/CMakeLists.txt`
- `UnitTests/Render/BonePaletteLimitTests.cpp`
- `UnitTests/Editor/EditorNetReplicaTests.cpp` stays behind `DE_BUILD_SANDBOX_APPS` and moves to `Crisper/tests/` in Brief 05. `Editor/EditorObject.h` stays with the 3D editor. It is not `EditorCore`.
- Engine tests currently reading game-only `content/` paths (audit all ~42 content-reading tests, including `ThrowableCatalogTests`, `AnimatedAnimalGraphTests`, `HumanoidGltfTests`, `LoadingScreenConfigTests`, `AssetManagerTests`, `WolfGltfTests`, `PhysicsSurfaceTests`, `AttackPatternTests`)
- Optional `UnitTests/Fixtures/` for minimal synthetic fixtures needed only by engine tests

## Required Behavior
1. **Gate game tests in `UnitTests/CMakeLists.txt`:**
   - Move `UnitTests/Game/**`, `UnitTests/Sandbox/**`, `UnitTests/Sandbox2D/**`, `UnitTests/Editor/EditorNetReplicaTests.cpp`, the `SandboxGame` link, and the direct `../Sandbox2DGame/Sandbox2DCamera.cpp` source behind `if(DE_BUILD_SANDBOX_APPS)`.
   - When `DE_BUILD_SANDBOX_APPS=OFF`, `UnitTests` links only `DarkEditorCore`, `DarkEngine`, and `GTest::gtest_main`.
2. **Decouple `BonePaletteLimitTests.cpp`:**
   - Remove `#include "Game/GameShaders.h"` from `UnitTests/Render/BonePaletteLimitTests.cpp`; test `content/shaders` in DE6's `UnitTests` (game shader bone-palette check moves into `Crisper/tests/Game/GameShadersTests.cpp` in Brief 05).
3. **Engine-only content fixture audit:**
   - Any engine unit test that reads a file slated to move to `Crisper/content/` or `F2142/content/` (scenes, terrain, models, weapons, audio, loading configs, AI/physics JSON) must either:
     (a) read a tiny self-contained fixture in `UnitTests/Fixtures/` (or temp file created in the test), OR
     (b) read an engine-owned default file that stays in `DarkEngine6/content/` (e.g., `content/loading/engine.json`, `content/shaders/`, `content/fonts/`).
   - Verify `UnitTests.exe` passes 100% when pointed at an engine-only `content/` directory (no game scenes/terrain/models/audio/ui).

## Constraints
- `Crisper` receives the 3D game and editor tests, and `F2142` receives the 2D tests. DE6 standalone verification uses `VisualDebugger` and engine `UnitTests` only; do not create a sample executable.
- Do not delete any game files from `DarkEngine6` yet (that happens in Brief 07 after extraction).
- No C++ exceptions in engine code.

## Verification
- **Box (Linux):**
  - `./scripts/linux-tests/run.sh --gtest_brief=1 --gtest_color=no` passes.
- **Windows / MSVC (VS 2026, required before merge):**
  - Configure with `-DDE_BUILD_SANDBOX_APPS=OFF -DDE_BUILD_TESTS=ON`, build `UnitTests` (Debug), and run `./build/bin/Debug/UnitTests.exe --gtest_brief=1 --gtest_color=no` against an engine-only staged `content/` copy. Confirm 0 failures and 0 skipped-due-to-missing-asset regressions.
  - Also verify default configure (`DE_BUILD_SANDBOX_APPS=ON`) still builds and passes all tests.
