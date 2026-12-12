# 23 — Feel pass: switch the shipped data from legacy-neutral to the researched values

| | |
|---|---|
| Branch | `aim/feel-pass` |
| Base | main (after 06, 08, 09, 13-18) |
| Phase | P3 Tuning and docs |
| Size | S (JSON only, plus one test update) |
| Needs merged first | `06 sway-and-reticle`, `08 ads-curve-sensitivity`, `09 first-person-scope`, `13 breath-fatigue-stance`, `14 brace-probe`, `15 spread-bloom-first-shot`, `16 progression-stats`, `18 scope-glint` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

After Travis has played the neutral builds, flip the JSON defaults to the researched starting values. Data-only, so it can be tuned and reverted without code. Do not merge before hands-on testing.

## Current code (verified)

- All prior PRs ship neutral values (climbFraction 1, κ 1, linear ADS, `adsView: shoulder`, sway 0, glint weight 0, stance multipliers 1). This PR changes only JSON.

## Changes

### Add

- none

### Change

- `content/weapons/aim.json` — set the [tune] values from the table below (rifle; pistol scaled in the same ratios).
- `content/ai/scope-glint.json` — `weight 0.35`.
- `UnitTests/Play/AimTuningTests.cpp` — replace `DefaultsMatchLegacyAimSettings` with `ShippedFileMatchesExpectedKeys` (checks shipped file parses with no error and values are in range) and keep the header-defaults test (header defaults remain neutral).

## API, behavior and data

| Key | Neutral | Proposed [tune] |
|---|---|---|
| `recoil.climbFraction` | 1.0 | 0.30 |
| `recoil.recoveryHalfLifeSeconds` | 0.12 | 0.12 |
| `view.offsetFraction` (κ) | 1.0 | 0.70 |
| `sway.ampDeg` | [0, 0] | [0.35, 0.25] |
| `sway.freqHz` / `octaves` | 0.35 / 2 | 0.35 / 2 |
| `sway.breathAmpDeg` | 0 | 0.15 |
| `ads.curve` | linear | smoothstep |
| `ads.minRealRaiseSeconds` | 0 | 0.08 |
| `ads.sensMode` | none | tanRatio |
| `view.adsView` | shoulder | firstPerson |
| `shake.rotGainDeg` / `rollGainDeg` | 0 / 0 | 1.2 / 0.8 |
| `stance.sway` still/walk/crouchStill/crouchWalk/air | 1 | 1.0 / 1.8 / 0.6 / 1.1 / 3.0 |
| `stance.spread` same keys | 1 | 1.0 / 1.5 / 0.7 / 1.1 / 2.5 |
| `fatigue.maxSwayGain` | 0 | 0.6 |
| `spread.distribution` | uniform | gaussian |
| `spread.bloomPerShotDeg` / `bloomMaxDeg` | 0 / 0 | 0.35 / 1.2 |
| `spread.restedScale` | 1 | 0.35 |
| `brace.swayScale` / `recoilScale` | 1 / 1 | 0.25 / 0.75 |
| `hiding.braceScale` | 0.6 | 0.6 |
| `recoil.adsScale` | 0.35 (honored since PR 05) | 0.35 |
| glint `weight` | 0 | 0.35 |


### Rules

- Do not change C++ in this PR.
- Each changed value goes in its own commit message line so Travis can bisect feel.

## Tests

| Test | Asserts |
|---|---|
| `AimTuning.ShippedFileMatchesExpectedKeys` | The shipped `aim.json` parses with no error; every value is inside its clamp range. |

## Windows / MSVC manual checks

- Play 15 minutes: hip fire, scope, crouch, move, hold breath ("Debug: hold breath" checkbox), brace on a table, hide-spot scope, switch rifle ↔ pistol (Digit2 / Digit4, pistol granted from the debug menu), Focus tiers ("Debug: Focus" checkbox). Adjust values in JSON only.
- Gamepad session of the same. Hold breath and Focus are unbound on keyboard and pad (Q8); use the debug checkboxes.
- Scoped bursts kick at the tuned 0.35 scale; the `recoilClamp` bounds stay as PR 05 left them.
- Measure frame time with scope full-screen: unchanged within noise.

## Out of scope

- Any code change. Any value outside the [tune] table without Travis's say.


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
