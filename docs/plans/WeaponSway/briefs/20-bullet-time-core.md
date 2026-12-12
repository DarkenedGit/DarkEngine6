# 20 — Bullet time core: controller, clocks, caps, gating and HUD meter

| | |
|---|---|
| Branch | `aim/bullet-time-core` |
| Base | main (after 02, 05-08, 12, 13, 15) |
| Phase | P2 Bullet time |
| Size | L (about 800 lines + tests) |
| Needs merged first | `02 frame-clocks`, `05 offset-recoil`, `06 sway-and-reticle`, `07 rotational-shake`, `08 ads-curve-sensitivity`, `12 gamepad-look`, `13 breath-fatigue-stance`, `15 spread-bloom-first-shot`, `19 prefs-accessibility` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Implement the Focus mechanic's engine side. While active the world runs at scale `s < 1` and the player's aim, fire and look run at `k` times world time, so with `k·s ≤ r_max` the player aims at up to real speed (or faster than real in higher tiers). The meter and ramp run on real time. It is off unless a Focus tier is granted; PR 21 grants tiers from mutations.

## Current code (verified)

- `PlaySession::setSimTimeScale` (clamp 0.05..8, `Ui/SimTimeHud.h` dev slider); `scaleDt` and `tickSimulation` already carry the clocks after PR 02: `m_frameClocks`, `m_tickClocks`, `m_bulletK`, `m_bulletMaxRatio`, `m_fastCaps`.
- Apps skip `scaleDt` while paused or stepping (`Sandbox/SandboxApp.cpp:745-752`): the bullet-time meter then freezes (intended).
- Net: `PlayHost::simAuthority` is false on a client; apps read `network().role()` (`Network/NetTypes.h`, `NetRole::Idle` offline). `HostAttack` validates ranged requests against the shared cooldown ticks (`sharedCooldownTicks 6`), so shots faster than that would be refused.
- `ProjectileWeapon::fire` applies `cooldownScale` clamped to [0.85, 1.0]; new cadence limits must not use that path.

## Changes

### Add

- `Play/BulletTime.h` — pure header: `struct BulletTier { float scale = 0.30f; float kTarget = 3.33f; float maxRatio = 1.0f; float meterSeconds = 4.0f; float regenSeconds = 30.0f; bool hasCaps = false; FastPlayerCaps caps; }`, `struct BulletTuning { BulletTier tiers[4]; int tierCount = 0; FastPlayerCaps globalCaps; float rampInSeconds = 0.15f; float rampOutSeconds = 0.25f; float minMeterToStart = 0.2f; float cooldownSeconds = 0.5f; }`, `struct BulletState { float meter = 1; float ramp = 0; bool active = false; float cooldown = 0; }`, `struct BulletOut { float scale = 1; float kTier = 1; float maxRatio = 1; FastPlayerCaps caps; }`, `BulletOut stepBulletTime(BulletState&, const BulletTuning&, int tier, bool want, bool allowed, float wallDt)`. `meterSeconds` is the real seconds a full meter lasts (higher tiers raise it, D6); `regenSeconds` is the real seconds to refill from empty.
- `Play/BulletTimeParse.cpp` (pure) / `Play/BulletTimeLoad.cpp` (MSVC) and `content/player/bullet-time.json`.
- `UnitTests/Play/BulletTimeTests.cpp` (Linux).

### Change

