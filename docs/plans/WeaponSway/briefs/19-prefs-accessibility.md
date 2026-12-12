# 19 — Aim preferences and accessibility: sensitivity, hold/toggle, shake, sway reduction

| | |
|---|---|
| Branch | `aim/prefs-accessibility` |
| Base | main (after 07, 12, 13) |
| Phase | P1 Aim feel |
| Size | L (about 600 lines + tests) |
| Needs merged first | `07 rotational-shake`, `12 gamepad-look`, `13 breath-fatigue-stance` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Persist player aim preferences in the same `settings.json` as master volume and expose them on the Sandbox settings page: look sensitivity (mouse, pad), invert Y, hold-or-toggle for scope, hold-breath and Focus, camera shake scale, and a sway-reduction option (accessibility).

## Current code (verified)

- `Audio/MasterVolumePref.h/.cpp` `loadMasterVolume(fallback)`/`saveMasterVolume(v)` read and merge-write `%LOCALAPPDATA%/DarkEngine6/settings.json`. It is the only persisted user setting.
- The settings page is Sandbox-only: `Ui/RmlUiHost.h` (`RmlSettingsMenu` at :50, `RmlSettingsEvent` at :63, `presentSettings`, `pollSettings`), `content/ui/menus/settings.rml`, applied in `Sandbox/SandboxApp.cpp:2157` `applyRmlSettingsInput`. Editor Play has no settings page; it should still *read* the prefs file.
- `aim` held is `playButtonHeld(m_host, "aim")` (right mouse / LeftTrigger); no toggle mode exists.

## Changes

### Add

- `Play/AimPrefs.h` — pure: `struct AimPrefs { float mouseSens = 1; float padSens = 1; bool invertY = false; bool padInvertY = false; bool scopeToggle = false; bool breathToggle = false; bool focusToggle = false; float shakeScale = 1; float swayScale = 1; }`, `bool parseAimPrefs(std::string_view settingsJson, AimPrefs&)`, `std::string mergeAimPrefs(std::string_view existingJson, const AimPrefs&)` (preserves every other key, e.g. masterVolume), clamps (sens 0.25..4, shakeScale 0..1, swayScale 0.25..1).
- `Play/AimPrefsStore.cpp` — MSVC: `AimPrefs loadAimPrefs()` / `bool saveAimPrefs(const AimPrefs&)` using the same path function as `MasterVolumePref.cpp` (reuse it; if it is file-local, expose `settingsFilePath()` from there rather than copying), `readTextFileCapped`, atomic write via `Core/AtomicFile`.
- `UnitTests/Play/AimPrefsTests.cpp` (Linux).

### Change

- `Play/PlaySession.h/.cpp` — `setAimPrefs(const AimPrefs&)`; sensitivity multiplies mouse count and pad rate; `invertY` flips pitch input; `shakeScale` scales PR 07 rotational gain and the existing translational `shake`; `swayScale` multiplies the final sway amplitude *after* the progression floor (a prefs option may go below the floor; document it). Toggle modes: `scopeToggle` makes `aimHeld` a latched bool (press toggles; the latch also clears on switching away from the ranged weapon, **including rifle ↔ pistol**, and on entering a hide spot when `hiding.allowAim` is false). `breathToggle` and `focusToggle` latch the same way (Focus latch clears when the meter empties). Because `hold_breath` and `focus` are unbound (Travis, Dec 10 2026, Q8), their toggle prefs are stored and shown but have no effect until a binding exists; the latch logic is exercised through the PR 12 debug override.
- `Ui/RmlUiHost.h/.cpp`, `content/ui/menus/settings.rml`, `Sandbox/SandboxApp.cpp` — rows for the new prefs (sliders for sens/shake/sway, checkboxes for toggles/invert); same write-on-release pattern as the volume slider (`SandboxApp.cpp:2169-2180`).
- Both apps load prefs at start (`loadAimPrefs`) and pass them to `PlaySession`. `Editor/EditorUi.cpp` or `EditorPlay.cpp` start-of-play hook: one call; no UI.
- `scripts/linux-tests/run.sh` — add `AimPrefsTests.cpp`.

## API, behavior and data

settings.json shape: `{ "masterVolume": 0.8, "aim": { "mouseSens": 1.0, "padSens": 1.0, "invertY": false, "padInvertY": false, "scopeToggle": false, "breathToggle": false, "focusToggle": false, "shakeScale": 1.0, "swayScale": 1.0 } }`. `saveMasterVolume` must keep the `aim` object (verify its merge keeps unknown keys; add a test).

### JSON keys

```
"aim": { "mouseSens": 1.0, "padSens": 1.0, "invertY": false, "padInvertY": false, "scopeToggle": false, "breathToggle": false, "focusToggle": false, "shakeScale": 1.0, "swayScale": 1.0 }
```

### Rules

- No pref changes gameplay balance except sway reduction, which is an accessibility choice and applies to the player only.
- Prefs file missing or corrupt → defaults, no crash, one log line.
- Sensitivity prefs multiply the PR 08 FOV scaling and are applied before the Fast-tier sensitivity cap (PR 20).

## Tests

| Test | Asserts |
|---|---|
| `AimPrefs.DefaultsWhenMissing` | Empty or `{}` → defaults. |
| `AimPrefs.ParsesAndClamps` | Out-of-range values clamp; wrong types keep defaults. |
| `AimPrefs.MergePreservesMasterVolume` | `mergeAimPrefs` of `{"masterVolume":0.4}` keeps 0.4 and adds `aim`. |
| `AimPrefs.MergeIsIdempotent` | Merging twice gives identical text. |
| `AimPrefs.CorruptJsonYieldsDefaults` | Truncated JSON → defaults, merge returns a fresh valid object. |
| `MasterVolumePref.KeepsAimObject (MSVC)` | `saveMasterVolume` after `saveAimPrefs` leaves the `aim` object. |
| `PlaySession.InvertYFlipsPitch (MSVC)` | Same mouse delta gives opposite pitch. |
| `PlaySession.ScopeToggleLatches (MSVC)` | Press-release-press toggles aim up then down. |

## Windows / MSVC manual checks

- Sandbox settings: change each pref, restart: values persist; master volume still persists.
- Toggle scope: press once to scope, again to unscope; switching to sword, or between rifle and pistol, unscopes.
- The hold-breath and Focus toggle checkboxes save and reload, but change nothing you can see, because those actions are unbound (Q8). With the PR 12 debug checkboxes, the latches behave as toggles.
- Shake 0%: hits no longer shake; sway 50%: visible calmer sway.
- Editor Play reads the same prefs.

## Out of scope

- Rebinding UI. Editor settings page. Controller vibration. Colour-blind marker palette.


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
