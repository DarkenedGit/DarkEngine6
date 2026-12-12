# 04 — Shoot XP on hit, with a per-target ledger

| | |
|---|---|
| Branch | `aim/shoot-xp-on-hit` |
| Base | main (independent) |
| Phase | P0 Foundations |
| Size | S (about 250 lines + tests) |
| Needs merged first | nothing |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Award Shoot XP when a projectile hits a target (any `HittableComponent`, wolves included), not when the trigger is pulled. Add a diminishing per-target ledger so a stationary dummy cannot be farmed, and nothing else gates it (hits through cover count). Add a **hit-target-kind seam** so destructibles (windows and similar) count once they exist. Travis decided this on Dec 10 2026 (Q1): destructibles are things like windows; bullet penetration comes eventually but is **not** in this plan; Shoot XP counts hits on destructible targets once they exist.

## Current code (verified)

- `firePlayerLoadout` (`Play/PlayerCombat.cpp`, fire at :270, `if (skill) noteShotXp(*skill, true);` at :274-275) grants Shoot XP per shot. `noteShotXp(SkillComponent&, bool projectileFired)` (`Character/SkillXp.cpp:161`) grants `SkillDef::xpPerEvent` (5 for `shoot` in `content/skills/skills.json:10`, built-in default `SkillCatalog.cpp:491`) and sets `comp.shootLock = kShootGrantInterval` (0.125 s; `Character/SkillComponent.h:25`).
- `onPlayerWeaponHit(host, runtime, combat, const WeaponHit&)` (`Play/PlayerCombat.cpp:611`) is the per-hit hook. `WeaponHit` (`Weapons/Weapon.h:27`) has `bool hitTarget`, `Entity targetEntity`, `int targetIndex`. The function resolves `victim` from `targetEntity` or `runtime.targets.entityAt(targetIndex)`, then has a replica-actor branch for net clients (`!host.simAuthority && isReplicaActor`). Award XP after `victim` is resolved and valid, before the replica branch.
- `Character/SkillXp.cpp` is not in the Linux harness list, so the new ledger is a separate pure header.
- `Weapons/HittableComponent.h:8` is only `halfExtents`; it carries no kind. `WeaponHit` (`Weapons/Weapon.h:27`) has `bool hitTarget`, `Entity targetEntity`, `int targetIndex`, `WeaponKind weapon`, `Combat::HitPart part`. There is no destructible component and no penetration anywhere in the tree.

## Changes

### Add

- `Character/ShootXpLedger.h` — header-only: `struct ShootXpLedger { float award(uint32_t targetId, float now, const ShootXpLedgerTuning&); void clear(); }` using a small fixed array (16 slots, oldest evicted). Per target: full XP for the first `fullHits` hits inside `windowSeconds`, then `repeatFraction` of it; the window slides on **world** time (pass `now` from the world clock, not wall).
- `Weapons/HitTargetKind.h` — header-only seam: `enum class HitTargetKind : uint8_t { None, Actor, Destructible }`, `struct HitTargetInfo { HitTargetKind kind = HitTargetKind::None; bool throughCover = false; }`, `HitTargetInfo classifyHitTarget(World&, const WeaponHit&)`. Today it returns `Actor` when `hit.hitTarget` and the resolved entity is alive, else `None`; `throughCover` is always false. A later destructibles change adds the `Destructible` case in this one function; a later penetration change sets `throughCover`. Both are future work, not part of this PR.
- `UnitTests/Weapons/HitTargetKindTests.cpp` (MSVC: needs `World`).
- `UnitTests/Character/ShootXpLedgerTests.cpp` (add to Linux harness).

### Change

- `Character/SkillXp.h/.cpp` — replace `noteShotXp` with `void noteHitXp(SkillComponent&, float multiplier)` (grants `xpPerEvent × multiplier`, same `shootLock` rate limit). Remove the old function and its callers.
- `Play/PlayerCombat.cpp` — delete the `noteShotXp` call in `firePlayerLoadout`; in `onPlayerWeaponHit`, when the shooter is the player (`host.simAuthority`), call `classifyHitTarget(*world, hit)`; when the kind is `Actor` or `Destructible`, call `noteHitXp(*skill, runtime.shootXpLedger.award(victim.id(), runtime.worldClock, tuning))`. `throughCover` does not gate the award (D13).
- `Play/PlaySession.h` — `PlayRuntime` gains `ShootXpLedger shootXpLedger` and `float worldClock = 0.0f` (accumulated in `tickWorld` by the world dt; also used by later PRs); both reset in `resetPawn`.
- `Character/SkillCatalog.h/.cpp` — `SkillDef` gains `xpRepeatFullHits` (3), `xpRepeatWindowSeconds` (20), `xpRepeatFraction` (0.2), parsed next to `xpPerEvent` (`SkillCatalog.cpp:261`) and set in the built-in shoot default (`:491`).
- `content/skills/skills.json` — `shoot` entry gains the three keys. `xpPerEvent` now means XP per **hit** for `shoot` (update the nearby description if the file has one).
- `UnitTests/Character/SkillXpTests.cpp`, `SkillCatalogTests.cpp` — update tests that used `noteShotXp`; `scripts/linux-tests/run.sh` — add `ShootXpLedgerTests.cpp`.

## API, behavior and data

`float ShootXpLedger::award(uint32_t targetId, float now, const ShootXpLedgerTuning&)` returns a multiplier in [0, 1]: 1 for the first `fullHits` awards inside `windowSeconds`, `repeatFraction` afterwards. `ShootXpLedgerTuning` is built from the three `SkillDef` keys.

### JSON keys

```
"id": "shoot", "xpPerEvent": 5, "xpRepeatFullHits": 3, "xpRepeatWindowSeconds": 20, "xpRepeatFraction": 0.2
```

### Rules

- XP is for hits whose `classifyHitTarget` kind is `Actor` (any entity with `HittableComponent` the weapon reports as `hitTarget`, wolves included) or `Destructible` (none exist yet). Walls, terrain and cubes give none.
- The seam is the only place that knows target kinds. Do not add a destructible component, break behavior or penetration in this PR (Travis, Dec 10 2026: penetration is future work).
- Net: only the authoritative side awards XP. A client with `simAuthority == false` must not award on its predicted hit; gate on `host.simAuthority`.
- `SkillXp` level-up behavior and the Shoot skill effects (spread/recoil scalars) are unchanged.

## Tests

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

## Windows / MSVC manual checks

- Sandbox: shoot a dummy three times, XP rises 5/5/5, then 1/hit. Shooting a wall gives nothing. Shoot a wolf: XP rises.
- Quick-save and load: ledger is not saved (fine); XP persists as before.

## Out of scope

- Destructible objects themselves (windows) and bullet penetration: future work, not in this plan. Only the seam is added. No HUD change.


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
