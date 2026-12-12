# 01 — Aim offset

| | |
|---|---|
| Branch | `aim/offset` |
| Base | main |
| Needs | nothing |
| Plan | `docs/plans/AimSway/PLAN.md` |

`main` was `0e45b3a` when this brief was written. If it has moved, find each symbol by name. The behavior rules and the tests are the contract. The old briefs under `docs/plans/WeaponSway/` are not.

## Goal

A rifle kick stops moving the shoulder camera. It offsets the shot and the crosshair, then a spring returns the offset to 0 on the sim dt. Scoped kicks use the authored 0.35 scale. Both apps draw the crosshair through one helper. With a zero offset the helper is the old centered crosshair.

## Current code

- `Play/AimStance.h`: raise 0.20 s, hip spread 2°, scoped spread 0.15°, `scopedRecoilScale` 0.35. `recoilScale()` lerps 1 → 0.35. Do not retune these.
- `Play/PlaySession.cpp` `tickPawn`: `m_rt.aim.tick(dt, aimUp)` near the `aimUp` line (`hiddenIn` and `frozen` already force the scope down). Motor tick is later in the same function. `tickCamera` runs on the last substep and calls `solveShoulderCamera` with `m_rt.lookYaw` and `m_rt.lookPitch`.
- `Play/PlayerCombat.cpp` `firePlayerLoadout`: builds the request from `camera.GetLook()`, multiplies `recoilScale` by `runtime.aim.recoilScale()` for the rifle, then `fire()`. On a hitless success it does `lookYaw += kick.yaw`, `lookPitch += kick.pitch`, wrap, clamp to ±0.96, then `refreshCamera`.
- `Weapons/ProjectileWeapon.cpp` `punchRecoil`: `clampSkill(recoilScale, kRecoilScaleMin, kRecoilScaleMax)` with `kRecoilScaleMin` 0.70. That is why 0.35 never arrives. Pitch kick is `recoilPitchDeg` (3.5) times that scale. Yaw is a random ±`recoilYawDeg` (0.8).
- `Weapons/AimCone.h` `deflectAimDirection`: positive yaw is view-right. A zero offset returns the direction.
- `Play/CombatHud.h` `drawAimVignette` (line 66) and `drawCrosshair` (line 98). Call sites: `Sandbox/SandboxFrame.cpp` (vignette then crosshair) and `Editor/EditorPlay.cpp` `drawPlayHud` (same pair).
- `Render/Camera3D.cpp` `WorldToScreen`: viewport-local pixels, origin top-left, Y down. It does not add the ImGui viewport position.
- `Weapons/WeaponTuning.h`: built-in defaults, `parseWeaponTuning`, `loadWeaponTuning`, `weaponTuning()`.
- `UnitTests/Weapons/WeaponTests.cpp` `ProjectileWeapon.ScaleBelowMinClampsUp`: a scale of 0.50 becomes 0.70.
- `UnitTests/Play/PlaySessionTests.cpp` `ResetPawnKeepsLookAndClearsHitStop`: `resetPawn` keeps `lookYaw`.

## Add

- `Play/AimOffset.h` — header-only.
  - `struct AimSpring { float x = 0, v = 0; }`
  - `void stepAimSpring(AimSpring&, float halfLife, float dt)` — goal is 0. Critical damping: `y = 2·ln2 / halfLife`, `j0 = x`, `j1 = v + j0·y`, `e = exp(-y·dt)`, `x' = e·(j0 + j1·dt)`, `v' = e·(v - j1·y·dt)`. `halfLife <= 1e-4` snaps to 0. `dt <= 0` or a non-finite input leaves the state unchanged.
  - `void impulseAimSpring(AimSpring&, float kick)` — adds `kick` to `x`. Non-finite kick is ignored.
  - `struct AimOffset { AimSpring yaw, pitch; }`
  - `struct AimKickSplit { float climbYaw, climbPitch, springYaw, springPitch; }`
  - `AimKickSplit splitKick(float yaw, float pitch, float climbFraction)` — fraction clamped to [0, 1]. Non-finite fraction is 0.
  - `struct AimViewFire { float cameraYaw, cameraPitch, fireYaw, firePitch; }`
  - `AimViewFire splitViewFire(float offsetYaw, float offsetPitch, float viewFraction)` — `camera = fraction * offset`, `fire = (1 - fraction) * offset`. Fraction clamped to [0, 1].
