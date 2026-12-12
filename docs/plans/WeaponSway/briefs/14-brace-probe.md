# 14 — Brace: lean the rifle on a surface for steadier aim

| | |
|---|---|
| Branch | `aim/brace-probe` |
| Base | main (after 13) |
| Phase | P1 Aim feel |
| Size | M (about 350 lines + tests) |
| Needs merged first | `13 breath-fatigue-stance` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Detect a nearby waist-to-chest-height surface in front of the player and apply a brace multiplier to sway and recoil, so cover play is rewarded. Raycast-based, injected for tests.

## Current code (verified)

- Raycast helpers exist: `shoulderBoomRay(user, ray, maxDistance)` over terrain plus physics (`Play/ShoulderCamera.h`) with `ShoulderRayQuery { terrain, physics, ignore }`; `PlayerCombat.cpp` has `makePlayerWeaponQuery`.
- `hiding.braceScale` (PR 10) is the existing 'hiding is a rest' multiplier.

## Changes

### Add

- `Play/AimBrace.h` — header-only: `struct BraceTuning { float probeDistance = 0.55f; float minHeight = 0.7f; float maxHeight = 1.4f; float blendSeconds = 0.20f; float swayScale = 1.0f; float recoilScale = 1.0f; }`, `struct BraceQuery { float (*surfaceHeightAhead)(void* user, Vector3f origin, Vector3f dir, float maxDist); void* user; }`, `float stepBrace(float& blend, bool surfaceInRange, bool aiming, float wallDt, const BraceTuning&)`.
- `UnitTests/Play/AimBraceTests.cpp` (Linux).

### Change

- `Play/PlaySession.cpp` — each tick while aiming, 2 rays (low and high, `shoulderBoomRay`) forward along look-yaw; `surfaceInRange` = hit within `probeDistance` and the hit height above feet inside `[minHeight, maxHeight]`; run `stepBrace` on wall time; sway and recoil multipliers = `lerp(1, scale, blend)`, composed with the stance scale from PR 13. Recoil scale is applied through the existing `req.recoilScale` path, multiplied with the other recoil factors, and clamped once by the JSON bounds from PR 05.
- `Play/AimTuning.*`, `content/weapons/aim.json` — the `brace` object shown below; defaults `swayScale 1.0, recoilScale 1.0` (neutral).
- `Play/AimHudState.h` — `bool braced`; `CombatHud.h` draws a small tick on the reticle while braced.
- `scripts/linux-tests/run.sh` — add the test.

## API, behavior and data

Rule: PR 05 changed `punchRecoil` to clamp the recoil scale to the JSON bounds `recoilClamp` (default 0.10..1.0), so a brace recoil scale down to 0.10 takes effect. This PR does not change the clamp. Compose the brace factor with the ADS factor before the clamp.

### JSON keys

```
"brace": { "probeDistance": 0.55, "minHeight": 0.7, "maxHeight": 1.4, "blendSeconds": 0.2, "swayScale": 1.0, "recoilScale": 1.0 }
```

### Rules

- Max 2 rays per tick, only while aiming; no ray when not scoped.
- Probe uses an injected query so tests need no physics.
- Do not brace while swimming, airborne or hidden (hide spot already has its own scale).

## Tests

| Test | Asserts |
|---|---|
| `AimBrace.BlendsInAndOutOnWallTime` | Reaches 1 in `blendSeconds` when in range and aiming; returns to 0 when out. |
| `AimBrace.HeightWindow` | Height 0.5 and 1.6 do not brace; 1.0 does. |
| `AimBrace.NoBraceWhenNotAiming` | aiming false → target 0. |
| `AimBrace.ScalesCompose` | Brace 0.5 × stance 0.8 = 0.4 on sway. |
| `PlaySession.BraceProbeUsesInjectedQuery (MSVC)` | A fake query returning 1.0 m triggers brace. |

## Windows / MSVC manual checks

- Walk the rifle up to a table/crate/wall at waist height while scoped: tick appears and sway calms (after tuning); at a pillar too tall/short nothing.
- Moving away releases within 0.2 s; no flicker at edges (hysteresis: use `probeDistance` to enter and `probeDistance + 0.1` to stay).

## Out of scope

- Prone/weapon rest animations. Bipods.


## Repo rules (apply to every brief)

