# 16 — Aim progression: skill, mutation and mod stats with floors and caps

| | |
|---|---|
| Branch | `aim/progression-stats` |
| Base | main (after 13, 15) |
| Phase | P1 Aim feel |
| Size | L (about 650 lines + tests) |
| Needs merged first | `13 breath-fatigue-stance`, `15 spread-bloom-first-shot` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Make aim improve with practice (Shoot skill levels), mutations (upgrades via their `mods`), and a mod seam, with one resolver that multiplies the sources and applies floors/caps so nothing can reach zero sway or instant ADS.

## Current code (verified)

- Shoot skill has two scalars today, `recoilScale` 1.0→0.70 and `cooldownScale` 1.0→0.85 (`content/skills/skills.json:9-17`); `SkillDef.scalars[4]` allows two more. `SkillScalar` is a closed enum parsed by name in `Character/SkillCatalog.cpp`; `skillScalar(id, scalar, level)` is at `:856` (linear between `atLevel1` and `atMaxLevel`, clamped to `min/max`); limit constants live in `Character/SkillLimits.h`. `applyShootSkill` (`Play/WeaponFire.h:29`) assigns `req.recoilScale` and `req.cooldownScale`.
- Mutations exist as `UpgradeDef` with `mods` (`StatMod{stat, op mul|add, value}`) in `content/upgrades.json`; `parseUpgrades` accepts an upgrade with `mods` and no `effect` (`Gameplay/Upgrades.cpp:~49`). `combinedStat(effects, stat)` returns the stacked value, or **1.0 when the stat is absent** (`:218`), so a presence-style stat cannot be told from absent (PR 21 adds `hasCombinedStat`). All aim stats in this PR are multipliers where 1.0 means identity, so they are safe today.
- `FacilityState.fx` (`UpgradeEffects`) lives in `Play/Facility.*` (tag CR); `Play/PlaySession.*` (E+CR) may read it. Engine-side files must not include `Play/Facility.h`.
- Travis decided on Dec 10 2026 (Q2): **mods** are things like faster muscle tissue, or drugs that steady the nerves. They are stat modifiers on the **same seam as mutations** (the upgrade `mods` list and `UpgradeEffects`). This PR defines the data shape only and ships no mod content.

## Changes

### Add

- `Play/AimProgression.h` — header-only, pure: `struct AimSource { float swayScale = 1, adsTimeScale = 1, recoilScale = 1, spreadScale = 1, breathSecondsAdd = 0; }`, `struct AimProgressionLimits { float swayFloor = 0.35f, adsTimeFloor = 0.50f, recoilFloor = 0.35f, spreadFloor = 0.40f, swayCeil = 2.0f, adsTimeCeil = 1.5f, recoilCeil = 2.0f, spreadCeil = 2.0f, maxHoldBreathSeconds = 8.0f }`, `AimSource combineAimSources(const AimSource* sources, size_t n)` (multiply scales, add breath seconds), `AimSource clampAimSource(AimSource, const AimProgressionLimits&)`.
- `Play/AimStatNames.h` — string constants for the upgrade stats: `aim.swayScale`, `aim.adsTimeScale`, `aim.recoilScale`, `aim.spreadScale`, `aim.holdBreathAdd`.
- `UnitTests/Play/AimProgressionTests.cpp` (Linux).

### Change

