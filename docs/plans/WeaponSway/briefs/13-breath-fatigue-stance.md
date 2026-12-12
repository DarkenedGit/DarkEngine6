# 13 — Hold-breath meter, fatigue, and stance sway multipliers

| | |
|---|---|
| Branch | `aim/breath-fatigue-stance` |
| Base | main (after 06, 12) |
| Phase | P1 Aim feel |
| Size | M (about 450 lines + tests) |
| Needs merged first | `06 sway-and-reticle`, `12 gamepad-look` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Add the hold-breath action (`hold_breath`) with a meter that runs on **real** time (D12), arm fatigue that raises sway while scoped, and a stance multiplier table (moving, crouching, airborne). Hold breath damps sway and then costs a short exhale spike.

## Current code (verified)

- Sprint is already disabled while scoped (`Play/PlaySession.cpp:~1156`), so Shift could later mean hold breath while scoped. Do **not** bind it now (Q8). Motor states: `Grounded, Jumping, Falling, Swimming, Dodge, Crouch, WallRun, Hang` (`Character/PlayerMotor.h:9`); there is no prone.
- `UpgradeEffects.breath` already exists and means underwater breath (`Gameplay/Upgrades.h`): the new stat names use the `aim.` prefix to avoid confusion.
- `hold_breath` is defined in `Play/AimActions.h` (PR 12) but **not bound** to any key or button (Travis, Dec 10 2026, Q8). Tests and manual checks drive it through the debug override `setAimActionOverride` (PR 12) or directly through `stepBreath`.

## Changes

### Add

- `Play/AimBreath.h` — header-only: `struct BreathTuning { float seconds = 4.0f; float swayScale = 0.2f; float exhaleSeconds = 1.5f; float exhaleScale = 1.6f; float regenPerSecond = 0.25f; float minToStart = 0.25f; }`, `struct BreathState { float meter = 1; float exhale = 0; bool holding = false; }`, `float stepBreath(BreathState&, const BreathTuning&, bool wantHold, bool scoped, float wallDt)` returning the current sway multiplier. Real-time only; the caller passes the wall dt.
- `Play/AimFatigue.h` — `struct FatigueTuning { float riseSeconds = 8; float maxSwayGain = 0.6f; float recoverSeconds = 3; }`, `float stepFatigue(float& fatigue, ..., bool scopedHolding, float wallDt)`.
- `Play/AimStanceTable.h` — `enum class AimPosture { Still, Walk, Run, CrouchStill, CrouchWalk, Air, Swim }`, `struct StanceTable { float sway[7]; float spread[7]; }`, `AimPosture postureOf(const PostureInput&)` where `PostureInput` is plain data (speed, crouched, grounded, swimming) so it stays Linux-testable.
- `UnitTests/Play/AimBreathTests.cpp`, `AimFatigueTests.cpp`, `AimStanceTableTests.cpp` (Linux).

### Change

- `Play/PlaySession.h/.cpp` — `PlayRuntime::breath`, `fatigue`; in `tickPawn` after the aim tick: `wantHold = holdBreathAction() && aim.alpha() > 0.9`, where `holdBreathAction()` reads the PR 12 helper (debug override if set, else `playButtonHeld(m_host, kActionHoldBreath)`); `stanceScale = table.sway[posture] · stepBreath(...) · (1 + stepFatigue(...))`; feed into `sampleSway` (PR 06) and spread (hip and ADS) as `table.spread[posture]`.
- `Play/AimHudState.h` — fill `breath01`; `Play/CombatHud.h` draws a thin arc around the reticle only while the meter is below 1 or an exhale is active.
- `Play/AimTuning.*`, `content/weapons/aim.json` — the `holdBreath`, `fatigue` and `stance` objects shown in the JSON block below keyed by posture name. Defaults: all multipliers 1.0 (neutral) except `holdBreath` which only applies once the player presses the new action.
- `scripts/linux-tests/run.sh` — add the three test files.

## API, behavior and data

Hold-breath rules: needs `scoped`, `meter ≥ minToStart`; drains at `1/seconds` per **wall** second; at 0 forces `exhale` for `exhaleSeconds` with sway ×`exhaleScale`; regen only when not holding and not exhaling. The meter freezes when the sim is paused (the app does not call `scaleDt`) and keeps real-time rate during bullet time.

### JSON keys

```
"holdBreath": { "seconds": 4.0, "swayScale": 0.2, "exhaleSeconds": 1.5, "exhaleScale": 1.6, "regenPerSecond": 0.25, "minToStart": 0.25 },
"fatigue": { "riseSeconds": 8.0, "maxSwayGain": 0.0, "recoverSeconds": 3.0 },
"stance": { "sway": { "still": 1.0, "walk": 1.0, "run": 1.0, "crouchStill": 1.0, "crouchWalk": 1.0, "air": 1.0, "swim": 1.0 }, "spread": { "still": 1.0, "walk": 1.0, "run": 1.0, "crouchStill": 1.0, "crouchWalk": 1.0, "air": 1.0, "swim": 1.0 } }
```

### Rules

- Neutral defaults: with `sway.ampDeg` 0 and `maxSwayGain` 0 nothing changes; the first visible effect is the breath arc when the key is held.
- Breath never reads the player clock (D12).
- Hold-breath does not gate firing.

## Clock model (reference)

Three clocks. Every consumer reads exactly one.

