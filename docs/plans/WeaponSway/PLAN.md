# DarkEngine6 plan: weapon sway, aiming, scope zoom and bullet time

Prepared by CodingBot · Principle Programmer for Travis Johnston. Dec 10, 2026 (Pacific).
Research source: `/workspace/weapon-sway-aiming-course.md` (Revision 3) and `/workspace/weapon-sway-aiming-cheatsheet.md`.
Verified against `DarkenedGit/DarkEngine6` `main` = `0e45b3a` (fresh clone `/workspace/de6-sway-plan-src`, unmodified). Nothing was committed, pushed or opened; `/workspace/DarkEngine6` was not touched.

## 1. Summary

Add aim physics to DarkEngine6 as engine code shared by Crisper and the second game: an **aim offset** (recoil kick that recovers, idle sway, breath), a **shared reticle** that shows where the bullet goes, **ADS** with an ease curve and FOV-correct sensitivity, a **first-person full-screen scope** with a mask, hide-spot aiming, a **pistol** on its own weapon slot with its own archetype, first-class **gamepad** look, **hold breath / fatigue / stance / brace**, a data-driven **progression** resolver (skill + mutations + mod seam), **hit markers**, **scope glint** that guards react to, and **bullet time** as the Focus mutation, with its own clocks, caps and meter.

Design stance for safe shipping:

- **Everything ships neutral first.** PRs 05-19 add systems with JSON defaults that reproduce today's feel (sway 0, glint 0, `adsView: shoulder`, kick permanent). PR 23 flips the JSON to the researched values after you have played it. Each switch can be reverted in data.
- **Three clocks, one rule per consumer** (section 4). Bullet time scales the world by `s` and gives the player `k × world`, capped so `k·s ≤ r_max`.
- **Engine owns behavior.** One shared HUD helper, one `PlaySession` path, plain-value seams to Crisper-tagged code.
- **24 PRs**, small and sequential, each with a self-contained brief you can paste into Grok Heavy. Briefs never push or open PRs.

**C++ standard:** CMake and AGENTS.md say **C++23**; the Linux test harness builds **C++20** (`-fno-exceptions -Werror`, g++ 13+). New pure-logic headers stay C++20-clean. No new libraries or CMake edits (sources are globbed). Linux baseline on main: 346 tests, 47 suites pass.

**Where main stands:** 0 commits ahead of `0e45b3a`. See section 9 for what the research got wrong or missed.

## 2. Decisions this plan relies on

| ID | Decision (Travis) | Plan |
|---|---|---|
| D1 | Bullet time is a mutation ability, unlocked later, with a meter | 20 controller and meter, 21 Focus tiers as upgrades; no tier prerequisites at this time, values stay placeholders (decided Dec 10 2026, Q7) |
| D2 | Aim and fire at `k` × world time; movement/physics/world stay on world time; hit-stop and ramp on real time | Clock model below; 02 clocks, 20 controller; hit-stop moves to wall time in 02 |
| D3 | Rifle and gun scope zoom is first person; at least rifle and pistol | 09 first-person scope; 11 pistol on its own slot 3 (decided Dec 10 2026, Q5). **Conflict:** DE6 has no pistol (see Conflicts) |
| D4 | Aim improves through practice, mutations and mods | 16 resolver: Shoot skill scalars, mutations via `mods`; mods (faster muscle tissue, nerve-steadying drugs) are stat modifiers on the same seam, data shape only (decided Dec 10 2026, Q2) |
| D5 | Engine-level, shared by Crisper and the second game | Everything in `Play/`, `AI/`, `Character/`, `Weapons/`; data in content JSON, per-game overlay replaces the file |
| D6 | Focus mutation owns bullet time; tiers raise `k` and meter capacity | 20 `tiers[]` (`kTarget`, `meterSeconds`), 21 three tier upgrades |
| D7 | Faster than real time allowed via per-tier `r_max` | `clampPlayerK` (01), tier `maxRatio` (20) |
| D8 | Guards react to scope glint, not raising-scope noise | 18; no stimulus on raise; course 4.13's ADS sound stimulus is dropped |
| D9 | From hiding spots: choose hip-fire or right-click scope | 10; braced modifier size is [tune] |
| D10 | Gamepad first-class; aim assist not designed | 12 curve, deadzone, sensitivity, identity seam `applyAimAssist`; aim assist listed open |
| D11 | Full-screen scope with a mask; PiP later | 09 (`scopeRender` kept as a switch) |
| D12 | Hold-breath meter on real time | 13, wall dt only. Focus and hold breath stay unbound; debug/test path drives them (decided Dec 10 2026, Q8) |
| D13 | Shoot XP on hits (wolves, destructibles, through cover) | 04, with a hit-target-kind seam; destructibles are windows and similar, and count for Shoot XP once they exist; penetration is future work (decided Dec 10 2026, Q1) |
| D14 | Own caps for shots per real second and look sensitivity when `k·s > 1` | 01 (`FastPlayerCaps`), 20 (global plus per-tier override), 02 and 20 wiring |

### Answers from Travis (Dec 10 2026)

These replace the former open questions 1–8.

| Q | Travis's answer (Dec 10 2026) | Plan |
|---|---|---|
| Q1 | Destructibles are things like windows. Bullet penetration will come eventually, but not in this plan. Shoot XP counts hits on destructible targets once they exist. | PR 04 adds a hit-target-kind seam (`HitTargetKind`: `None`, `Actor`, `Destructible`, plus `throughCover` for later penetration). XP counts `Actor` and `Destructible`. Destructibles and penetration are future work; no penetration code in this plan. |
| Q2 | Mods are things like faster muscle tissue, or drugs that steady the nerves. They are stat modifiers on the same seam as mutations. | PR 16 names both examples and adds a mod source (`setAimModEffects`) that uses the upgrade `mods` / `UpgradeEffects` shape. Data shape only, no content. |
| Q3 | Bullet time is solo only. | Decided: bullet time is gated to `NetRole::Idle` (PR 20). |
| Q4 | Yes, scope glint can reveal a hidden player, at the planned ×0.5. | Decided: `hiddenScale 0.5` (PR 18). |
| Q5 | The pistol gets its own slot, not an archetype swap. | PR 11 reworked: loadout slot 3, `weapon_4` on Digit4, net report mapped to `NetWeaponSlot::Projectile`, save accepts slot 3, HUD pistol cell. |
| Q6 | Loosen the scoped recoil clamp so the configured 0.35 is honored. Clamp bounds configurable in JSON. Recoil is modified by many factors later through the stats seam. | PR 05 clamps to `recoilClamp` in `weapons.json` (default 0.10..1.0). Scoped shots kick ×0.35 (a visible change). The Shoot skill scalar keeps its own 0.70 floor. PRs 14 and 16 compose factors before the clamp. |
| Q7 | No tier prerequisites for Focus at this time. The values stay placeholders. | PR 21 keeps tiers independent; PR 20 values stay [tune]. |
| Q8 | Do not bind Focus or hold breath to any keys or buttons yet. | PR 12 defines the actions `focus` and `hold_breath` unbound and adds a debug override. PRs 13, 20, 21 and 23 trigger them through the debug checkboxes or a direct call, not a key. |

### Conflicts and gaps between the research / your decisions and the code

1. **Pistol does not exist (D3).** `WeaponLoadout` has one projectile slot; `content/items/core.items.json` has no pistol; `Play/HostAttack` validates ranged requests against rifle numbers (`rifleRange`, `rifleFlightTicks`, damage, shared 0.30 s cooldown). Travis decided on Dec 10 2026 (Q5) that the pistol gets its **own slot**. PR 11 adds loadout slot 3 for the pistol (slots stay 0 melee, 1 rifle, 2 throwable, 3 pistol), `weapon_4` on Digit4, a `pistol` item, and its own cooldown and shots. Slot 3 keeps `WeaponKind::Projectile`, and `publishLocalWeaponSlot` reports it to the host as `NetWeaponSlot::Projectile`, so the net protocol and `HostAttack` do not change. Pistol damage and range are clamped to the rifle's, and its cooldown is ≥ the host floor, so the rifle-keyed host checks stay valid. No gamepad weapon-select button exists for any weapon today.
2. **No rifle or gun model (D3, D11).** The repo has a sword mesh only; `content/scenes/viewmodel.json` is a lighting studio, not a viewmodel. The research's "hide the head in first person" becomes "hide the whole body model" in PR 09; the scope mask and reticle carry the view until art exists.
3. **No destructibles or penetration (D13).** Targets are entities with `HittableComponent`; terrain and solids are not targets, and no round passes through cover. PR 04 awards XP on a hit whose target kind is `Actor`, with a ledger, and adds a hit-target-kind seam (`HitTargetKind`, `throughCover`) so hits on destructibles (windows and similar) count once they exist. Travis decided this on Dec 10 2026 (Q1). Bullet penetration is future work and is not implemented in this plan. "Through cover" does not gate XP.
4. **Scoped recoil 0.35 is really 0.70.** `ProjectileWeapon::punchRecoil` clamps the scale to [0.70, 1.0] (`kRecoilScaleMin`) and `fire()` clamps cooldown to [0.85, 1.0]. The research assumed 0.35 works. Travis decided on Dec 10 2026 (Q6) to loosen the clamp so 0.35 is honored: PR 05 reads the clamp bounds from `recoilClamp` in `weapons.json` (default 0.10..1.0), and later recoil factors come through the stats seam (PR 16) and are clamped once. Scoped shots then kick ×0.35, a visible change. New Focus/fire-cap cooldowns bypass the cooldown clamp (`raiseCooldownTo`).
5. **ADS noise stimulus (course 4.13) conflicts with D8.** Dropped.
6. **Bullet time in net sessions (D2, D7).** A host slow-down slows peers, and host validation assumes 20 Hz real cadence. The plan gates bullet time to `NetRole::Idle`. Travis decided on Dec 10 2026 (Q3) that bullet time is solo only.
7. **D9 versus layering.** Hiding state lives in Crisper-tagged `Play/Facility.*`. Generic aim code receives a plain `bool hidden`/`AimSource` from `PlaySession` (E+CR). Aiming from a hide spot needs the `PlaySession.cpp:1104` change (PR 10); firing from hiding already works because only `canSteer` gates attacks.
8. **Research sketches use `std::expected`.** The Linux harness compiles C++20 and AGENTS.md says no exceptions; use `bool` + out-parameter or `std::string* error`.
9. **Gamepad deadzone.** The research quotes 0.15; DE6 hard-codes a 0.2 radial deadzone (`Input/Input.cpp:31`) and has no curve or sensitivity setting. PR 12 adds all three (default 0.15 inner on look axes only).
10. **"Mods" (D4).** DE6 has no weapon-mod concept (README "mod" means content packages). Travis decided on Dec 10 2026 (Q2) that mods are things like faster muscle tissue or nerve-steadying drugs: stat modifiers on the same seam as mutations. PR 16 defines that data shape and ships no mod content.
11. **`PlayHost::frozen` is dead.** Never written anywhere in the tree; the plan leaves it in place and does not rely on it.
12. **Mouse look ignores the sim scale today** (only the pad does). PR 02 scales mouse look by the frame `k·s`, which is a visible change when the dev slider is not 1×.

## 3. Phases

| Phase | PRs | Goal | Exit criteria |
|---|---|---|---|
| **P0 Foundations** | 01–04 | Pure math and clock types, wired clocks, data-driven aim, XP on hits. **No gameplay feel change** except hit-stop wall time and mouse scaling at dev scale ≠ 1 | Linux harness green (baseline 346 + new), Windows UnitTests green, `check-layering` clean; hands-on: Sandbox plays exactly as before at scale 1 |
| **P1 Aim feel** | 05–19 | Offset recoil, sway and shared reticle, shake, ADS curve, first-person scope with mask, hide-spot aim, pistol, gamepad, breath/fatigue/stance, brace, spread shaping, progression stats, hit feedback, glint, prefs. **All shipped neutral** (legacy values, sway 0, glint 0, `adsView: shoulder`) so each PR can merge without changing feel | Each PR: its tests; both apps verified; neutral build identical to P0. Together: every research module exists and is tunable by JSON only |
| **P2 Bullet time** | 20–22 | Focus controller, mutation tiers, audio and HUD polish | Tier override in Sandbox slows the world while aim, fire rate and look stay at `k·s` (≈ real time); caps hold at `k·s > 1`; no bullet time in net; meters on wall time; pause freezes meters |
| **P3 Tuning and docs** | 23–24 | Switch JSON to researched values after hands-on, then land the design doc | Travis signs off the feel; `Play/DESIGN-aim.md` Accepted; README updated |

Recommended merge order is numeric. Independent branches that can be built in parallel once their needs are merged: 03 ∥ 04 ∥ 07 ∥ 17 (after 01/02 as listed), 11 ∥ 12, 14 ∥ 17. If a PR is stacked on an unmerged parent, remember this repo keeps branches after merge: retarget the child to `main` before merging it, or open a catch-up PR.

## 4. Clock model as implemented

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

Order inside one frame (apps unchanged): app calls `scaleDt(wallDt)` → controller step on wall time → effective scale → world dt (hit-stop) → `FrameClocks` captured → app calls `tickSimulation(worldDt)` → per tick: `AimClocks` built, `tickPawn(world)` (look, ADS, offset, sway, spread read the player clock), `tickCamera()` on the last tick, `tickWorld(world)` (loadout split: cooldown on player dt, flight on world dt).

## 5. Ordered PR list

| # | Branch | Phase | Size | Needs | Title |
|---|---|---|---|---|---|
| 01 | `aim/core-math` | P0 | S | — | Aim math primitives and the clock type |
| 02 | `aim/frame-clocks` | P0 | M | 01 | Frame clocks: real, world and player time in PlaySession |
| 03 | `aim/tuning-data` | P0 | M | 01 | Aim tuning data: content/weapons/aim.json and AimStance on archetypes |
| 04 | `aim/shoot-xp-on-hit` | P0 | S | — | Shoot XP on hit, with a per-target ledger |
| 05 | `aim/offset-recoil` | P1 | M | 02, 03 | Aim offset: recoil climb plus recovering kick, fire from the aim ray |
| 06 | `aim/sway-and-reticle` | P1 | M | 05 | Idle sway, breathing, and a shared reticle HUD |
| 07 | `aim/rotational-shake` | P1 | S | 02 | Camera shake: trauma-squared rotation on real time |
| 08 | `aim/ads-curve-sensitivity` | P1 | S | 02, 03 | ADS ease curve, tan-ratio sensitivity, minimum raise time |
| 09 | `aim/first-person-scope` | P1 | L | 05, 06, 08 | First-person scoped view with a full-screen mask |
| 10 | `aim/hiding-spot-aim` | P1 | S | 06 | Aim and fire from hiding spots (hip-fire or scope) |
| 11 | `aim/pistol-slot` | P1 | L | 03 | Pistol: its own weapon slot, with host limits |
| 12 | `aim/gamepad-look` | P1 | M | 02, 08 | Gamepad look: radial deadzone, response curve, sensitivity |
| 13 | `aim/breath-fatigue-stance` | P1 | M | 06, 12 | Hold-breath meter, fatigue, and stance sway multipliers |
| 14 | `aim/brace-probe` | P1 | M | 13 | Brace: lean the rifle on a surface for steadier aim |
| 15 | `aim/spread-bloom-first-shot` | P1 | M | 05, 13 | Spread shaping: gaussian, bloom, rested first shot, recoil pattern, seeded RNG |
| 16 | `aim/progression-stats` | P1 | L | 13, 15 | Aim progression: skill, mutation and mod stats with floors and caps |
| 17 | `aim/hit-feedback` | P1 | M | 04 | Hit markers: hit, kill and head marker feedback |
| 18 | `aim/scope-glint` | P1 | L | 09 | Scope glint: guards react to light on the lens, not to raising the scope |
| 19 | `aim/prefs-accessibility` | P1 | L | 07, 12, 13 | Aim preferences and accessibility: sensitivity, hold/toggle, shake, sway reduction |
| 20 | `aim/bullet-time-core` | P2 | L | 02, 05, 06, 07, 08, 12, 13, 15, 19 | Bullet time core: controller, clocks, caps, gating and HUD meter |
| 21 | `aim/focus-mutation-content` | P2 | S | 16, 20 | Focus mutation: tiers as upgrades |
| 22 | `aim/bullet-time-audio-polish` | P2 | M | 20 | Bullet time audio, HUD timers and physics audit |
| 23 | `aim/feel-pass` | P3 | S | 06, 08, 09, 13, 14, 15, 16, 18 | Feel pass: switch the shipped data from legacy-neutral to the researched values |
| 24 | `aim/design-docs` | P3 | S | all | Design doc, README and skills-doc updates |

