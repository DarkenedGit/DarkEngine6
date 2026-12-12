# 03 — Aim tuning data: content/weapons/aim.json and AimStance on archetypes

| | |
|---|---|
| Branch | `aim/tuning-data` |
| Base | main (after 01; independent of 02) |
| Phase | P0 Foundations |
| Size | M (about 400 lines + tests) |
| Needs merged first | `01 core-math` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Move the aim constants out of `AimSettings` defaults into a data file with one archetype per weapon, keyed by weapon id, with header defaults for every key. Defaults reproduce today's behavior exactly, so this PR is feel-neutral. Later PRs add keys to the same file.

## Current code (verified)

- `Play/AimStance.h` (102 lines): `struct AimSettings { raiseSeconds 0.20; hipSpreadDeg 2.0; scopedSpreadDeg 0.15; scopedRecoilScale 0.35; moveSpeedScale 0.50; hipFovDeg 60; scopedFovDeg 42; }`, `class AimStance` (linear alpha, `update(dt, held)`, `alpha()`, `spreadDeg()`, `recoilScale()`, `fovDeg()`, `moveScale()`), and `decideAimOrShield`.
- Readers of `AimStance`: `PlaySession.cpp` (hands block ≈ :1098-1118, camera FOV in `tickCamera`), `Play/PlayerCombat.cpp:257-264` (spread, recoil scale), `Sandbox/SandboxFrame.cpp:~1180/1192` and `Editor/EditorPlay.cpp:~1236` (vignette via `aim.alpha()`), `Sandbox/SandboxHud.cpp` tuning sliders ("Recoil pitch" ≈ :2084).
- `ProjectileWeapon::punchRecoil` clamps the recoil scale to `[kRecoilScaleMin 0.70, 1.0]`, so the authored scoped scale 0.35 acts as 0.70 today. Keep that behavior in this PR (the data default stays 0.35). PR 05 loosens the clamp so 0.35 is honored (Travis's answer to Q6, Dec 10 2026).
- Pattern to copy for loading: `Weapons/WeaponTuning.cpp` (`jsonFloatOr`, `readTextFileCapped`, log and keep defaults) and `Scene/EntityMaster.cpp:126` `resolveContentFile`. The Linux harness has `Core/Json.cpp` but not `EntityMaster.cpp`, so the parse step must be separate from the file-load step.

## Changes

### Add

- `Play/AimTuning.h` — `AimArchetype`, `AimTuning`, defaults, `const AimArchetype& AimTuning::forWeapon(std::string_view id) const` (falls back to `rifle`).
- `Play/AimTuningParse.cpp` — `bool parseAimTuning(std::string_view json, AimTuning& out, std::string* error)`: pure, no file access. Unknown keys are ignored; wrong types keep the default and append to `error`; out-of-range values are clamped (see rules).
- `Play/AimTuningLoad.cpp` — `bool loadAimTuning(AimTuning& out)` using `resolveContentFile(kAimTuningPath)` with `kAimTuningPath = "weapons/aim.json"`, `readTextFileCapped`, then `parseAimTuning`; log with `DE_LOG_WARN(LogCategory::Core, ...)` and keep defaults on failure; plus `const AimTuning& aimTuning()` — a function-local static loaded once, exactly like `weaponTuning()` (`Weapons/WeaponTuning.cpp:138`). MSVC target only.
- `content/weapons/aim.json` — shipped defaults (below).
- `UnitTests/Play/AimTuningTests.cpp` (parse tests, Linux-testable: add it and `Play/AimTuningParse.cpp` to `scripts/linux-tests/run.sh`).

### Change

- `Play/AimStance.h` — `AimSettings` becomes a view built from an `AimArchetype` (`AimSettings fromArchetype(const AimArchetype&)`); the class API is unchanged so existing tests keep passing.
- `Play/PlaySession.h/.cpp` — read `aimTuning()` (no new member needed; tests that need a custom tuning pass an `AimTuning` into `AimStance` directly). Build `aim` from the archetype of the equipped projectile weapon id (`rifle` today; `WeaponLoadout` has one `m_projectile`). PR 11 adds the pistol on its own slot 3 and switches the archetype with `activeProjectileId()`.
- `UnitTests/Play/PlaySharedTests.cpp` — keep the `AimStance` tests; they must pass unchanged.

## API, behavior and data

**Header (shape, not final names):**
```cpp
struct AimArchetype {
    float raiseSeconds = 0.20f; float hipSpreadDeg = 2.0f; float adsSpreadDeg = 0.15f;
    float adsRecoilScale = 0.35f; float moveSpeedScale = 0.50f;
    float hipFovDeg = 60.0f; float adsFovDeg = 42.0f;
};
struct AimTuning { int version = 1; AimArchetype rifle; AimArchetype pistol; /* pistol filled in PR 11 */ };
bool parseAimTuning(std::string_view json, AimTuning& out, std::string* error);
bool loadAimTuning(AimTuning& out);
const AimTuning& aimTuning(); // static, loaded once
```

`AimTuning` holds one `AimArchetype` per weapon id plus top-level blocks that later PRs add (`shake`, `hiding`, `progression`, `feedback`). Per-weapon values go in the archetype; global ones go in a top-level block.

### JSON keys

```
{
  "version": 1,
  "archetypes": {
    "rifle": {
      "ads": { "raiseSeconds": 0.20, "hipFovDeg": 60.0, "adsFovDeg": 42.0, "moveSpeedScale": 0.50 },
      "spread": { "hipDeg": 2.0, "adsDeg": 0.15 },
      "recoil": { "adsScale": 0.35 }
    }
  }
}
```

### Rules

- Per-game override: a game ships its own `weapons/aim.json` in its content root; `resolveContentFile` returns the first match (overlay roots first), so an override replaces the whole file. Any key missing from the override takes the header default. Say so in a comment on `loadAimTuning`.
- Clamp on parse: `raiseSeconds` 0.05..2, spreads 0..20, scales 0..2, FOV 10..120, `adsFov < hipFov`. A clamped value logs once.
- No hot reload. No new content root. `scripts/check-content.ps1` must still pass (it validates content JSON; if it lists known files, add this one).
- The file is read once per session start, never per frame.

## Tests

| Test | Asserts |
|---|---|
| `AimTuning.DefaultsMatchLegacyAimSettings` | `AimTuning{}.rifle` equals the old `AimSettings{}` field by field. |
| `AimTuning.ParseFullFile` | The shipped JSON (embed as a string literal) parses with no error and equals defaults. |
| `AimTuning.MissingKeysKeepDefaults` | `{"version":1,"archetypes":{"rifle":{"ads":{"raiseSeconds":0.3}}}}` changes only raiseSeconds. |
| `AimTuning.WrongTypeKeepsDefaultAndReports` | A string where a number is expected leaves the default and fills `error`. |
| `AimTuning.ClampsOutOfRange` | raiseSeconds −1 clamps to 0.05; adsFov ≥ hipFov resets both to defaults. |
| `AimTuning.UnknownKeysIgnored` | Extra keys do not fail the parse. |
| `AimTuning.UnknownWeaponFallsBackToRifle` | `forWeapon("nope")` returns the rifle archetype. |
| `AimTuning.MalformedJsonReturnsFalse` | Truncated JSON returns false, leaves `out` at defaults. |
| `AimStance.FromArchetypeMatchesLegacy (MSVC or Linux)` | Stance built from defaults gives the same `spreadDeg/recoilScale/fovDeg/moveScale` curves as before for alpha 0, 0.5, 1. |

## Windows / MSVC manual checks

- Sandbox: raise the rifle, FOV 60→42 and spread numbers look exactly as before.
- Edit `content/weapons/aim.json` `ads.adsFovDeg` to 30, restart Sandbox: the scope zooms further. Revert.
- Delete the file: the game still runs on defaults and logs one warning.

## Out of scope

- No new keys beyond the table above (later PRs add theirs). No JSON schema file. No editor UI.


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
