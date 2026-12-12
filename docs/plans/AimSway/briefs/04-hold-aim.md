# 04 — Steady aim

| | |
|---|---|
| Branch | `aim/hold` |
| Base | main after `aim/stance` |
| Needs | steps 2 and 3, and a play note that the step 2 amplitude is worth keeping |
| Plan | `docs/plans/AimSway/PLAN.md` |

Do not start this branch until that play note exists. If the wander is wrong, change `aim.json` or step 2. Do not bury it under a meter.

## Goal

A debug checkbox steadies rifle sway while a meter lasts, then an exhale swells it, then the meter refills. No key and no pad button. The swim oxygen meter is a different system and stays put.

## Current code

- `PlayerMotor::breath` and `breathSeconds` are drown time. `SandboxHud::drawBreathBar` draws that meter while swimming. `Gameplay/Upgrades` has a stat named `breath`. Do not read or write any of those.
- Sway's last multiplier is `stanceScale`. This step adds one more, default 1.
- Sandbox debug checkboxes live in `SandboxHud.cpp` beside God Mode. Editor Play has no God Mode panel. `EditorApp::drawPlayHud` is the play HUD.
- Input bindings are `content/entities/player.entity.input.json`. Do not add an action.

## Add

- `Play/AimHold.h` — header-only.
  - `struct HoldTuning` with the plan defaults: `seconds` 4, `swayScale` 0.25, `exhaleSeconds` 1.2, `exhaleScale` 1.5, `regenPerSecond` 0.35, `minToStart` 0.25.
  - `struct HoldState { float meter = 1; float exhale = 0; bool holding = false; }`
  - `struct HoldStep { float swayScale; float meter01; bool showMeter; }`
  - `HoldStep stepAimHold(HoldState&, const HoldTuning&, bool want, float dt)`
- `UnitTests/Play/AimHoldTests.cpp`

## Change

- `parseAimTuning` — read `hold`. Clamp `seconds` to [0.5, 20], scales to [0, 3], `exhaleSeconds` to [0.1, 5], `regenPerSecond` to [0, 2], `minToStart` to [0, 1].
- `content/weapons/aim.json` — add the `hold` object from the plan.
- `PlayRuntime` — `HoldState aimHold`. `resetPawn` restores meter 1, exhale 0, holding false.
- `PlaySession::setSteadyAim(bool)` — the only input. Stores the want flag. The tick reads it.
- Post-motor tick, rifle in hand (`WeaponKind::Projectile`) — `stepAimHold` with the pawn `dt`, and pass its `swayScale` into `sampleSway` after the stance scale (multiply). Any other weapon: pass sway scale 1, and still step the meter so regen continues with `want` false.
- Meter rules, all on this `dt`:
  - `want` and meter ≥ `minToStart` and exhale == 0 starts a hold.
  - While holding, meter falls by `dt / seconds`. Sway scale is `swayScale`.
  - Hitting 0 ends the hold, sets exhale to `exhaleSeconds`, and sway scale becomes `exhaleScale` until exhale reaches 0.
  - Exhale counts down by `dt`. It does not refill the meter.
  - When not holding and exhale == 0, meter rises by `regenPerSecond * dt`, capped at 1.
  - `want` during exhale, or with meter < `minToStart`, does not start a hold.
  - `dt <= 0` or non-finite leaves the state unchanged.
  - `showMeter` is true while holding, exhaling, or meter < 1. A full idle meter draws nothing.
- `AimHudState` — `float steadyMeter` (0..1) and `bool showSteady`.
- `drawAimHud` — when `showSteady`, a thin vertical bar just to the right of the crosshair, height `uiPx(36)`, filled from the bottom by `steadyMeter`. No label. Color from `UiPalette`, same family as the crosshair. This is not `drawBreathBar`.
- `SandboxHud.cpp` — checkbox "Steady aim" next to the existing debug checkboxes. It calls `setSteadyAim`. Releasing the checkbox clears the want.
- `EditorApp::drawPlayHud` — the same checkbox, same setter, above the vignette, only while play mode is active. Editor has no other play-debug list to hang it on.

## Rules

- The checkbox is not a binding. Grep the input JSON and confirm `steady` and `hold_breath` are absent.
- Hold multiplies sway only. It does not change recoil, spread, FOV, or move speed.
- Drown breath, `drawBreathBar`, and the upgrade stat `breath` are unchanged. The new names are `steady` / `AimHold` / `setSteadyAim`.
- Both apps call `setSteadyAim`. The meter draw lives only in `drawAimHud`.

## Tests

| Test | Asserts |
|---|---|
| `AimHold.HoldDrainsOnDt` | Want held, 4 s of dt: meter goes 1 → 0 and the last step has started exhale. Sway scale is 0.25 while the meter is falling. |
| `AimHold.ExhaleThenRegen` | At empty, sway scale is 1.5 for 1.2 s. Want during exhale does not restart. After exhale, regen at 0.35 fills the meter in about 2.86 s. |
| `AimHold.MinToStart` | Meter 0.2 does not start. Meter 0.25 does. |
| `AimHold.ZeroDtIsIdle` | dt 0 and NaN leave meter, exhale, and holding unchanged. |
| `AimHold.ShowMeter` | Full and idle is hidden. Holding, exhaling, or a partial meter is shown. |
| `AimTuning.ParsesHold` | Shipped block parses. A negative `seconds` keeps 4. |

Linux: add `AimHoldTests.cpp` to `TESTS`.

## Play check

After the step 2 play note. Sandbox and Editor Play.

- Rifle out, checkbox off: step 3 sway, no bar.
- Checkbox on: wander drops to about a quarter, a bar appears and empties in about 4 s, then the wander swells for about a second, then the bar refills and the wander returns to the stance amplitude.
- Release the checkbox mid-hold: refill starts, no exhale.
- Sword out: no extra calm, bar refills if it was low.
- Swim under and empty the oxygen meter: that bar is unchanged, and Steady aim still only affects the crosshair.
- Press every bound key and pad button: none of them steady the aim.

## Out of scope

A real binding, fatigue, brace, progression, prefs, and any change to drown breath.
