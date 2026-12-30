# Brief 08 — Per-Repo CI Workflows & DarkGameTemplate

- **Repos:** `DarkenedGit/Crisper`, `DarkenedGit/F2142`, `DarkenedGit/DarkEngine6`, and optional new `DarkenedGit/DarkGameTemplate`
- **Branch:** `ci/08-workflows-and-template` (in each repo)
- **Prerequisite:** Brief 07 merged and tagged `v0.1.0`. Nightly budget decided (PLAN.md section 8): skip unchanged nights.
- **Goal:** Add Debug CI and nightly Release workflows to `Crisper` and `F2142`, add a matching nightly Release workflow to `DarkEngine6`, and create an optional `DarkGameTemplate` for future games.

## Private Game Repo Debug CI (`Crisper` & `F2142`)
Add `.github/workflows/ci.yml` to each private game repo:
- **Triggers:** `pull_request` on `main`, `push` on `main`, `workflow_dispatch`. Every trigger in this workflow builds **Debug only**.
- **Paths ignore:** `docs/**`, `**/*.md`.
- **Permissions:** `contents: read`.
- **Concurrency:** `group: ci-${ github.workflow }-${ github.ref }`, `cancel-in-progress: ${ github.event_name == 'pull_request' }`.
- **Job `windows` (`runs-on: windows-2025`, `timeout-minutes: 45`):**
  1. `actions/checkout` (pinned SHA matching DE6) with `submodules: recursive`, `lfs: true`, and `persist-credentials: false` (public `DarkEngine6` requires no extra token).
  2. `actions/cache` for `build/_deps` (ImGui, FreeType, RmlUi, GoogleTest FetchContent) and NuGet package cache (Agility, DXC, D3D12MA, WinPix). Determine the pinned engine commit with an early step (`git rev-parse HEAD:darkengine6`), and key the cache on that value plus the game's CMake files.
  3. Run static checks via submodule scripts: `./darkengine6/scripts/check-no-exceptions.ps1 -Path source,tests`, `./darkengine6/scripts/check-path-string.ps1 -Path source,tests`, and the game-scoped layering check.
  4. Configure: `cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DDE_BUILD_TESTS=OFF`.
  5. Build Debug:
     - Crisper: `cmake --build build --config Debug --target CrisperTests Crisper CrisperEditor --parallel`
     - F2142: `cmake --build build --config Debug --target F2142Tests F2142 F2142Editor --parallel`
  6. Run `./build/bin/Debug/CrisperTests.exe` or `./build/bin/Debug/F2142Tests.exe` with `--gtest_brief=1 --gtest_color=no --gtest_print_time=1`. Verify `build/bin/Debug/content/content.manifest.json` exists.
- **Optional `linux` job (`runs-on: ubuntu-24.04`, 1x multiplier)** in `F2142` for portable logic tests; run only by manual dispatch to save minutes.

## Nightly Release (`Crisper` & `F2142`)
Add a separate `.github/workflows/nightly.yml` to each repo:
- **Triggers:** `schedule` with cron, plus `workflow_dispatch`. Do not trigger this workflow on push or pull request.
  - Crisper: cron `17 10 * * *` = 10:17 UTC (2:17 AM PST / 3:17 AM PDT).
  - F2142: cron `17 11 * * *` = 11:17 UTC (3:17 AM PST / 4:17 AM PDT).
  - Scheduled workflows run on the default branch. GitHub cron is UTC, so local times change with daylight saving.
- Use the same checkout and dependency cache, a separate concurrency group, and no cancellation of an in-progress nightly run.
- **Skip unchanged nights:** a first lightweight job compares `HEAD` and the `darkengine6` submodule SHA against the last successful nightly Release run (Actions API / `gh run list --workflow nightly.yml --status success`) and skips the Windows build job when both match. `workflow_dispatch` always builds. The skip job runs on `ubuntu-latest` (1x billing) so a skipped night costs about 1 minute.
- Configure with `-DDE_BUILD_TESTS=OFF` and build **Release**: `CrisperTests Crisper CrisperEditor` or `F2142Tests F2142 F2142Editor`. This runs the full DXC shader bake and content merge.
- Run the Release game tests and verify `build/bin/Release/content/content.manifest.json` and baked `.dxil` files in `build/bin/Release/shaders/`.

