# 07 — Camera shake: trauma-squared rotation on real time

| | |
|---|---|
| Branch | `aim/rotational-shake` |
| Base | main (after 02) |
| Phase | P1 Aim feel |
| Size | S (about 200 lines + tests) |
| Needs merged first | `02 frame-clocks` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Add a rotational (yaw/pitch/roll) shake channel driven by the existing `PlayRuntime::shake`, scaled by zoom so a scoped view is not wobblier than the hip view, and move shake decay to real time. Default rotational gain 0, so the visible default behavior is unchanged except shake lasting the same wall time at any dev slider.

## Current code (verified)

- `PlayRuntime::shake` and `shakeTime` (`Play/PlaySession.h:118`) are set by hits/blocks (`Play/PlayerCombat.cpp:376, 428, 522, 710`) and decay in `scaleDt` (`PlaySession.cpp:322-326`) at 0.5/s in world seconds.
- Translational shake only: `solveShoulderCamera` (`Play/ShoulderCamera.h:90`) adds sines at 95 and 120 rad/s to the eye.
- No camera roll. `camera.LookAt(eye, aim, worldUp)` accepts an up vector, so roll is a rotated `worldUp`.

## Changes

### Add

- `Play/CameraShake.h` — header-only: `struct ShakeTuning { float rotGainDeg = 0, rollGainDeg = 0; float freqHz = 18; float zoomComp = 1; float fullScale = 0.10f; }`, `AimAngles shakeRotation(float trauma, float t, const ShakeTuning&, float fovRatio, float& roll)` using `trauma²` and `fbmNoise1D`, `Vector3f rolledUp(const Vector3f& look, float rollRad)`.
- `UnitTests/Play/CameraShakeTests.cpp` (Linux).

### Change

- `Play/PlaySession.cpp` `scaleDt` — decay `shake` and advance `shakeTime` with the **wall** dt (the existing 0.5/s rate).
- `Play/PlaySession.cpp` `tickCamera` — after computing `view`, rotate `view.aim` about the eye by the shake yaw/pitch (compose with `deflectAimDirection`) and call `LookAt` with `rolledUp`. `fovRatio = tanFovRatio(adsFov, hipFov)` evaluated at the current alpha so the zoomed view scales the angle down.
- `Play/AimTuning.*`, `content/weapons/aim.json` — add a top-level `shake` block: `{ rotGainDeg, rollGainDeg, freqHz, zoomComp }` (defaults 0, 0, 18, 1).
- `UnitTests/Play/PlaySessionTests.cpp` — add a test for wall-time decay (see below).
- `scripts/linux-tests/run.sh` — add `CameraShakeTests.cpp`.

## API, behavior and data

Rotation = `rotGainDeg · trauma² · fbm(freqHz·t)`; roll uses `rollGainDeg` and an independent seed. `trauma = clamp(shake / fullScale, 0, 1)`. Existing profiles set `shake` to 0.06 (block), 0.08 (hit) and 0.09 (parry) (`content/entities/player.entity.combat.json:19-21`), so `fullScale` is a data key defaulting to 0.10.

### JSON keys

```
"shake": { "rotGainDeg": 0.0, "rollGainDeg": 0.0, "freqHz": 18.0, "zoomComp": 1.0, "fullScale": 0.10 }
```

### Rules

- Shake is a view effect only: it never changes the fire ray.
- `PlayRuntime::shake` semantics for existing callers are unchanged.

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
| `CameraShake.ZeroGainIsIdentity` | Gain 0: zero angles for any trauma. |
| `CameraShake.QuadraticInTrauma` | Amplitude at trauma 0.5 is 0.25× amplitude at trauma 1 (noise fixed). |
| `CameraShake.ZoomCompensationScalesAngle` | fovRatio 0.665 with zoomComp 1 scales the angle by 0.665. |
| `CameraShake.RolledUpIsPerpendicularToLook` | `dot(rolledUp, look)` ≈ 0, length 1, roll 0 equals world up. |
| `PlaySession.ShakeDecaysOnWallTime (MSVC)` | shake 0.2, dev scale 0.25: four `scaleDt(0.1)` calls decay shake by 4 × 0.1 × 0.5 = 0.2, so it reaches 0 (the old code decayed it by a quarter of that). |

## Windows / MSVC manual checks

- Default JSON: taking a hit looks identical to before at scale 1.
- Set `rotGainDeg` 1.5 locally: hits and blocks shake rotationally; scoped view is calmer than hip by about the FOV ratio.
- Slider at 0.25×: shake lasts the same wall time as at 1×.

## Out of scope

- Accessibility shake scale (PR 19). No change to which events set shake.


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
