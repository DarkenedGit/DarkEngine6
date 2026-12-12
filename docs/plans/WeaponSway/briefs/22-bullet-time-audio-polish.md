# 22 — Bullet time audio, HUD timers and physics audit

| | |
|---|---|
| Branch | `aim/bullet-time-audio-polish` |
| Base | main (after 20) |
| Phase | P2 Bullet time |
| Size | M (about 450 lines + tests) |
| Needs merged first | `20 bullet-time-core` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Make bullet time feel right: world sounds slow in pitch and soften, the player's own shots and UI stay at normal pitch, HUD/UI timers stay on real time, and physics presentation does not jitter at low scale.

## Current code (verified)

- Audio: `PlayDesc` has `pitch` and `ui` (`Audio/AudioSystem.h:32-44`); per-voice frequency is set at `Audio/AudioSystem.cpp:~765` through `voiceFrequencyRatio(pitch, doppler)` clamped to 0.5..2.0 (`Audio/AudioMatrix.h:54`). `AudioSystem::setWorldHeld(bool)` exists (pause). `occludedFilterFrequency(occlusion, sampleRate)` (`AudioMatrix.h:70`) drives a per-voice low-pass.
- `Sandbox/SandboxApp.cpp` uses `m_simDt` for `sandboxTickVision` (:794), demo spin (:927), `cloudTime` (:2261): world-time effects stay on world time; HUD/UI banners must use wall dt.
- `Physics/PhysicsWorld` interpolation alpha comment at `Physics/PhysicsWorld.h:~197`.

## Changes

### Add

- `Audio/WorldPitch.h` — pure: `float worldPitchForScale(float s, float follow)` = `clamp(lerp(1, s, follow), 0.5, 1)`, `float worldMuffleForScale(float s)` (0..1).
- `UnitTests/Audio/WorldPitchTests.cpp` (Linux).

### Change

- `Audio/AudioSystem.h/.cpp` — `void setWorldPitchScale(float)` and `void setWorldMuffle(float)`; applied to every non-`ui`, spatial voice at the `SetFrequencyRatio` site (pitch × scale, then the existing clamp) and combined with `occludedFilterFrequency` via `max(occlusion, muffle)`. Voices flagged `ui` and music are untouched. Add a `PlayDesc::playerOwned` flag so the player's own shots/footsteps bypass the world pitch (set where `playSoundCue*` plays the player's weapon and body cues).
- `Play/PlaySession.cpp` — each frame `audio.setWorldPitchScale(worldPitchForScale(effectiveScale, follow))` and muffle from the bullet ramp (not from the dev slider unless `follow` is configured for it); `content/player/bullet-time.json` gains `audio { pitchFollow, muffle }`.
- HUD/timer audit: list every place a HUD/UI timer reads `m_simDt`/world dt (`rg "m_simDt" Sandbox Editor Play Ui`); change only those that animate UI, banners, markers or meters to wall dt; record the audited list in the PR description.
- Physics audit: step the Sandbox with the dev slider at 0.05 and with bullet time; fix any interpolation-alpha jitter found in `PhysicsWorld` use sites (alpha must come from the world accumulator, not wall dt). If no jitter is found, change nothing and say so.
- `scripts/linux-tests/run.sh` — add `WorldPitchTests.cpp`.

## API, behavior and data

Pitch follow default 0.5 (s 0.25 → pitch 0.625). Muffle follow default 0.6. [tune].

### JSON keys

```
"audio": { "pitchFollow": 0.5, "muffle": 0.6 }   // content/player/bullet-time.json
```

### Rules

- Never write to `PlayDesc.pitch` of shared cue descriptors; apply in the voice update.
- Stimulus reporting (`reportStimulus`) is unchanged: guards still hear at world time.
- Sound stimulus timing for guards does not use `playerOwned`.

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
| `WorldPitch.IdentityAtScaleOne` | s 1 → pitch 1, muffle 0. |
| `WorldPitch.ClampsToHalf` | s 0.05, follow 1 → 0.5. |
| `WorldPitch.FollowBlends` | s 0.25, follow 0.5 → 0.625. |
| `WorldPitch.MuffleMonotone` | Muffle rises as s falls. |
| `AudioSystem.WorldPitchSkipsUiVoices (MSVC)` | If the existing audio tests can run without a device, assert `ui` voices ignore the scale; otherwise cover the rule in the pure helper and say so in the PR. |

## Windows / MSVC manual checks

- Bullet time: footsteps/enemy sounds drop in pitch and soften; your gunshot and UI clicks stay normal; release: smooth return, no clicks.
- Pause menu timers/banners keep correct real durations at 0.25×.
- Physics crates falling during bullet time look smooth.

## Out of scope

- Music changes. New sound assets. Time-stretch (needs a DSP).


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
