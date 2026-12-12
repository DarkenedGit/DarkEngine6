# 02 — Frame clocks: real, world and player time in PlaySession

| | |
|---|---|
| Branch | `aim/frame-clocks` |
| Base | main (after 01 merges) |
| Phase | P0 Foundations |
| Size | M (about 350 lines + tests) |
| Needs merged first | `01 core-math` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Make the three clocks real in `PlaySession` while `k = 1` and the only scale source is the dev slider. Look sensitivity, ranged cooldowns and hit-stop read the right clock. The visible changes are exactly two, both only when the dev slider is not 1×: mouse look now scales with the sim scale (today only the pad does), and hit-stop lasts the same wall time at every scale.

## Current code (verified)

- `PlaySession::scaleDt(float dt)` (`Play/PlaySession.cpp:316`) calls `m_rt.predictor.tick(dt)` with wall dt, then `dt = planSimTicks(dt, m_simTimeScale).total`, advances `shake`/`shakeTime` in sim seconds (`:322-326`), and applies hit-stop: `hitStop -= dt; dt *= 0.05` (`:327-331`). Callers: `Sandbox/SandboxApp.cpp:752` and `:2233`, `Editor/EditorUi.cpp:1326`. Where an app skips scaling (`allowScale` false at `SandboxApp.cpp:746`) it passes wall dt straight to `tickSimulation`.
- `PlaySession::tickSimulation(float dt)` (`:969`) re-plans with `planSimTicks(dt, 1.0f)` and runs `tickPawn(plan.tickDt)`, `tickCamera()` (last tick), `tickWorld(plan.tickDt)`. Wall dt is not available there.
- `accumulatePlayLook(yaw, pitch, mouseX, mouseY, applyMouse, padYaw, padPitch, dt)` (`Play/PlayLook.h:20`): mouse is pixels × `kMouseSens = 0.0045` with **no time term**, so mouse look ignores the sim scale today; pad is `padAxis × kPadLook (2.1 rad/s) × dt` with the tick's world dt, so pad look already slows with the dev slider. Called from `tickPawn` at `PlaySession.cpp:1031` (`m_host.applyMouseLook` gates the mouse). Mouse deltas count on the first tick of a frame only (`Input::setRepeatSimTick`, `tickSimulation` at `:969`).
- `tickPlayerLoadout(host, runtime, dt, hooks)` (`Play/PlayerCombat.cpp:226`) calls `WeaponLoadout::tick(dt, query)` → `ProjectileWeapon::tick(dt, world)` (`Weapons/ProjectileWeapon.cpp`), which advances the cooldown and every live projectile with the same dt. `Weapon::tickCooldown/startCooldown` are protected (`Weapons/Weapon.h`).
- Existing tests that pin today's behavior: `UnitTests/Play/PlaySessionTests.cpp:23` `SimTimeScaleStretchesHitStop`, `UnitTests/Play/PlaySessionTimerTests.cpp:100` `HitStopSlowsOneShot`.

## Changes

### Add

- `UnitTests/Play/PlayLookTests.cpp` (Linux-testable; add to `scripts/linux-tests/run.sh`).

### Change

- `Play/PlaySession.h` — `PlayRuntime` unchanged. `PlaySession`: add `const FrameClocks& frameClocks() const`, `const AimClocks& tickClocks() const`, private `FrameClocks m_frameClocks`, `AimClocks m_tickClocks`, `float m_bulletK = 1.0f`, `float m_bulletMaxRatio = 1.0f`, `FastPlayerCaps m_fastCaps`. Update the comment at `:289-292` (hit-stop counts real seconds).
- `Play/PlaySession.cpp` — `scaleDt`: clamp wall dt to `kSimFrameMaxSeconds`; compute `s = clamp(m_simTimeScale, min, max)`; `world = planSimTicks(wall, s).total`; decay `shake`/`shakeTime` exactly as today (world seconds before hit-stop; PR 07 moves them) and hit-stop with the wall dt; apply `hitStop` factor 0.05 to `world` only; store `m_frameClocks = { wall, world, s, k = clampPlayerK(m_bulletK, s, m_bulletMaxRatio), valid = true }`. `tickSimulation`: per tick set `m_tickClocks = makeAimClocks(frame.wall / ticks, tickDt, s, m_bulletK, m_bulletMaxRatio)`; when `m_frameClocks.valid` is false (app skipped `scaleDt`) use wall = world = tickDt. Clear `valid` at the end of `tickSimulation`.
- `Play/PlayLook.h` — `accumulatePlayLook` gains `float mouseRatio` (frame value `k·s`, after the sensitivity cap) and the pad term uses the **player dt**. Keep `kMouseSens`/`kPadLook` as the header defaults (PR 12 moves them to JSON). Pitch clamp ±0.96 and `WrapPi` stay.
- `Play/PlaySession.cpp` `tickPawn` — pass `mouseRatio = cappedSensitivityMultiplier(frameKs, m_fastCaps)` and `m_tickClocks.player` to `accumulatePlayLook`. Every other `dt` use in `tickPawn` stays on the world dt it receives (movement, motor, skills).
- `Weapons/ProjectileWeapon.h/.cpp` — add `tickCooldownOnly(float playerDt)` and `tickFlight(float worldDt, const WeaponWorldQuery&)`; keep `tick(dt, world)` = both, so NPC loadouts and existing tests are unchanged.
- `Weapons/WeaponLoadout.h/.cpp` — add `tickSplit(float playerDt, float worldDt, const WeaponWorldQuery&)`: melee ticks on **world** dt, projectile uses the split pair. PR 11 later adds a second ranged weapon (the pistol, slot 3); write the loop so it is easy to extend to it.
- `Play/PlayerCombat.cpp` `tickPlayerLoadout` — call `tickSplit(runtime-owned player dt, dt, query)`. Because `tickWorld` receives the world dt, read the player dt from a new `PlayRuntime::playerDt` field that `tickPawn` writes from `m_tickClocks.player` each tick.
- `UnitTests/Play/PlaySessionTests.cpp` — rename `SimTimeScaleStretchesHitStop` to `HitStopCountsRealSeconds` and assert the new behavior (see tests). `UnitTests/Play/PlaySessionTimerTests.cpp` — `HitStopSlowsOneShot` keeps passing; re-check.

