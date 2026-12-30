# Brief 07 — Remove Games from DarkEngine6 & Update Tooling / Docs

- **Repo:** `DarkenedGit/DarkEngine6`
- **Branch:** `split/07-de6-remove-games-and-update-tooling` (off `main`)
- **Prerequisite:** Briefs 05 and 06 verified building and passing tests on Windows in their private repos.
- **Goal:** Remove all game code, game editors, game tests, and game-only content from `DarkEngine6`; update all build scripts, lints, dupguard configs, docs, and `AGENTS.md`; tag `v0.1.0` and bump `darkengine6/` submodule pins in `Crisper` and `F2142`.

## Files to Remove
- Folders: `Game/`, `SandboxPlay/`, `Sandbox/`, `Editor/`, `Sandbox2D/`, `Sandbox2DGame/`, `Sandbox2DEditor/`, `UnitTests/Game/`, `UnitTests/Sandbox/`, `UnitTests/Sandbox2D/`, `Pref/` (moved to `Crisper`).
- Game-only content under `content/` (everything moved to `Crisper/content/` and `F2142/content/`, keeping engine-owned `shaders/`, `fonts/`, `env/`, `render/`, `loading/engine.json`, `ui/icons/`, base `ui/menus/`, `package.json`, and any fixtures retained for engine `UnitTests`).

Make these deletions in a normal commit. **Do not rewrite DarkEngine6 history** (decided Dec 30, 2026).

## Files to Update
- `CMakeLists.txt`, `cmake/DarkEngineTargets.cmake`, `UnitTests/CMakeLists.txt`: remove `DE_BUILD_SANDBOX_APPS` and deleted target definitions; DE6 now builds 9 engine static libs (`DarkFoundation`, `DarkAssets`, `DarkRender`, `DarkNet`, `DarkGameplay`, `DarkEngine`, `DarkEditorCore`, `DarkEditor`, `DarkUi`) + `VisualDebugger` + `UnitTests`.
- Keep `VisualDebugger` and engine `UnitTests` as the standalone engine verification targets. Do not add a sample executable. Update hardcoded `Sandbox`/`Sandbox2D` display strings in `VisualDebugger/DebuggerApp.cpp` and `Ui/RmlUiMenus.cpp` to generic engine wording or host-supplied names.
- `.github/workflows/ci.yml`: trim to engine targets plus `UnitTests`. Keep Debug builds on PRs, pushes to `main`, and manual dispatch. Build all nine engine libraries (including `DarkEditorCore`, `DarkEditor`, and `DarkUi`), `VisualDebugger`, and `UnitTests`; run `UnitTests`. Keep the static checks and the Linux unit-test job.
- `scripts/check-layering.ps1` & `scripts/layering/classification.csv`: remove deleted game/editor roots; keep engine + `DarkUi` + `DarkEditor` + `DarkEditorCore` rules.
- `scripts/check-no-exceptions.ps1`, `scripts/check-path-string.ps1`, `scripts/code-hygiene.ps1`, `scripts/format-all.ps1`, `scripts/nightly-quality.ps1`, `scripts/capture-baselines.ps1`: update target lists to engine targets (`UnitTests`, `VisualDebugger`), transferring the game-specific parts of `capture-baselines.ps1` to `Crisper`, and accept `-Path` / `-RepoRoot` so game repos can invoke them from `darkengine6/scripts/`.
- `scripts/linux-tests/run.sh`: remove `Sandbox2DGame/Sandbox2DCamera.cpp` and `UnitTests/Sandbox2D/ForwardScrollTests.cpp`.
- `scripts/dupguard/dupguard-config.json`, `scripts/dupguard/duplicates.py`, `scripts/dupguard/duplicate-baseline.json`, `scripts/dupguard/clone-baseline.json`, `scripts/dupguard/tests/run_tests.py`: remove `SandboxGame`, `Sandbox2DGame`, `app-Sandbox*` entries and regenerate `docs/api-index/`.
- `Network/DESIGN.md` and other current docs: update examples that launch the old game executables.
- `AGENTS.md`, `.grok/rules/no-exceptions.md`, `README.md`, `.gitignore`: reflect the engine-only repo, and reword any hard "<=10 libraries" rule as a goal (keep the count low and justify new libraries; currently 9 engine libraries).

## Post-Merge Tag & Submodule Bump
1. Tag `DarkEngine6` `main` as `v0.1.0`.
2. In `Crisper` (`split/07-crisper-bump-engine`) and `F2142` (`split/07-f2142-bump-engine`), bump `darkengine6/` submodule to `v0.1.0`. Remove any references to the transitional `DE_BUILD_SANDBOX_APPS` option from both game `CMakeLists.txt` files, and verify both repos still build and pass tests.

## Verification
- **Box (Linux):**
  - `./scripts/linux-tests/run.sh --gtest_brief=1 --gtest_color=no` passes.
  - `python3 scripts/dupguard/tests/run_tests.py` passes.
- **Windows / MSVC (VS 2026, required before merge):**
  - `./scripts/check-no-exceptions.ps1`, `./scripts/check-layering.ps1`, `./scripts/check-path-string.ps1`, `./scripts/check-committed-resource.ps1` all pass.
  - Fresh `BuildProjectFiles.bat` + Debug & Release build of `UnitTests` and `VisualDebugger`.
  - `./build/bin/Debug/UnitTests.exe --gtest_brief=1 --gtest_color=no` passes 100%.