## Private-Repo Budget Check

- **Private-repo monthly budget (GitHub Free = 2,000 mins/month, shared across all private repos; Windows = 2x multiplier = 1,000 real Windows mins/month):**
  - Three successful public DE6 Windows CI jobs on Dec 29, 2026 (PST) took **14.9, 18.9 and 22.6 minutes** to build and run only Debug `UnitTests`. Caching downloaded dependencies saves download time, but a hosted runner still compiles the engine. The earlier estimate of 8-12 minutes was therefore too low.
  - Planning assumptions (replace with measured times after the first runs): **15 real mins per Debug run = 30 billed mins**, and **20 real mins per standalone Release nightly run = 40 billed mins**. Nightly Release runners start clean, so they pay for a full build and shader bake.
  - Nightly Release for 30 nights, two repos: 30 x 2 = **60 runs = 1,200 real mins = 2,400 billed mins**. That alone exceeds the free monthly allowance. A 31-night month is 62 runs = 2,480 billed mins. Even at an optimistic 12 real mins per Release run, 60 runs cost 1,440 billed mins.
  - Example with typical activity: assume 30 Debug runs/month across both repos (20 PR runs + 10 pushes to `main`, including submodule bumps) = 30 x 30 = **900 billed mins**.
    - Every night, two private repos: 2,400 + 900 = **3,300 billed mins** (1,300 over the free allowance).
    - Decided Dec 30, 2026: the nightly Release build runs only when the game commit or its engine pin changed since the last successful Release build (skip otherwise). Example: about 10 Release builds per repo per month (20 runs) cost 800 billed mins; total about 800 + 900 = **1,700 billed mins**, inside the 2,000 free minutes.
  - Optional Linux jobs run only manually and are not included. DE6's public CI does not consume the private allowance. The template repo is not scheduled unless a generated game enables its workflows.

## DarkEngine6 CI Update
- Verify the trimmed `DarkEngine6/.github/workflows/ci.yml` from Brief 07: Debug builds of all nine engine libraries, `VisualDebugger`, and `UnitTests`, followed by `UnitTests`; Linux runs `scripts/linux-tests/run.sh`.
- **Match the game schedule:** add `DarkEngine6/.github/workflows/nightly.yml` with cron `17 9 * * *` (9:17 UTC; 1:17 AM PST / 2:17 AM PDT) and `workflow_dispatch`. Build Release versions of all nine engine libraries, `VisualDebugger`, and `UnitTests`, and run Release `UnitTests`. Do not add a sample executable. DE6 is public, so its CI does not consume private-repo minutes.

## DarkGameTemplate (for future games)
Create an optional minimal template repo (Travis creates `DarkenedGit/DarkGameTemplate` and marks it as a GitHub Template Repository). Crisper and F2142 are already created by extraction.
- Exact confirmed lowercase layout: `content/`, `darkengine6/` (submodule @ `v0.1.0`), `source/` (minimal `GameLib` + `GameApp` + `GameEditor` stubs), `tests/` (1 smoke GTest), `third_party/.gitkeep`, `scripts/`, `docs/`, `.github/workflows/ci.yml`, `.github/workflows/nightly.yml`, `.gitattributes` (LFS), `.gitignore`, `BuildProjectFiles.bat`, `CMakeLists.txt`, `AGENTS.md`, proprietary `LICENSE`.
- The template game and editor set a per-game user-data folder through `Core/Paths`.

## Verification
- **Windows / MSVC (VS 2026):** Before pushing workflow changes, run the Debug and Release build and test commands locally in both game repos and DE6.
- Push `ci/08-workflows-and-template` PR in `Crisper` and `F2142`; verify a green Debug-only `windows-2025` CI run and a cache hit on the second run. Record actual job durations and update the budget estimate.
- Manually dispatch each `nightly.yml` workflow and verify a green Release build, shader bake, content merge, and tests. Confirm no Release job runs on a PR or a push to `main`, and that a second scheduled run with no new commits skips the build job.
- Verify `DarkEngine6` Debug and nightly Release workflows are green.
- If created, generate a test repo from `DarkGameTemplate`, run `BuildProjectFiles.bat` on VS 2026, and verify Debug build + smoke test pass.
