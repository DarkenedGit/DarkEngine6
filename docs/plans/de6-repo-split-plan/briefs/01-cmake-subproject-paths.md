# Brief 01 — CMake Subproject Readiness & External Shader Roots

- **Repo:** `DarkenedGit/DarkEngine6`
- **Branch:** `split/01-cmake-subproject-paths` (off `main`)
- **Goal:** Make `DarkEngine6` consumable via `add_subdirectory(darkengine6)` from the future private `Crisper` and `F2142` repositories without changing current top-level builds.

## Files to Modify
- `CMakeLists.txt`
- `cmake/DarkEngineTargets.cmake`
- `cmake/CompilerOptions.cmake`
- `cmake/HostExe.cmake`
- `cmake/ShaderBake.cmake`
- `UnitTests/CMakeLists.txt` and new `cmake/GoogleTest.cmake`
- `cmake/AgilitySdk.cmake`, `cmake/D3D12MA.cmake`, `cmake/WinPixEventRuntime.cmake`, `cmake/Dxc.cmake` (verify any `CMAKE_SOURCE_DIR` references)

## Required Behavior
1. **Engine root variable:** Immediately after `project()`, define `set(DE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "DarkEngine6 source tree" FORCE)`. A plain `set()` stays in the subdirectory scope. A parent `CMakeLists.txt` that calls `de_set_compiler_options()`, `de_add_shader_root()`, or `de_host_exe()` after `add_subdirectory` would not see it. Do **not** add `DE_BINARY_DIR` or move outputs onto `CMAKE_CURRENT_BINARY_DIR`. Shader bake, generated headers, and exes stay under the top-level `CMAKE_BINARY_DIR` (`build/shaders`, `build/generated`, `build/bin/<Config>`), which is already the game's build tree when the engine is a subdirectory. Replace every `CMAKE_SOURCE_DIR` in `CMakeLists.txt` and `cmake/*.cmake` with `DE_SOURCE_DIR`. At the end of the engine `CMakeLists.txt`, publish the path variables those functions read (`DE_SHADER_SOURCE_DIR`, `DE_BAKED_SHADER_*`, `DE_SHADER_MODEL`, `DE_AGILITY_*`, `DE_DXC_BIN`, `DE_DXC_INCLUDE`, `DE_WINPIX_*`) as `CACHE INTERNAL` so a parent call sees them. Leave `DE_DXC_EXE` as the existing user-overridable cache entry. Pass `PROJECT_VERSION` (the engine `project()` call) into `GenerateVersion.cmake`, not `CMAKE_PROJECT_VERSION` (the top-level game). Point the git `SOURCE_DIR` and the `.git/HEAD` configure dependency at `DE_SOURCE_DIR`.
2. **Subproject options:**
   - `option(DE_BUILD_SANDBOX_APPS "Build in-tree Sandbox/Sandbox2D executables and game libs" ${PROJECT_IS_TOP_LEVEL})`
   - `option(DE_BUILD_TESTS "Build UnitTests executable and CTest targets" ${PROJECT_IS_TOP_LEVEL})`
   - `option(DE_ENABLE_BOX2D "Build Box2D 3.x static library for 2D games" ON)`
   When `DE_BUILD_SANDBOX_APPS` is `OFF`, do not create `SandboxGame`, `Sandbox2DGame`, `Sandbox`, `SandboxEditor`, `Sandbox2D`, or `Sandbox2DEditor`, and do not register `DE_GAME_SHADER_ROOT` automatically.
3. **Expose `box2d::box2d`:** `third_party/box2d` already creates `box2d::box2d`. Do not add a second alias. When `DE_ENABLE_BOX2D` is `ON`, keep the existing `add_subdirectory(third_party/box2d EXCLUDE_FROM_ALL)`, the sample/test option forces, and the output-directory restore, and set the `box2d` target's `MSVC_RUNTIME_LIBRARY` to `/MD`/`/MDd` the same way `box3d` is forced. `Sandbox2DGame` already publishes `third_party/box2d/include`. In-tree `DE_BUILD_SANDBOX_APPS=ON` requires `DE_ENABLE_BOX2D=ON` because `Sandbox2DGame` includes `box2d.h`. Link `box2d::box2d`.
4. **External shader roots:** In `cmake/ShaderBake.cmake`, relax `de_add_shader_root(root_dir)` so `root_dir` can be any existing directory containing `shaders.manifest`. Identity and nesting checks use the absolute path, not "must live under engine `content/`". Preserve duplicate shader filename and baked `.dxil` name checks across all roots, and keep `-I "${DE_SHADER_SOURCE_DIR}"` after the root's own directory so game shaders can `#include` engine `.hlsli` files. Register `content/game/shaders` only when `DE_BUILD_SANDBOX_APPS` is `ON`.
5. **Propagate compile options cleanly:** Ensure `de_set_compiler_options(target)` works when called from a parent game `CMakeLists.txt` (using `${DE_SOURCE_DIR}/Core/JsonThrowConfig.h`, `/EHs-c-`, `/D_HAS_EXCEPTIONS=0`, C++23).

6. **GoogleTest for game tests:** Make GoogleTest available to game test executables even when `DE_BUILD_TESTS=OFF` disables engine `UnitTests`. Move the pinned GoogleTest setup and its no-exceptions flags from `UnitTests/CMakeLists.txt` into a reusable function `de_add_googletest()` in `cmake/GoogleTest.cmake`. Make repeated calls harmless. Engine `UnitTests` and each game repository call this function; game repositories enable testing for their own tests.
7. Keep existing in-tree target names during this PR. Targets are renamed to `Crisper*` and `F2142*` only in the new repos in Briefs 05 and 06.
8. **Tests still need the in-tree games until Brief 04.** `UnitTests` links `SandboxGame` and compiles game tests. `DE_BUILD_SANDBOX_APPS=OFF` with `DE_BUILD_TESTS=ON` is a configure error until Brief 04. The subproject smoke test sets both options `OFF`.

## Constraints
- No C++ exceptions (`/EHs-c-`), no Lua, no hot-reload.
- Comments explain constraints, not history.
- Keep all existing top-level targets building identically when `DE_BUILD_SANDBOX_APPS=ON`.

## Verification
- **Box (Linux):**
  - `rg "CMAKE_SOURCE_DIR" CMakeLists.txt cmake/` returns zero hits.
  - `./scripts/linux-tests/run.sh --gtest_brief=1 --gtest_color=no` passes.
- **Windows / MSVC (VS 2026, required before merge):**
  - Top-level configure & build: `BuildProjectFiles.bat`, then `cmake --build build --config Debug --target UnitTests Sandbox Sandbox2D SandboxEditor Sandbox2DEditor VisualDebugger --parallel`.
  - Run `./build/bin/Debug/UnitTests.exe --gtest_brief=1 --gtest_color=no`.
  - Subproject smoke test: configure a throwaway 5-line parent `CMakeLists.txt` that calls `add_subdirectory(<path-to-DE6> darkengine6 EXCLUDE_FROM_ALL)` and links a minimal exe against `DarkEngine`; confirm configure succeeds with `DE_BUILD_SANDBOX_APPS=OFF` and `DE_BUILD_TESTS=OFF`.