- `Play/AimTuning.h` — `AimTuning` with the step-1 fields and the header defaults from the plan (`climbFraction` 0, `recoveryHalfLifeSeconds` 0.12, `offsetFraction` 0). Later blocks have defaults too, so steps 2–4 only parse new keys.
- `Play/AimTuningParse.cpp` — `bool parseAimTuning(std::string_view json, AimTuning& out, std::string* error)`. No file IO, no `EntityMaster.h`. Unknown keys ignored. A wrong type or an out-of-range value keeps the default, appends to `error` when the pointer is non-null, and does not fail the whole file. Ranges: climb and view fraction [0, 1], half-life [0.02, 1].
- `Play/AimTuningLoad.cpp` — `bool loadAimTuning(AimTuning& out)` via `resolveContentFile("weapons/aim.json")`, `readTextFileCapped`, then `parseAimTuning`. Missing file logs and keeps `out`. `const AimTuning& aimTuning()` caches one load, same shape as `weaponTuning()`.
- `Play/AimHudState.h` — no ImGui. `bool valid`, `float reticleX`, `float reticleY` (viewport-local pixels), `float adsAlpha`, `WeaponKind weapon`, `bool throwableSlot`.
- `content/weapons/aim.json` — `version`, `recoil`, `view` only.
- `UnitTests/Play/AimOffsetTests.cpp`, `UnitTests/Play/AimTuningTests.cpp`.

## Change

- `Weapons/WeaponTuning.h` / `.cpp` and `content/weapons/weapons.json` — `recoilScaleMin` 0.10, `recoilScaleMax` 1.0, from `"recoilClamp": { "min", "max" }`. Both finite, `0 < min <= max <= 2`. Otherwise keep the defaults and log.
- `ProjectileWeapon::punchRecoil` — clamp with `weaponTuning().recoilScaleMin` / `Max` instead of `kRecoilScaleMin` / `kRecoilScaleMax`. Non-finite still becomes identity (×1), matching today.
- `PlayRuntime` — `AimOffset aimOffset`. `resetPawn` zeroes both springs. It still does not touch `lookYaw` / `lookPitch`.
- `tickPawn`, after the motor tick — `stepAimSpring` on both axes with `aimTuning().recoveryHalfLifeSeconds` and this function's `dt`. Sway is 0 until step 2. Store nothing else.
- `tickCamera` — read `splitViewFire`. Pass `lookYaw + cameraYaw` and `clamp(lookPitch + cameraPitch, ±0.96)` into `solveShoulderCamera`. Do not deflect the camera look a second time. At fraction 0 the arguments match today.
- `firePlayerLoadout`, rifle only, after `makeCameraFireRequest` and before `fire()` — `deflectAimDirection(req.direction, fireYaw, firePitch)`. Then the existing spread assignment. The cone stays centered on the deflected ray.
- Same function, where the kick is added to look — `splitKick`. Add the climb part to look with the existing wrap and pitch clamp. `impulseAimSpring` the spring part. Then the existing `refreshCamera`.
- `PlaySession::aimHud(const Camera3D&, float vpW, float vpH) const` — fire direction is `deflectAimDirection(camera.GetLook(), fireYaw, firePitch)`. Project `camera.GetPosition() + fireDir * 30`. If `dot(fireDir, camera.GetLook()) <= 0` or the size is not positive, return the viewport center and `valid` false only when there is no camera. `adsAlpha` is `runtime().aim.alpha()`.
- `Play/CombatHud.h` — `drawAimHud(const AimHudState&)`. Vignette uses `adsAlpha` and stays on the viewport edges (`drawAimVignette`). Crosshair arms and weapon cells use `vp->Pos + (reticleX, reticleY)` and the existing sizes, gap, and aim-tightening. Keep `drawCrosshair` as the implementation, parameterized by center, so a centered state matches the old pixels.
- `Sandbox/SandboxFrame.cpp` and `Editor/EditorPlay.cpp` — one `drawAimHud(play.aimHud(...))` in place of the vignette plus crosshair pair. Pass the viewport width and height those draws already use. No new logic in either app.