- **Repo:** `DarkenedGit/DarkEngine6`, Windows, MSVC, D3D12. Work on a branch named in the header, based on the base shown there. Read `AGENTS.md` before you start.
- **Language:** CMake sets C++23 (`CMAKE_CXX_STANDARD 23`, required, no extensions; MSVC flags `/W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0`). The Linux test harness (`scripts/linux-tests/run.sh`) compiles at **C++20** with `-Wall -Wextra -Werror -fno-exceptions`, so any header or `.cpp` you add to that harness must stay C++20-clean: no `std::expected`, `std::print`, `std::unreachable`, `if consteval`. Return `bool` plus an out-parameter or `std::string* error`.
- **No exceptions** (no `try`/`catch`/`throw`); log with `DE_LOG_*(LogCategory::...)`; `DE_ASSERT` for invariants. Read JSON through the `Core/Json.h` helpers (`jsonFloatOr` etc.), not raw `value()`/`get<T>()`. Paths: `pathUtf8` / `pathFromText`, never `path::string()`.
- **Style:** Allman braces, 4 spaces, `.clang-format`. Includes follow types. Comments say what and why, not history.
- **Engine owns behavior.** Sandbox and Editor are wrappers: any shared behavior (including HUD drawing) goes in the engine once, never duplicated between `Sandbox/` and `Editor/`. If a change touches one app's play path, check the other.
- **Layering** (`scripts/check-layering.ps1`, `scripts/layering/classification.csv`): files in `Play/`, `Weapons/`, `Gameplay/`, `Combat/` are tagged GG; `AI/`, `Character/`, `Audio/`, `Input/` are E. E/GG files must not include `Editor*`, `Games` or CR files: `Play/Facility.*`, `Game/*`, `SandboxPlay/*`. `Play/PlaySession.*` is E+CR and may read the facility and pass plain values (a `bool hidden`, an `AimSource`) into generic code. ImGui may only be included from the allow-listed `Play/CombatHud.h` (plus the existing HUD headers) and exe code; new HUD drawing goes into `Play/CombatHud.h`, with pure state structs in `Play/AimHudState.h`.
- **No new libraries or CMake targets.** Sources are globbed; re-run the CMake configure to pick up new files.
- **Data:** tuning values live in content JSON with header defaults for every key; a per-game override replaces the whole file through `resolveContentFile`. Parsing is a pure `*Parse.cpp` (Linux-testable, no file access) separate from a `*Load.cpp` that reads the file (MSVC only). Follow `Weapons/WeaponTuning.cpp`: log and keep the default on a bad value. No hot reload.
- **Do not commit** `DESIGN-*.md` files or README edits (the last PR does that; repo convention).
- **Tests** are GoogleTest under `UnitTests/<Module>/`, discovered by a glob. A test marked **(MSVC)** needs `PlaySession`, `Facility`, audio or other Windows-only code and only runs in the Windows `UnitTests` target. An unmarked test is pure logic and must also be added to `scripts/linux-tests/run.sh` (SRC and TESTS lists; a listed file that is missing fails the harness, so list a file only once it exists).

## Git rules

- Author every commit as `Travis Johnston <travisjjohnston@comcast.net>`. Normal commits only; no force-push, no rebase, no amend after push. Run `git ls-remote origin` before pushing if you were told to push.
- **Do not push, open a pull request, comment on GitHub, or merge.** Stop with the work committed locally on the branch and the report below. Travis pushes and opens the PR himself.
- If this PR is stacked on an unmerged parent, tell Travis in the report: this repo keeps branches after merge, so GitHub does not retarget the child; he retargets it to `main` before merging, or opens a catch-up PR.

## Verification (scale it to the change)

Run only what your change touches, once, before reporting. Do not run mutation tests or the full shader/DXC suite.

1. **Linux logic tests** (if a Linux/WSL shell with g++ 13+ is available): `scripts/linux-tests/run.sh --no-sanitize`. Baseline on current main: 346 tests, 47 suites, all pass. Then once with sanitizers if time allows.
2. **Windows build:** `cmake -S . -B ./build` (new files), then `cmake --build build --config Debug` (both apps build) and `cmake --build build --config Debug --target UnitTests`.
3. **Tests:** `build\bin\Debug\UnitTests.exe --gtest_filter=<the suites this PR adds or touches>`, then the whole `UnitTests.exe` once.
4. **Scripts:** `scripts\check-layering.ps1`, `scripts\check-no-exceptions.ps1`, `scripts\check-path-string.ps1`, `scripts\check-content.ps1` (when content JSON changed), `scripts\format-all.ps1` (check mode) on touched files.
5. **Manual MSVC checks** listed in the brief, in Sandbox and Editor Play.

## Report back

Branch and commit list; files changed; test results (Linux and Windows, counts); script results; each manual check done or not done; anything you deviated from and why; open issues. Report times in Pacific time.
