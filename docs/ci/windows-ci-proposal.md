# CI

**Status: active.** `.github/workflows/ci.yml` runs on GitHub-hosted runners. No self-hosted runner and no secrets are required.

The earlier draft waited on a self-hosted Windows PC. That is no longer needed: this repository is public, and `windows-2025` ships Visual Studio 2026, CMake, Git, and PowerShell. GitHub-hosted Windows jobs can run on pull requests, including forks, without executing PR code on a personal machine.

## What it checks

| Job | Where | What |
| --- | --- | --- |
| `windows` | GitHub-hosted `windows-2025` | no-exceptions scan, layering check, path-string check, committed-resource check, configure, Debug build of `UnitTests`, run `UnitTests.exe` |
| `linux` | GitHub-hosted `ubuntu-24.04` | `scripts/linux-tests/run.sh` (g++ with ASan and UBSan) |

Triggers: `push` to `main`, `pull_request` to `main`, and `workflow_dispatch`.

`DE_NO_ASSERT_DIALOG=1` stops a failed `DE_ASSERT` from showing an error box that would hang an unattended run. The first configure downloads the Agility SDK, DXC and D3D12MA (SHA-256 checked, see README), so it needs network access. GPU tests create a WARP device and skip when WARP is missing or lacks enhanced barriers. Tests that need gitignored art (`models/AnimatedAnimals`, BirchTree, Dandelion, RockMoss) skip when those files are not in the checkout.

Actions are pinned to full commit SHAs, matching the FreeType, RmlUi, ImGui and GoogleTest pins.

## Path-string and committed-resource lints

`scripts/check-path-string.ps1` fails when a new `std::filesystem::path::string()` call appears outside the baseline at `scripts/path-string/path-string-baseline.txt`.

`scripts/check-committed-resource.ps1` fails when a committed GPU resource is created outside `Render/GpuAllocator` and the enhanced-barrier helper.

Both run in the Windows job.

```powershell
.\scripts\check-path-string.ps1
.\scripts\check-committed-resource.ps1
pwsh -File scripts/check-path-string.ps1   # Linux
```

Regenerate the path-string baseline with `-UpdateBaseline`.

## Open points

- `run.sh` calls plain `g++` and needs 13 or newer. `ubuntu-24.04` ships g++ 13 as the default.
- The Windows job builds `UnitTests` only. A full Debug tree is several gigabytes, and GitHub-hosted Windows runners have a 14 GB SSD. The nightly script still builds `Sandbox`, `Sandbox2D`, `SandboxEditor`, `Sandbox2DEditor`, and `VisualDebugger`.
- Nothing runs the clang-tidy or analyzer passes; they stay in the nightly script.
- Release-mode shader baking (`de_shaders`) is not exercised.
- If the repo later becomes private, Windows minutes count against the account quota.
