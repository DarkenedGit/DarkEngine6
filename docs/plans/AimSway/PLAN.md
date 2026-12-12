# Aim offset and weapon sway

Written 11 Dec 2026, from the review of `docs/plans/WeaponSway/`. That folder is the parked 24-step program (first-person scope, pistol, bullet time, glint, and the rest). It is not this plan. Do not implement it.

This plan is four steps. Step 2 is the first one you can feel as sway. Step 4 waits until step 2 has been played.

## What ships

The shoulder camera stays on look intent. Recoil and sway move an aim offset. The rifle shot and the shared reticle use that offset. The boom, corner lean, FOV, and swim breath meter stay as they are.

Play already fires from `camera.GetLook()` (`Play/WeaponFire.h`, `makeCameraFireRequest`) and then adds the whole kick into `lookYaw` / `lookPitch` (`Play/PlayerCombat.cpp`, after `takeRecoil`). Those two angles are also the player's aim. There is no rifle viewmodel. Putting sway on the camera would swim the world on a 2.4 m boom. This plan does not do that.

```
look intent     player mouse and stick only, plus an optional permanent climb (JSON, default 0)
spring          recoil kick that returns to 0 on the sim dt AimStance already uses
sway            slow noise + breath, added beside the spring, not inside it
offset          spring + sway
camera          intent + viewFraction * offset     viewFraction ships at 0
fire / reticle  camera look deflected by (1 - viewFraction) * offset
```

At the shipped numbers the camera does not kick and does not sway. The crosshair does. Bullets go where the crosshair is. The random cone (`spreadRadians`) stays centered on that direction. The reticle is the cone center, not a pellet.

One sim dt. No wall clock, no player clock, no bullet-time scale. `AimStance::tick` already takes the tick dt from `tickPawn`. The spring, the sway time, the stance, and the hold meter use that same dt.

## Feel on the day each step lands

Step 1 changes recoil. A hip shot is a 3.5° pitch kick (`ProjectileWeaponDesc::recoilPitchDeg`) on the crosshair, then the spring returns it. The horizon stays put. A scoped shot is 3.5° × 0.35. Today the same scoped shot is clamped up to 3.5° × 0.70 and added to the camera forever (`kRecoilScaleMin` in `punchRecoil`).

The rifle cooldown is 0.40 s and the recovery half-life is 0.12 s, so one kick has mostly returned before the next shot. Bursts do not stack into a pattern. Pattern fire is out of scope.

Step 2 adds a small wander on that same crosshair: about 0.35° yaw and 0.22° pitch, plus a 0.12° breath on pitch. Scoped sway is ×0.45. On a 60° view that is on the order of ten pixels. The boom does not move.

Step 3 multiplies that wander by stance. Still is calmer, crouch calmer still, run and air larger.

Step 4, after you have played step 2, lets a debug checkbox steady the wander and then spend a meter. It is not the swim breath bar.

Every number above lives in JSON. Tuning does not need a code change.

## Decisions kept from 10 Dec 2026

- Scoped recoil 0.35 is real. The weapon clamp widens so `punchRecoil` stops lifting it to 0.70. The Shoot skill floor stays 0.70, and it applies only to the skill scalar, before the scope multiplies.
- Hold-aim has no key and no button. A debug checkbox drives it.
- Engine owns the behavior. Sandbox and Editor Play call one HUD helper.

## Decisions this plan does not take

First-person scope, hiding-spot aim, a pistol slot, gamepad curves, brace, spread bloom, skill or mutation aim stats, hit markers, scope glint, aim prefs, bullet time, and a second clock. Those stay in `docs/plans/WeaponSway/` until a later plan picks one up. Scope glint's "reveal a hidden player" line and its "only when already seen" line still contradict each other; do not implement that brief as written.

## Steps

| # | Brief | Lands | Depends on |
|---|---|---|---|
| 1 | `briefs/01-aim-offset.md` | Recovering recoil on the reticle and the shot. Scoped kick honors 0.35. Shared reticle helper, still centered when the offset is 0. | — |
| 2 | `briefs/02-sway.md` | Visible idle sway and breath on that offset. | 1 |
| 3 | `briefs/03-stance.md` | Still, walk, run, crouch, and air scales on the sway. | 2 |
| 4 | `briefs/04-hold-aim.md` | Debug-only steady aim and a meter. Do not start until step 2 has been played in both apps. | 3, and a play note that the step 2 amplitude is acceptable |

Merge in order. Each step is one branch, both apps, then stop for play. Do not stack step 4 onto an unplayed step 2.

## Data

`content/weapons/aim.json` (new, step 1, grows through step 4):

```json
{
  "version": 1,
  "recoil": { "climbFraction": 0.0, "recoveryHalfLifeSeconds": 0.12 },
  "view": { "offsetFraction": 0.0 },
  "sway": {
    "ampYawDeg": 0.35,
    "ampPitchDeg": 0.22,
    "freqHz": 0.35,
    "octaves": 2,
    "breathHz": 0.25,
    "breathAmpDeg": 0.12,
    "adsScale": 0.45
  },
  "stance": { "still": 0.55, "walk": 1.0, "run": 1.65, "crouch": 0.40, "air": 1.85 },
  "hold": {
    "seconds": 4.0,
    "swayScale": 0.25,
    "exhaleSeconds": 1.2,
    "exhaleScale": 1.5,
    "regenPerSecond": 0.35,
    "minToStart": 0.25
  }
}
```

