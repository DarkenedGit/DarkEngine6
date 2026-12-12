# 12 — Gamepad look: radial deadzone, response curve, sensitivity

| | |
|---|---|
| Branch | `aim/gamepad-look` |
| Base | main (after 02, 08) |
| Phase | P1 Aim feel |
| Size | M (about 350 lines + tests) |
| Needs merged first | `02 frame-clocks`, `08 ads-curve-sensitivity` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Make gamepad aiming first-class (D10): configurable inner/outer deadzone, a response curve, per-axis sensitivity, and a reserved identity seam for aim assist. Aim assist itself is not designed here.

## Current code (verified)

- `Input/Input.cpp:31` `kStickDeadzone = 0.2` radial deadzone, hard-coded; no response curve; no sensitivity setting.
- `Play/PlayLook.h`: `kPadLook = 2.1` rad/s, `kMouseSens = 0.0045` per count; look actions `look_yaw`, `look_pitch` (RightX/RightY); `aim` is right mouse or LeftTrigger (threshold 0.45).
- Travis decided on Dec 10 2026 (Q8): do **not** bind Focus or hold breath to any key or button yet. The actions `focus` and `hold_breath` stay defined in code but unbound.
- The only persisted user setting today is master volume in `%LOCALAPPDATA%/DarkEngine6/settings.json` (`Audio/MasterVolumePref.cpp`, merge-write).

## Changes

### Add

- `Play/LookResponse.h` — header-only: `struct LookResponseTuning { float innerDeadzone = 0.15f; float outerSaturation = 0.98f; float exponent = 1.6f; float yawRadPerSec = 2.1f; float pitchRadPerSec = 2.1f; float adsScale = 0.6f; float mouseSens = 0.0045f; }`, `Math::Vector2f applyStickCurve(Math::Vector2f raw, const LookResponseTuning&)` (radial deadzone, rescale, power curve), and the aim-assist seam: `struct AimAssistInput { uint32_t candidateId = 0; float strength = 0.0f; }` plus `AimAngles applyAimAssist(AimAngles look, const AimAssistInput&)`, which returns `look` unchanged today.
- `content/player/look.json` — `{ "gamepad": {...}, "mouse": {...} }` shipped defaults.
- `Play/LookResponseParse.cpp` (pure) and `Play/LookResponseLoad.cpp` (MSVC) following the PR 03 split.
- `Play/AimActions.h` — `inline constexpr const char* kActionFocus = "focus";` `inline constexpr const char* kActionHoldBreath = "hold_breath";` and `struct AimActionOverride { bool focusSet = false, focus = false, breathSet = false, breath = false; }`. `PlaySession` gets `setAimActionOverride(const AimActionOverride&)` and a helper that returns the override value when set, else `playButtonHeld(host, name)`. The Sandbox debug HUD (existing aim section near `Sandbox/SandboxHud.cpp:2084`) gets two checkboxes, "Debug: hold breath" and "Debug: Focus", that set the override. Nothing in this PR reads them yet.
- `UnitTests/Play/LookResponseTests.cpp` (Linux).

### Change

- `Input/Input.cpp` — `look_yaw`/`look_pitch` axes keep a *tiny* hardware deadzone (0.05) so the game-side curve sees raw values; other actions keep `kStickDeadzone`. Do not change movement stick feel.
- `Play/PlayLook.h` / `PlaySession::tickPawn` — pad look = `applyStickCurve(raw)` × per-axis rad/s × ADS scale × sensitivity multiplier (PR 08) × player dt; mouse uses `mouseSens`.
- Do **not** add any binding for `focus` or `hold_breath` to any input JSON. Leave `content/entities/player.entity.input.json`, `content/sandbox.input.json` and `content/editor.input.json` unchanged. An action name with no binding reads as not pressed, so later PRs can query it safely. Add `Play/AimActions.h` with the two action-name constants `kActionFocus = "focus"` and `kActionHoldBreath = "hold_breath"`, plus a debug override (below), so PR 13 and PR 20 use one path.
- `scripts/linux-tests/run.sh` — add `LookResponseTests.cpp` and `LookResponseParse.cpp`.

## API, behavior and data

Curve: `m = |raw|`; if `m < inner` → 0; `u = clamp((m − inner)/(outer − inner), 0, 1)`; result `raw/m · u^exponent`. Aim assist seam: `applyAimAssist` is called in `tickPawn` right after the curve and returns its input today; keep the call so a future design only edits one function.

### JSON keys

```
{ "gamepad": { "innerDeadzone": 0.15, "outerSaturation": 0.98, "exponent": 1.6, "yawRadPerSec": 2.1, "pitchRadPerSec": 2.1, "adsScale": 0.6 },
  "mouse": { "countSens": 0.0045 } }
```

### Rules

- `exponent 1.0` with `inner 0.2` must reproduce today's pad behavior except for rescaling; the default must be close to old feel at full deflection (2.1 rad/s).
- Do not read gamepad in `Play/` code except through `Input` actions.
- No settings UI in this PR (PR 19).

## Tests

| Test | Asserts |
|---|---|
| `LookResponse.InsideDeadzoneIsZero` | Any vector with \|v\| < inner returns (0,0). |
| `LookResponse.FullDeflectionIsOne` | \|raw\| ≥ outer returns magnitude 1 in the same direction. |
| `LookResponse.RadialNotAxial` | (0.1, 0.9) keeps its direction (no axis snapping). |
| `LookResponse.ExponentOneIsLinearRescale` | exponent 1 gives (m − inner)/(outer − inner). |
| `LookResponse.MonotoneInMagnitude` | Output magnitude is non-decreasing in input magnitude. |
| `LookResponse.AimAssistSeamIsIdentity` | `applyAimAssist(look, anything)` returns `look` bit-for-bit. |
| `LookResponseParse.DefaultsAndClamp` | Missing keys keep defaults; inner ≥ outer resets both. |
| `InputMap.FocusAndHoldBreathUnbound (MSVC)` | No shipped input JSON binds `focus` or `hold_breath`; querying either returns false. |
| `PlaySession.AimActionOverrideWins (MSVC)` | With the override set, the helper returns the override value; without it, it returns the (unbound, false) action state. |

## Windows / MSVC manual checks

- Press every key and pad button: nothing triggers Focus or hold breath, and no existing binding changed.
- Xbox/DualSense pad: small stick drift does not turn the camera; slow precise nudges are possible; full deflection turns at ≈ today's speed; trigger-aim scales turn rate.
- Keyboard/mouse unchanged.
- Plug/unplug the pad mid-game: no stuck turning.

## Out of scope

- Aim assist design (open question). Haptics. Settings UI (PR 19). Rebinding UI.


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
