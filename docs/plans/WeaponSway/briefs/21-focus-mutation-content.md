# 21 — Focus mutation: tiers as upgrades

| | |
|---|---|
| Branch | `aim/focus-mutation-content` |
| Base | main (after 20) |
| Phase | P2 Bullet time |
| Size | S (about 200 lines + tests) |
| Needs merged first | `16 progression-stats`, `20 bullet-time-core` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Make Focus a mutation Travis can unlock later: three tier upgrades in `content/upgrades.json` using only `mods`, and a way for `PlaySession::focusTier()` to read them. Needs `hasCombinedStat` because `combinedStat` returns 1.0 for an absent stat.

## Current code (verified)

- `UpgradeEffects.extra` holds stats other than the five named ones; `combineUpgrades` stacks `mul`/`add` per stat; `combinedStat` returns `1.0f` when absent (`Gameplay/Upgrades.cpp:201-219`). Tier upgrades have no prerequisite field, so summing a `tier` stat would let tier 2 alone count as 1.
- The facility UI lists upgrades from `content/upgrades.json` (`Play/Facility.*`, CR); costs are items (`research`, `bio_material`).
- `content/upgrades.json` presently has five upgrades; this PR adds three.

## Changes

### Add

- `UnitTests/Gameplay/UpgradeTests.cpp` additions (existing file).

### Change

- `Gameplay/Upgrades.h/.cpp` — `bool hasCombinedStat(const UpgradeEffects&, std::string_view stat)`: true for any `extra` entry with that stat; for the five named fields true when the value differs from its identity. `combinedStat` unchanged.
- `content/upgrades.json` — add `focus_1`, `focus_2`, `focus_3`, each with `mods: [{ "stat": "bulletTime.t1" | "t2" | "t3", "op": "add", "value": 1 }]`. Names, descriptions and costs are placeholders (e.g. 4/6/8 research plus bio_material); Travis edits them. Tier = highest `bulletTime.tN` present.
- `Play/AimStatNames.h` — constants `kStatBulletTier1/2/3`.
- `Play/PlaySession.cpp` — `focusTier()`: override if set, else highest N with `hasCombinedStat(m_facility.fx, ...)`. Cached with the other aim sources (PR 16).
- `UnitTests/Play/FacilityTests.cpp` — extend only if buying an upgrade has an existing helper to reuse.

## API, behavior and data

Each tier upgrade is independent: owning `focus_3` alone gives tier 3. **Decided** (Travis, Dec 10 2026, Q7): no tier prerequisites for Focus at this time. Costs and tier values stay placeholders.

### JSON keys

```
{ "id": "focus_1", "name": "Focus I", "description": "Slow the world while you aim.", "mods": [ { "stat": "bulletTime.t1", "op": "add", "value": 1 } ], "cost": [ { "item": "research", "count": 4 }, { "item": "bio_material", "count": 2 } ] }
```

### Rules

- `combinedStat` behavior for existing stats must not change (existing tests must pass).
- No unlock-by-level in this PR.

## Tests

| Test | Asserts |
|---|---|
| `Upgrades.HasCombinedStatDistinguishesAbsent` | Absent stat: false while `combinedStat` returns 1.0; owned `bulletTime.t1`: true. |
| `Upgrades.HasCombinedStatForNamedFields` | `speed` unmodified false; with `fast_legs` true. |
| `Upgrades.FocusTiersParse` | The shipped upgrades file parses; `focus_2` yields `bulletTime.t2`. |
| `Upgrades.TiersAreIndependent` | Owning only `focus_3` sets only t3. |
| `PlaySession.FocusTierFromOwnedUpgrades (MSVC)` | Owning focus_1 and focus_2 → tier 2; none → 0; override wins. |

## Windows / MSVC manual checks

- Sandbox/Crisper facility: buy Focus I, then tick "Debug: Focus" in the debug HUD: time now slows. Focus II/III change feel per the JSON. No key is bound to Focus (Q8).
- Quick-save with Focus owned, reload: still owned.

## Out of scope

- Prerequisites, unlock by level, Focus tutorial text.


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
