# 09 — First-person scoped view with a full-screen mask

| | |
|---|---|
| Branch | `aim/first-person-scope` |
| Base | main (after 05, 06, 08) |
| Phase | P1 Aim feel |
| Size | L (about 700 lines + tests) |
| Needs merged first | `05 offset-recoil`, `06 sway-and-reticle`, `08 ads-curve-sensitivity` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

When scoped with a ranged weapon, blend the camera from the third-person shoulder boom to a first-person eye at the head, hide the player's body model, and draw a full-screen scope mask (black outside a circle, thin reticle, fine ring). Picture-in-picture is out of scope; keep the draw behind `scopeRender` so it can be added.

## Current code (verified)

- Camera is third person: `solveShoulderCamera` (`Play/ShoulderCamera.h:49`); `aim` shortens the boom and steps in toward the sights (`:~60-80`). Lean offsets via `leanShoulderEye`; swim via `solveSwimCamera`.
- The player entity's `ModelComponent` is the visible body; hide spots already hide it via `showBody` (`Play/Facility.cpp`, CR). There is no rifle/viewmodel mesh in the repo (only a sword); `content/scenes/viewmodel.json` is a lighting studio, not a viewmodel. So v1 hides the whole body.
- `drawAimVignette` (`Play/CombatHud.h:66`) is the existing edge darkening.

## Changes

### Add

- `Play/FirstPersonView.h` — header-only: `struct FirstPersonTuning { float blendSeconds = 0.25f; float eyeHeight = 1.45f; float eyeForward = 0.10f; float maskRadius01 = 0.42f; bool hideBody = true; }`, `bool wantFirstPerson(float adsShaped, bool ranged, float swimPose)`, `ShoulderView blendFirstPerson(const ShoulderView& thirdPerson, const ShoulderView& firstPerson, float blend)`, `float stepBlend(float blend, bool wantFp, float wallDt, const FirstPersonTuning&)`.
- `UnitTests/Play/FirstPersonViewTests.cpp` (Linux).

### Change

- `Play/PlaySession.h/.cpp` — `PlayRuntime::fpBlend`. In `tickCamera`: `wantFp = aim.shaped() > 0.5 && ranged weapon && !swimming (swimPose < 0.05)`; `fpBlend = stepBlend(.., m_tickClocks.wall)` (real time); eye = `xf->position + (0, eyeHeight, 0)` (the motor already lowers the entity root when crouched; `solveShoulderCamera` ignores `crouched` for the same reason, `ShoulderCamera.h:52`), with the same `leanShoulderEye` offset applied, aim point = eye + look; blend the final `ShoulderView` between third person and first person by `fpBlend`.
- Body visibility: single owner. New `PlaySession::syncBodyVisible()` sets `ModelComponent.visible = !hiddenIn && fpBlend < 0.5`. `Play/Facility.cpp` `showBody` stays authoritative while hiding (it runs earlier in the tick; read `facility().hiddenIn.valid()` in `PlaySession`, which is E+CR so reading CR is allowed there).
- `Play/AimHudState.h` — add `fpBlend`, `maskRadiusPx`. `Play/CombatHud.h` — add `drawScopeMask(const AimHudState&)`: full-viewport black minus a circle (use `AddConvexPolyFilled` quads or a 4-rect + circle-cutout using `PathArcTo` polygons; no texture), a 1 px reticle line pair, and a thin ring; alpha = `fpBlend`.
- `Play/AimTuning.*`, `content/weapons/aim.json` — `view.{adsView: "firstPerson" | "shoulder", blendSeconds, eyeHeight, eyeForward, maskRadius, hideBody}`. Ship `adsView: "shoulder"` in this PR so merging changes nothing; Travis flips it to `firstPerson` in PR 23 after a hands-on look. The brief for PR 23 includes that flip.
- `scripts/linux-tests/run.sh` — add the test file.

## API, behavior and data

FP eye = `root + (0, eyeHeight, 0) + look·eyeForward`; the same `lookYaw/lookPitch + κ·offset` drive both views, so recoil/sway from PR 05/06 apply unchanged. `HostAttackRules::eyeHeight` is 1.4 (`Play/HostAttack.h:46`), used for host line of sight; keep `eyeHeight` within 0.2 of it. Check `Camera3D::GetNearZ()`: if the near plane clips the face or weapon, lower it only while `fpBlend > 0`.

### JSON keys

```
"view": { "adsView": "shoulder", "blendSeconds": 0.25, "eyeHeight": 1.45, "eyeForward": 0.10, "maskRadius": 0.42, "hideBody": true }
```

### Rules

- Real-time blend: bullet time must not make the camera snap or crawl (clock model).
- Never leave the body hidden after leaving first person or after loading a save: `resetPawn` restores visibility.
- No change when `adsView` is `shoulder`: tests assert the old output.
- The mask is a HUD draw in `Play/CombatHud.h`; `check-layering.ps1` R5 allows it.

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
| `FirstPersonView.BlendZeroIsThirdPerson` | blend 0 returns the third-person view unchanged. |
| `FirstPersonView.BlendOneIsEye` | blend 1 returns the first-person view (eye, aim) exactly; blend 0.5 is the midpoint. |
| `FirstPersonView.StepBlendRunsInRealSeconds` | blend reaches 1 after `blendSeconds` of wall time regardless of the player clock. |
| `FirstPersonView.WantFirstPersonRules` | Only true when `adsShaped > 0.5`, a ranged weapon is equipped and `swimPose < 0.05`. |
| `FirstPersonView.SwimmingDisablesFp` | swimPose ≥ 0.05 forces wantFp false (in the pure `wantFirstPerson(...)` helper). |
| `PlaySession.BodyHiddenWhenFpAndNotWhenLeft (MSVC)` | after scoping, `ModelComponent.visible` is false; after unscoping it is true. |
| `PlaySession.HideSpotKeepsBodyHidden (MSVC)` | while `hiddenIn` is valid the body stays hidden at fpBlend 0 and returns after leaving. |

## Windows / MSVC manual checks

- Scope in with the rifle: camera glides to eyes, body vanishes, mask appears; unscope: reverses with no pop.
- Crouch, lean (Q/E), jump, climb, ladder, swim edge: camera never ends in the floor or inside the head; near plane does not clip against walls when leaning.
- Step into and out of a hide spot while scoped and not: body visibility always correct.
- Window sizes 1280×720 to 4K and 21:9: the mask circle stays round and centered.
- Run the GPU timeline or frame counter: the mask adds < 0.1 ms.

## Out of scope

- PiP scope. A rifle viewmodel mesh. Glint flare (PR 18). Hip-fire first person.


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