Size: S under about 250 lines of non-test code, M about 250-500, L over 500. Tests are extra.

### Data files

| File | Introduced | Holds | Override |
|---|---|---|---|
| `content/weapons/aim.json` | 03 (grows through 18) | per-weapon archetypes (ADS, spread, recoil, sway, view, stance, brace, breath, fatigue), top-level `shake`, `hiding`, `progression`, `feedback` | whole-file overlay replace per game |
| `content/player/look.json` | 12 | gamepad stick curve, deadzone, rates, mouse count sensitivity | same |
| `content/player/bullet-time.json` | 20 | ramp, meter, tiers (`scale`, `kTarget`, `maxRatio`, `meterSeconds`, `regenSeconds`), `fastCaps`, audio | same |
| `content/ai/scope-glint.json` | 18 | glint weight, cone, sun limits, hidden scale | same |
| `content/weapons/weapons.json` | 05, 11 | 05 adds top-level `recoilClamp` (`min` 0.10, `max` 1.0); 11 adds the `pistol` entry (damage, range, reachSlack) | same |
| `content/skills/skills.json` | 04, 16 | shoot XP repeat keys; `swayScale`, `adsTimeScale` scalars | same |
| `content/upgrades.json` | 16, 21 | `steady_hands`, `focus_1..3` (via `mods`) | same |
| `content/items/core.items.json` | 11 | adds the `pistol` item (not in the starting kit) | same |
| `content/entities/player.entity.input.json` | 11 | adds `weapon_4` on Digit4; `focus` and `hold_breath` stay unbound (Q8) | same |
| `%LOCALAPPDATA%/DarkEngine6/settings.json` | 19 | player prefs under `"aim"` next to `masterVolume` | user file |

### Deferred (not in these 24 PRs)

Picture-in-picture scope; look lag/inertia; Dead Eye-style marking; aim assist; wolf scent counterpart; mod content (tissue, drugs) and how mods are acquired; per-weapon host table; pistol gamepad select; binding Focus and hold breath; destructible objects and bullet penetration (seam only in PR 04); lamp and flashlight glints (sun only in v1); rifle/pistol viewmodel meshes and animation; bullet time over the network; scope-sway-aware NPC shooters; Sandbox2D (a 2D sim, out of scope).

## 6. PR details

Each section below is a summary. The full self-contained brief (current code, rules, repo rules, verify commands) is in `briefs/NN-<slug>.md`. A test marked **(MSVC)** only builds in the Windows UnitTests target; every other test is pure logic that must also be added to `scripts/linux-tests/run.sh`.

### PR 01 — Aim math primitives and the clock type

- **Branch** `aim/core-math` · **Base** main · **Size** S (about 300 lines + tests) · **Needs** — · **Brief** `briefs/01-core-math.md`
- **Goal.** Add the pure, header-only building blocks every later PR uses: exact critically damped spring, frame-rate-independent decay, deterministic gradient noise, FOV sensitivity ratios, and the `AimClocks` value type with the k-clamp and the two fast-tier caps. Nothing is wired into play yet, so there is no behavior change.
- **Add**
  - `Play/AimMath.h` — header-only. `expDecayFactor(dt, halfLife)`, `struct Spring1 { float x = 0, v = 0; }`, `criticalSpringStep(Spring1&, goal, halfLife, dt)`, `struct AimAngles { float yaw = 0, pitch = 0; }`, `gradientNoise1D(t,…
  - `Play/AimClocks.h` — header-only. `AimClock` enum, `AimClocks`, `FastPlayerCaps`, `clampPlayerK`, `cappedFireCooldown`, `cappedSensitivityMultiplier`, `makeAimClocks`, `FrameClocks` (the per-frame record `scaleDt` will fill in …
  - `UnitTests/Play/AimMathTests.cpp`, `UnitTests/Play/AimClocksTests.cpp`.
- **Change**
  - `scripts/linux-tests/run.sh` — add the two test files to `TESTS` (the harness fails a run when a listed file is missing, so add them in this PR, not before).
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimMath.CriticalSpringMatchesAcrossFrameRates` | Unit step to goal 1 with halfLife 0.1; sample x at t = 1 s using 30, 60, 144 Hz and one 0.25 s hitch followed by fixed steps. All agree within 1e-4. |
  | `AimMath.CriticalSpringErrorAtHalfLifeIsAnalytic` | x(h) − goal equals the initial error × 0.25·(1 + 2·ln2) ≈ 0.5966 within 1e-3 (critical damping, v0 = 0). |
  | `AimMath.CriticalSpringNeverOvershoots` | From x = 0, v = 0, goal 1: x stays in [0, 1] at every step for halfLife 0.05..1 and dt 1/240..0.25. |
  | `AimMath.CriticalSpringCarriesVelocity` | Non-zero v0 is honored: with goal = x0 and v0 > 0 the state moves forward then returns; \|x − goal\| < 1e-3 after 10 half-lives. |
  | `AimMath.ExpDecayIsFrameRateIndependent` | 60 steps of 1/60 s give the same remaining fraction as one 1 s step within 1e-5. |
  | `AimMath.DegenerateInputsAreIdentity` | NaN dt, negative dt, zero or negative halfLife leave state unchanged (or snap to goal for halfLife ≈ 0). |
  | `AimMath.NoiseIsDeterministicAndBounded` | 10 000 samples in [−1, 1]; same (t, seed) gives bit-identical output; two seeds differ somewhere. |
  | `AimMath.NoiseIsContinuous` | \|n(t + 1e-3) − n(t)\| < 0.02 over 10 000 random t. |
  | `AimMath.FbmStaysBounded` | `fbmNoise1D` with 1..4 octaves stays in [−1, 1]. |
  | `AimMath.TanRatioSixtyToFortyTwo` | `tanFovRatio(42°, 60°)` ≈ 0.6649 within 1e-3; `fovRatio` = 0.70. |
  | `AimClocks.PlayerClockIsKTimesWorld` | makeAimClocks(wall 0.016, world 0.004, s 0.25, kTier 2, rMax 1) gives k 2, player 0.008, playerOverReal 0.5. |
  | `AimClocks.KIsCappedByTierRatio` | s 0.25: kTier 10 with rMax 1 gives k 4 (real-time aim); with rMax 1.5 gives k 6 and k·s = 1.5. |
  | `AimClocks.KIsOneOutsideBulletTime` | s = 1 and s = 8 both give k = 1 regardless of kTier. |
  | `AimClocks.CapUsesTheRampedScale` | s = 0.5 (mid-ramp), rMax 1: kMax = 2, so kTier 4 clamps to 2. |
  | `AimClocks.SensitivityCapOnlyAboveOne` | playerOverReal 0.5 with cap 1.2 returns 0.5; 2.0 returns 1.2; cap 0 returns 2.0. |
  | `AimClocks.FireCapOnlyAboveOne` | cap 8 shots per real second: playerOverReal 0.5 returns the input cooldown; 1.5 returns at least (1/8)·1.5 player seconds. |
  | `AimClocks.NonFiniteInputsFallBack` | NaN s, negative kTier, zero rMax all return k = 1 and finite clocks. |

- **Windows/MSVC manual checks**
  - None. The PR adds headers and tests only. Confirm `UnitTests.exe --gtest_filter=AimMath.*:AimClocks.*` passes on MSVC (float semantics differ from g++ at -O1 only in the last ulp; the tolerances above allow for it).

### PR 02 — Frame clocks: real, world and player time in PlaySession

- **Branch** `aim/frame-clocks` · **Base** main (after 01 merges) · **Size** M (about 350 lines + tests) · **Needs** 01 · **Brief** `briefs/02-frame-clocks.md`
- **Goal.** Make the three clocks real in `PlaySession` while `k = 1` and the only scale source is the dev slider. Look sensitivity, ranged cooldowns and hit-stop read the right clock. The visible changes are exactly two, both only when the dev slider is not 1×: mouse look now scales with the sim scale (today only the pad does), and hit-stop lasts the same wall time at every scale.
- **Add**
  - `UnitTests/Play/PlayLookTests.cpp` (Linux-testable; add to `scripts/linux-tests/run.sh`).
