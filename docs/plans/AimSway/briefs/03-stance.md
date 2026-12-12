# 03 — Stance

| | |
|---|---|
| Branch | `aim/stance` |
| Base | main after `aim/sway` |
| Needs | step 2 |
| Plan | `docs/plans/AimSway/PLAN.md` |

## Goal

Sway amplitude follows how the body is moving. Still and crouch calm it. Run and air enlarge it. Recoil kick, look speed, and the boom do not change.

You can feel this on the sway from step 2. Do not ship the multipliers at 1.

## Current code

- `sampleSway` already takes `stanceScale` and step 2 passes 1.
- After the motor tick, `PlaySession::tickPawn` has `motor->state()` (`PlayerMoveState` in `Character/PlayerMotor.h`) and `motor->velocity()`. `m_rt.sprintApplied` is already set for this tick.
- States: `Grounded`, `Jumping`, `Falling`, `Swimming`, `Dodge`, `Crouch`, `WallRun`, `Hang`.
- Walk speed is 3.6 m/s, crouch 1.6, sprint 7. A still threshold of 0.25 m/s sits under a real step and above noise.

## Add

- `Play/AimPosture.h` — header-only.
  - `enum class AimPosture { Still, Walk, Run, Crouch, Air }`
  - `struct AimPostureInput { PlayerMoveState state; bool sprint; float horizontalSpeed; }`
  - `struct StanceTuning { float still, walk, run, crouch, air; }` with the plan defaults 0.55, 1, 1.65, 0.40, 1.85.
  - `AimPosture classifyAimPosture(const AimPostureInput&)`
  - `float stanceScale(AimPosture, const StanceTuning&)`
- `UnitTests/Play/AimPostureTests.cpp`

## Change

- `parseAimTuning` — read `stance`. Each value clamps to [0, 3]. A missing key keeps that field's default.
- `content/weapons/aim.json` — add the `stance` object from the plan.
- The sway sample call — pass `stanceScale(classify(...), tuning)`.
  - Speed is the horizontal length of `motor->velocity()` after `motor->tick`. No motor: `Still`.
  - `Crouch` → Crouch, moving or not.
  - `Jumping` or `Falling` → Air.
  - `Dodge` or `WallRun` → Run.
  - `Swimming` → Walk. There is no swim multiplier in this step.
  - `Hang` → Still.
  - `Grounded` and `sprintApplied` → Run, even while speed is still catching up.
  - `Grounded` and horizontal speed ≥ 0.25 → Walk.
  - else Still.
- The 0.25 m/s threshold is a named constant on `AimPosture.h`, `kAimStillSpeed`.

## Rules

- Stance multiplies sway only. It does not multiply the recoil impulse, spread, or move speed. `AimStance::speedScale` is untouched.
- Classification is a pure function of the input struct. The session code only fills the struct.
- Crouch wins over sprint. A crouched player is Crouch even if `sprintApplied` was true earlier in the tick. Read the state after the motor tick; the motor is what decides crouch.

## Tests

| Test | Asserts |
|---|---|
| `AimPosture.GroundedSpeed` | Speed 0 → Still. Speed 0.24 → Still. Speed 0.25 → Walk. Sprint → Run at speed 0. |
| `AimPosture.CrouchWins` | Crouch state, any speed, sprint true → Crouch. |
| `AimPosture.AirAndMappedStates` | Jumping and Falling → Air. Dodge and WallRun → Run. Swimming → Walk. Hang → Still. |
| `AimPosture.Scales` | Shipped tuning: Still 0.55, Walk 1, Run 1.65, Crouch 0.40, Air 1.85. |
| `AimSway.StanceScalesAmplitude` | Scale 0.40 yields 0.40 of the scale-1 sample, same `t`. |
| `AimTuning.ParsesStance` | Shipped block parses. A value of 9 clamps to 3. |

Linux: add `AimPostureTests.cpp` to `TESTS`.

## Play check

Sandbox and Editor Play, rifle out, step 2's wander already visible.

- Stand: calmer than a walk.
- Walk: the step 2 amplitude.
- Sprint: visibly larger. Jump: larger again. Crouch: the calmest, including a crouch-walk.
- Scope while crouched: ads scale and crouch both apply (0.45 × 0.40 of the raw noise).
- Hip recoil kick size matches step 1. A sprint does not make the kick bigger.
- Swim: wander matches a walk, and the oxygen bar is unchanged.

## Out of scope

A separate crouch-walk or swim multiplier, brace, hold-aim, movement speed changes.
