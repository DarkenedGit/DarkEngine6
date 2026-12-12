# 15 — Spread shaping: gaussian, bloom, rested first shot, recoil pattern, seeded RNG

| | |
|---|---|
| Branch | `aim/spread-bloom-first-shot` |
| Base | main (after 05, 13) |
| Phase | P1 Aim feel |
| Size | M (about 450 lines + tests) |
| Needs merged first | `05 offset-recoil`, `13 breath-fatigue-stance` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Make spread feel authored: a clamped gaussian distribution, per-shot bloom that decays, a rested first shot that is nearly exact, an optional recoil pattern, and one seeded `AimRng` so every aim random draw is deterministic. Ship neutral (uniform cone, no bloom, no pattern).

## Current code (verified)

- Spread: `req.spreadRadians = runtime.aim.spreadRadians()` (`PlayerCombat.cpp:~262`), sampled in `ProjectileWeapon.cpp:176` as a uniform cone via `deflectAimDirection`-style math. Recoil yaw: random in ±yaw (`ProjectileWeapon::punchRecoil`).
- `Math::RandF` (`Math/MathHelper.h`) calls the global `rand()`. There is no seeded per-session RNG for gameplay; `AI/AiRandom.h` has `aiMix` hashing for AI.
- No replay system exists in the repo, but nothing forbids one later.

## Changes

### Add

- `Play/AimRng.h` — header-only SplitMix/PCG32 `AimRng { uint64_t state; float next01(); float nextSigned(); }`, `gaussianClamped(AimRng&, float sigmaFraction, float clampSigmas)`.
- `Play/AimSpread.h` — `struct SpreadTuning { float distribution = 0 /*0 uniform, 1 gaussian*/; float sigmaFraction = 0.5f; float clampSigmas = 2.0f; float bloomPerShotDeg = 0; float bloomHalfLifeSeconds = 0.25f; float bloomMaxDeg = 0; float movingAddDeg = 0; float restedSeconds = 0.5f; float restedMaxSpeed = 0.2f; float restedScale = 1.0f; float firstShotScale = 1.0f; }`, `struct SpreadState { float bloomDeg; float sinceShot; }`, `float currentSpreadDeg(...)`, `void onShot(SpreadState&, ...)`, `void stepSpread(SpreadState&, ..., float playerDt)`, `AimAngles sampleSpread(AimRng&, float spreadRad, const SpreadTuning&)`.
- `UnitTests/Play/AimRngTests.cpp`, `AimSpreadTests.cpp` (Linux).

### Change

- `Weapons/Weapon.h` — `WeaponFireRequest` gains `float spreadSample[2]`/`AimAngles` optional pre-sampled offsets: when `hasSpreadSample` is true `ProjectileWeapon::fire` uses them instead of its own random draw (keeps NPC behavior unchanged). Edit `ProjectileWeapon.cpp:176` accordingly.
- `Play/PlayerCombat.cpp` — at fire: compute current spread via `currentSpreadDeg`, sample with the session `AimRng`, set the request; call `onShot`. Recoil yaw uses the same RNG through the request (`recoilYawSample`) so the session is reproducible.
- `Play/PlaySession.h/.cpp` — `PlayRuntime::aimRng` seeded from a session seed (`PlaySession::seedAim(uint64_t)`; default constant; both apps pass a time-based seed in play start; tests pass a fixed seed), `SpreadState spread`; `stepSpread` per tick on the player clock.
- `Play/AimTuning.*`, `content/weapons/aim.json` — `spread.{distribution:"uniform", sigmaFraction, clampSigmas, bloomPerShotDeg, bloomHalfLifeSeconds, bloomMaxDeg, movingAddDeg, restedSeconds, restedMaxSpeed, restedScale, firstShotScale}` (all neutral).
- `Play/AimHudState.h` / `CombatHud.h` — crosshair gap uses `spreadPx` from the **current** spread including bloom.
- `scripts/linux-tests/run.sh` — add test files.

## API, behavior and data

Recoil pattern (optional, off by default): `recoil.pattern: [ [yawDeg, pitchDeg] … ]` indexed by consecutive-shot count, with `recoil.patternRandomDeg` jitter; consecutive count resets after `recoil.patternResetSeconds`.

### JSON keys

```
"spread": { "hipDeg": 2.0, "adsDeg": 0.15, "distribution": "uniform", "sigmaFraction": 0.5, "clampSigmas": 2.0, "bloomPerShotDeg": 0.0, "bloomHalfLifeSeconds": 0.25, "bloomMaxDeg": 0.0, "movingAddDeg": 0.0, "restedSeconds": 0.5, "restedMaxSpeed": 0.2, "restedScale": 1.0, "firstShotScale": 1.0 }
```

### Rules

- No `Math::RandF`/`rand()` in any new aim code.
- NPC `ProjectileWeapon` users (hunters) keep the existing sampling path when `hasSpreadSample` is false.
- Bloom, first-shot and rested logic run on the player clock; the cap on shots per real second (PR 20) limits bloom farming.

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
| `AimRng.DeterministicFromSeed` | Two RNGs with the same seed produce the same 1 000 values; different seeds differ. |
| `AimRng.Uniform01InRange` | Values in [0, 1). |
| `AimSpread.GaussianClampedBounded` | \|x\| ≤ clampSigmas·sigma over 100 000 draws; mean ≈ 0. |
| `AimSpread.UniformDefaultMatchesLegacyBounds` | distribution 0: angles stay inside the cone; area-uniform. |
| `AimSpread.BloomDecaysOnPlayerClock` | After one half-life of player time bloom halves. |
| `AimSpread.BloomCapped` | Never exceeds `bloomMaxDeg`. |
| `AimSpread.RestedFirstShotScalesDown` | still for `restedSeconds`, speed ≤ max: spread × `restedScale × firstShotScale`; moving: unscaled. |
| `AimSpread.PatternIndexesAndResets` | Shot n reads pattern[n]; after reset time it restarts at 0. |
| `ProjectileWeapon.PresampledSpreadIsUsed (MSVC)` | `hasSpreadSample` direction = expected deflection; false keeps legacy path. |

## Windows / MSVC manual checks

- Defaults: shooting feels the same.
- With bloom 0.4°/shot locally: sustained fire widens the crosshair gap and groups; stop for 1 s and it tightens.
- Check one fixed seed produces the same group twice (restart Sandbox with a debug fixed seed flag).

## Out of scope

- Penetration, ricochet, ballistics changes. Weapon swap penalty.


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
