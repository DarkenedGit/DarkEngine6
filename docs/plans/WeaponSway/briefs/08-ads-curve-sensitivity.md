# 08 — ADS ease curve, tan-ratio sensitivity, minimum raise time

| | |
|---|---|
| Branch | `aim/ads-curve-sensitivity` |
| Base | main (after 02, 03) |
| Phase | P1 Aim feel |
| Size | S (about 250 lines + tests) |
| Needs merged first | `02 frame-clocks`, `03 tuning-data` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Put ADS raise/lower on the **player clock** with a selectable curve, scale look sensitivity by the FOV tangent ratio so a zoomed view turns at the same screen speed, and guarantee a minimum *real* raise time so fast bullet time cannot make the scope pop instantly. Defaults keep the linear curve and `sensMode: "none"` (legacy).

## Current code (verified)

- `AimStance::update(dt, held)` is linear in alpha over `raiseSeconds`; `PlaySession.cpp:1105` calls `m_rt.aim.tick(dt, aimUp)` with the world dt of the tick.
- `accumulatePlayLook` applies `kMouseSens` regardless of FOV (zoomed look is faster on screen).
- FOV: `PlaySession::tickCamera` `camera.SetLens(m_rt.aim.fovRadians(), ...)` (`:1584`).

## Changes

### Add

- `UnitTests/Play/AimAdsTests.cpp` (Linux; extend `Play/AimStance.h` tests there, not in PlaySharedTests).

### Change

- `Play/AimStance.h` — `AimSettings` gains `curve` (`Linear`, `Smoothstep`, `EaseOut`), `minRealRaiseSeconds` (0), `sensMode` (`None`, `TanRatio`), `sensFloor` (0.25). `update(playerDt, wallDt, held)` advances alpha at `1/raiseSeconds` per player second but never faster than `1/minRealRaiseSeconds` per wall second; add `float shaped() const` returning the curve of alpha; FOV, spread and recoil blends use `shaped()`, the boom/vignette use `alpha()`. `float sensitivityMultiplier(hipFov, adsFov) const` = `max(sensFloor, tanRatio^mix)` evaluated at the current shaped alpha.
- `Play/PlayLook.h` — `accumulatePlayLook` takes the sensitivity multiplier (applied to mouse and pad look).
- `Play/PlaySession.cpp` — `aim.tick(m_tickClocks.player, m_tickClocks.wall, aimUp)` at :1105; `tickPawn` passes `aim.sensitivityMultiplier(...)`.
- `Play/AimTuning.*`, `content/weapons/aim.json` — `ads.curve` (`"linear"`), `ads.minRealRaiseSeconds` (0.0), `ads.sensMode` (`"none"`), `ads.sensFloor` (0.25).

## API, behavior and data

Curves on `a ∈ [0,1]`: Linear `a`; Smoothstep `a²(3−2a)`; EaseOut `1−(1−a)²`. `TanRatio` multiplier = `tan(adsFov/2)/tan(hipFov/2)` = 0.665 for 42°/60°.

### JSON keys

```
"ads": { "raiseSeconds": 0.20, "curve": "linear", "minRealRaiseSeconds": 0.0, "sensMode": "none", "sensFloor": 0.25 }
```

### Rules

- Lowering the scope uses the same limits.
- With defaults every output equals the old code (the test compares against a copy of the old linear logic).
- The Fast-tier sensitivity cap from PR 01 is applied on top in `tickPawn`, not inside `AimStance`.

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
| `AimAds.LinearDefaultsMatchLegacy` | 100 random dt sequences: alpha equals the pre-change linear implementation. |
| `AimAds.SmoothstepEndpointsAndMonotone` | shaped(0)=0, shaped(1)=1, strictly increasing, shaped(0.5)=0.5. |
| `AimAds.RaiseRunsOnPlayerClock` | playerDt = 0.5·wallDt: raise takes twice as many wall seconds as raiseSeconds. |
| `AimAds.MinRealRaiseTimeCapsFastBulletTime` | playerDt = 4·wallDt, raiseSeconds 0.2, minReal 0.08: full raise needs ≥ 0.08 wall s. |
| `AimAds.LowerUsesSameRules` | Lowering mirrors raising. |
| `AimAds.TanRatioMultiplier` | 42°/60° gives 0.665 at alpha 1, 1.0 at alpha 0; mode None gives 1. |
| `AimAds.SensitivityFloorApplies` | A 5° zoom (ratio 0.04) is floored to 0.25. |
| `PlayLook.SensitivityMultiplierScalesMouseAndPad` | 0.5 halves both. |

## Windows / MSVC manual checks

- Defaults: scope behaves as before.
- Set `curve` `"smoothstep"`, `sensMode` `"tanRatio"` locally: scoping eases in; look speed on screen feels equal hip vs scoped.
- Slider at 0.25× (world slow): raise time scales with the slider as before.

## Out of scope

- Per-weapon FOV changes (PR 11). Progression scalar `adsTimeScale` (PR 16).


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