- `Character/SkillLimits.h` — add `kSwayScaleMin 0.40f / Max 1.00f`, `kAdsTimeScaleMin 0.60f / Max 1.00f`.
- `Character/SkillCatalog.h/.cpp` — add `SkillScalar::SwayScale`, `AdsTimeScale` and their name parsing/built-ins (default identity, so a skills file without them is unchanged). Optional `"curve": "linear" | "easeOut"` per scalar, default linear.
- `content/skills/skills.json` — `shoot` gains `{ "id": "swayScale", "atLevel1": 1.0, "atMaxLevel": 0.70, "min": 0.40, "max": 1.0 }` and `{ "id": "adsTimeScale", "atLevel1": 1.0, "atMaxLevel": 0.80, "min": 0.60, "max": 1.0 }`. (Filling the 4 scalar slots.)
- `Play/PlaySession.cpp` — build `AimSource` list each time the facility fx or the skill level changes (cache; not per frame): skill (via `skillScalar`), mutations (`combinedStat(m_facility.fx, "aim.swayScale")` etc.), mods (same seam as mutations: `combinedStat(effects, "aim.swayScale")` etc., read from a second `UpgradeEffects` that holds the active mods, see below). Combine, clamp with limits from `aim.json` (`progression.limits`), then apply: sway amplitude × `swayScale`, ADS `raiseSeconds` × `adsTimeScale` (after PR 08's min-real-time), recoil `req.recoilScale` × `recoilScale`. Travis decided (Q6, Dec 10 2026) that recoil is a value modified by many factors through this seam; PR 05 made the final clamp bounds JSON (`recoilClamp`, default 0.10..1.0), so factors below 0.70 take effect, spread × `spreadScale`, breath seconds + `holdBreathAdd`.
- `Play/PlaySession.h/.cpp` — add `UpgradeEffects m_modEffects` (starts empty) with `void setAimModEffects(const UpgradeEffects&)` and `void clearAimModEffects()`. It is combined with the mutation effects by the resolver, as one more source. Nothing fills it in this plan: there is no mod item, drug or tissue content yet.
- Document in a comment on `setAimModEffects` the intended content, as examples only: a **faster muscle tissue** mod (for example `aim.adsTimeScale mul 0.9`) and a **nerve-steadying drug** (for example `aim.swayScale mul 0.85`). Data shape: the same `{ "stat", "op": "mul"|"add", "value" }` entries as upgrade `mods`, combined with `combineUpgrades`-style stacking into an `UpgradeEffects`.
- `content/upgrades.json` — one example mutation using only `mods`: `steady_hands` (`aim.swayScale mul 0.8`, cost 3 research). Name and cost are placeholders for Travis to rename.
- `Play/AimHudState.h`, `Sandbox/SandboxHud.cpp` — debug overlay in the Sandbox HUD (existing aim tuning section near `:2084`): shows each source and the resolved stat.
- `UnitTests/Character/SkillCatalogTests.cpp`, `UnitTests/Gameplay/UpgradeTests.cpp` — extended.
- `scripts/linux-tests/run.sh` — add `AimProgressionTests.cpp`.

## API, behavior and data

Resolution: `final = clamp(skill × mutation × mod, floor, ceil)` per stat. Worked example: skill 0.70 × mutation 0.80 × mod 0.64 = 0.3584 → stays 0.358; skill 0.60 × mutation 0.80 × mod 0.60 = 0.288 → floors at 0.35. Breath: `seconds + Σadd`, capped at `maxHoldBreathSeconds` (8).

### JSON keys

```
// skills.json shoot.scalars: swayScale, adsTimeScale
// aim.json:
"progression": { "limits": { "swayFloor": 0.35, "adsTimeFloor": 0.50, "recoilFloor": 0.35, "spreadFloor": 0.40, "maxHoldBreathSeconds": 8.0 } }
```

### Rules

- Practice (skill XP) and mutations both feed the same resolver; no separate code path per source.
- The resolver is pure; the session passes it plain values. The `Play/AimProgression.h` file must not include `Facility.h` or `Skill*.h`.
- With no mutations and level 1, every output equals the previous PR (identity).

## Tests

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

## Windows / MSVC manual checks

- Sandbox debug overlay: raise Shoot level (shoot dummies), see `swayScale` fall toward 0.7 and ADS time shorten; buy `steady_hands` in the facility UI and see ×0.8 stack.
- Quick-save/load: stats recompute correctly after load.
- `scripts\check-content.ps1` passes.

## Out of scope

- Mod content (tissue, drugs), how mods are acquired, timed or permanent, and stacking rules between mods. Skill UI text. Dead Eye marking.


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
