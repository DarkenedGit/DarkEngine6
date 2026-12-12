# 01 — Aim math primitives and the clock type

| | |
|---|---|
| Branch | `aim/core-math` |
| Base | main |
| Phase | P0 Foundations |
| Size | S (about 300 lines + tests) |
| Needs merged first | nothing |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Add the pure, header-only building blocks every later PR uses: exact critically damped spring, frame-rate-independent decay, deterministic gradient noise, FOV sensitivity ratios, and the `AimClocks` value type with the k-clamp and the two fast-tier caps. Nothing is wired into play yet, so there is no behavior change.

## Current code (verified)

- No spring, noise or clock type exists. `Play/AimStance.h` (102 lines) is the only aim code. `Math/MathHelper.h` has `Lerp`, `Clamp`, `WrapPi`, `DegToRad`, `RandF` (uses `rand()`).
- `Play/SimTicks.h` / `SimTicks.cpp`: `planSimTicks(wallDt, scale)` returns `{ticks, tickDt, total, clamped}`; `kSimFrameMaxSeconds 0.25`, `kSimTickMaxSeconds 1/30`, `kSimTicksMax 8`.
- Linux harness compiles with `-std=c++20 -Wall -Wextra -Werror -fno-exceptions` (scripts/linux-tests/run.sh). Keep both new headers C++20-clean: no `std::expected`, no `std::print`.

## Changes

### Add

- `Play/AimMath.h` — header-only. `expDecayFactor(dt, halfLife)`, `struct Spring1 { float x = 0, v = 0; }`, `criticalSpringStep(Spring1&, goal, halfLife, dt)`, `struct AimAngles { float yaw = 0, pitch = 0; }`, `gradientNoise1D(t, seed)`, `fbmNoise1D(t, seed, octaves)`, `smoothstep01(x)`, `fovRatio(adsFovRad, hipFovRad)`, `tanFovRatio(adsFovRad, hipFovRad)`.
- `Play/AimClocks.h` — header-only. `AimClock` enum, `AimClocks`, `FastPlayerCaps`, `clampPlayerK`, `cappedFireCooldown`, `cappedSensitivityMultiplier`, `makeAimClocks`, `FrameClocks` (the per-frame record `scaleDt` will fill in PR 02).
- `UnitTests/Play/AimMathTests.cpp`, `UnitTests/Play/AimClocksTests.cpp`.

### Change

- `scripts/linux-tests/run.sh` — add the two test files to `TESTS` (the harness fails a run when a listed file is missing, so add them in this PR, not before).

## API, behavior and data

**Spring (Holden, exact).** With `y = 2·ln2 / halfLife`, `j0 = x − goal`, `j1 = v + j0·y`, `e = exp(−y·dt)`: `x' = e·(j0 + j1·dt) + goal`, `v' = e·(v − j1·y·dt)`. `halfLife <= 1e-4` snaps `x = goal, v = 0`. `dt <= 0` or non-finite is a no-op. Unconditionally stable, so a 0.25 s hitch equals fifteen 1/60 s steps.

**Noise.** `gradientNoise1D(t, seed)` returns a value in [−1, 1], deterministic in (t, seed), continuous in t, from an integer hash of the lattice points (no `rand()`, no static state). `fbmNoise1D` sums octaves with weight `2^-i` and frequency `2^i`, normalised so the result stays in [−1, 1].

**Clocks.**
```cpp
enum class AimClock : uint8_t { Wall, World, Player };
struct AimClocks { float wall = 0, world = 0, player = 0, k = 1; float dt(AimClock c) const; float playerOverReal() const; };
struct FastPlayerCaps { float maxShotsPerRealSecond = 0; float maxSensitivityMultiplier = 0; }; // <= 0 means no cap
float clampPlayerK(float kTier, float s, float maxRatioTier); // k >= 1; s >= 1 -> 1; k*s <= rMax; non-finite -> 1
AimClocks makeAimClocks(float wallTick, float worldTick, float s, float kTier, float maxRatioTier);
float cappedFireCooldown(float cooldownPlayer, float playerOverReal, const FastPlayerCaps&);
float cappedSensitivityMultiplier(float playerOverReal, const FastPlayerCaps&);
```
`playerOverReal() = player / wall` (1 when wall is 0). The caps apply only when `playerOverReal > 1`.


