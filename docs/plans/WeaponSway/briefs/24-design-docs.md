# 24 — Design doc, README and skills-doc updates

| | |
|---|---|
| Branch | `aim/design-docs` |
| Base | main (last) |
| Phase | P3 Tuning and docs |
| Size | S (docs only) |
| Needs merged first | `01 core-math`, `02 frame-clocks`, `03 tuning-data`, `04 shoot-xp-on-hit`, `05 offset-recoil`, `06 sway-and-reticle`, `07 rotational-shake`, `08 ads-curve-sensitivity`, `09 first-person-scope`, `10 hiding-spot-aim`, `11 pistol-slot`, `12 gamepad-look`, `13 breath-fatigue-stance`, `14 brace-probe`, `15 spread-bloom-first-shot`, `16 progression-stats`, `17 hit-feedback`, `18 scope-glint`, `19 prefs-accessibility`, `20 bullet-time-core`, `21 focus-mutation-content`, `22 bullet-time-audio-polish`, `23 feel-pass` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Land the design documentation after the code, as repo convention requires (implementation PRs do not commit `DESIGN-*.md`; `Character/DESIGN-skills.md` states it).

## Current code (verified)

- `Character/DESIGN-skills.md` exists and documents Shoot XP per shot (update). `README.md` documents content files in a table near :160 and the file map near :389-414. Existing design docs: `AI/DESIGN-sound-stimuli.md`, `Audio/DESIGN-audio-system.md`.

## Changes

### Add

- `Play/DESIGN-aim.md` — status Accepted. Sections: clock model (below), aim ray and reticle, offset/sway/shake, ADS and first person, progression resolver, glint, bullet time, prefs, content files, tests, open items (aim assist, wolf scent, PiP scope), decisions recorded Dec 10 2026 (Q1–Q8: hit-target-kind seam, mods as stat modifiers, bullet time solo only, hidden glint ×0.5, pistol own slot, JSON recoil clamp, no Focus prerequisites, Focus and hold breath unbound), future work (bullet penetration, destructibles, pistol gamepad select, binding Focus and hold breath).

### Change

- `README.md` — add rows for `content/weapons/aim.json`, `content/player/bullet-time.json`, `content/player/look.json`, `content/ai/scope-glint.json`; extend the `content/upgrades.json` and `content/weapons/weapons.json` (pistol) rows; add `Play/Aim*.h`, `BulletTime.h`, `FirstPersonView.h`, `LookResponse.h` to the file map; mention `settings.json` `aim` prefs.
- `Character/DESIGN-skills.md` — Shoot XP is per hit with the repeat ledger; new scalars `swayScale`, `adsTimeScale`.

## API, behavior and data

Copy the "Clock model" section of `PLAN.md` verbatim into the design doc.


### Rules

- Docs only. No code.
- Run `scripts\check-content.ps1` if it lists docs.

## Tests

No code tests (docs only).

## Windows / MSVC manual checks

- None.

## Out of scope

- Code changes.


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
