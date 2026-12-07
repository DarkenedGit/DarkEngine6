# CI proposal (not active)

**Status: proposal only. Nothing here runs.** The repo has no CI today; the nightly script (`scripts/nightly-quality.ps1`) is a local scheduled task. This page holds a workflow to land once a self-hosted Windows runner exists on the new PC. It lives under `docs/`, not `.github/workflows/`, so GitHub Actions does not pick it up, and it needs no secrets.

## To turn it on

1. Register the PC as a self-hosted runner for this repo (Settings > Actions > Runners > New self-hosted runner, Windows x64). Give it the labels `self-hosted`, `windows`, `x64`. Run the runner service under a normal user account, not an administrator.
2. Keep fork pull requests off the runner. A self-hosted runner executes whatever a PR's workflow file says, and a fork can delete an `if:` and still schedule the job, so the Windows job does not trigger on `pull_request`. It runs only on push to `main` and `workflow_dispatch`. Fork PR checks stay on the GitHub-hosted Linux job. If the repo is public, also set Settings > Actions > General > "Fork pull request workflows" to require approval.
3. Copy the YAML below to `.github/workflows/ci.yml` in a PR and merge it. Until step 1 is done the job would queue forever, which is why it is not committed as a workflow yet.
4. Pin the two `actions/*` steps to full commit SHAs (the repo pins FreeType, RmlUi, ImGui and GoogleTest the same way); the `@v4` tags below are placeholders.

## What it checks

| Job | Where | What |
| --- | --- | --- |
| `windows` | self-hosted Windows | no-exceptions scan, layering check, configure, Debug build of `UnitTests`, run `UnitTests.exe` |
| `linux` | GitHub-hosted Ubuntu | `scripts/linux-tests/run.sh` (about 271 tests on g++ 13 with ASan and UBSan). No runner or secret needed, so it could be enabled before the Windows job. |

`DE_NO_ASSERT_DIALOG=1` stops a failed `DE_ASSERT` from showing an error box that would hang an unattended run. The first configure downloads the Agility SDK, DXC and D3D12MA (SHA-256 checked, see README), so it needs network access. GPU tests create a WARP device and skip when WARP is missing; check the first run's skip count.

## Workflow

```yaml
# Proposed .github/workflows/ci.yml. Not active: see docs/ci/windows-ci-proposal.md.
name: CI

on:
  push:
    branches: [main]
  pull_request:
    branches: [main]
  workflow_dispatch:

permissions:
  contents: read

concurrency:
  group: ci-${{ github.ref }}
  cancel-in-progress: true

jobs:
  windows:
    # Not on pull_request: a fork can change this file and drop any `if`, and GitHub
    # would then run that PR's workflow on the self-hosted machine.
    if: github.event_name == 'push' || github.event_name == 'workflow_dispatch'
    runs-on: [self-hosted, windows, x64]
    timeout-minutes: 90
    env:
      DE_NO_ASSERT_DIALOG: "1"
    steps:
      - uses: actions/checkout@v4          # pin to a commit SHA
        with:
          persist-credentials: false
      - name: No-exceptions scan
        shell: pwsh
        run: ./scripts/check-no-exceptions.ps1
      - name: Layering check
        shell: pwsh
        run: ./scripts/check-layering.ps1
      - name: Configure
        shell: pwsh
        run: cmake -S . -B build
      - name: Build UnitTests (Debug)
        shell: pwsh
        run: cmake --build build --config Debug --target UnitTests
      - name: Run UnitTests
        shell: pwsh
        working-directory: build/bin/Debug
        run: ./UnitTests.exe --gtest_brief=1 --gtest_color=no

  linux:
    runs-on: ubuntu-latest
    timeout-minutes: 30
    steps:
      - uses: actions/checkout@v4          # pin to a commit SHA
        with:
          persist-credentials: false
      - name: Install GoogleTest
        run: sudo apt-get update && sudo apt-get install -y libgtest-dev
      - name: Linux unit tests
        run: ./scripts/linux-tests/run.sh
```

## Path-string lint (not in this workflow)

`scripts/check-path-string.ps1` fails when a new `std::filesystem::path::string()` call appears outside the baseline at `scripts/path-string/path-string-baseline.txt`. It is a local check: it is not a step in the YAML above and is not invoked from `scripts/nightly-quality.ps1`.

```powershell
.\scripts\check-path-string.ps1
pwsh -File scripts/check-path-string.ps1   # Linux
```

Regenerate the baseline with `-UpdateBaseline`.

## Open points

- `run.sh` calls plain `g++` and needs 13 or newer. `ubuntu-latest` (24.04) ships g++ 13 as the default, so no install step is needed; if the image changes, the script needs a compiler override. Check that `libgtest-dev` provides `libgtest.a` and `libgtest_main.a` on the image.
- Neither job builds the other executables (`Sandbox`, `Sandbox2D`, `SandboxEditor`, `Sandbox2DEditor`, `VisualDebugger`). The nightly script does; adding them here roughly doubles the Windows job time.
- Nothing runs the clang-tidy or analyzer passes; they stay in the nightly script.
- Release-mode shader baking (`de_shaders`) is not exercised.