## API, behavior and data

**FrameClocks** (in `Play/AimClocks.h`, added in PR 01): `{ float wall, world, s, k; bool valid; float ks() const { return k*s; } }`. `wall` is the real frame dt after the 0.25 s clamp. `world` is the value `scaleDt` returns (after hit-stop). `s` is the effective scale that frame.

**Rules.** Mouse counts use the frame `ks` (not the per-tick value and not including hit-stop), so a multi-tick frame turns the same per count. Pad look uses `player` dt, so hit-stop still freezes the stick as it does today. With `k = 1` and `s = 1` every number equals today's.


### Rules

- Movement, `PlayerMotor`, physics step hook, AI, projectiles, particles keep the world dt (no change).
- Melee cooldowns stay on world dt [design]; only ranged cooldowns move to the player clock.
- Aim state timers added later (ADS alpha, sway, recoil recovery) read `m_tickClocks.player`; hold-breath and fatigue read `m_tickClocks.wall`.
- Do not read `m_frameClocks` from `tickWorld` consumers other than the loadout split; pass values explicitly.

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
| `PlayLook.RatioOneMatchesLegacyFormula` | With mouseRatio 1 and pad dt d the result equals the pre-change formula for 100 random inputs (copy the old formula into the test). |
| `PlayLook.MouseCountsScaleByRatio` | 10 counts at ratio 0.25 turn 0.25 × the ratio-1 amount. |
| `PlayLook.PadScalesWithPlayerDt` | Pad stick 1.0 for dt 0.016 turns `2.1·0.016`; with dt doubled it doubles. |
| `PlayLook.PitchStillClamped` | Large input stays within ±0.96 rad; yaw stays in (−π, π]. |
| `PlaySession.HitStopCountsRealSeconds (MSVC)` | hitStop 0.12, scale 0.25: three `scaleDt(0.04)` calls reduce hitStop by 0.12 total (not 0.03); the returned dt is `0.05 × world`. |
| `PlaySession.ScaleDtRecordsFrameClocks (MSVC)` | After `scaleDt(0.1)` at scale 0.5: `frameClocks().wall == 0.1`, `.world == 0.05`, `.s == 0.5`, `.valid`; after `tickSimulation` `valid` is false. |
| `PlaySession.TickClocksSplitAcrossTicks (MSVC)` | scale 8, wall 0.05: ticks > 1; sum of tick wall = 0.05, sum of tick world = frame world, `player == world` while k = 1. |
| `PlaySession.SkippedScaleDtUsesDtForAllClocks (MSVC)` | `tickSimulation(0.016)` without `scaleDt`: wall = world = player. |
| `ProjectileWeapon.SplitTickKeepsFlightOnWorldClock (MSVC)` | Cooldown 0.4: `tickCooldownOnly(0.5)` makes `canFire()` true while a live shot's age is unchanged; `tickFlight(0.1)` advances the shot without touching the cooldown. |
| `WeaponLoadout.MeleeTicksOnWorldDt (MSVC)` | `tickSplit(playerDt 1.0, worldDt 0.1)` reduces the sword cooldown by 0.1. |

## Windows / MSVC manual checks

- Sandbox dev slider at 0.25×: mouse turn speed is now ≈ ¼ (it used to ignore the slider) and matches pad turn speed; at 1× nothing changes.
- Heavy hit with the slider at 0.25×: hit-stop lasts the same wall time as at 1× (the old build stretched it 4×).
- Rifle fire cadence and ADS raise time at 0.25× are unchanged from before (both are world time while k = 1).
- Editor Play (F12) shows the same behavior as Sandbox.
- 8× slider: no frame spikes; look still smooth.

## Out of scope

- Bullet-time controller (PR 20). Any change to what the camera or fire ray reads. Shake decay moves in PR 07.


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
