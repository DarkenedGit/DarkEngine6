# 05 — Aim offset: recoil climb plus recovering kick, fire from the aim ray

| | |
|---|---|
| Branch | `aim/offset-recoil` |
| Base | main (after 02, 03) |
| Phase | P1 Aim feel |
| Size | M (about 500 lines + tests) |
| Needs merged first | `02 frame-clocks`, `03 tuning-data` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Split the player's aim into **intent** (`lookYaw/lookPitch`, set only by the player's input) and a small **offset** (recoil kick that springs back). The camera shows `intent + κ·offset`; the fire ray is the camera ray deflected by the remaining `(1−κ)·offset`. Ship with legacy numbers (`climbFraction 1`, κ 1) so the offset split is unchanged. Also **loosen the scoped recoil clamp** so the configured `adsScale` 0.35 is honored, with the clamp bounds in JSON (Travis's answer to Q6, Dec 10 2026: loosen the clamp, make it configurable, and treat recoil as a value modified by many factors later through the stats seam). This one change is visible: scoped shots kick less than today.

## Current code (verified)

- Recoil today: `firePlayerLoadout` (`Play/PlayerCombat.cpp:~300-309`) calls `wFire->projectile().takeRecoil()` and adds the kick into `runtime.lookYaw`/`lookPitch`, then `WrapPi` and `Clamp(lookPitch, −0.96, 0.96)`, then `hooks.refreshCamera`. There is no recovery: the kick is permanent until the player pulls back.
- `ProjectileWeapon::punchRecoil` (`Weapons/ProjectileWeapon.cpp:209-214`) clamps the recoil scale to `[0.70, 1.0]` (`kRecoilScaleMin`, `Character/SkillLimits.h:16`), so the authored scoped scale 0.35 acts as ×0.70 today. `Character/SkillCatalog.cpp:95` uses the same `kRecoilScaleMin` as the hard range of the Shoot skill's `recoilScale` scalar (1.0 at level 1 to 0.70 at max level), so the scalar cannot go below 0.70 either. `Weapons/` is in `DarkGameplay` and may use `weaponTuning()` (`Weapons/WeaponTuning.cpp:138`), so the clamp bounds can come from `content/weapons/weapons.json`.
- The final per-shot scale is `req.recoilScale` = skill scalar × ADS scale (`Play/WeaponFire.h:34`, `Play/PlayerCombat.cpp:264`).
- `PlaySession::tickCamera` (`Play/PlaySession.cpp:1548`) passes `m_rt.lookYaw, m_rt.lookPitch` to `solveShoulderCamera` and then `camera.LookAt(view.eye, view.aim, up)`. The fire ray comes from `host.camera->GetPosition()/GetLook()` (`makeCameraFireRequest`, `Play/WeaponFire.h`).
- `Weapons/AimCone.h::deflectAimDirection(dir, yawRad, pitchRad)` rotates a direction by yaw/pitch offsets (positive yaw is right). Reuse it; do not write a second rotation helper.
- Save/load stores `lookYaw/lookPitch` (`Editor/EditorSave.cpp:229,269`, `Sandbox/SandboxSave.cpp:303`). Those are intent; the offset is not saved and resets to zero on load.

## Changes

### Add

- `Play/AimOffset.h` — header-only: `struct AimOffsetState { Spring1 yaw; Spring1 pitch; }`, `struct AimOffsetTuning { float climbFraction = 1.0f; float recoveryHalfLifeSeconds = 0.12f; float viewFraction = 1.0f; }`, `AimAngles viewOffset(const AimOffsetState&, const AimOffsetTuning&)` (= κ·offset), `AimAngles fireDeflection(...)` (= (1−κ)·offset), `void applyKick(state, tuning, RecoilKick, float& intentYaw, float& intentPitch)`, `void stepOffset(state, tuning, playerDt)`.
- `UnitTests/Play/AimOffsetTests.cpp` (Linux-testable).

### Change

- `Play/PlaySession.h` — `PlayRuntime` gains `AimOffsetState aimOffset`; `resetPawn` zeroes it (`PlaySession.cpp:~252`).
- `Play/PlayerCombat.cpp` — replace the direct `lookYaw += kick.yaw` block with `applyKick(...)`: `climbFraction` of the kick goes to intent (still wrapped and clamped as today), the rest into the offset springs' goal-relative velocity (add to `x`, not `v`). Build the fire request from the camera ray deflected by `fireDeflection` via `deflectAimDirection` **before** `applyShootSkill`/spread, so spread cones are centered on the aimed direction.
- `Play/PlaySession.cpp` — `tickPawn` calls `stepOffset(m_rt.aimOffset, tuning, m_tickClocks.player)` once per tick; `tickCamera` passes `lookYaw + viewOffset.yaw`, `clamp(lookPitch + viewOffset.pitch, ±0.96)` into `solveShoulderCamera`. Pitch clamp applies to the *shown* pitch.
- `Play/AimTuning.h/.cpp`, `content/weapons/aim.json` — archetype gains `recoil.climbFraction` (1.0), `recoil.recoveryHalfLifeSeconds` (0.12), `view.offsetFraction` (1.0). Clamp: climb 0..1, half-life 0.02..1, offsetFraction 0..1.
- `Weapons/WeaponTuning.h/.cpp` — add `recoilScaleMin` (default **0.10**) and `recoilScaleMax` (default **1.0**), parsed from a top-level `recoilClamp` object in `content/weapons/weapons.json`. Parse rules: both finite, `0 < min ≤ max`, `max ≤ 4`; otherwise keep the defaults and log. Extend `UnitTests/Weapons/WeaponTuningTests.cpp`.
- `content/weapons/weapons.json` — add `"recoilClamp": { "min": 0.10, "max": 1.0 }`.
- `Weapons/ProjectileWeapon.cpp` `punchRecoil` — clamp `recoilScale` to `[weaponTuning().recoilScaleMin, weaponTuning().recoilScaleMax]` instead of `[kRecoilScaleMin, kRecoilScaleMax]`. Keep the non-finite-to-identity behavior of `clampSkill`. Do **not** change `kRecoilScaleMin` or the skill catalog's hard range: the Shoot skill scalar keeps its own 0.70 floor.
- `UnitTests/Weapons/WeaponTests.cpp` — the tests at :357, :383, :457 and :513 assert that a request at `kRecoilScaleMin` gives `10° × 0.70`; they still pass only if they use the scale, so re-check each and update any that assumed the 0.70 floor applies to a 0.35 request.
- `scripts/linux-tests/run.sh` — add `AimOffsetTests.cpp`.

## API, behavior and data

Kick split: `intent += c·kick`; `offset += (1−c)·kick`. Offset recovers to 0 with the critical spring (half-life `recoveryHalfLifeSeconds`) on the **player clock**, so in bullet time recovery is as fast per player-second as normal.

With `c = 1` the offset is always 0 and every output equals the pre-PR code path (the test asserts this bit-for-bit).

### JSON keys

```
"recoil": { "adsScale": 0.35, "climbFraction": 1.0, "recoveryHalfLifeSeconds": 0.12 },
"view": { "offsetFraction": 1.0 }

// content/weapons/weapons.json, top level:
"recoilClamp": { "min": 0.10, "max": 1.0 }
```

### Rules

- Do not change `RecoilKick` magnitudes or the cooldown clamp (0.85). Change only the recoil-scale clamp in `punchRecoil` as described below.
- A shot fired the same tick as a kick uses the offset *before* that shot's kick is applied.
- Replica/net: the client's `NetAttackRequest.aimDir` already carries the fire ray (`Network/Replication.h`), so the host sees the deflected ray; no net change.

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
| `AimOffset.ClimbFractionOneEqualsLegacy` | For 100 random kicks with c = 1, intent after `applyKick` equals the legacy `Clamp(WrapPi(...))` result exactly; offset stays 0. |
| `AimOffset.KickSplitsBetweenIntentAndOffset` | c = 0.3: intent gets 0.3·kick, offset 0.7·kick. |
| `AimOffset.OffsetRecoversToZero` | After 10 half-lives \|offset\| < 1e-3 of the kick. |
| `AimOffset.RecoveryRunsOnPlayerDtNotWallDt` | Step with player dt = 0.25·wall dt: recovery after N frames matches N·0.25 wall frames of a normal step (compare to a reference spring). |
| `AimOffset.FireDeflectionIsOneMinusKappaOfOffset` | κ 0.4, offset (0.1, 0.05): view = (0.04, 0.02), fire = (0.06, 0.03); view + fire = offset. |
| `AimOffset.ZeroOffsetIsIdentity` | Deflection of zero offset returns the input direction exactly. |
| `AimOffset.ShownPitchStaysClamped` | Intent 0.9 + offset 0.3 shows ≤ 0.96. |
| `AimTuning.ParsesRecoilAndViewKeys` | New keys parse and clamp. |
| `ProjectileWeapon.ScopedRecoilHonorsConfiguredScale (MSVC)` | Skill scalar 1.0, ADS scale 0.35: the kick pitch is `3.5° × 0.35` (was `3.5° × 0.70`). |
| `ProjectileWeapon.RecoilClampBoundsComeFromTuning (MSVC)` | With `recoilScaleMin` 0.5 a 0.35 request gives `× 0.5`; with max 1.0 a 1.5 request gives `× 1.0`; NaN gives identity. |
| `WeaponTuning.ParsesRecoilClamp (MSVC)` | Missing key keeps 0.10 / 1.0; `min > max` or a negative min keeps the defaults and logs. |
| `SkillCatalog.RecoilScalarHardRangeUnchanged (MSVC)` | The Shoot `recoilScale` scalar still cannot be authored below 0.70. |

## Windows / MSVC manual checks

- Default JSON: hip-fire bursts climb exactly as before. **Scoped** bursts now kick less (×0.35 instead of ×0.70): confirm the scoped kick is about half the old one and record it for Travis.
- Set `recoilClamp.min` to 0.70 locally: scoped recoil returns to today's behavior. Revert.
- Set `climbFraction` 0.3 locally (do not commit): the view kicks then drifts back; bullets in the burst still land where the reticle was at the time of each shot.
- Set `view.offsetFraction` 0.3 locally: the view barely moves but shots climb; confirm the ray (use the debug impact marks).
- Quick-save during recovery, load: no residual offset.

## Out of scope

- Idle sway (PR 06). Reticle HUD change (PR 06). No change to the authored recoil degrees or the skill scalar's own 0.70 floor. Many-factor recoil (skill × ADS × brace × progression) is composed in later PRs and clamped once by these bounds.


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
