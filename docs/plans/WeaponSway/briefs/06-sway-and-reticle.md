# 06 — Idle sway, breathing, and a shared reticle HUD

| | |
|---|---|
| Branch | `aim/sway-and-reticle` |
| Base | main (after 05) |
| Phase | P1 Aim feel |
| Size | M (about 450 lines + tests) |
| Needs merged first | `05 offset-recoil` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Add a deterministic aim sway layer (slow 2-axis noise plus a breath term) to the offset system, and replace the two duplicated HUD call sites with one shared reticle helper that draws where the aim ray actually points. Ship sway amplitude 0, so feel is unchanged until PR 23.

## Current code (verified)

- HUD duplication: `Sandbox/SandboxFrame.cpp:1180` (`drawAimVignette`) and `:1192` (`drawCrosshair`), `Editor/EditorPlay.cpp:1237` and `:1249`. `Play/CombatHud.h` is the allow-listed ImGui header (`drawAimVignette` at :66, `drawCrosshair` at :98, centered on the viewport).
- `Camera3D::WorldToScreen(world, vpW, vpH)` exists (`Render/Camera3D.h`). `Camera3D::LookAt/Pitch/Yaw` only; there is no roll.
- `PlayRuntime::aim` is an `AimStance` with linear alpha; PR 03 made its constants data-driven.

## Changes

### Add

- `Play/AimSway.h` — header-only: `struct SwayTuning { float ampYawDeg = 0, ampPitchDeg = 0; float freqHz = 0.35f; int octaves = 2; float breathHz = 0.25f; float breathAmpDeg = 0; float adsScale = 1.0f; }`, `struct SwayState { float t = 0; uint32_t seed = 1; }`, `AimAngles sampleSway(SwayState&, const SwayTuning&, float adsAlpha, float stanceScale, float playerDt)`. Uses `fbmNoise1D` from PR 01 with distinct seeds per axis. Time `t` advances on the **player** clock.
- `Play/AimHudState.h` — plain struct (no ImGui): `{ bool valid; float reticleX, reticleY /* pixels from viewport top-left */; float adsAlpha; float spreadPx; float breath01; float glint01; bool scoped; WeaponKind weapon; bool throwableSlot; }`. PR 11 (pistol on its own slot 3) later adds `pistolOwned` and `pistolActive`.
- `UnitTests/Play/AimSwayTests.cpp` (Linux).

### Change

- `Play/PlaySession.h/.cpp` — `PlayRuntime::sway` (`SwayState`); in `tickPawn` after `stepOffset`, add the sway sample to a separate `m_rt.swayAngles` (not into the spring state). `viewOffset` = `κ·(offset + sway)`; `fireDeflection` = `(1−κ)·(offset + sway)`. Add `AimHudState PlaySession::aimHud(const Camera3D&, float vpW, float vpH) const`: project `camera.GetPosition() + fireDirection × 100` with `WorldToScreen`; clamp to the viewport; `spreadPx` from the current spread angle and `m_rt.aim.fovRadians()`.
- `Play/CombatHud.h` — add `drawAimHud(const AimHudState&)` which draws vignette, crosshair arms at `(reticleX, reticleY)` and the weapon cells under it. The weapon cells are keyed by `WeaponKind` today (melee, gun, throwable); PR 11 adds a pistol cell, so keep the cell drawing in one place inside this helper. Keep `drawAimVignette`/`drawCrosshair` as the internals so layout is unchanged when the reticle is centered.
- `Sandbox/SandboxFrame.cpp` (:1180-1192) and `Editor/EditorPlay.cpp` (:1237-1249) — replace both call pairs with `drawAimHud(app().m_play.aimHud(camera, vpW, vpH))`. Each file shrinks; no new logic in either.
- `Play/AimTuning.*`, `content/weapons/aim.json` — `sway.{ampDeg:[yaw,pitch], freqHz, octaves, breathHz, breathAmpDeg, adsScale}` with all amplitudes 0.
- `scripts/linux-tests/run.sh` — add `AimSwayTests.cpp`.

## API, behavior and data

Sway angle per axis = `ampDeg[axis] · fbm(t·freqHz, seed_axis)`, plus `breathAmpDeg · sin(2π·breathHz·t)` on pitch, times `lerp(1, adsScale, adsAlpha)` times `stanceScale` (1 until PR 13). The shown part is `κ·sway` and the fire part is `(1−κ)·sway`, the same split as the recoil offset.

### JSON keys

```
"sway": { "ampDeg": [0.0, 0.0], "freqHz": 0.35, "octaves": 2, "breathHz": 0.25, "breathAmpDeg": 0.0, "adsScale": 1.0 }
```

### Rules

- Keep `AimHudState` free of ImGui and of CR types (it lives in `Play/`, tag GG; `scripts/check-layering.ps1` must pass).
- Seeds: `SwayState.seed` comes from the session seed (PR 15 adds `AimRng`); until then a constant. Never call `Math::RandF` (global `rand()`).
- Reticle is where the *bullet* goes, so with κ = 1 it is the screen center, identical to today.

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
| `AimSway.ZeroAmplitudeIsExactlyZero` | Any t, seed: output (0, 0). |
| `AimSway.DeterministicInSeedAndTime` | Two states with the same seed produce identical sequences; different seeds differ. |
| `AimSway.AmplitudeBound` | \|yaw\| ≤ ampYaw, \|pitch\| ≤ ampPitch + breathAmp over 100 000 samples. |
| `AimSway.AdvancesOnPlayerClock` | Same player-dt total in different step sizes gives the same angle within 1e-4 (continuous in t). |
| `AimSway.AdsScaleBlends` | adsAlpha 0 uses full amplitude; 1 uses `adsScale`. |
| `AimHud.CenteredWhenNoOffset (MSVC)` | `aimHud` with zero offset returns the viewport center ±0.5 px. |
| `AimHud.ReticleMovesWithFireDeflection (MSVC)` | κ 0, offset yaw +0.05 rad: reticle moves right of center by ≈ `tan(0.05)/tan(fov/2)·halfWidth`. |

## Windows / MSVC manual checks

- Default JSON: HUD looks pixel-identical to before in Sandbox and Editor Play.
- Temporarily set ampDeg [0.4, 0.3]: the view drifts, reticle stays centered (κ 1). Set `view.offsetFraction` 0: view is stable, reticle wanders; fire at a distant wall mark to confirm hits follow the reticle.
- Resize the window / 4K / UI scale: reticle remains correct (`uiPx` scaling unchanged).
- Both apps run the same helper; grep that no draw code was duplicated.

## Out of scope

- Hold-breath meter and stance multipliers (PR 13). Roll sway. Look lag/inertia (deferred).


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