| Clock | Value | Source |
|---|---|---|
| **Wall (real)** | the frame's real dt, clamped to 0.25 s | the dt the app hands to `PlaySession::scaleDt` |
| **World** | wall × effective scale `s`, after hit-stop's 0.05× | the value `scaleDt` returns; `tickSimulation` splits it into ticks (`planSimTicks`) |
| **Player** | `k` × world, per tick | `m_tickClocks.player`, set in `tickSimulation` |

**Scale.** `s = clamp(devSlider × bulletScale, 0.05, 8)`. The dev slider is `setSimTimeScale` and the bullet controller never writes it. `bulletScale` is 1 outside bullet time.
**k.** `k = clampPlayerK(kTier, s, rMaxTier)`: 1 whenever `s ≥ 1`; otherwise `min(kTier, rMax/s)` (and ≥ 1). So `k·s ≤ rMax` at every point of the ramp. `rMax = 1` means at most real-time aim; `rMax > 1` is a faster-than-real tier (D7).
**Caps (D14).** Only when `player/wall > 1`: shots per real second (`raiseCooldownTo` after each shot) and a look-sensitivity multiplier cap (mouse counts and pad rate).
**Frame capture.** `scaleDt` fills a `FrameClocks {wall, world, s, k, valid}`. `tickSimulation` re-plans ticks with `planSimTicks(dt, 1)`, so it cannot see wall dt; it builds `AimClocks` per tick from the captured frame (wall and world split evenly across ticks). When an app skips `scaleDt` (paused, stepping, `allowScale` false) `valid` is false and all three clocks equal the tick dt. Paused frames never call `scaleDt`, so real-time meters freeze, as intended.
**Hit-stop** counts wall seconds (changed in PR 02) and multiplies world dt by 0.05. The player clock inherits that (it is `k × world`), so the stick look still freezes during hit-stop like today. Mouse counts use the frame value `k·s` without the hit-stop factor, as today's mouse look ignores hit-stop.

| Consumer | Clock | Where | PR |
|---|---|---|---|
| Movement, motor, AI, physics, particles, projectile flight, melee cooldown and swing | World | unchanged (`tickWorld(dt)`, `tickPawn(dt)`) | — |
| Ranged weapon cooldown (`ProjectileWeapon::tickCooldownOnly`) | Player | `tickPlayerLoadout` via `WeaponLoadout::tickSplit` | 02 |
| Pad look rate | Player (× cap ratio) | `accumulatePlayLook` | 02, 20 |
| Mouse look counts | Frame `k·s` (capped) | `accumulatePlayLook`, first tick only | 02, 20 |
| ADS alpha raise/lower | Player, but not faster than `minRealRaiseSeconds` of wall time | `AimStance::update` | 08 |
| Recoil recovery spring, sway noise time, spread bloom decay, rested-first-shot timer | Player | `stepOffset`, `sampleSway`, `stepSpread` | 05, 06, 15 |
| Hold-breath meter, fatigue, brace blend, first-person blend, hit markers, HUD meters | Wall | `stepBreath`, `stepFatigue`, `stepBrace`, `stepBlend`, `stepMarker` | 13, 14, 9, 17 |
| Bullet-time ramp, meter, cooldown | Wall | `stepBulletTime` | 20 |
| Hit-stop timer, shake decay | Wall | `scaleDt` | 02, 07 |
| Scope glint, exposure | World (guards tick on world dt) | `AiSystem` | 18 |
| World audio pitch/muffle | follows effective `s` | `AudioSystem::setWorldPitchScale` | 22 |
| Shoot XP ledger window | World | `PlayRuntime::worldClock` | 04 |

## Tests

| Test | Asserts |
|---|---|
| `AimBreath.DrainsOnWallTime` | Holding for `seconds` wall seconds empties the meter; player clock is not an input. |
| `AimBreath.ExhaleOnEmpty` | Hitting 0 starts exhale with sway ×`exhaleScale` for `exhaleSeconds`. |
| `AimBreath.CannotStartBelowMin` | meter 0.1 < minToStart: hold ignored. |
| `AimBreath.RegensWhenReleased` | Regen at `regenPerSecond`, not during exhale. |
| `AimBreath.OnlyWhileScoped` | `scoped=false` forces release. |
| `AimBreath.PausedFrameKeepsMeter` | `wallDt` 0 leaves all state unchanged. |
| `AimFatigue.RisesWhileScopedAndRecovers` | Rises to 1 over `riseSeconds`; recovers over `recoverSeconds`. |
| `AimStanceTable.PostureOf` | Speed/crouch/grounded combos map to the right posture; swimming wins. |
| `AimStanceTable.NeutralDefaultsAreOne` | All shipped multipliers 1. |
| `PlaySession.BreathUsesWallClockInBulletTime (MSVC)` | `s` 0.25: after 1 wall second holding, meter drained by 0.25 (seconds=4). Drive holding with `setAimActionOverride`, not a key. |
| `PlaySession.UnboundHoldBreathNeverHolds (MSVC)` | With no override and no binding, the breath meter never drains. |

## Windows / MSVC manual checks

- Scope in, tick "Debug: hold breath" in the Sandbox debug HUD: arc shows, sway calms (after tuning), meter runs out in ≈4 s, exhale wobble, then regen. Untick: regen. No key or button is bound to hold breath.
- Sprint key still sprints when not scoped.
- Move/crouch/jump while scoped: posture changes apply smoothly (no pops; multipliers are lerped over 0.1 s in `AimStanceTable` — add `blendSeconds 0.1`).

## Out of scope

- Bullet-time meter (PR 20). Stat-driven breath length (PR 16).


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
