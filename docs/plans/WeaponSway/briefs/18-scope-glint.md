# 18 — Scope glint: guards react to light on the lens, not to raising the scope

| | |
|---|---|
| Branch | `aim/scope-glint` |
| Base | main (after 09; independent of 16) |
| Phase | P1 Aim feel |
| Size | L (about 600 lines + tests) |
| Needs merged first | `09 first-person-scope` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

D8: aiming through a scope adds a glint to the player's visibility for guards whose line of sight and view cone already see the player. Raising the scope makes **no sound stimulus**. The glint depends on the sun direction, the scope angle and the guard's position.

## Current code (verified)

- `AI/AiSystem.cpp:2247`: `in.exposure = Math::Clamp(bodyShown * m_playerExposure, 0.0f, 1.0f)` per guard, after `bodyShown` (the guard's own cone/occlusion result) is computed; the `sees` flag is `bodyShown >= 0.05`. `m_playerExposure` is set by `setPlayerExposure` (`AI/AiSystem.h:78`); per target it is carried as `t.sysExposure` (`AiSystem.cpp:1758, 1768, 3263`): mirror every one of those sites for the glint.
- `tickPlayerExposure` gives exposure 0 while hidden (`Character/PlayerStealth.h`, `Play/Facility.cpp` sets `stealth->hidden`).
- Sun: `PlayHost::sunDir` and `sunElevation`. Lamp/flashlight light: `AI::sampleLightLevel` exists but v1 does not use it.
- `Play/Facility.*`, `Game/*` and `SandboxPlay/*` are CR: glint math goes in `AI/` (tag E) with plain inputs.
- The course's 4.13 suggestion to emit a small ADS sound stimulus conflicts with D8 and is dropped.

## Changes

### Add

- `AI/ScopeGlint.h` — header-only: `struct ScopeGlintSource { bool active; Math::Vector3f lensPos; Math::Vector3f lookDir; float adsAlpha; float sunElevation; Math::Vector3f sunDir; bool hidden; }`, `struct GlintTuning { float weight = 0.0f; float coneDeg = 25.0f; float minSunElevationDeg = 5.0f; float rangeMax = 120.0f; float hiddenScale = 0.5f; float nightScale = 0.0f; }`, `float glintTerm(const ScopeGlintSource&, const Math::Vector3f& guardEye, const GlintTuning&)`.
- `content/ai/scope-glint.json` — tuning, per-game overridable (`resolveContentFile`, whole-file replace). Default `weight 0.0` = off.
- `AI/ScopeGlintParse.cpp` / `AI/ScopeGlintLoad.cpp` — pure parse + MSVC load.
- `UnitTests/AI/ScopeGlintTests.cpp` (Linux; add parse file).

### Change

- `AI/AiSystem.h/.cpp` — `void setScopeGlint(const ScopeGlintSource&)` stored like `m_playerExposure`; at :2247 when `bodyShown ≥ 0.05` (the guard already sees the player) `in.exposure = clamp(bodyShown * m_playerExposure + glintTerm(...), 0, 1)`; extend the per-target struct and the three save/restore sites.
- `Play/PlaySession.cpp` — each tick build `ScopeGlintSource` from the camera (`GetPosition()`, `GetLook()`), `aim.alpha()`, `m_host.sunDir/sunElevation`, and a plain `hidden = m_facility.hiddenIn.valid()`; call `ai.setScopeGlint(...)` where `setPlayerExposure` is called.
- `Play/AimHudState.h` / `CombatHud.h` — `glint01` drawn as a faint lens flare (the player sees their own glint risk).
- `scripts/linux-tests/run.sh` — add test + parse file.

## API, behavior and data

`glintTerm = weight · adsAlpha · cone(angle between lookDir and the direction from lens to the guard's eye and the sun reflection) · sunVisibility · rangeFalloff`. The sun term is `max(0, dot(reflect(sunDir, lookDir), toGuard))^p` over `coneDeg` (smooth). Hidden: ×`hiddenScale` (0.5). Travis decided on Dec 10 2026 (Q4) that scope glint **can** reveal a hidden player, at ×0.5. No sun → 0 (night/indoors) in v1.

### JSON keys

```
{ "version": 1, "weight": 0.0, "coneDeg": 25.0, "minSunElevationDeg": 5.0, "rangeMax": 120.0, "hiddenScale": 0.5, "nightScale": 0.0 }
```

### Rules

- No `Audio::StimulusKind` is emitted when the scope is raised.
- Glint can only add exposure for a guard that already has line of sight and is inside its cone (it never bypasses walls).
- Ship `weight 0` so merging changes nothing; PR 23 sets the value.

## Tests

| Test | Asserts |
|---|---|
| `ScopeGlint.ZeroWeightIsZero` | weight 0 → 0. |
| `ScopeGlint.NeedsAdsAlpha` | adsAlpha 0 → 0; 1 → max. |
| `ScopeGlint.ConeFalloff` | Guard on the reflection axis > off-axis > outside cone (0). |
| `ScopeGlint.SunBelowHorizonIsZero` | sunElevation below min → 0. |
| `ScopeGlint.RangeFalloff` | Beyond `rangeMax` → 0; linear-ish decrease inside. |
| `ScopeGlint.HiddenScales` | hidden → ×hiddenScale. |
| `ScopeGlintParse.DefaultsAndClamps` | Missing keys keep defaults; negative weight clamps to 0. |
| `AiSystem.GlintRaisesExposureOnlyWhenSeen (MSVC)` | Guard with bodyShown ≥ 0.05 gets higher exposure; guard behind a wall (bodyShown 0) does not. |
| `AiSystem.RaisingScopeEmitsNoStimulus (MSVC)` | No `SoundStimulus` event is queued. |

## Windows / MSVC manual checks

- Sandbox with sun up: scope toward a guard in the open: its suspicion rises faster (after weight > 0); scope away or at night: no change.
- Raising the scope next to a guard out of view: no reaction.
- Hidden in a locker, scoping toward a guard in sunlight: the guard's suspicion rises at about half the open-ground rate (weight > 0); not scoping: no change.

## Out of scope

- Lamp/flashlight glints (follow-up with `sampleLightLevel`). Lens covers/mods that cut glint. NPC scopes.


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
