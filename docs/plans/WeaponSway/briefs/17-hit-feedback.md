# 17 — Hit markers: hit, kill and head marker feedback

| | |
|---|---|
| Branch | `aim/hit-feedback` |
| Base | main (after 04) |
| Phase | P1 Aim feel |
| Size | M (about 350 lines + tests) |
| Needs merged first | `04 shoot-xp-on-hit` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Give hit/kill/head feedback for player shots (HUD tick plus a UI-bus sound), driven by the same hit event that now awards XP. Works for predicted client hits and host-confirmed hits without double-playing.

## Current code (verified)

- `HitCue` bits 0-4 are used: `Impact, HitStop, Block, Wound, Grunt` (`Play/HitPrediction.h:12-19`); `predictedHitCues`, `hostHitCues(hit, mine)` and the reconcile enum drive net de-duplication. Bit 5 (`1 << 5`) is free.
- `HitPart` includes `Head` (`Combat/HitPart.h`). `onPlayerWeaponHit` (`PlayerCombat.cpp:611`) has the part and victim; the XP award from PR 04 sits there.
- Audio: `Audio/AudioSystem` plays 2D (UI-flag) voices; `PlayDesc.pitch` and `ui` flag exist; sound cues play through `playSoundCue/playSoundCueAt(world, audio, assets, entity, "pain", ...)`.

## Changes

### Add

- `Play/HitMarker.h` — plain data: `enum class MarkerKind : uint8_t { None, Hit, Head, Kill }`, `struct MarkerState { MarkerKind kind; float age; }`, `MarkerKind markerFor(Combat::HitPart, bool killed)`, `void stepMarker(MarkerState&, float wallDt, float lifeSeconds)`.
- `UnitTests/Play/HitMarkerTests.cpp` (Linux).

### Change

- `Play/HitPrediction.h` — `HitCue::Marker = 1 << 5`; `predictedHitCues` includes Marker for ranged only (not Kill, which only the host knows); `hostHitCues` includes it for `mine`; update `UnitTests/Play/HitPredictionTests.cpp` (grep for the existing test file).
- `Play/PlayerCombat.cpp` — `playHitCues` handles Marker: set `runtime.marker` and play the UI sound `marker.hit|head|kill` (silent + one log line if the asset is missing).
- `Play/AimHudState.h`, `Play/CombatHud.h` — marker tick drawn at the reticle (white hit, orange head, red kill) fading on wall time.
- `content/weapons/aim.json` — `feedback { markerSeconds, hitSound, headSound, killSound }`. Sound asset names are placeholders; Travis supplies the audio files (see windows checks).
- `scripts/linux-tests/run.sh` — add test.

## API, behavior and data

Markers use wall time and the UI bus so bullet time does not warp them. `MarkerKind` is chosen by the highest priority hit in the last 0.1 s window.

### JSON keys

```
"feedback": { "markerSeconds": 0.18, "hitSound": "ui/marker_hit", "headSound": "ui/marker_head", "killSound": "ui/marker_kill" }
```

### Rules

- A hit predicted on the client and then confirmed by the host plays once (`HitReconcile::Confirmed` plays only the missing cues).
- No marker for friendly or non-target hits (`hitTarget` false).
- Use PR 04's `classifyHitTarget` seam if you need to tell target kinds apart: a hit classified `Destructible` (future windows) gets the plain hit marker, never kill or head. Nothing else changes today, because no destructible exists.

## Tests

| Test | Asserts |
|---|---|
| `HitMarker.HeadBeatsHit` | Head part, not killed → Head. |
| `HitMarker.KillBeatsHead` | killed → Kill. |
| `HitMarker.FadesOnWallTime` | After `markerSeconds` the kind is None. |
| `HitPrediction.PredictedRangedIncludesMarker (MSVC)` | Ranged predicted cues include Marker; melee do not. |
| `HitPrediction.ConfirmedDoesNotReplayMarker (MSVC)` | Reconcile Confirmed omits the Marker bit. |

## Windows / MSVC manual checks

- Sandbox: shoot a dummy: tick + sound; headshot orange; kill red; shoot a wall: nothing.
- Slider 0.25×: marker lasts the same wall time.
- Net client hitting a host actor: one marker per shot.

## Out of scope

- Audio asset creation. Damage numbers. Kill feed.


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
