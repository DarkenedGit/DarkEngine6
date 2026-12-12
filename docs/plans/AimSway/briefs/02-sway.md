# 02 — Sway

| | |
|---|---|
| Branch | `aim/sway` |
| Base | main after `aim/offset` |
| Needs | step 1 |
| Plan | `docs/plans/AimSway/PLAN.md` |

## Goal

The crosshair wanders a little while the rifle is ready, and a slow breath rocks pitch. Scoping calms it. The shoulder boom, lean, and look intent do not move. The shot follows the crosshair.

The amplitude ships non-zero. This step is the one you play.

## Current code

- Step 1 left `AimOffset` on `PlayRuntime`, stepped after the motor tick, and a fire deflection of `(1 - viewFraction) * offset`. `view.offsetFraction` is 0, so the camera arguments to `solveShoulderCamera` are still raw look.
- `AimTuning` parses `recoil` and `view`. Header defaults for `sway` are already the numbers in the plan. The file does not have the block yet.
- `Math::RandF` is global `rand()`. Do not use it here.
- Spread stays inside `ProjectileWeapon::fire`. The reticle is not the pellet.

## Add

- `Play/AimSway.h` — header-only.
  - `struct SwayTuning` with the plan defaults: yaw 0.35°, pitch 0.22°, `freqHz` 0.35, `octaves` 2, `breathHz` 0.25, `breathAmpDeg` 0.12, `adsScale` 0.45.
  - `struct SwayState { float t = 0; uint32_t seed = 1; }`
  - `struct AimAngles { float yaw = 0, pitch = 0; }` in degrees is the wrong unit. Use radians in the sample result, matching `deflectAimDirection`.
  - `AimAngles sampleSway(SwayState&, const SwayTuning&, float adsAlpha, float stanceScale, float dt)`
  - Noise: 1D value noise from an integer hash of the lattice point and the seed. Smoothstep between neighbors. Range [−1, 1]. Deterministic in `(t, seed)`. No static state.
  - `fbm` sums octaves `i` at frequency `2^i` and weight `2^-i`, then divides by the weight sum so the result stays in [−1, 1]. Octaves clamp to 1..4.
  - Yaw = `ampYaw * fbm(t * freq, seed)`. Pitch = `ampPitch * fbm(t * freq, seed + 101)` plus `breathAmp * sin(2π * breathHz * t)`. Then multiply both by `lerp(1, adsScale, saturate(adsAlpha)) * stanceScale`. `stanceScale` is 1 until step 3. Advance `t` by `dt` only when `dt` is finite and positive.

- `UnitTests/Play/AimSwayTests.cpp`

## Change

- `parseAimTuning` — read `sway`. Clamp amplitudes to [0, 5] degrees, `freqHz` and `breathHz` to [0.05, 3], `adsScale` to [0, 2]. Bad values keep the defaults.
- `content/weapons/aim.json` — add the `sway` object from the plan.
- `PlayRuntime` — `SwayState sway`. `resetPawn` zeroes `t` and leaves `seed` at 1.
- The post-motor step in `tickPawn` — sample sway with `m_rt.aim.alpha()`, stance scale 1, and the pawn `dt`. Offset used by the camera and by `aimHud` / fire is spring position plus the sway sample. Do not impulse the spring with sway.
- Tests that parse the shipped file now expect the sway keys.

## Rules

- Sway is 0 when both amplitudes and the breath amplitude are 0. That path stays, for a local JSON mute.
- The sample is a pure function of `(t, seed, tuning, ads, stance)`. Two states with the same inputs match bit for bit.
- Same dt as `AimStance::tick`. Do not read wall time.
- Rifle only. Sword and throwable keep a zero fire deflection.
- Seed stays 1. Do not call `rand()`.

## Tests

| Test | Asserts |
|---|---|
| `AimSway.ZeroAmplitudeIsZero` | All three amplitudes 0: result is (0, 0) over a second of steps. |
| `AimSway.Bounded` | \|yaw\| ≤ ampYaw and \|pitch\| ≤ ampPitch + breathAmp, in degrees, over 100 000 samples at the shipped tuning. |
| `AimSway.Deterministic` | Same seed and dt sequence matches. A different seed differs somewhere. |
| `AimSway.DtSumMatches` | 60 steps of 1/60 and 30 steps of 1/30 land on the same `t` and agree within 1e-3 rad. |
| `AimSway.AdsScale` | ads 0 uses the full sample. ads 1 scales it by `adsScale` (0.45 on the shipped tuning). |
| `AimTuning.ParsesSway` | Shipped block parses. A negative amplitude keeps the default. |

Linux: add `AimSwayTests.cpp` to `TESTS`.

## Play check

Sandbox and Editor Play.

- Stand with the rifle: the crosshair wanders and breathes. The horizon and the boom stay put. Lean still moves the camera and the crosshair stays glued to the shot.
- Scope: the wander shrinks to a bit under half.
- Fire: the kick from step 1 stacks on the wander for one recovery, then the wander remains. Impacts follow the crosshair, inside the old spread cone.
- Set `sway.ampYawDeg` and `ampPitchDeg` and `breathAmpDeg` to 0 locally: the crosshair rests at center except when a shot kicks it. Revert.
- Sword out: centered reticle, no wander.

## Out of scope

Stance multipliers, the hold meter, moving the boom, roll, look lag, a per-session random seed.