### Rules

- All functions are `inline`/`constexpr` where possible, `noexcept`, with no allocation and no globals.
- Every public function treats NaN/inf/negative input as the identity value (k = 1, dt = 0, factor = 1). Do not assert.
- Comments state the constraint (e.g. "s >= 1 keeps k at 1"), not history.

## Tests

| Test | Asserts |
|---|---|
| `AimMath.CriticalSpringMatchesAcrossFrameRates` | Unit step to goal 1 with halfLife 0.1; sample x at t = 1 s using 30, 60, 144 Hz and one 0.25 s hitch followed by fixed steps. All agree within 1e-4. |
| `AimMath.CriticalSpringErrorAtHalfLifeIsAnalytic` | x(h) − goal equals the initial error × 0.25·(1 + 2·ln2) ≈ 0.5966 within 1e-3 (critical damping, v0 = 0). |
| `AimMath.CriticalSpringNeverOvershoots` | From x = 0, v = 0, goal 1: x stays in [0, 1] at every step for halfLife 0.05..1 and dt 1/240..0.25. |
| `AimMath.CriticalSpringCarriesVelocity` | Non-zero v0 is honored: with goal = x0 and v0 > 0 the state moves forward then returns; \|x − goal\| < 1e-3 after 10 half-lives. |
| `AimMath.ExpDecayIsFrameRateIndependent` | 60 steps of 1/60 s give the same remaining fraction as one 1 s step within 1e-5. |
| `AimMath.DegenerateInputsAreIdentity` | NaN dt, negative dt, zero or negative halfLife leave state unchanged (or snap to goal for halfLife ≈ 0). |
| `AimMath.NoiseIsDeterministicAndBounded` | 10 000 samples in [−1, 1]; same (t, seed) gives bit-identical output; two seeds differ somewhere. |
| `AimMath.NoiseIsContinuous` | \|n(t + 1e-3) − n(t)\| < 0.02 over 10 000 random t. |
| `AimMath.FbmStaysBounded` | `fbmNoise1D` with 1..4 octaves stays in [−1, 1]. |
| `AimMath.TanRatioSixtyToFortyTwo` | `tanFovRatio(42°, 60°)` ≈ 0.6649 within 1e-3; `fovRatio` = 0.70. |
| `AimClocks.PlayerClockIsKTimesWorld` | makeAimClocks(wall 0.016, world 0.004, s 0.25, kTier 2, rMax 1) gives k 2, player 0.008, playerOverReal 0.5. |
| `AimClocks.KIsCappedByTierRatio` | s 0.25: kTier 10 with rMax 1 gives k 4 (real-time aim); with rMax 1.5 gives k 6 and k·s = 1.5. |
| `AimClocks.KIsOneOutsideBulletTime` | s = 1 and s = 8 both give k = 1 regardless of kTier. |
| `AimClocks.CapUsesTheRampedScale` | s = 0.5 (mid-ramp), rMax 1: kMax = 2, so kTier 4 clamps to 2. |
| `AimClocks.SensitivityCapOnlyAboveOne` | playerOverReal 0.5 with cap 1.2 returns 0.5; 2.0 returns 1.2; cap 0 returns 2.0. |
| `AimClocks.FireCapOnlyAboveOne` | cap 8 shots per real second: playerOverReal 0.5 returns the input cooldown; 1.5 returns at least (1/8)·1.5 player seconds. |
| `AimClocks.NonFiniteInputsFallBack` | NaN s, negative kTier, zero rMax all return k = 1 and finite clocks. |

## Windows / MSVC manual checks

- None. The PR adds headers and tests only. Confirm `UnitTests.exe --gtest_filter=AimMath.*:AimClocks.*` passes on MSVC (float semantics differ from g++ at -O1 only in the last ulp; the tolerances above allow for it).

## Out of scope

- Wiring into `PlaySession` (PR 02). JSON (PR 03). No new CMake target: sources are globbed.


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
