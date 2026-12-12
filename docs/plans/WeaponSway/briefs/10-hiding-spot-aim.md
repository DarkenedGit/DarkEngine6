# 10 — Aim and fire from hiding spots (hip-fire or scope)

| | |
|---|---|
| Branch | `aim/hiding-spot-aim` |
| Base | main (after 06; 09 optional) |
| Phase | P1 Aim feel |
| Size | S (about 150 lines + tests) |
| Needs merged first | `06 sway-and-reticle` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Let the player right-click into the scope, or hip-fire, while inside a hiding spot (D9). Hiding remains a stealth state (exposure stays 0 by the existing rule); the aim code only gets a plain `bool hidden` so engine files never include Crisper's `Play/Facility.h`.

## Current code (verified)

- `Play/PlaySession.cpp:1104`: `const bool aimUp = handsOut.wantAim && !m_host.frozen && !m_facility.hiddenIn.valid();` — hiding blocks scoping. `m_host.frozen` is never written anywhere in the tree (dead flag); leave it.
- Firing does not test `hiddenIn`; `canSteer` governs attacks. Motor input is zeroed and lean is disallowed while hidden (`PlaySession.cpp:1152, 1158, 1202`).
- `Play/Facility.*` is tagged CR in `scripts/layering/classification.csv`; `Play/PlaySession.*` is E+CR so it may read the facility and pass plain values to generic code.
- Hiding places the body at the spot and hides the model through `showBody` (`Play/Facility.cpp`).

## Changes

### Add

- `UnitTests/Play/AimGateTests.cpp` (Linux).

### Change

- `Play/AimStance.h` — add `struct AimGate { bool wantAim, frozen, hidden; bool allowWhileHidden; }` and `inline bool aimRaiseAllowed(const AimGate&)` (= `wantAim && !frozen && (!hidden || allowWhileHidden)`).
- `Play/PlaySession.cpp:1104` — `aimUp = aimRaiseAllowed({ handsOut.wantAim, m_host.frozen, m_facility.hiddenIn.valid(), aimTuning().hiding.allowAim })`.
- `Play/AimTuning.*`, `content/weapons/aim.json` — `hiding: { allowAim: true, braceScale: 0.6 }`. `braceScale` multiplies sway and spread while hidden (a hiding spot is a rest). It reads PR 06's `stanceScale`; if PR 06 is not merged, ship only `allowAim` and add `braceScale` in PR 13.
- `Play/PlaySession.cpp` — when hidden and aiming, the body stays hidden (PR 09's `syncBodyVisible` already owns that); no change here if PR 09 is not in yet.

## API, behavior and data

Hip-fire from hiding is already allowed by the attack path; this PR adds a regression test so it stays that way.

### JSON keys

```
"hiding": { "allowAim": true, "braceScale": 0.6 }
```

### Rules

- Do not change exposure (`tickPlayerExposure` still gives 0 while hidden). The glint exception is PR 18: Travis decided on Dec 10 2026 (Q4) that scope glint can reveal a hidden player, at ×0.5.
- Do not include `Play/Facility.h` from any new file.

## Tests

| Test | Asserts |
|---|---|
| `AimGate.HiddenBlocksWhenPolicyOff` | hidden true, allowWhileHidden false → false. |
| `AimGate.HiddenAllowedWhenPolicyOn` | hidden true, allow true, wantAim true → true. |
| `AimGate.FrozenAlwaysBlocks` | frozen true → false regardless. |
| `AimGate.NoAimWantNeverRaises` | wantAim false → false. |
| `PlaySession.CanScopeFromHidingSpot (MSVC)` | Enter a hide spot (existing test rig in `PlaySessionTests`), hold `aim`: `runtime().aim.alpha()` rises; with `allowAim` false it stays 0. |
| `PlaySession.CanFireFromHidingSpot (MSVC)` | Hidden, fire: a projectile spawns (guards against a future `hiddenIn` gate). |

## Windows / MSVC manual checks

- Crisper/Sandbox facility: enter a locker/hide spot, right-click: scope raises; release: lowers. Left-click hip fire works.
- Leaving the spot while scoped lowers the scope and restores the body.
- Exposure meter remains 0 while hidden (unchanged).

## Out of scope

- Glint reveal while hidden (PR 18). Aim punish rules. Lean while hidden.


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