Step 1 ships `recoil` and `view` only. Later steps add their block. Header defaults match the file. A missing or bad key keeps the default and logs. No hot reload.

`content/weapons/weapons.json` gains a top-level clamp used by `punchRecoil`:

```json
"recoilClamp": { "min": 0.10, "max": 1.0 }
```

Scale order for a player shot:

1. `applyShootSkill` writes the Shoot `recoilScale` scalar, still clamped to [0.70, 1.0] by the skill catalog.
2. `firePlayerLoadout` multiplies by `AimStance::recoilScale()` (1 at the hip, 0.35 scoped).
3. `punchRecoil` clamps that product to `recoilClamp`, not to `kRecoilScaleMin`.

A scoped shot at skill level 1 is ×0.35. A scoped shot at the skill floor is ×0.245. A hip shot is unchanged (×1 or ×0.70). NPC shots pass `recoilScale` 1 and stay on 1. `kRecoilScaleMin` stays the skill-catalog floor. It is no longer the weapon clamp.

`climbFraction` 1 puts the whole kick back on the camera and leaves the spring at rest. `view.offsetFraction` 1 puts the whole offset on the camera and leaves the reticle centered. Both ship at 0.

## Where the code lives

| Piece | File | Notes |
|---|---|---|
| Spring, kick split, view/fire split | `Play/AimOffset.h` | Header-only. Linux test. |
| Sway sample | `Play/AimSway.h` | Header-only. No `Math::RandF`. |
| Stance from motor state | `Play/AimPosture.h` | Header-only. Five multipliers. |
| Hold meter | `Play/AimHold.h` | Header-only. Not `PlayerMotor::breath`. |
| JSON | `Play/AimTuning.h`, `AimTuningParse.cpp`, `AimTuningLoad.cpp` | Parse has no file IO. Load uses `resolveContentFile` and `pathUtf8`. |
| Runtime | `PlayRuntime` in `Play/PlaySession.h` | Spring, sway time, hold meter. `resetPawn` zeroes them and still keeps `lookYaw`. |
| Shot | `Play/PlayerCombat.cpp` | Deflect `req.direction` before `fire()`. Kick feeds the spring. |
| Camera | `PlaySession::tickCamera` | Adds `viewFraction * offset` to the yaw and pitch passed into `solveShoulderCamera`. At 0, that call is unchanged. |
| Reticle state | `Play/AimHudState.h` | No ImGui. |
| Draw | `Play/CombatHud.h` | `drawAimHud`. Vignette stays on the viewport edges. Crosshair and weapon cells move. |
| Apps | `Sandbox/SandboxFrame.cpp`, `Editor/EditorPlay.cpp` | Replace the `drawAimVignette` + `drawCrosshair` pair with one `drawAimHud` call. |
| Checkbox | `Sandbox/SandboxHud.cpp`, `Editor/EditorPlay.cpp` | Step 4 only. Label "Steady aim". |

`PlaySession.cpp` does not include `CombatHud.h`. DarkEngine does not link ImGui.

The replicated `aimDir` is copied from the hit direction, which comes from `req.direction`. Deflecting before `fire()` is enough. No new network field. Do not widen host line-of-sight checks in these steps. A kick of a few degrees can fail a tight host check at long range; if play shows false rejects, that is a follow-up, not a silent tolerance change.

## Tick

Inside `tickPawn`, after the motor has produced this frame's velocity and state, step the spring and sample sway with that function's `dt`. `tickCamera` on the last substep reads the offset. `tickCombat` (inside `tickWorld`, after the camera) deflects the shot, then applies the new kick and calls the existing `refreshCamera`.

The shot uses the offset from before the kick. The kick shows on the next draw. That matches today, where `takeRecoil` runs after `fire()`.

## Tests

Pure headers go in `scripts/linux-tests/run.sh` `TESTS`. `AimTuningParse.cpp` goes in `SRC` (it must not include `EntityMaster.h` or open files). `AimTuningLoad.cpp` stays on the MSVC target. `ProjectileWeapon.ScaleBelowMinClampsUp` expects a scale of 0.50 to become 0.70. Update it for the new weapon floor. Skill-catalog tests that expect the 0.70 skill floor stay.

`PlaySession.ResetPawnKeepsLookAndClearsHitStop` must still pass. Extend it so the spring and the sway time clear and `lookYaw` does not.

## Play check, both apps

After each step, Sandbox and Editor Play (F12):

- Hip shot: horizon steady, crosshair kicks and returns, the impact sits on the crosshair.
- Scoped shot: smaller kick, about 0.35 of the hip kick.
- Sword, throw, shield, crouch, lean, and the swim breath bar behave as before.
- Dev time scale at 1× matches a normal session. This plan does not retune mouse look against the slider.

Step 2 adds: standing still, the crosshair wanders; scoping calms it; the boom does not.
Step 3 adds: crouch calms it further, sprint and a jump enlarge it.
Step 4 adds: the Steady aim checkbox calms it, the meter runs out, the exhale swells it, letting go refills it. No key does this.