## Rules

- Look intent changes only from look input and from `climbFraction`. Shipped fraction is 0, so a shot does not change `lookYaw` or `lookPitch`.
- The spring is not fed sway. Step 2 adds sway beside it.
- Sword and throwable paths do not deflect and do not take a recoil impulse.
- No `try` / `catch` / `throw`. No `std::expected`. The new headers stay C++20-clean for the Linux harness.
- Do not include `CombatHud.h` from a `.cpp` in `Play/`. Do not include `Facility.h` from the new headers.

## Tests

| Test | Asserts |
|---|---|
| `AimOffset.SpringReturnsWithoutCrossing` | x = 1, v = 0, half-life 0.12: x stays in (0, 1] for 2 s at 1/60, and \|x\| < 1e-3 after 10 half-lives. |
| `AimOffset.SpringHalfLifeMatchesAnalytic` | At t = half-life, x ≈ 0.5966 of the start (the factor `0.25·(1 + 2·ln2)`). |
| `AimOffset.KickSplitDefaultIsAllSpring` | climb fraction 0: climb is 0, spring equals the kick. Fraction 1: the opposite. Fraction 0.25 splits 1:3. |
| `AimOffset.ViewFractionZeroLeavesCamera` | Fraction 0: camera angles 0, fire angles equal the offset. Fraction 1: the opposite. |
| `AimOffset.DegenerateDtAndHalfLife` | Negative dt, NaN, and a tiny half-life follow the rules above. |
| `AimTuning.ParsesRecoilAndView` | The shipped JSON text parses. Missing keys keep the header defaults. `climbFraction` 2 clamps to 1. |
| `ProjectileWeapon.ScopedScaleIsNotLiftedToSkillFloor` (MSVC) | Scale 0.35 stays 0.35. Scale 0.50 stays 0.50. Scale 0.05 becomes 0.10. Scale 2 becomes 1. NaN becomes 1. |
| `SkillCatalog.RecoilScalarHardRangeUnchanged` (MSVC, existing) | The Shoot scalar still cannot be authored below 0.70. |
| `PlaySession.ResetClearsOffsetKeepsLook` (MSVC) | Extend the existing reset test. |

Update `ScaleBelowMinClampsUp` so it no longer expects 0.50 to become 0.70. Tests that pass `kRecoilScaleMin` (0.70) still pass: 0.70 is inside the new range.

Linux: add `AimOffsetTests.cpp` and `AimTuningTests.cpp` to `TESTS`, and `Play/AimTuningParse.cpp` to `SRC`, in `scripts/linux-tests/run.sh`.

## Play check

Sandbox and Editor Play, rifle out.

- Hip shot: the view does not pitch up. The crosshair kicks up about 3.5° and settles in well under half a second. The impact mark sits on the crosshair.
- Scoped shot: the crosshair kick is about a third of the hip kick.
- Set `recoilClamp.min` to 0.70 locally: the scoped kick grows back to the old size. Set `climbFraction` to 1 locally: the camera climbs and stays, and the crosshair returns to center. Set `view.offsetFraction` to 1 locally: the camera takes the kick and the crosshair stays centered. Revert all three. Do not commit those edits.
- Sword, throw, shield, lean, crouch, and the swim breath bar are unchanged.
- Quick-save during recovery and load: no leftover offset, look unchanged from the save.

## Out of scope

Sway, stance, hold-aim, spread changes, camera shake, ADS curves, input bindings, network message changes, host reach changes.