- `Play/PlaySession.h/.cpp` — `PlayRuntime::bullet` (`BulletState`); `int focusTier() const`; `void setBulletTimeAllowed(bool)`; `void setFocusTierOverride(int)` (Sandbox debug and tests). In `scaleDt` before computing `s`: `BulletOut b = stepBulletTime(bullet, tuning, tier, focusHeld, allowed && alive && !dialogueOpen, wall)`; `m_bulletK = b.kTier; m_bulletMaxRatio = b.maxRatio; m_fastCaps = b.caps; effective s = clamp(devSlider × b.scale, 0.05, 8)` — the controller **never writes** `m_simTimeScale`.
- `Play/PlayerCombat.cpp` — after a player shot: `if (playerOverReal > 1) <fired ranged weapon>.raiseCooldownTo(cappedFireCooldown(...))` on the weapon that fired: the rifle, or the pistol when slot 3 is active (PR 11 added `activeProjectile()`). `Weapons/ProjectileWeapon.h/.cpp` — `void raiseCooldownTo(float seconds)` (max with current; bypasses the 0.85 clamp; player seconds).
- `Play/PlaySession.cpp` `tickPawn` — pad look rate × `cappedSensitivityMultiplier(ks)/ks` so pad and mouse have the same cap.
- `Play/AimHudState.h`, `Play/CombatHud.h` — `bulletMeter01`, `bulletActive`; draw a thin vertical meter by the reticle only while Focus is owned; a subtle desaturation vignette while active (HUD-only).
- `Sandbox/SandboxApp.cpp` (both `scaleDt` call sites need no change) — each frame `m_play.setBulletTimeAllowed(network().role() == NetRole::Idle)`; `Editor/EditorUi.cpp:~1326` same (Editor Play is offline → `true`). `Sandbox/SandboxHud.cpp` debug: tier override, meter, `s`, `k`, `k·s`.
- `Play/PlaySession.cpp` — Focus input: `focusHeld = prefs.focusToggle ? latched : focusAction()`, where `focusAction()` is the PR 12 helper: the debug override `setAimActionOverride` when set, else `playButtonHeld(m_host, kActionFocus)` (the `focusToggle` pref is defined in PR 19).
- `focus` is defined in `Play/AimActions.h` (PR 12) but **not bound** to any key or button (Travis, Dec 10 2026, Q8). Do not add a binding. Drive Focus in tests and manual checks through the debug override or `setFocusTierOverride` plus a direct `stepBulletTime` call.
- `scripts/linux-tests/run.sh` — add `BulletTimeTests.cpp` + `BulletTimeParse.cpp`.

## API, behavior and data

**Step.** `want` = Focus held (or latched, PR 19). Starts only when `tier > 0`, `allowed`, `meter ≥ minMeterToStart`, `cooldown == 0`. Active: `ramp` rises to 1 over `rampInSeconds`, `meter -= wallDt / meterSeconds`; at 0 or release: ramp falls over `rampOutSeconds`, `cooldown = cooldownSeconds`. Inactive and ramp 0: `meter += wallDt / regenSeconds`. Output `scale = lerp(1, tier.scale, ease(ramp))`, `kTier = lerp(1, tier.kTarget, ease(ramp))`, `caps = tier.hasCaps ? tier.caps : globalCaps`.

**k clamp.** `clampPlayerK(kTier, s, maxRatio)` (PR 01) is applied per tick in `makeAimClocks`, so `k·s ≤ maxRatio` through the ramp. Tier 1 example: s 0.30, kTarget 3.33, maxRatio 1.0 → full real-time aim. A faster tier: s 0.25, kTarget 6, maxRatio 1.5 → aim at 1.5× real, subject to the shots cap and sensitivity cap.

**Caps** (D14) apply only when `player/wall > 1`: `maxShotsPerRealSecond` (cooldown stretch) and `maxSensitivityMultiplier` (look speed). A global `fastCaps` object is the default and a tier may carry its own `fastCaps` to override it; 0 means no cap. Values are [tune] placeholders (Travis, Dec 10 2026, Q7: they stay placeholders).

### JSON keys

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

### Rules

- Gate: `allowed` false whenever `NetRole != Idle`. **Decided** (Travis, Dec 10 2026, Q3): bullet time is solo only. A host-side slow-down would slow peers, and host cooldown checks assume 20 Hz real cadence.
- Meter and ramp read wall dt only.
- Dev slider multiplies with bullet scale; the effective scale is clamped to [0.05, 8].
- Melee cooldowns, projectile flight, AI, physics, movement stay on world dt (they slow with the world).
- Reset `bullet` on `resetPawn` and on death; on load meter = full.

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

## Windows / MSVC manual checks

- Sandbox debug: set tier 1, tick "Debug: Focus" in the debug HUD (no key or button is bound): world slows, your crosshair still moves at normal speed (mouse and stick), fire rate looks normal, enemies/projectiles slow; release: ramps back.
- Meter drains and regens on wall time even when the dev slider is 0.25×.
- Tier 3: aim moves 1.5× faster than real but capped; shots cap visible.
- Open the pause menu: meter frozen; resume continues.
- Join a net session: Focus does nothing; leave: works again.
- Press every key and pad button with Focus owned: nothing starts bullet time.
- No hitches at ramp start/stop; physics objects do not jitter at s 0.2.

## Out of scope

- Mutation unlock content (PR 21). Audio and polish (PR 22). Network bullet time. Rewind. Per-tier visual FX beyond the HUD vignette.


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