- **Change**
  - `Play/PlaySession.h` — `PlayRuntime` unchanged. `PlaySession`: add `const FrameClocks& frameClocks() const`, `const AimClocks& tickClocks() const`, private `FrameClocks m_frameClocks`, `AimClocks m_tickClocks`, `float m_bulletK…
  - `Play/PlaySession.cpp` — `scaleDt`: clamp wall dt to `kSimFrameMaxSeconds`; compute `s = clamp(m_simTimeScale, min, max)`; `world = planSimTicks(wall, s).total`; decay `shake`/`shakeTime` exactly as today (world seconds before …
  - `Play/PlayLook.h` — `accumulatePlayLook` gains `float mouseRatio` (frame value `k·s`, after the sensitivity cap) and the pad term uses the **player dt**. Keep `kMouseSens`/`kPadLook` as the header defaults (PR 12 moves them to …
  - `Play/PlaySession.cpp` `tickPawn` — pass `mouseRatio = cappedSensitivityMultiplier(frameKs, m_fastCaps)` and `m_tickClocks.player` to `accumulatePlayLook`. Every other `dt` use in `tickPawn` stays on the world dt it receives (m…
  - `Weapons/ProjectileWeapon.h/.cpp` — add `tickCooldownOnly(float playerDt)` and `tickFlight(float worldDt, const WeaponWorldQuery&)`; keep `tick(dt, world)` = both, so NPC loadouts and existing tests are unchanged.
  - `Weapons/WeaponLoadout.h/.cpp` — add `tickSplit(float playerDt, float worldDt, const WeaponWorldQuery&)`: melee ticks on **world** dt, projectile uses the split pair. PR 11 later adds a second ranged weapon (the pistol, slot 3)…
  - `Play/PlayerCombat.cpp` `tickPlayerLoadout` — call `tickSplit(runtime-owned player dt, dt, query)`. Because `tickWorld` receives the world dt, read the player dt from a new `PlayRuntime::playerDt` field that `tickPawn` writes f…
  - `UnitTests/Play/PlaySessionTests.cpp` — rename `SimTimeScaleStretchesHitStop` to `HitStopCountsRealSeconds` and assert the new behavior (see tests). `UnitTests/Play/PlaySessionTimerTests.cpp` — `HitStopSlowsOneShot` keeps passi…
- **Unit tests**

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

- **Windows/MSVC manual checks**
  - Sandbox dev slider at 0.25×: mouse turn speed is now ≈ ¼ (it used to ignore the slider) and matches pad turn speed; at 1× nothing changes.
  - Heavy hit with the slider at 0.25×: hit-stop lasts the same wall time as at 1× (the old build stretched it 4×).
  - Rifle fire cadence and ADS raise time at 0.25× are unchanged from before (both are world time while k = 1).
  - Editor Play (F12) shows the same behavior as Sandbox.
  - 8× slider: no frame spikes; look still smooth.

### PR 03 — Aim tuning data: content/weapons/aim.json and AimStance on archetypes

- **Branch** `aim/tuning-data` · **Base** main (after 01; independent of 02) · **Size** M (about 400 lines + tests) · **Needs** 01 · **Brief** `briefs/03-tuning-data.md`
- **Goal.** Move the aim constants out of `AimSettings` defaults into a data file with one archetype per weapon, keyed by weapon id, with header defaults for every key. Defaults reproduce today's behavior exactly, so this PR is feel-neutral. Later PRs add keys to the same file.
- **Add**
  - `Play/AimTuning.h` — `AimArchetype`, `AimTuning`, defaults, `const AimArchetype& AimTuning::forWeapon(std::string_view id) const` (falls back to `rifle`).
  - `Play/AimTuningParse.cpp` — `bool parseAimTuning(std::string_view json, AimTuning& out, std::string* error)`: pure, no file access. Unknown keys are ignored; wrong types keep the default and append to `error`; out-of-range valu…
  - `Play/AimTuningLoad.cpp` — `bool loadAimTuning(AimTuning& out)` using `resolveContentFile(kAimTuningPath)` with `kAimTuningPath = "weapons/aim.json"`, `readTextFileCapped`, then `parseAimTuning`; log with `DE_LOG_WARN(LogCatego…
  - `content/weapons/aim.json` — shipped defaults (below).
  - `UnitTests/Play/AimTuningTests.cpp` (parse tests, Linux-testable: add it and `Play/AimTuningParse.cpp` to `scripts/linux-tests/run.sh`).
- **Change**
  - `Play/AimStance.h` — `AimSettings` becomes a view built from an `AimArchetype` (`AimSettings fromArchetype(const AimArchetype&)`); the class API is unchanged so existing tests keep passing.
  - `Play/PlaySession.h/.cpp` — read `aimTuning()` (no new member needed; tests that need a custom tuning pass an `AimTuning` into `AimStance` directly). Build `aim` from the archetype of the equipped projectile weapon id (`rifle` …
  - `UnitTests/Play/PlaySharedTests.cpp` — keep the `AimStance` tests; they must pass unchanged.
- **JSON keys**

```
{
  "version": 1,
  "archetypes": {
    "rifle": {
      "ads": { "raiseSeconds": 0.20, "hipFovDeg": 60.0, "adsFovDeg": 42.0, "moveSpeedScale": 0.50 },
      "spread": { "hipDeg": 2.0, "adsDeg": 0.15 },
      "recoil": { "adsScale": 0.35 }
    }
  }
}
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimTuning.DefaultsMatchLegacyAimSettings` | `AimTuning{}.rifle` equals the old `AimSettings{}` field by field. |
  | `AimTuning.ParseFullFile` | The shipped JSON (embed as a string literal) parses with no error and equals defaults. |
  | `AimTuning.MissingKeysKeepDefaults` | `{"version":1,"archetypes":{"rifle":{"ads":{"raiseSeconds":0.3}}}}` changes only raiseSeconds. |
  | `AimTuning.WrongTypeKeepsDefaultAndReports` | A string where a number is expected leaves the default and fills `error`. |
  | `AimTuning.ClampsOutOfRange` | raiseSeconds −1 clamps to 0.05; adsFov ≥ hipFov resets both to defaults. |
  | `AimTuning.UnknownKeysIgnored` | Extra keys do not fail the parse. |
  | `AimTuning.UnknownWeaponFallsBackToRifle` | `forWeapon("nope")` returns the rifle archetype. |
  | `AimTuning.MalformedJsonReturnsFalse` | Truncated JSON returns false, leaves `out` at defaults. |
  | `AimStance.FromArchetypeMatchesLegacy (MSVC or Linux)` | Stance built from defaults gives the same `spreadDeg/recoilScale/fovDeg/moveScale` curves as before for alpha 0, 0.5, 1. |

- **Windows/MSVC manual checks**
  - Sandbox: raise the rifle, FOV 60→42 and spread numbers look exactly as before.
  - Edit `content/weapons/aim.json` `ads.adsFovDeg` to 30, restart Sandbox: the scope zooms further. Revert.
  - Delete the file: the game still runs on defaults and logs one warning.

### PR 04 — Shoot XP on hit, with a per-target ledger

- **Branch** `aim/shoot-xp-on-hit` · **Base** main (independent) · **Size** S (about 250 lines + tests) · **Needs** — · **Brief** `briefs/04-shoot-xp-on-hit.md`
- **Goal.** Award Shoot XP when a projectile hits a target (any `HittableComponent`, wolves included), not when the trigger is pulled. Add a diminishing per-target ledger so a stationary dummy cannot be farmed, and nothing else gates it (hits through cover count). Add a **hit-target-kind seam** so destructibles (windows and similar) count once they exist. Travis decided this on Dec 10 2026 (Q1): destructibles are things like windows; bullet penetration comes eventually but is **not** in this plan; Shoot XP counts hits on destructible targets once they exist.
- **Add**
  - `Character/ShootXpLedger.h` — header-only: `struct ShootXpLedger { float award(uint32_t targetId, float now, const ShootXpLedgerTuning&); void clear(); }` using a small fixed array (16 slots, oldest evicted). Per target: full X…
  - `Weapons/HitTargetKind.h` — header-only seam: `enum class HitTargetKind : uint8_t { None, Actor, Destructible }`, `struct HitTargetInfo { HitTargetKind kind = HitTargetKind::None; bool throughCover = false; }`, `HitTargetInfo c…
  - `UnitTests/Weapons/HitTargetKindTests.cpp` (MSVC: needs `World`).
  - `UnitTests/Character/ShootXpLedgerTests.cpp` (add to Linux harness).
- **Change**
  - `Character/SkillXp.h/.cpp` — replace `noteShotXp` with `void noteHitXp(SkillComponent&, float multiplier)` (grants `xpPerEvent × multiplier`, same `shootLock` rate limit). Remove the old function and its callers.
  - `Play/PlayerCombat.cpp` — delete the `noteShotXp` call in `firePlayerLoadout`; in `onPlayerWeaponHit`, when the shooter is the player (`host.simAuthority`), call `classifyHitTarget(*world, hit)`; when the kind is `Actor` or `De…
  - `Play/PlaySession.h` — `PlayRuntime` gains `ShootXpLedger shootXpLedger` and `float worldClock = 0.0f` (accumulated in `tickWorld` by the world dt; also used by later PRs); both reset in `resetPawn`.
  - `Character/SkillCatalog.h/.cpp` — `SkillDef` gains `xpRepeatFullHits` (3), `xpRepeatWindowSeconds` (20), `xpRepeatFraction` (0.2), parsed next to `xpPerEvent` (`SkillCatalog.cpp:261`) and set in the built-in shoot default (`:49…
  - `content/skills/skills.json` — `shoot` entry gains the three keys. `xpPerEvent` now means XP per **hit** for `shoot` (update the nearby description if the file has one).
  - `UnitTests/Character/SkillXpTests.cpp`, `SkillCatalogTests.cpp` — update tests that used `noteShotXp`; `scripts/linux-tests/run.sh` — add `ShootXpLedgerTests.cpp`.
- **JSON keys**

```
"id": "shoot", "xpPerEvent": 5, "xpRepeatFullHits": 3, "xpRepeatWindowSeconds": 20, "xpRepeatFraction": 0.2
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `ShootXpLedger.FirstHitsAreFull` | Three hits on target 7 inside 20 s return 1.0 each. |
  | `ShootXpLedger.RepeatHitsDiminish` | The fourth hit within the window returns 0.2. |
  | `ShootXpLedger.WindowSlides` | After 20 s with no hits the same target pays 1.0 again. |
  | `ShootXpLedger.TargetsAreIndependent` | Hits on target 8 are unaffected by target 7. |
  | `ShootXpLedger.EvictsOldestWhenFull` | 17 distinct targets: the first target pays 1.0 again. |
  | `ShootXpLedger.ClearResets` | `clear()` restores full pay. |
  | `SkillCatalog.ParsesShootRepeatKeys (MSVC)` | Defaults and a parsed override match. |
  | `PlayerCombat.HitAwardsXpAndMissDoesNot (MSVC)` | Fire at a `HittableComponent` dummy: Shoot XP rises by `xpPerHit`; fire at open sky: unchanged. |
  | `PlayerCombat.ClientPredictedHitAwardsNothing (MSVC)` | `simAuthority = false`: no XP. |
  | `HitTargetKind.ActorForHittableTarget (MSVC)` | A hit with `hitTarget` on a live entity classifies as `Actor`. |
  | `HitTargetKind.NoneWhenNoTarget (MSVC)` | `hitTarget` false, or the entity dead, classifies as `None`. |
  | `HitTargetKind.ThroughCoverIsFalseToday (MSVC)` | `throughCover` is false for every hit. |
  | `HitTargetKind.AwardRuleCountsActorAndDestructible` | Pure helper `bool countsForShootXp(HitTargetKind, bool throughCover)`: true for `Actor` and `Destructible` with `throughCover` true or false; false for `None`. Put it in `Weapons/HitTargetKind.h` so it is testable without a world; add that test to the Linux harness. |

- **Windows/MSVC manual checks**
  - Sandbox: shoot a dummy three times, XP rises 5/5/5, then 1/hit. Shooting a wall gives nothing. Shoot a wolf: XP rises.
  - Quick-save and load: ledger is not saved (fine); XP persists as before.

### PR 05 — Aim offset: recoil climb plus recovering kick, fire from the aim ray

- **Branch** `aim/offset-recoil` · **Base** main (after 02, 03) · **Size** M (about 500 lines + tests) · **Needs** 02, 03 · **Brief** `briefs/05-offset-recoil.md`
- **Goal.** Split the player's aim into **intent** (`lookYaw/lookPitch`, set only by the player's input) and a small **offset** (recoil kick that springs back). The camera shows `intent + κ·offset`; the fire ray is the camera ray deflected by the remaining `(1−κ)·offset`. Ship with legacy numbers (`climbFraction 1`, κ 1) so the offset split is unchanged. Also **loosen the scoped recoil clamp** so the configured `adsScale` 0.35 is honored, with the clamp bounds in JSON (Travis's answer to Q6, Dec 10 2026: loosen the clamp, make it configurable, and treat recoil as a value modified by many factors later through the stats seam). This one change is visible: scoped shots kick less than today.
- **Add**
  - `Play/AimOffset.h` — header-only: `struct AimOffsetState { Spring1 yaw; Spring1 pitch; }`, `struct AimOffsetTuning { float climbFraction = 1.0f; float recoveryHalfLifeSeconds = 0.12f; float viewFraction = 1.0f; }`, `AimAngles v…
  - `UnitTests/Play/AimOffsetTests.cpp` (Linux-testable).
- **Change**
  - `Play/PlaySession.h` — `PlayRuntime` gains `AimOffsetState aimOffset`; `resetPawn` zeroes it (`PlaySession.cpp:~252`).
  - `Play/PlayerCombat.cpp` — replace the direct `lookYaw += kick.yaw` block with `applyKick(...)`: `climbFraction` of the kick goes to intent (still wrapped and clamped as today), the rest into the offset springs' goal-relative ve…
  - `Play/PlaySession.cpp` — `tickPawn` calls `stepOffset(m_rt.aimOffset, tuning, m_tickClocks.player)` once per tick; `tickCamera` passes `lookYaw + viewOffset.yaw`, `clamp(lookPitch + viewOffset.pitch, ±0.96)` into `solveShoulder…
  - `Play/AimTuning.h/.cpp`, `content/weapons/aim.json` — archetype gains `recoil.climbFraction` (1.0), `recoil.recoveryHalfLifeSeconds` (0.12), `view.offsetFraction` (1.0). Clamp: climb 0..1, half-life 0.02..1, offsetFraction 0..1.
  - `Weapons/WeaponTuning.h/.cpp` — add `recoilScaleMin` (default **0.10**) and `recoilScaleMax` (default **1.0**), parsed from a top-level `recoilClamp` object in `content/weapons/weapons.json`. Parse rules: both finite, `0 < min …
  - `content/weapons/weapons.json` — add `"recoilClamp": { "min": 0.10, "max": 1.0 }`.
  - `Weapons/ProjectileWeapon.cpp` `punchRecoil` — clamp `recoilScale` to `[weaponTuning().recoilScaleMin, weaponTuning().recoilScaleMax]` instead of `[kRecoilScaleMin, kRecoilScaleMax]`. Keep the non-finite-to-identity behavior of…
  - `UnitTests/Weapons/WeaponTests.cpp` — the tests at :357, :383, :457 and :513 assert that a request at `kRecoilScaleMin` gives `10° × 0.70`; they still pass only if they use the scale, so re-check each and update any that assume…
  - `scripts/linux-tests/run.sh` — add `AimOffsetTests.cpp`.
- **JSON keys**

```
"recoil": { "adsScale": 0.35, "climbFraction": 1.0, "recoveryHalfLifeSeconds": 0.12 },
"view": { "offsetFraction": 1.0 }

// content/weapons/weapons.json, top level:
"recoilClamp": { "min": 0.10, "max": 1.0 }
```
- **Unit tests**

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

- **Windows/MSVC manual checks**
  - Default JSON: hip-fire bursts climb exactly as before. **Scoped** bursts now kick less (×0.35 instead of ×0.70): confirm the scoped kick is about half the old one and record it for Travis.
  - Set `recoilClamp.min` to 0.70 locally: scoped recoil returns to today's behavior. Revert.
  - Set `climbFraction` 0.3 locally (do not commit): the view kicks then drifts back; bullets in the burst still land where the reticle was at the time of each shot.
  - Set `view.offsetFraction` 0.3 locally: the view barely moves but shots climb; confirm the ray (use the debug impact marks).
  - Quick-save during recovery, load: no residual offset.

### PR 06 — Idle sway, breathing, and a shared reticle HUD

- **Branch** `aim/sway-and-reticle` · **Base** main (after 05) · **Size** M (about 450 lines + tests) · **Needs** 05 · **Brief** `briefs/06-sway-and-reticle.md`
- **Goal.** Add a deterministic aim sway layer (slow 2-axis noise plus a breath term) to the offset system, and replace the two duplicated HUD call sites with one shared reticle helper that draws where the aim ray actually points. Ship sway amplitude 0, so feel is unchanged until PR 23.
- **Add**
  - `Play/AimSway.h` — header-only: `struct SwayTuning { float ampYawDeg = 0, ampPitchDeg = 0; float freqHz = 0.35f; int octaves = 2; float breathHz = 0.25f; float breathAmpDeg = 0; float adsScale = 1.0f; }`, `struct SwayState { fl…
  - `Play/AimHudState.h` — plain struct (no ImGui): `{ bool valid; float reticleX, reticleY /* pixels from viewport top-left */; float adsAlpha; float spreadPx; float breath01; float glint01; bool scoped; WeaponKind weapon; bool th…
  - `UnitTests/Play/AimSwayTests.cpp` (Linux).
- **Change**
  - `Play/PlaySession.h/.cpp` — `PlayRuntime::sway` (`SwayState`); in `tickPawn` after `stepOffset`, add the sway sample to a separate `m_rt.swayAngles` (not into the spring state). `viewOffset` = `κ·(offset + sway)`; `fireDeflecti…
  - `Play/CombatHud.h` — add `drawAimHud(const AimHudState&)` which draws vignette, crosshair arms at `(reticleX, reticleY)` and the weapon cells under it. The weapon cells are keyed by `WeaponKind` today (melee, gun, throwable); P…
  - `Sandbox/SandboxFrame.cpp` (:1180-1192) and `Editor/EditorPlay.cpp` (:1237-1249) — replace both call pairs with `drawAimHud(app().m_play.aimHud(camera, vpW, vpH))`. Each file shrinks; no new logic in either.
  - `Play/AimTuning.*`, `content/weapons/aim.json` — `sway.{ampDeg:[yaw,pitch], freqHz, octaves, breathHz, breathAmpDeg, adsScale}` with all amplitudes 0.
  - `scripts/linux-tests/run.sh` — add `AimSwayTests.cpp`.
- **JSON keys**

```
"sway": { "ampDeg": [0.0, 0.0], "freqHz": 0.35, "octaves": 2, "breathHz": 0.25, "breathAmpDeg": 0.0, "adsScale": 1.0 }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimSway.ZeroAmplitudeIsExactlyZero` | Any t, seed: output (0, 0). |
  | `AimSway.DeterministicInSeedAndTime` | Two states with the same seed produce identical sequences; different seeds differ. |
  | `AimSway.AmplitudeBound` | \|yaw\| ≤ ampYaw, \|pitch\| ≤ ampPitch + breathAmp over 100 000 samples. |
  | `AimSway.AdvancesOnPlayerClock` | Same player-dt total in different step sizes gives the same angle within 1e-4 (continuous in t). |
  | `AimSway.AdsScaleBlends` | adsAlpha 0 uses full amplitude; 1 uses `adsScale`. |
  | `AimHud.CenteredWhenNoOffset (MSVC)` | `aimHud` with zero offset returns the viewport center ±0.5 px. |
  | `AimHud.ReticleMovesWithFireDeflection (MSVC)` | κ 0, offset yaw +0.05 rad: reticle moves right of center by ≈ `tan(0.05)/tan(fov/2)·halfWidth`. |

- **Windows/MSVC manual checks**
  - Default JSON: HUD looks pixel-identical to before in Sandbox and Editor Play.
  - Temporarily set ampDeg [0.4, 0.3]: the view drifts, reticle stays centered (κ 1). Set `view.offsetFraction` 0: view is stable, reticle wanders; fire at a distant wall mark to confirm hits follow the reticle.
  - Resize the window / 4K / UI scale: reticle remains correct (`uiPx` scaling unchanged).
  - Both apps run the same helper; grep that no draw code was duplicated.

### PR 07 — Camera shake: trauma-squared rotation on real time

- **Branch** `aim/rotational-shake` · **Base** main (after 02) · **Size** S (about 200 lines + tests) · **Needs** 02 · **Brief** `briefs/07-rotational-shake.md`
- **Goal.** Add a rotational (yaw/pitch/roll) shake channel driven by the existing `PlayRuntime::shake`, scaled by zoom so a scoped view is not wobblier than the hip view, and move shake decay to real time. Default rotational gain 0, so the visible default behavior is unchanged except shake lasting the same wall time at any dev slider.
- **Add**
  - `Play/CameraShake.h` — header-only: `struct ShakeTuning { float rotGainDeg = 0, rollGainDeg = 0; float freqHz = 18; float zoomComp = 1; float fullScale = 0.10f; }`, `AimAngles shakeRotation(float trauma, float t, const ShakeTun…
  - `UnitTests/Play/CameraShakeTests.cpp` (Linux).
- **Change**
  - `Play/PlaySession.cpp` `scaleDt` — decay `shake` and advance `shakeTime` with the **wall** dt (the existing 0.5/s rate).
  - `Play/PlaySession.cpp` `tickCamera` — after computing `view`, rotate `view.aim` about the eye by the shake yaw/pitch (compose with `deflectAimDirection`) and call `LookAt` with `rolledUp`. `fovRatio = tanFovRatio(adsFov, hipFov…
  - `Play/AimTuning.*`, `content/weapons/aim.json` — add a top-level `shake` block: `{ rotGainDeg, rollGainDeg, freqHz, zoomComp }` (defaults 0, 0, 18, 1).
  - `UnitTests/Play/PlaySessionTests.cpp` — add a test for wall-time decay (see below).
  - `scripts/linux-tests/run.sh` — add `CameraShakeTests.cpp`.
- **JSON keys**

```
"shake": { "rotGainDeg": 0.0, "rollGainDeg": 0.0, "freqHz": 18.0, "zoomComp": 1.0, "fullScale": 0.10 }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `CameraShake.ZeroGainIsIdentity` | Gain 0: zero angles for any trauma. |
  | `CameraShake.QuadraticInTrauma` | Amplitude at trauma 0.5 is 0.25× amplitude at trauma 1 (noise fixed). |
  | `CameraShake.ZoomCompensationScalesAngle` | fovRatio 0.665 with zoomComp 1 scales the angle by 0.665. |
  | `CameraShake.RolledUpIsPerpendicularToLook` | `dot(rolledUp, look)` ≈ 0, length 1, roll 0 equals world up. |
  | `PlaySession.ShakeDecaysOnWallTime (MSVC)` | shake 0.2, dev scale 0.25: four `scaleDt(0.1)` calls decay shake by 4 × 0.1 × 0.5 = 0.2, so it reaches 0 (the old code decayed it by a quarter of that). |

- **Windows/MSVC manual checks**
  - Default JSON: taking a hit looks identical to before at scale 1.
  - Set `rotGainDeg` 1.5 locally: hits and blocks shake rotationally; scoped view is calmer than hip by about the FOV ratio.
  - Slider at 0.25×: shake lasts the same wall time as at 1×.

### PR 08 — ADS ease curve, tan-ratio sensitivity, minimum raise time

- **Branch** `aim/ads-curve-sensitivity` · **Base** main (after 02, 03) · **Size** S (about 250 lines + tests) · **Needs** 02, 03 · **Brief** `briefs/08-ads-curve-sensitivity.md`
- **Goal.** Put ADS raise/lower on the **player clock** with a selectable curve, scale look sensitivity by the FOV tangent ratio so a zoomed view turns at the same screen speed, and guarantee a minimum *real* raise time so fast bullet time cannot make the scope pop instantly. Defaults keep the linear curve and `sensMode: "none"` (legacy).
- **Add**
  - `UnitTests/Play/AimAdsTests.cpp` (Linux; extend `Play/AimStance.h` tests there, not in PlaySharedTests).
- **Change**
  - `Play/AimStance.h` — `AimSettings` gains `curve` (`Linear`, `Smoothstep`, `EaseOut`), `minRealRaiseSeconds` (0), `sensMode` (`None`, `TanRatio`), `sensFloor` (0.25). `update(playerDt, wallDt, held)` advances alpha at `1/raiseSe…
  - `Play/PlayLook.h` — `accumulatePlayLook` takes the sensitivity multiplier (applied to mouse and pad look).
  - `Play/PlaySession.cpp` — `aim.tick(m_tickClocks.player, m_tickClocks.wall, aimUp)` at :1105; `tickPawn` passes `aim.sensitivityMultiplier(...)`.
  - `Play/AimTuning.*`, `content/weapons/aim.json` — `ads.curve` (`"linear"`), `ads.minRealRaiseSeconds` (0.0), `ads.sensMode` (`"none"`), `ads.sensFloor` (0.25).
- **JSON keys**

```
"ads": { "raiseSeconds": 0.20, "curve": "linear", "minRealRaiseSeconds": 0.0, "sensMode": "none", "sensFloor": 0.25 }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimAds.LinearDefaultsMatchLegacy` | 100 random dt sequences: alpha equals the pre-change linear implementation. |
  | `AimAds.SmoothstepEndpointsAndMonotone` | shaped(0)=0, shaped(1)=1, strictly increasing, shaped(0.5)=0.5. |
  | `AimAds.RaiseRunsOnPlayerClock` | playerDt = 0.5·wallDt: raise takes twice as many wall seconds as raiseSeconds. |
  | `AimAds.MinRealRaiseTimeCapsFastBulletTime` | playerDt = 4·wallDt, raiseSeconds 0.2, minReal 0.08: full raise needs ≥ 0.08 wall s. |
  | `AimAds.LowerUsesSameRules` | Lowering mirrors raising. |
  | `AimAds.TanRatioMultiplier` | 42°/60° gives 0.665 at alpha 1, 1.0 at alpha 0; mode None gives 1. |
  | `AimAds.SensitivityFloorApplies` | A 5° zoom (ratio 0.04) is floored to 0.25. |
  | `PlayLook.SensitivityMultiplierScalesMouseAndPad` | 0.5 halves both. |

- **Windows/MSVC manual checks**
  - Defaults: scope behaves as before.
  - Set `curve` `"smoothstep"`, `sensMode` `"tanRatio"` locally: scoping eases in; look speed on screen feels equal hip vs scoped.
  - Slider at 0.25× (world slow): raise time scales with the slider as before.

### PR 09 — First-person scoped view with a full-screen mask

- **Branch** `aim/first-person-scope` · **Base** main (after 05, 06, 08) · **Size** L (about 700 lines + tests) · **Needs** 05, 06, 08 · **Brief** `briefs/09-first-person-scope.md`
- **Goal.** When scoped with a ranged weapon, blend the camera from the third-person shoulder boom to a first-person eye at the head, hide the player's body model, and draw a full-screen scope mask (black outside a circle, thin reticle, fine ring). Picture-in-picture is out of scope; keep the draw behind `scopeRender` so it can be added.
- **Add**
  - `Play/FirstPersonView.h` — header-only: `struct FirstPersonTuning { float blendSeconds = 0.25f; float eyeHeight = 1.45f; float eyeForward = 0.10f; float maskRadius01 = 0.42f; bool hideBody = true; }`, `bool wantFirstPerson(floa…
  - `UnitTests/Play/FirstPersonViewTests.cpp` (Linux).
- **Change**
  - `Play/PlaySession.h/.cpp` — `PlayRuntime::fpBlend`. In `tickCamera`: `wantFp = aim.shaped() > 0.5 && ranged weapon && !swimming (swimPose < 0.05)`; `fpBlend = stepBlend(.., m_tickClocks.wall)` (real time); eye = `xf->position +…
  - Body visibility: single owner. New `PlaySession::syncBodyVisible()` sets `ModelComponent.visible = !hiddenIn && fpBlend < 0.5`. `Play/Facility.cpp` `showBody` stays authoritative while hiding (it runs earlier in the tick; read …
  - `Play/AimHudState.h` — add `fpBlend`, `maskRadiusPx`. `Play/CombatHud.h` — add `drawScopeMask(const AimHudState&)`: full-viewport black minus a circle (use `AddConvexPolyFilled` quads or a 4-rect + circle-cutout using `PathArcT…
  - `Play/AimTuning.*`, `content/weapons/aim.json` — `view.{adsView: "firstPerson" | "shoulder", blendSeconds, eyeHeight, eyeForward, maskRadius, hideBody}`. Ship `adsView: "shoulder"` in this PR so merging changes nothing; Travis …
  - `scripts/linux-tests/run.sh` — add the test file.
- **JSON keys**

```
"view": { "adsView": "shoulder", "blendSeconds": 0.25, "eyeHeight": 1.45, "eyeForward": 0.10, "maskRadius": 0.42, "hideBody": true }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `FirstPersonView.BlendZeroIsThirdPerson` | blend 0 returns the third-person view unchanged. |
  | `FirstPersonView.BlendOneIsEye` | blend 1 returns the first-person view (eye, aim) exactly; blend 0.5 is the midpoint. |
  | `FirstPersonView.StepBlendRunsInRealSeconds` | blend reaches 1 after `blendSeconds` of wall time regardless of the player clock. |
  | `FirstPersonView.WantFirstPersonRules` | Only true when `adsShaped > 0.5`, a ranged weapon is equipped and `swimPose < 0.05`. |
  | `FirstPersonView.SwimmingDisablesFp` | swimPose ≥ 0.05 forces wantFp false (in the pure `wantFirstPerson(...)` helper). |
  | `PlaySession.BodyHiddenWhenFpAndNotWhenLeft (MSVC)` | after scoping, `ModelComponent.visible` is false; after unscoping it is true. |
  | `PlaySession.HideSpotKeepsBodyHidden (MSVC)` | while `hiddenIn` is valid the body stays hidden at fpBlend 0 and returns after leaving. |

- **Windows/MSVC manual checks**
  - Scope in with the rifle: camera glides to eyes, body vanishes, mask appears; unscope: reverses with no pop.
  - Crouch, lean (Q/E), jump, climb, ladder, swim edge: camera never ends in the floor or inside the head; near plane does not clip against walls when leaning.
  - Step into and out of a hide spot while scoped and not: body visibility always correct.
  - Window sizes 1280×720 to 4K and 21:9: the mask circle stays round and centered.
  - Run the GPU timeline or frame counter: the mask adds < 0.1 ms.

### PR 10 — Aim and fire from hiding spots (hip-fire or scope)

- **Branch** `aim/hiding-spot-aim` · **Base** main (after 06; 09 optional) · **Size** S (about 150 lines + tests) · **Needs** 06 · **Brief** `briefs/10-hiding-spot-aim.md`
- **Goal.** Let the player right-click into the scope, or hip-fire, while inside a hiding spot (D9). Hiding remains a stealth state (exposure stays 0 by the existing rule); the aim code only gets a plain `bool hidden` so engine files never include Crisper's `Play/Facility.h`.
- **Add**
  - `UnitTests/Play/AimGateTests.cpp` (Linux).
- **Change**
  - `Play/AimStance.h` — add `struct AimGate { bool wantAim, frozen, hidden; bool allowWhileHidden; }` and `inline bool aimRaiseAllowed(const AimGate&)` (= `wantAim && !frozen && (!hidden || allowWhileHidden)`).
  - `Play/PlaySession.cpp:1104` — `aimUp = aimRaiseAllowed({ handsOut.wantAim, m_host.frozen, m_facility.hiddenIn.valid(), aimTuning().hiding.allowAim })`.
  - `Play/AimTuning.*`, `content/weapons/aim.json` — `hiding: { allowAim: true, braceScale: 0.6 }`. `braceScale` multiplies sway and spread while hidden (a hiding spot is a rest). It reads PR 06's `stanceScale`; if PR 06 is not mer…
  - `Play/PlaySession.cpp` — when hidden and aiming, the body stays hidden (PR 09's `syncBodyVisible` already owns that); no change here if PR 09 is not in yet.
- **JSON keys**

```
"hiding": { "allowAim": true, "braceScale": 0.6 }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimGate.HiddenBlocksWhenPolicyOff` | hidden true, allowWhileHidden false → false. |
  | `AimGate.HiddenAllowedWhenPolicyOn` | hidden true, allow true, wantAim true → true. |
  | `AimGate.FrozenAlwaysBlocks` | frozen true → false regardless. |
  | `AimGate.NoAimWantNeverRaises` | wantAim false → false. |
  | `PlaySession.CanScopeFromHidingSpot (MSVC)` | Enter a hide spot (existing test rig in `PlaySessionTests`), hold `aim`: `runtime().aim.alpha()` rises; with `allowAim` false it stays 0. |
  | `PlaySession.CanFireFromHidingSpot (MSVC)` | Hidden, fire: a projectile spawns (guards against a future `hiddenIn` gate). |

- **Windows/MSVC manual checks**
  - Crisper/Sandbox facility: enter a locker/hide spot, right-click: scope raises; release: lowers. Left-click hip fire works.
  - Leaving the spot while scoped lowers the scope and restores the body.
  - Exposure meter remains 0 while hidden (unchanged).

### PR 11 — Pistol: its own weapon slot, with host limits

- **Branch** `aim/pistol-slot` · **Base** main (after 03) · **Size** L (about 750 lines + tests) · **Needs** 03 · **Brief** `briefs/11-pistol-slot.md`
- **Goal.** Make D3 true: rifle **and** pistol have aim archetypes. Travis decided on Dec 10 2026 (Q5) that the pistol gets its **own slot**, not an archetype swap of the rifle slot. Add loadout slot 3 for the pistol, a way to select it, its own tuning and aim archetype, and keep the host's ranged checks valid. The pistol is owned only when the player carries the `pistol` item, so nothing changes for players who do not have it.
- **Add**
  - `UnitTests/Weapons/WeaponSlotTests.cpp`.
- **Change**
  - `Weapons/WeaponLoadout.h/.cpp` - Add `ProjectileWeapon m_pistol` and a slot constant `kSlotPistol = 3`. `slot()`: 0 melee, 1 rifle, 2 throwable, 3 pistol. - `activeKind()`: slots 1 **and 3** return `WeaponKind::Projectile`, so …
  - `Play/PlayerCombat.cpp` `firePlayerLoadout` — read the recoil kick from `wFire->activeProjectile().takeRecoil()` instead of `projectile()`, so the pistol's own recoil applies. Gate the shot by the active slot: on slot 3 require…
  - `Sandbox/SandboxHud.cpp:2080-2087` — the debug recoil sliders edit `projectile()` (rifle). Leave them on the rifle and label them "Rifle recoil"; do not add pistol sliders.
  - `Weapons/WeaponTuning.h/.cpp` — add `pistolDamage` (14), `pistolRange` (40), `pistolReachSlack` (2.0), parsed from a `pistol` entry in the `weapons` array. After parsing, clamp `pistolDamage ≤ rifleDamage` and `pistolRange ≤ ri…
  - `content/weapons/weapons.json` — add `{ "id": "pistol", "damage": 14, "range": 40, "reachSlack": 2 }`.
  - `Weapons/ProjectileWeapon.h/.cpp` — add `ProjectileWeaponDesc rifleDesc(const WeaponTuning&)` and `pistolDesc(const WeaponTuning&)`. Pistol: name "Pistol", cooldown 0.32 (≥ host 0.30), speed 55, gravity 5, recoil 2.2°/0.5°, max…
  - `Play/CharacterAttach.cpp` (both blocks at :400 and :415) — set the rifle desc through `rifleDesc` and the pistol desc through `pistolDesc`.
  - `Play/CharacterAudio.cpp:408` — set the same audio on `pistol()`. `Sandbox/SandboxApp.cpp:2357` and `Sandbox/SandboxBoot.cpp:398` — clear audio on both.
  - `content/items/core.items.json` — add `{ "id": "pistol", "name": "Pistol", "type": "weapon", "slot": "none", "maxStack": 1, "heal": 0, "armor": 0 }`. Do not add it to `content/player/loadout.json` or any world. For testing, add…
  - Ownership — add `bool playerOwnsPistol(const PlayHost&)` (inventory holds `"pistol"`) in `Play/PlayerCombat.cpp` next to `playerOwnsWeapon`, and use it for slot 3. Leave `playerOwnsWeapon` as is for the other kinds. Mirror it i…
  - Input — `content/entities/player.entity.input.json`: add `{ "action": "weapon_4", "key": "Digit4" }`. Digit4 is the editor's `type_point_light` in edit mode only (`content/editor.input.json:21`), the same overlap Digit1-3 alrea…
  - `Play/PlayerCombat.cpp` `switchPlayerWeapons` — `weapon_4` pressed, `playerOwnsPistol` and `selectPistol()`: store `wlc->slot`, click sound, log, as the other keys do. If the pistol is not owned, ignore the key.
  - `Play/PlayPawnWeapon.h:22-23` — report slot 3 as `NetWeaponSlot::Projectile` (the pistol is a ranged hand). Do not add a net slot value and do not bump the protocol.
  - `Play/HostAttack.cpp` — no logic change: the host sees `Projectile` and rifle-keyed limits, and the pistol is bounded by them. Add a test that pins it.
  - `Play/PlaySession.cpp:708-709` — host weapon stats keep reading the rifle desc (the upper bound). Do not switch them to the active weapon.
  - Drawing — add `WeaponLoadout` helpers that visit both ranged weapons (for example `forEachProjectile`) and use them in `Sandbox/SandboxFrame.cpp` and `Editor/EditorRender3D.cpp` for live shots and impact emitters, so pistol sho…
  - Save — `Save/PersistCombat.cpp`: accept `slot` 0..3; save `pistolCd` and `pistolShots` as optional keys; restore them when present. A slot 3 save whose inventory has no pistol loads as the sword. Old saves (no pistol keys, slot…
  - HUD — `Play/CombatHud.h` `drawCrosshair` (and `drawAimHud` from PR 06) gains a pistol cell, shown only while the pistol is owned, highlighted when slot 3 is active. `Play/AimHudState.h` gains `bool pistolOwned` and `bool pistol…
  - `Play/AimTuning.h/.cpp`, `content/weapons/aim.json` — add the `pistol` archetype: `ads.adsFovDeg 50`, `ads.raiseSeconds 0.12`, `spread.hipDeg 1.8`, `spread.adsDeg 0.35`, `recoil.adsScale 0.6`, `ads.moveSpeedScale 0.75`. [tune] …
  - `Play/PlaySession.cpp`, `Play/PlayerCombat.cpp` — when the active slot changes between rifle and pistol, rebuild the `AimStance` settings via `aimTuning().forWeapon(loadout.activeProjectileId())`, keeping alpha.
- **JSON keys**

```
// content/weapons/weapons.json, in the "weapons" array:
{ "id": "pistol", "damage": 14, "range": 40, "reachSlack": 2 }

// content/entities/player.entity.input.json:
{ "action": "weapon_4", "key": "Digit4" }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `WeaponTuning.ParsesPistolEntry` | Pistol damage/range/reachSlack parse; missing entry keeps 14 / 40 / 2. |
  | `WeaponTuning.PistolClampedToRifle` | A pistol damage 99 or range 500 is clamped to the rifle values and logged. |
  | `WeaponDesc.RifleDescEqualsLegacyDefaults` | `rifleDesc(WeaponTuning{})` equals today's `ProjectileWeaponDesc{}` plus the damage/range overwrite, field by field. |
  | `WeaponDesc.PistolCooldownNotBelowHostFloor` | `pistolDesc().cooldown ≥ sharedCooldownTicks / 20`. |
  | `WeaponSlot.SlotThreeIsProjectileKind` | `selectSlot(3)`: `slot() == 3`, `activeKind() == Projectile`, `active()` is the pistol, `activeProjectileId() == "pistol"`. |
  | `WeaponSlot.RifleAndPistolKeepSeparateCooldowns` | Fire the pistol, switch to the rifle: the rifle can fire at once; switching back finds the pistol still cooling down. |
  | `WeaponSlot.SlotsZeroToTwoUnchanged` | Existing slot selection behavior and the throwable rules are unchanged. |
  | `WeaponSlot.TickAdvancesBothRangedWeapons` | `tick` advances rifle and pistol shots and cooldowns. |
  | `WeaponLoadout.PistolSlotReportedAsProjectile (MSVC)` | `publishLocalWeaponSlot` with slot 3 writes `NetWeaponSlot::Projectile`. |
  | `Save.PistolSlotAndStateRoundTrip (MSVC)` | Slot 3, pistol cooldown and pistol shots survive save/load; an old save without pistol keys loads as before; slot 3 without the pistol item loads as the sword. |
  | `AimTuning.PistolArchetypeParses` | Pistol aim keys parse; `forWeapon("pistol")` returns them. |
  | `HostAttack.PistolRequestPassesRifleKeyedChecks (MSVC)` | A Ranged request at pistol damage/range with the hand reported as `Projectile` validates. |
  | `PlaySession.PistolShotUsesPistolRecoilAndOwnership (MSVC)` | Firing on slot 3 returns the pistol's recoil kick and needs the `pistol` item, not the `rifle` item. |
  | `PlaySession.PistolKeySelectsSlotOnlyWhenOwned (MSVC)` | With the pistol item, `weapon_4` selects slot 3; without it, the slot does not change. |
  | `PlaySession.SwitchingToPistolSwapsAimArchetype (MSVC)` | FOV and spread curves change with the active ranged weapon; alpha is preserved. |
  | `InputMap.Weapon4IsDigit4 (MSVC)` | The shipped input JSON binds `weapon_4` to Digit4. |

- **Windows/MSVC manual checks**
  - Sandbox: grant the pistol from the debug menu. Digit4 selects it; Digit2 returns to the rifle; Digit1 and Digit3 still work. Scope with the pistol: wider FOV, faster raise, lower recoil. Fire: pistol shots and impacts draw in Sandbox and in Editor Play.
  - Without the pistol item, Digit4 does nothing and the HUD shows no pistol cell.
  - HUD cells: the pistol cell appears only when owned and highlights when active, with and without throwables carried.
  - Fire the pistol, switch to the rifle and back: cooldowns are independent, and the pistol kick is the smaller pistol recoil. The debug recoil sliders change the rifle only.
  - Net host/client session: pistol shots are accepted by the host; the remote pawn does not drop.
  - Save with the pistol in hand, load: the pistol is still in hand.
  - Editor Play: Digit4 in edit mode still picks the point-light type; in Play it selects the pistol.

### PR 12 — Gamepad look: radial deadzone, response curve, sensitivity

- **Branch** `aim/gamepad-look` · **Base** main (after 02, 08) · **Size** M (about 350 lines + tests) · **Needs** 02, 08 · **Brief** `briefs/12-gamepad-look.md`
- **Goal.** Make gamepad aiming first-class (D10): configurable inner/outer deadzone, a response curve, per-axis sensitivity, and a reserved identity seam for aim assist. Aim assist itself is not designed here.
- **Add**
  - `Play/LookResponse.h` — header-only: `struct LookResponseTuning { float innerDeadzone = 0.15f; float outerSaturation = 0.98f; float exponent = 1.6f; float yawRadPerSec = 2.1f; float pitchRadPerSec = 2.1f; float adsScale = 0.6f;…
  - `content/player/look.json` — `{ "gamepad": {...}, "mouse": {...} }` shipped defaults.
  - `Play/LookResponseParse.cpp` (pure) and `Play/LookResponseLoad.cpp` (MSVC) following the PR 03 split.
  - `Play/AimActions.h` — `inline constexpr const char* kActionFocus = "focus";` `inline constexpr const char* kActionHoldBreath = "hold_breath";` and `struct AimActionOverride { bool focusSet = false, focus = false, breathSet = fa…
  - `UnitTests/Play/LookResponseTests.cpp` (Linux).
- **Change**
  - `Input/Input.cpp` — `look_yaw`/`look_pitch` axes keep a *tiny* hardware deadzone (0.05) so the game-side curve sees raw values; other actions keep `kStickDeadzone`. Do not change movement stick feel.
  - `Play/PlayLook.h` / `PlaySession::tickPawn` — pad look = `applyStickCurve(raw)` × per-axis rad/s × ADS scale × sensitivity multiplier (PR 08) × player dt; mouse uses `mouseSens`.
  - Do **not** add any binding for `focus` or `hold_breath` to any input JSON. Leave `content/entities/player.entity.input.json`, `content/sandbox.input.json` and `content/editor.input.json` unchanged. An action name with no bindin…
  - `scripts/linux-tests/run.sh` — add `LookResponseTests.cpp` and `LookResponseParse.cpp`.
- **JSON keys**

```
{ "gamepad": { "innerDeadzone": 0.15, "outerSaturation": 0.98, "exponent": 1.6, "yawRadPerSec": 2.1, "pitchRadPerSec": 2.1, "adsScale": 0.6 },
  "mouse": { "countSens": 0.0045 } }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `LookResponse.InsideDeadzoneIsZero` | Any vector with \|v\| < inner returns (0,0). |
  | `LookResponse.FullDeflectionIsOne` | \|raw\| ≥ outer returns magnitude 1 in the same direction. |
  | `LookResponse.RadialNotAxial` | (0.1, 0.9) keeps its direction (no axis snapping). |
  | `LookResponse.ExponentOneIsLinearRescale` | exponent 1 gives (m − inner)/(outer − inner). |
  | `LookResponse.MonotoneInMagnitude` | Output magnitude is non-decreasing in input magnitude. |
  | `LookResponse.AimAssistSeamIsIdentity` | `applyAimAssist(look, anything)` returns `look` bit-for-bit. |
  | `LookResponseParse.DefaultsAndClamp` | Missing keys keep defaults; inner ≥ outer resets both. |
  | `InputMap.FocusAndHoldBreathUnbound (MSVC)` | No shipped input JSON binds `focus` or `hold_breath`; querying either returns false. |
  | `PlaySession.AimActionOverrideWins (MSVC)` | With the override set, the helper returns the override value; without it, it returns the (unbound, false) action state. |

- **Windows/MSVC manual checks**
  - Press every key and pad button: nothing triggers Focus or hold breath, and no existing binding changed.
  - Xbox/DualSense pad: small stick drift does not turn the camera; slow precise nudges are possible; full deflection turns at ≈ today's speed; trigger-aim scales turn rate.
  - Keyboard/mouse unchanged.
  - Plug/unplug the pad mid-game: no stuck turning.

### PR 13 — Hold-breath meter, fatigue, and stance sway multipliers

- **Branch** `aim/breath-fatigue-stance` · **Base** main (after 06, 12) · **Size** M (about 450 lines + tests) · **Needs** 06, 12 · **Brief** `briefs/13-breath-fatigue-stance.md`
- **Goal.** Add the hold-breath action (`hold_breath`) with a meter that runs on **real** time (D12), arm fatigue that raises sway while scoped, and a stance multiplier table (moving, crouching, airborne). Hold breath damps sway and then costs a short exhale spike.
- **Add**
  - `Play/AimBreath.h` — header-only: `struct BreathTuning { float seconds = 4.0f; float swayScale = 0.2f; float exhaleSeconds = 1.5f; float exhaleScale = 1.6f; float regenPerSecond = 0.25f; float minToStart = 0.25f; }`, `struct Br…
  - `Play/AimFatigue.h` — `struct FatigueTuning { float riseSeconds = 8; float maxSwayGain = 0.6f; float recoverSeconds = 3; }`, `float stepFatigue(float& fatigue, ..., bool scopedHolding, float wallDt)`.
  - `Play/AimStanceTable.h` — `enum class AimPosture { Still, Walk, Run, CrouchStill, CrouchWalk, Air, Swim }`, `struct StanceTable { float sway[7]; float spread[7]; }`, `AimPosture postureOf(const PostureInput&)` where `PostureInp…
  - `UnitTests/Play/AimBreathTests.cpp`, `AimFatigueTests.cpp`, `AimStanceTableTests.cpp` (Linux).
- **Change**
  - `Play/PlaySession.h/.cpp` — `PlayRuntime::breath`, `fatigue`; in `tickPawn` after the aim tick: `wantHold = holdBreathAction() && aim.alpha() > 0.9`, where `holdBreathAction()` reads the PR 12 helper (debug override if set, els…
  - `Play/AimHudState.h` — fill `breath01`; `Play/CombatHud.h` draws a thin arc around the reticle only while the meter is below 1 or an exhale is active.
  - `Play/AimTuning.*`, `content/weapons/aim.json` — the `holdBreath`, `fatigue` and `stance` objects shown in the JSON block below keyed by posture name. Defaults: all multipliers 1.0 (neutral) except `holdBreath` which only appli…
  - `scripts/linux-tests/run.sh` — add the three test files.
- **JSON keys**

```
"holdBreath": { "seconds": 4.0, "swayScale": 0.2, "exhaleSeconds": 1.5, "exhaleScale": 1.6, "regenPerSecond": 0.25, "minToStart": 0.25 },
"fatigue": { "riseSeconds": 8.0, "maxSwayGain": 0.0, "recoverSeconds": 3.0 },
"stance": { "sway": { "still": 1.0, "walk": 1.0, "run": 1.0, "crouchStill": 1.0, "crouchWalk": 1.0, "air": 1.0, "swim": 1.0 }, "spread": { "still": 1.0, "walk": 1.0, "run": 1.0, "crouchStill": 1.0, "crouchWalk": 1.0, "air": 1.0, "swim": 1.0 } }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimBreath.DrainsOnWallTime` | Holding for `seconds` wall seconds empties the meter; player clock is not an input. |
  | `AimBreath.ExhaleOnEmpty` | Hitting 0 starts exhale with sway ×`exhaleScale` for `exhaleSeconds`. |
  | `AimBreath.CannotStartBelowMin` | meter 0.1 < minToStart: hold ignored. |
  | `AimBreath.RegensWhenReleased` | Regen at `regenPerSecond`, not during exhale. |
  | `AimBreath.OnlyWhileScoped` | `scoped=false` forces release. |
  | `AimBreath.PausedFrameKeepsMeter` | `wallDt` 0 leaves all state unchanged. |
  | `AimFatigue.RisesWhileScopedAndRecovers` | Rises to 1 over `riseSeconds`; recovers over `recoverSeconds`. |
  | `AimStanceTable.PostureOf` | Speed/crouch/grounded combos map to the right posture; swimming wins. |
  | `AimStanceTable.NeutralDefaultsAreOne` | All shipped multipliers 1. |
  | `PlaySession.BreathUsesWallClockInBulletTime (MSVC)` | `s` 0.25: after 1 wall second holding, meter drained by 0.25 (seconds=4). Drive holding with `setAimActionOverride`, not a key. |
  | `PlaySession.UnboundHoldBreathNeverHolds (MSVC)` | With no override and no binding, the breath meter never drains. |

- **Windows/MSVC manual checks**
  - Scope in, tick "Debug: hold breath" in the Sandbox debug HUD: arc shows, sway calms (after tuning), meter runs out in ≈4 s, exhale wobble, then regen. Untick: regen. No key or button is bound to hold breath.
  - Sprint key still sprints when not scoped.
  - Move/crouch/jump while scoped: posture changes apply smoothly (no pops; multipliers are lerped over 0.1 s in `AimStanceTable` — add `blendSeconds 0.1`).

### PR 14 — Brace: lean the rifle on a surface for steadier aim

- **Branch** `aim/brace-probe` · **Base** main (after 13) · **Size** M (about 350 lines + tests) · **Needs** 13 · **Brief** `briefs/14-brace-probe.md`
- **Goal.** Detect a nearby waist-to-chest-height surface in front of the player and apply a brace multiplier to sway and recoil, so cover play is rewarded. Raycast-based, injected for tests.
- **Add**
  - `Play/AimBrace.h` — header-only: `struct BraceTuning { float probeDistance = 0.55f; float minHeight = 0.7f; float maxHeight = 1.4f; float blendSeconds = 0.20f; float swayScale = 1.0f; float recoilScale = 1.0f; }`, `struct Brace…
  - `UnitTests/Play/AimBraceTests.cpp` (Linux).
- **Change**
  - `Play/PlaySession.cpp` — each tick while aiming, 2 rays (low and high, `shoulderBoomRay`) forward along look-yaw; `surfaceInRange` = hit within `probeDistance` and the hit height above feet inside `[minHeight, maxHeight]`; run …
  - `Play/AimTuning.*`, `content/weapons/aim.json` — the `brace` object shown below; defaults `swayScale 1.0, recoilScale 1.0` (neutral).
  - `Play/AimHudState.h` — `bool braced`; `CombatHud.h` draws a small tick on the reticle while braced.
  - `scripts/linux-tests/run.sh` — add the test.
- **JSON keys**

```
"brace": { "probeDistance": 0.55, "minHeight": 0.7, "maxHeight": 1.4, "blendSeconds": 0.2, "swayScale": 1.0, "recoilScale": 1.0 }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimBrace.BlendsInAndOutOnWallTime` | Reaches 1 in `blendSeconds` when in range and aiming; returns to 0 when out. |
  | `AimBrace.HeightWindow` | Height 0.5 and 1.6 do not brace; 1.0 does. |
  | `AimBrace.NoBraceWhenNotAiming` | aiming false → target 0. |
  | `AimBrace.ScalesCompose` | Brace 0.5 × stance 0.8 = 0.4 on sway. |
  | `PlaySession.BraceProbeUsesInjectedQuery (MSVC)` | A fake query returning 1.0 m triggers brace. |

- **Windows/MSVC manual checks**
  - Walk the rifle up to a table/crate/wall at waist height while scoped: tick appears and sway calms (after tuning); at a pillar too tall/short nothing.
  - Moving away releases within 0.2 s; no flicker at edges (hysteresis: use `probeDistance` to enter and `probeDistance + 0.1` to stay).

### PR 15 — Spread shaping: gaussian, bloom, rested first shot, recoil pattern, seeded RNG

- **Branch** `aim/spread-bloom-first-shot` · **Base** main (after 05, 13) · **Size** M (about 450 lines + tests) · **Needs** 05, 13 · **Brief** `briefs/15-spread-bloom-first-shot.md`
- **Goal.** Make spread feel authored: a clamped gaussian distribution, per-shot bloom that decays, a rested first shot that is nearly exact, an optional recoil pattern, and one seeded `AimRng` so every aim random draw is deterministic. Ship neutral (uniform cone, no bloom, no pattern).
- **Add**
  - `Play/AimRng.h` — header-only SplitMix/PCG32 `AimRng { uint64_t state; float next01(); float nextSigned(); }`, `gaussianClamped(AimRng&, float sigmaFraction, float clampSigmas)`.
  - `Play/AimSpread.h` — `struct SpreadTuning { float distribution = 0 /*0 uniform, 1 gaussian*/; float sigmaFraction = 0.5f; float clampSigmas = 2.0f; float bloomPerShotDeg = 0; float bloomHalfLifeSeconds = 0.25f; float bloomMaxDe…
  - `UnitTests/Play/AimRngTests.cpp`, `AimSpreadTests.cpp` (Linux).
- **Change**
  - `Weapons/Weapon.h` — `WeaponFireRequest` gains `float spreadSample[2]`/`AimAngles` optional pre-sampled offsets: when `hasSpreadSample` is true `ProjectileWeapon::fire` uses them instead of its own random draw (keeps NPC behavi…
  - `Play/PlayerCombat.cpp` — at fire: compute current spread via `currentSpreadDeg`, sample with the session `AimRng`, set the request; call `onShot`. Recoil yaw uses the same RNG through the request (`recoilYawSample`) so the ses…
  - `Play/PlaySession.h/.cpp` — `PlayRuntime::aimRng` seeded from a session seed (`PlaySession::seedAim(uint64_t)`; default constant; both apps pass a time-based seed in play start; tests pass a fixed seed), `SpreadState spread`; `…
  - `Play/AimTuning.*`, `content/weapons/aim.json` — `spread.{distribution:"uniform", sigmaFraction, clampSigmas, bloomPerShotDeg, bloomHalfLifeSeconds, bloomMaxDeg, movingAddDeg, restedSeconds, restedMaxSpeed, restedScale, firstSh…
  - `Play/AimHudState.h` / `CombatHud.h` — crosshair gap uses `spreadPx` from the **current** spread including bloom.
  - `scripts/linux-tests/run.sh` — add test files.
- **JSON keys**

```
"spread": { "hipDeg": 2.0, "adsDeg": 0.15, "distribution": "uniform", "sigmaFraction": 0.5, "clampSigmas": 2.0, "bloomPerShotDeg": 0.0, "bloomHalfLifeSeconds": 0.25, "bloomMaxDeg": 0.0, "movingAddDeg": 0.0, "restedSeconds": 0.5, "restedMaxSpeed": 0.2, "restedScale": 1.0, "firstShotScale": 1.0 }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimRng.DeterministicFromSeed` | Two RNGs with the same seed produce the same 1 000 values; different seeds differ. |
  | `AimRng.Uniform01InRange` | Values in [0, 1). |
  | `AimSpread.GaussianClampedBounded` | \|x\| ≤ clampSigmas·sigma over 100 000 draws; mean ≈ 0. |
  | `AimSpread.UniformDefaultMatchesLegacyBounds` | distribution 0: angles stay inside the cone; area-uniform. |
  | `AimSpread.BloomDecaysOnPlayerClock` | After one half-life of player time bloom halves. |
  | `AimSpread.BloomCapped` | Never exceeds `bloomMaxDeg`. |
  | `AimSpread.RestedFirstShotScalesDown` | still for `restedSeconds`, speed ≤ max: spread × `restedScale × firstShotScale`; moving: unscaled. |
  | `AimSpread.PatternIndexesAndResets` | Shot n reads pattern[n]; after reset time it restarts at 0. |
  | `ProjectileWeapon.PresampledSpreadIsUsed (MSVC)` | `hasSpreadSample` direction = expected deflection; false keeps legacy path. |

- **Windows/MSVC manual checks**
  - Defaults: shooting feels the same.
  - With bloom 0.4°/shot locally: sustained fire widens the crosshair gap and groups; stop for 1 s and it tightens.
  - Check one fixed seed produces the same group twice (restart Sandbox with a debug fixed seed flag).

### PR 16 — Aim progression: skill, mutation and mod stats with floors and caps

- **Branch** `aim/progression-stats` · **Base** main (after 13, 15) · **Size** L (about 650 lines + tests) · **Needs** 13, 15 · **Brief** `briefs/16-progression-stats.md`
- **Goal.** Make aim improve with practice (Shoot skill levels), mutations (upgrades via their `mods`), and a mod seam, with one resolver that multiplies the sources and applies floors/caps so nothing can reach zero sway or instant ADS.
- **Add**
  - `Play/AimProgression.h` — header-only, pure: `struct AimSource { float swayScale = 1, adsTimeScale = 1, recoilScale = 1, spreadScale = 1, breathSecondsAdd = 0; }`, `struct AimProgressionLimits { float swayFloor = 0.35f, adsTime…
  - `Play/AimStatNames.h` — string constants for the upgrade stats: `aim.swayScale`, `aim.adsTimeScale`, `aim.recoilScale`, `aim.spreadScale`, `aim.holdBreathAdd`.
  - `UnitTests/Play/AimProgressionTests.cpp` (Linux).
- **Change**
  - `Character/SkillLimits.h` — add `kSwayScaleMin 0.40f / Max 1.00f`, `kAdsTimeScaleMin 0.60f / Max 1.00f`.
  - `Character/SkillCatalog.h/.cpp` — add `SkillScalar::SwayScale`, `AdsTimeScale` and their name parsing/built-ins (default identity, so a skills file without them is unchanged). Optional `"curve": "linear" | "easeOut"` per scalar…
  - `content/skills/skills.json` — `shoot` gains `{ "id": "swayScale", "atLevel1": 1.0, "atMaxLevel": 0.70, "min": 0.40, "max": 1.0 }` and `{ "id": "adsTimeScale", "atLevel1": 1.0, "atMaxLevel": 0.80, "min": 0.60, "max": 1.0 }`. (F…
  - `Play/PlaySession.cpp` — build `AimSource` list each time the facility fx or the skill level changes (cache; not per frame): skill (via `skillScalar`), mutations (`combinedStat(m_facility.fx, "aim.swayScale")` etc.), mods (same…
  - `Play/PlaySession.h/.cpp` — add `UpgradeEffects m_modEffects` (starts empty) with `void setAimModEffects(const UpgradeEffects&)` and `void clearAimModEffects()`. It is combined with the mutation effects by the resolver, as one …
  - Document in a comment on `setAimModEffects` the intended content, as examples only: a **faster muscle tissue** mod (for example `aim.adsTimeScale mul 0.9`) and a **nerve-steadying drug** (for example `aim.swayScale mul 0.85`). …
  - `content/upgrades.json` — one example mutation using only `mods`: `steady_hands` (`aim.swayScale mul 0.8`, cost 3 research). Name and cost are placeholders for Travis to rename.
  - `Play/AimHudState.h`, `Sandbox/SandboxHud.cpp` — debug overlay in the Sandbox HUD (existing aim tuning section near `:2084`): shows each source and the resolved stat.
  - `UnitTests/Character/SkillCatalogTests.cpp`, `UnitTests/Gameplay/UpgradeTests.cpp` — extended.
  - `scripts/linux-tests/run.sh` — add `AimProgressionTests.cpp`.
- **JSON keys**

```
// skills.json shoot.scalars: swayScale, adsTimeScale
// aim.json:
"progression": { "limits": { "swayFloor": 0.35, "adsTimeFloor": 0.50, "recoilFloor": 0.35, "spreadFloor": 0.40, "maxHoldBreathSeconds": 8.0 } }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimProgression.IdentityWhenNoSources` | Empty or all-1 sources return 1/1/1/1/0. |
  | `AimProgression.ScalesMultiply` | 0.7 × 0.8 × 0.64 = 0.3584. |
  | `AimProgression.FloorClampsAtPointThreeFive` | 0.288 → 0.35. |
  | `AimProgression.CeilingClamps` | 3.0 sway → ceiling. |
  | `AimProgression.BreathAddsAndCaps` | 4 + 2 + 3 = 9 → 8. |
  | `AimProgression.NonFiniteSourceIgnored` | NaN source treated as identity. |
  | `SkillCatalog.ParsesSwayAndAdsScalars (MSVC)` | Defaults, parsed values, `curve: easeOut` differs from linear at mid level. |
  | `SkillCatalog.MissingNewScalarsAreIdentity (MSVC)` | An old skills.json yields 1.0. |
  | `Upgrades.MutationWithOnlyModsParses (MSVC) — in UpgradeTests.cpp` | `steady_hands` parses and `combineUpgrades` yields `aim.swayScale` 0.8. |
  | `PlaySession.OwningSteadyHandsLowersSway (MSVC)` | Resolved sway scale 0.8 with the mutation owned, 1.0 without. |
  | `AimProgression.ModSourceStacksLikeMutation` | A mod source of 0.85 and a mutation of 0.8 give 0.68 before floors. |
  | `PlaySession.ModEffectsApplyAndClear (MSVC)` | `setAimModEffects` with `aim.swayScale` 0.85 lowers the resolved sway scale; `clearAimModEffects` restores it. |
  | `PlaySession.ProgressionRecoilBelowOldFloor (MSVC)` | Resolved recoil scale 0.5 with scoped ADS 0.35 gives a kick scaled by 0.175 (above the 0.10 clamp floor), not 0.70. |

- **Windows/MSVC manual checks**
  - Sandbox debug overlay: raise Shoot level (shoot dummies), see `swayScale` fall toward 0.7 and ADS time shorten; buy `steady_hands` in the facility UI and see ×0.8 stack.
  - Quick-save/load: stats recompute correctly after load.
  - `scripts\check-content.ps1` passes.

### PR 17 — Hit markers: hit, kill and head marker feedback

- **Branch** `aim/hit-feedback` · **Base** main (after 04) · **Size** M (about 350 lines + tests) · **Needs** 04 · **Brief** `briefs/17-hit-feedback.md`
- **Goal.** Give hit/kill/head feedback for player shots (HUD tick plus a UI-bus sound), driven by the same hit event that now awards XP. Works for predicted client hits and host-confirmed hits without double-playing.
- **Add**
  - `Play/HitMarker.h` — plain data: `enum class MarkerKind : uint8_t { None, Hit, Head, Kill }`, `struct MarkerState { MarkerKind kind; float age; }`, `MarkerKind markerFor(Combat::HitPart, bool killed)`, `void stepMarker(MarkerSt…
  - `UnitTests/Play/HitMarkerTests.cpp` (Linux).
- **Change**
  - `Play/HitPrediction.h` — `HitCue::Marker = 1 << 5`; `predictedHitCues` includes Marker for ranged only (not Kill, which only the host knows); `hostHitCues` includes it for `mine`; update `UnitTests/Play/HitPredictionTests.cpp` …
  - `Play/PlayerCombat.cpp` — `playHitCues` handles Marker: set `runtime.marker` and play the UI sound `marker.hit|head|kill` (silent + one log line if the asset is missing).
  - `Play/AimHudState.h`, `Play/CombatHud.h` — marker tick drawn at the reticle (white hit, orange head, red kill) fading on wall time.
  - `content/weapons/aim.json` — `feedback { markerSeconds, hitSound, headSound, killSound }`. Sound asset names are placeholders; Travis supplies the audio files (see windows checks).
  - `scripts/linux-tests/run.sh` — add test.
- **JSON keys**

```
"feedback": { "markerSeconds": 0.18, "hitSound": "ui/marker_hit", "headSound": "ui/marker_head", "killSound": "ui/marker_kill" }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `HitMarker.HeadBeatsHit` | Head part, not killed → Head. |
  | `HitMarker.KillBeatsHead` | killed → Kill. |
  | `HitMarker.FadesOnWallTime` | After `markerSeconds` the kind is None. |
  | `HitPrediction.PredictedRangedIncludesMarker (MSVC)` | Ranged predicted cues include Marker; melee do not. |
  | `HitPrediction.ConfirmedDoesNotReplayMarker (MSVC)` | Reconcile Confirmed omits the Marker bit. |

- **Windows/MSVC manual checks**
  - Sandbox: shoot a dummy: tick + sound; headshot orange; kill red; shoot a wall: nothing.
  - Slider 0.25×: marker lasts the same wall time.
  - Net client hitting a host actor: one marker per shot.

### PR 18 — Scope glint: guards react to light on the lens, not to raising the scope

- **Branch** `aim/scope-glint` · **Base** main (after 09; independent of 16) · **Size** L (about 600 lines + tests) · **Needs** 09 · **Brief** `briefs/18-scope-glint.md`
- **Goal.** D8: aiming through a scope adds a glint to the player's visibility for guards whose line of sight and view cone already see the player. Raising the scope makes **no sound stimulus**. The glint depends on the sun direction, the scope angle and the guard's position.
- **Add**
  - `AI/ScopeGlint.h` — header-only: `struct ScopeGlintSource { bool active; Math::Vector3f lensPos; Math::Vector3f lookDir; float adsAlpha; float sunElevation; Math::Vector3f sunDir; bool hidden; }`, `struct GlintTuning { float we…
  - `content/ai/scope-glint.json` — tuning, per-game overridable (`resolveContentFile`, whole-file replace). Default `weight 0.0` = off.
  - `AI/ScopeGlintParse.cpp` / `AI/ScopeGlintLoad.cpp` — pure parse + MSVC load.
  - `UnitTests/AI/ScopeGlintTests.cpp` (Linux; add parse file).
- **Change**
  - `AI/AiSystem.h/.cpp` — `void setScopeGlint(const ScopeGlintSource&)` stored like `m_playerExposure`; at :2247 when `bodyShown ≥ 0.05` (the guard already sees the player) `in.exposure = clamp(bodyShown * m_playerExposure + glint…
  - `Play/PlaySession.cpp` — each tick build `ScopeGlintSource` from the camera (`GetPosition()`, `GetLook()`), `aim.alpha()`, `m_host.sunDir/sunElevation`, and a plain `hidden = m_facility.hiddenIn.valid()`; call `ai.setScopeGlint…
  - `Play/AimHudState.h` / `CombatHud.h` — `glint01` drawn as a faint lens flare (the player sees their own glint risk).
  - `scripts/linux-tests/run.sh` — add test + parse file.
- **JSON keys**

```
{ "version": 1, "weight": 0.0, "coneDeg": 25.0, "minSunElevationDeg": 5.0, "rangeMax": 120.0, "hiddenScale": 0.5, "nightScale": 0.0 }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `ScopeGlint.ZeroWeightIsZero` | weight 0 → 0. |
  | `ScopeGlint.NeedsAdsAlpha` | adsAlpha 0 → 0; 1 → max. |
  | `ScopeGlint.ConeFalloff` | Guard on the reflection axis > off-axis > outside cone (0). |
  | `ScopeGlint.SunBelowHorizonIsZero` | sunElevation below min → 0. |
  | `ScopeGlint.RangeFalloff` | Beyond `rangeMax` → 0; linear-ish decrease inside. |
  | `ScopeGlint.HiddenScales` | hidden → ×hiddenScale. |
  | `ScopeGlintParse.DefaultsAndClamps` | Missing keys keep defaults; negative weight clamps to 0. |
  | `AiSystem.GlintRaisesExposureOnlyWhenSeen (MSVC)` | Guard with bodyShown ≥ 0.05 gets higher exposure; guard behind a wall (bodyShown 0) does not. |
  | `AiSystem.RaisingScopeEmitsNoStimulus (MSVC)` | No `SoundStimulus` event is queued. |

- **Windows/MSVC manual checks**
  - Sandbox with sun up: scope toward a guard in the open: its suspicion rises faster (after weight > 0); scope away or at night: no change.
  - Raising the scope next to a guard out of view: no reaction.
  - Hidden in a locker, scoping toward a guard in sunlight: the guard's suspicion rises at about half the open-ground rate (weight > 0); not scoping: no change.

### PR 19 — Aim preferences and accessibility: sensitivity, hold/toggle, shake, sway reduction

- **Branch** `aim/prefs-accessibility` · **Base** main (after 07, 12, 13) · **Size** L (about 600 lines + tests) · **Needs** 07, 12, 13 · **Brief** `briefs/19-prefs-accessibility.md`
- **Goal.** Persist player aim preferences in the same `settings.json` as master volume and expose them on the Sandbox settings page: look sensitivity (mouse, pad), invert Y, hold-or-toggle for scope, hold-breath and Focus, camera shake scale, and a sway-reduction option (accessibility).
- **Add**
  - `Play/AimPrefs.h` — pure: `struct AimPrefs { float mouseSens = 1; float padSens = 1; bool invertY = false; bool padInvertY = false; bool scopeToggle = false; bool breathToggle = false; bool focusToggle = false; float shakeScale…
  - `Play/AimPrefsStore.cpp` — MSVC: `AimPrefs loadAimPrefs()` / `bool saveAimPrefs(const AimPrefs&)` using the same path function as `MasterVolumePref.cpp` (reuse it; if it is file-local, expose `settingsFilePath()` from there rat…
  - `UnitTests/Play/AimPrefsTests.cpp` (Linux).
- **Change**
  - `Play/PlaySession.h/.cpp` — `setAimPrefs(const AimPrefs&)`; sensitivity multiplies mouse count and pad rate; `invertY` flips pitch input; `shakeScale` scales PR 07 rotational gain and the existing translational `shake`; `swaySc…
  - `Ui/RmlUiHost.h/.cpp`, `content/ui/menus/settings.rml`, `Sandbox/SandboxApp.cpp` — rows for the new prefs (sliders for sens/shake/sway, checkboxes for toggles/invert); same write-on-release pattern as the volume slider (`Sandbo…
  - Both apps load prefs at start (`loadAimPrefs`) and pass them to `PlaySession`. `Editor/EditorUi.cpp` or `EditorPlay.cpp` start-of-play hook: one call; no UI.
  - `scripts/linux-tests/run.sh` — add `AimPrefsTests.cpp`.
- **JSON keys**

```
"aim": { "mouseSens": 1.0, "padSens": 1.0, "invertY": false, "padInvertY": false, "scopeToggle": false, "breathToggle": false, "focusToggle": false, "shakeScale": 1.0, "swayScale": 1.0 }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimPrefs.DefaultsWhenMissing` | Empty or `{}` → defaults. |
  | `AimPrefs.ParsesAndClamps` | Out-of-range values clamp; wrong types keep defaults. |
  | `AimPrefs.MergePreservesMasterVolume` | `mergeAimPrefs` of `{"masterVolume":0.4}` keeps 0.4 and adds `aim`. |
  | `AimPrefs.MergeIsIdempotent` | Merging twice gives identical text. |
  | `AimPrefs.CorruptJsonYieldsDefaults` | Truncated JSON → defaults, merge returns a fresh valid object. |
  | `MasterVolumePref.KeepsAimObject (MSVC)` | `saveMasterVolume` after `saveAimPrefs` leaves the `aim` object. |
  | `PlaySession.InvertYFlipsPitch (MSVC)` | Same mouse delta gives opposite pitch. |
  | `PlaySession.ScopeToggleLatches (MSVC)` | Press-release-press toggles aim up then down. |

- **Windows/MSVC manual checks**
  - Sandbox settings: change each pref, restart: values persist; master volume still persists.
  - Toggle scope: press once to scope, again to unscope; switching to sword, or between rifle and pistol, unscopes.
  - The hold-breath and Focus toggle checkboxes save and reload, but change nothing you can see, because those actions are unbound (Q8). With the PR 12 debug checkboxes, the latches behave as toggles.
  - Shake 0%: hits no longer shake; sway 50%: visible calmer sway.
  - Editor Play reads the same prefs.

### PR 20 — Bullet time core: controller, clocks, caps, gating and HUD meter

- **Branch** `aim/bullet-time-core` · **Base** main (after 02, 05-08, 12, 13, 15) · **Size** L (about 800 lines + tests) · **Needs** 02, 05, 06, 07, 08, 12, 13, 15, 19 · **Brief** `briefs/20-bullet-time-core.md`
- **Goal.** Implement the Focus mechanic's engine side. While active the world runs at scale `s < 1` and the player's aim, fire and look run at `k` times world time, so with `k·s ≤ r_max` the player aims at up to real speed (or faster than real in higher tiers). The meter and ramp run on real time. It is off unless a Focus tier is granted; PR 21 grants tiers from mutations.
- **Add**
  - `Play/BulletTime.h` — pure header: `struct BulletTier { float scale = 0.30f; float kTarget = 3.33f; float maxRatio = 1.0f; float meterSeconds = 4.0f; float regenSeconds = 30.0f; bool hasCaps = false; FastPlayerCaps caps; }`, `s…
  - `Play/BulletTimeParse.cpp` (pure) / `Play/BulletTimeLoad.cpp` (MSVC) and `content/player/bullet-time.json`.
  - `UnitTests/Play/BulletTimeTests.cpp` (Linux).
- **Change**
  - `Play/PlaySession.h/.cpp` — `PlayRuntime::bullet` (`BulletState`); `int focusTier() const`; `void setBulletTimeAllowed(bool)`; `void setFocusTierOverride(int)` (Sandbox debug and tests). In `scaleDt` before computing `s`: `Bull…
  - `Play/PlayerCombat.cpp` — after a player shot: `if (playerOverReal > 1) <fired ranged weapon>.raiseCooldownTo(cappedFireCooldown(...))` on the weapon that fired: the rifle, or the pistol when slot 3 is active (PR 11 added `acti…
  - `Play/PlaySession.cpp` `tickPawn` — pad look rate × `cappedSensitivityMultiplier(ks)/ks` so pad and mouse have the same cap.
  - `Play/AimHudState.h`, `Play/CombatHud.h` — `bulletMeter01`, `bulletActive`; draw a thin vertical meter by the reticle only while Focus is owned; a subtle desaturation vignette while active (HUD-only).
  - `Sandbox/SandboxApp.cpp` (both `scaleDt` call sites need no change) — each frame `m_play.setBulletTimeAllowed(network().role() == NetRole::Idle)`; `Editor/EditorUi.cpp:~1326` same (Editor Play is offline → `true`). `Sandbox/San…
  - `Play/PlaySession.cpp` — Focus input: `focusHeld = prefs.focusToggle ? latched : focusAction()`, where `focusAction()` is the PR 12 helper: the debug override `setAimActionOverride` when set, else `playButtonHeld(m_host, kActio…
  - `focus` is defined in `Play/AimActions.h` (PR 12) but **not bound** to any key or button (Travis, Dec 10 2026, Q8). Do not add a binding. Drive Focus in tests and manual checks through the debug override or `setFocusTierOverrid…
  - `scripts/linux-tests/run.sh` — add `BulletTimeTests.cpp` + `BulletTimeParse.cpp`.
- **JSON keys**

```
{ "version": 1, "rampInSeconds": 0.15, "rampOutSeconds": 0.25, "minMeterToStart": 0.2, "cooldownSeconds": 0.5,
  "fastCaps": { "maxShotsPerRealSecond": 10, "maxSensitivityMultiplier": 1.25 },
  "tiers": [
    { "scale": 0.30, "kTarget": 3.33, "maxRatio": 1.0, "meterSeconds": 4.0, "regenSeconds": 30 },
    { "scale": 0.25, "kTarget": 4.0,  "maxRatio": 1.0, "meterSeconds": 5.0, "regenSeconds": 25 },
    { "scale": 0.20, "kTarget": 7.5,  "maxRatio": 1.5, "meterSeconds": 6.5, "regenSeconds": 20,
      "fastCaps": { "maxShotsPerRealSecond": 10, "maxSensitivityMultiplier": 1.25 } }
  ] }   // all values are [tune] placeholders; Travis decided on Dec 10 2026 (Q7) that there are no tier prerequisites at this time and the values stay placeholders
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `BulletTime.NoTierNeverStarts` | tier 0 → scale 1, k 1. |
  | `BulletTime.RampInOnRealTime` | wall 0.15 s at 1/60 steps reaches ramp 1; scale = tier.scale. |
  | `BulletTime.MeterDrainsAndEndsActive` | Holding drains the meter in `meterSeconds` real seconds; at 0 it ends and starts the cooldown. |
  | `BulletTime.CooldownBlocksRestart` | During cooldown `want` is ignored. |
  | `BulletTime.RegenWhenInactive` | Meter refills over `regenSeconds` real seconds, only once the ramp is 0. |
  | `BulletTime.MinMeterToStart` | meter 0.1 < 0.2: cannot start. |
  | `BulletTime.NetGateBlocks` | allowed false: ramps out, no start. |
  | `BulletTime.ZeroWallDtKeepsState` | wallDt 0: all state unchanged (paused). |
  | `BulletTime.KRespectsRMaxDuringRamp` | At every ramp sample `k·s ≤ maxRatio` and `k ≥ 1` (via `makeAimClocks`). |
  | `BulletTime.FasterTierAllowsRatioAboveOne` | tier 3: `k·s` reaches 1.5. |
  | `BulletTime.CapsFollowTierOrGlobal` | A tier without `fastCaps` returns the global caps; tier 3 returns its own; `cappedFireCooldown`/`cappedSensitivityMultiplier` ignore them when `player/wall ≤ 1`. |
  | `BulletTimeParse.DefaultsAndClamps` | Missing keys keep defaults; scale clamps to 0.05..1; kTarget ≥ 1; maxRatio 0.5..4. |
  | `ProjectileWeapon.RaiseCooldownToBypassesSkillClamp (MSVC)` | Cooldown 0.4 × 0.85 floor does not limit `raiseCooldownTo(0.9)`. |
  | `PlaySession.BulletTimeScalesWorldNotPlayer (MSVC)` | With override tier 1 active: world dt = 0.3×wall, player dt ≈ wall. |
  | `PlaySession.DevSliderMultipliesBulletScale (MSVC)` | slider 0.5 × s 0.3 = 0.15; `simTimeScale()` still returns 0.5. |
  | `PlaySession.FireCapLimitsShotsPerRealSecond (MSVC)` | Tier 3, hold fire for 1 real second: ≤ 10 shots. |
  | `PlaySession.NoBulletTimeOnClient (MSVC)` | `setBulletTimeAllowed(false)`: scale stays 1. |
  | `BulletTime.HigherTierHasLongerMeter` | Tier 3 lasts `meterSeconds` 6.5 real seconds vs tier 1's 4.0. |

- **Windows/MSVC manual checks**
  - Sandbox debug: set tier 1, tick "Debug: Focus" in the debug HUD (no key or button is bound): world slows, your crosshair still moves at normal speed (mouse and stick), fire rate looks normal, enemies/projectiles slow; release: ramps back.
  - Meter drains and regens on wall time even when the dev slider is 0.25×.
  - Tier 3: aim moves 1.5× faster than real but capped; shots cap visible.
  - Open the pause menu: meter frozen; resume continues.
  - Join a net session: Focus does nothing; leave: works again.
  - Press every key and pad button with Focus owned: nothing starts bullet time.
  - No hitches at ramp start/stop; physics objects do not jitter at s 0.2.

### PR 21 — Focus mutation: tiers as upgrades

- **Branch** `aim/focus-mutation-content` · **Base** main (after 20) · **Size** S (about 200 lines + tests) · **Needs** 16, 20 · **Brief** `briefs/21-focus-mutation-content.md`
- **Goal.** Make Focus a mutation Travis can unlock later: three tier upgrades in `content/upgrades.json` using only `mods`, and a way for `PlaySession::focusTier()` to read them. Needs `hasCombinedStat` because `combinedStat` returns 1.0 for an absent stat.
- **Add**
  - `UnitTests/Gameplay/UpgradeTests.cpp` additions (existing file).
- **Change**
  - `Gameplay/Upgrades.h/.cpp` — `bool hasCombinedStat(const UpgradeEffects&, std::string_view stat)`: true for any `extra` entry with that stat; for the five named fields true when the value differs from its identity. `combinedSta…
  - `content/upgrades.json` — add `focus_1`, `focus_2`, `focus_3`, each with `mods: [{ "stat": "bulletTime.t1" | "t2" | "t3", "op": "add", "value": 1 }]`. Names, descriptions and costs are placeholders (e.g. 4/6/8 research plus bio…
  - `Play/AimStatNames.h` — constants `kStatBulletTier1/2/3`.
  - `Play/PlaySession.cpp` — `focusTier()`: override if set, else highest N with `hasCombinedStat(m_facility.fx, ...)`. Cached with the other aim sources (PR 16).
  - `UnitTests/Play/FacilityTests.cpp` — extend only if buying an upgrade has an existing helper to reuse.
- **JSON keys**

```
{ "id": "focus_1", "name": "Focus I", "description": "Slow the world while you aim.", "mods": [ { "stat": "bulletTime.t1", "op": "add", "value": 1 } ], "cost": [ { "item": "research", "count": 4 }, { "item": "bio_material", "count": 2 } ] }
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `Upgrades.HasCombinedStatDistinguishesAbsent` | Absent stat: false while `combinedStat` returns 1.0; owned `bulletTime.t1`: true. |
  | `Upgrades.HasCombinedStatForNamedFields` | `speed` unmodified false; with `fast_legs` true. |
  | `Upgrades.FocusTiersParse` | The shipped upgrades file parses; `focus_2` yields `bulletTime.t2`. |
  | `Upgrades.TiersAreIndependent` | Owning only `focus_3` sets only t3. |
  | `PlaySession.FocusTierFromOwnedUpgrades (MSVC)` | Owning focus_1 and focus_2 → tier 2; none → 0; override wins. |

- **Windows/MSVC manual checks**
  - Sandbox/Crisper facility: buy Focus I, then tick "Debug: Focus" in the debug HUD: time now slows. Focus II/III change feel per the JSON. No key is bound to Focus (Q8).
  - Quick-save with Focus owned, reload: still owned.

### PR 22 — Bullet time audio, HUD timers and physics audit

- **Branch** `aim/bullet-time-audio-polish` · **Base** main (after 20) · **Size** M (about 450 lines + tests) · **Needs** 20 · **Brief** `briefs/22-bullet-time-audio-polish.md`
- **Goal.** Make bullet time feel right: world sounds slow in pitch and soften, the player's own shots and UI stay at normal pitch, HUD/UI timers stay on real time, and physics presentation does not jitter at low scale.
- **Add**
  - `Audio/WorldPitch.h` — pure: `float worldPitchForScale(float s, float follow)` = `clamp(lerp(1, s, follow), 0.5, 1)`, `float worldMuffleForScale(float s)` (0..1).
  - `UnitTests/Audio/WorldPitchTests.cpp` (Linux).
- **Change**
  - `Audio/AudioSystem.h/.cpp` — `void setWorldPitchScale(float)` and `void setWorldMuffle(float)`; applied to every non-`ui`, spatial voice at the `SetFrequencyRatio` site (pitch × scale, then the existing clamp) and combined with…
  - `Play/PlaySession.cpp` — each frame `audio.setWorldPitchScale(worldPitchForScale(effectiveScale, follow))` and muffle from the bullet ramp (not from the dev slider unless `follow` is configured for it); `content/player/bullet-t…
  - HUD/timer audit: list every place a HUD/UI timer reads `m_simDt`/world dt (`rg "m_simDt" Sandbox Editor Play Ui`); change only those that animate UI, banners, markers or meters to wall dt; record the audited list in the PR desc…
  - Physics audit: step the Sandbox with the dev slider at 0.05 and with bullet time; fix any interpolation-alpha jitter found in `PhysicsWorld` use sites (alpha must come from the world accumulator, not wall dt). If no jitter is f…
  - `scripts/linux-tests/run.sh` — add `WorldPitchTests.cpp`.
- **JSON keys**

```
"audio": { "pitchFollow": 0.5, "muffle": 0.6 }   // content/player/bullet-time.json
```
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `WorldPitch.IdentityAtScaleOne` | s 1 → pitch 1, muffle 0. |
  | `WorldPitch.ClampsToHalf` | s 0.05, follow 1 → 0.5. |
  | `WorldPitch.FollowBlends` | s 0.25, follow 0.5 → 0.625. |
  | `WorldPitch.MuffleMonotone` | Muffle rises as s falls. |
  | `AudioSystem.WorldPitchSkipsUiVoices (MSVC)` | If the existing audio tests can run without a device, assert `ui` voices ignore the scale; otherwise cover the rule in the pure helper and say so in the PR. |

- **Windows/MSVC manual checks**
  - Bullet time: footsteps/enemy sounds drop in pitch and soften; your gunshot and UI clicks stay normal; release: smooth return, no clicks.
  - Pause menu timers/banners keep correct real durations at 0.25×.
  - Physics crates falling during bullet time look smooth.

### PR 23 — Feel pass: switch the shipped data from legacy-neutral to the researched values

- **Branch** `aim/feel-pass` · **Base** main (after 06, 08, 09, 13-18) · **Size** S (JSON only, plus one test update) · **Needs** 06, 08, 09, 13, 14, 15, 16, 18 · **Brief** `briefs/23-feel-pass.md`
- **Goal.** After Travis has played the neutral builds, flip the JSON defaults to the researched starting values. Data-only, so it can be tuned and reverted without code. Do not merge before hands-on testing.
- **Add**
  - none
- **Change**
  - `content/weapons/aim.json` — set the [tune] values from the table below (rifle; pistol scaled in the same ratios).
  - `content/ai/scope-glint.json` — `weight 0.35`.
  - `UnitTests/Play/AimTuningTests.cpp` — replace `DefaultsMatchLegacyAimSettings` with `ShippedFileMatchesExpectedKeys` (checks shipped file parses with no error and values are in range) and keep the header-defaults test (header d…
- **Unit tests**

  | Test | Asserts |
  |---|---|
  | `AimTuning.ShippedFileMatchesExpectedKeys` | The shipped `aim.json` parses with no error; every value is inside its clamp range. |

- **Windows/MSVC manual checks**
  - Play 15 minutes: hip fire, scope, crouch, move, hold breath ("Debug: hold breath" checkbox), brace on a table, hide-spot scope, switch rifle ↔ pistol (Digit2 / Digit4, pistol granted from the debug menu), Focus tiers ("Debug: Focus" checkbox). Adjust values in JSON only.
  - Gamepad session of the same. Hold breath and Focus are unbound on keyboard and pad (Q8); use the debug checkboxes.
  - Scoped bursts kick at the tuned 0.35 scale; the `recoilClamp` bounds stay as PR 05 left them.
  - Measure frame time with scope full-screen: unchanged within noise.

### PR 24 — Design doc, README and skills-doc updates

- **Branch** `aim/design-docs` · **Base** main (last) · **Size** S (docs only) · **Needs** all · **Brief** `briefs/24-design-docs.md`
- **Goal.** Land the design documentation after the code, as repo convention requires (implementation PRs do not commit `DESIGN-*.md`; `Character/DESIGN-skills.md` states it).
- **Add**
  - `Play/DESIGN-aim.md` — status Accepted. Sections: clock model (below), aim ray and reticle, offset/sway/shake, ADS and first person, progression resolver, glint, bullet time, prefs, content files, tests, open items (aim assist,…
- **Change**
  - `README.md` — add rows for `content/weapons/aim.json`, `content/player/bullet-time.json`, `content/player/look.json`, `content/ai/scope-glint.json`; extend the `content/upgrades.json` and `content/weapons/weapons.json` (pistol)…
  - `Character/DESIGN-skills.md` — Shoot XP is per hit with the repeat ledger; new scalars `swayScale`, `adsTimeScale`.
- **Unit tests**

  No code tests (docs only).

- **Windows/MSVC manual checks**
  - None.


## 7. Risks and mitigations

| Risk | Why | Mitigation in the plan |
|---|---|---|
| **Determinism / replay** | No replay system exists today, so nothing breaks now; but `Math::RandF` is global `rand()`, and bullet-time ramp/meters depend on wall dt | All new aim randomness uses a seeded per-session `AimRng` (PR 15), sway noise is a pure function of (time, seed) (PR 01/06), no new `rand()`. A future replay must record the wall dt and focus input per frame (documented in the design doc). Tests fix seeds |
| **Net sessions** | A host slowdown slows peers; host checks assume 20 Hz real cadence and rifle numbers; clients predict their own shots | Bullet time only when `NetRole::Idle` (PR 20); pistol bounded by rifle limits (PR 11); `NetAttackRequest.aimDir` already carries the deflected ray; XP only on the authoritative side (PR 04); pistol slot 3 reported as `Projectile` (PR 11). Bullet time over the network is out of scope: solo only (decided Dec 10 2026, Q3) |
| **Hidden-state regression** | Hiding blocks aim today; the body model visibility is owned by `Facility::showBody`; first person also hides the body; `hidden` zeroes exposure | PR 10 only changes the aim gate; PR 09 defines one visibility owner (`!hiddenIn && fpBlend < 0.5`) with tests; glint can reveal a hidden player at ×0.5 (decided Dec 10 2026, Q4); engine files never include `Facility.h` |
| **Recoil migration feel** | The kick is currently permanent; scoped recoil is secretly 0.70 | PR 05 keeps `climbFraction 1` and κ 1, so the offset split is neutral, but it loosens the clamp so the scoped 0.35 is honored (decided Dec 10 2026, Q6): scoped kicks get smaller in PR 05. The bounds are JSON (`recoilClamp`), so 0.70 can be restored in data. The recovering recoil arrives in PR 23 as a JSON flip that can be reverted |
| **Gamepad** | Hard-coded 0.2 deadzone, no curve, no sensitivity; `k·s > 1` amplifies stick turn | PR 12 data-driven curve; pad look scales with the same sensitivity cap as the mouse (PR 20); aim-assist seam is an identity function so a future design edits one place |
| **Perf** | Full-screen scope mask, per-tick brace rays, sway noise, per-guard glint, `WorldToScreen` per frame | Mask is ImGui geometry (no extra scene pass); ≤ 2 rays/tick only while aiming; noise is a few hashes per tick; glint reuses each guard's existing LOS/cone result and runs only for guards with `bodyShown ≥ 0.05`; PR 09/23 check frame time |
| **Hit-stop and timer tests change** | Hit-stop moves to wall time | PR 02 renames/updates `SimTimeScaleStretchesHitStop`; `HitStopSlowsOneShot` re-checked |
| **Mouse/pad parity under bullet time** | Mouse counts have no dt; pad does | Mouse uses frame `k·s`, pad uses player dt; both go through the same sensitivity cap |
| **Tier stat pitfall** | `combinedStat` returns 1.0 when a stat is absent | Tiers are independent presence flags `bulletTime.t1..t3` read with the new `hasCombinedStat` (PR 21) |
| **Linux harness gaps** | Harness lacks `EntityMaster.cpp`, `WeaponTuning.cpp`, `Skill*.cpp`, `PlaySession` | Parse and load are split; every pure header gets a Linux test; (MSVC) tests are marked in each brief |
| **Layering** | `Play/Facility.*` is Crisper-tagged; HUD uses ImGui | Plain-value seams; HUD drawing only in `Play/CombatHud.h`; `check-layering.ps1` in every brief |
| **Scope creep** | Research covers PiP, look lag, Dead Eye marking, aim assist, wolf scent | Explicitly deferred (list below) |

## 8. Open questions for Travis

Travis answered questions 1–8 on Dec 10 2026. They are recorded as decisions in section 2 ("Answers from Travis").

No open questions remain.

Not questions, but still open by decision: **aim assist** (seam only, PR 12) and **wolf scent** (no counterpart to glint is planned).

## 9. What the fresh check of main found

Main has **not moved**: `origin/main` is still `0e45b3a1ad3ef6be39895f79465473e9c6e5f537` ("Bug fixes", Dec 8, 2026, 10:50 PM PST), checked with `git ls-remote` and a fresh clone at `/workspace/de6-sway-plan-src` (0 commits ahead of the research baseline), so no line number is stale. Everything below was found by re-reading the code, not by drift. Where the research was wrong or incomplete:

- C++ standard: **C++23** in CMake and AGENTS.md; the Linux harness compiles **C++20**. No C++23-only library features are used in the tree. Research sketches' `std::expected` must go.
- `Editor/EditorPlay.cpp:1237/1249` is a second HUD reader of `aim.alpha()` (research listed only Sandbox).
- Recoil and cooldown clamps (`punchRecoil` ≥ 0.70, cooldown ≥ 0.85) were missed.
- `WeaponHit` carries `targetEntity` and `hitTarget` (bool); XP award point is `onPlayerWeaponHit` (`PlayerCombat.cpp:611`) before the replica branch. `noteShotXp` is at `PlayerCombat.cpp:275`, defined in `Character/SkillXp.cpp:161`.
- `scaleDt` loses wall dt before `tickSimulation` re-plans ticks (`planSimTicks(dt, 1)`); `accumulatePlayLook` is called at `PlaySession.cpp:1031`; mouse look has no time term and ignores the sim scale today.
- The camera is a third-person shoulder boom (`ShoulderCamera.h`), so first person is a new camera path, not a tweak; `Camera3D` has no roll (use the `LookAt` up vector).
- Spread is a uniform disc using `Math::RandF` inside `ProjectileWeapon::fire` (`ProjectileWeapon.cpp:176-181`); recoil yaw also uses `RandF`. Player rifle: cooldown 0.40 s, speed 42 m/s, gravity 6.
- `Gameplay/Upgrades` `mods` (`StatMod`) is the existing mutation seam; `combinedStat` returns 1.0 for an absent stat.
- Skill scalars are a closed enum (`SkillScalar`), 4 slots per skill (shoot uses 2), limits in `Character/SkillLimits.h`.
- Settings page is Sandbox-only (`Ui/RmlUiHost.h`, `content/ui/menus/settings.rml`, `SandboxApp.cpp:2157`); only `masterVolume` persists.
- Glint seam is `AI/AiSystem.cpp:2247` with per-target `sysExposure` copies (`:1758, 1768, 3263`).
- Audio has no global pitch bus; `voiceFrequencyRatio` clamps 0.5..2.0 and is applied per voice (`AudioSystem.cpp:~765`).
- The `hands` block starts at `PlaySession.cpp:1098` (`aimUp` is :1104). Pad and keyboard bindings: `content/entities/player.entity.input.json`.
- The research's "ADS makes a small sound stimulus" (4.13) is stale after D8. 
- `SimTimeScaleStretchesHitStop` lives in `UnitTests/Play/PlaySessionTests.cpp:23`.

## 10. How to use the briefs

1. Pick the next unmerged PR in section 5; confirm its **Needs** are merged on `main`.
2. Download `briefs/NN-<slug>.md` and run it in Grok Heavy locally. It creates the branch, commits as Travis, verifies, and stops. It does not push or open a PR.
3. Review the local branch, push, and open the PR yourself. Review fixes go in normal commits. Re-run only the checks the fix touches.
4. Before starting a brief, `git ls-remote origin refs/heads/main`: if `main` moved from `0e45b3a`, re-find each symbol by name; the briefs say so.
