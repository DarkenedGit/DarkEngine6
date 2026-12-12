# 11 — Pistol: its own weapon slot, with host limits

| | |
|---|---|
| Branch | `aim/pistol-slot` |
| Base | main (after 03) |
| Phase | P1 Aim feel |
| Size | L (about 750 lines + tests) |
| Needs merged first | `03 tuning-data` |
| Source | `/workspace/de6-weapon-sway-plan/PLAN.md`; research `/workspace/weapon-sway-aiming-course.md` (Revision 3) |

Everything below was checked against DarkEngine6 `main` at commit `0e45b3a` (Dec 8, 2026, 10:50 PM PST). Line numbers are exact at that commit; if `main` has moved, re-find each symbol by name before editing. Sketches are proposals, not compiled code: the names are suggestions, the behavior rules and tests are the contract.

## Goal

Make D3 true: rifle **and** pistol have aim archetypes. Travis decided on Dec 10 2026 (Q5) that the pistol gets its **own slot**, not an archetype swap of the rifle slot. Add loadout slot 3 for the pistol, a way to select it, its own tuning and aim archetype, and keep the host's ranged checks valid. The pistol is owned only when the player carries the `pistol` item, so nothing changes for players who do not have it.

## Current code (verified)

- `Weapons/WeaponLoadout.h`: slots are 0 melee, 1 projectile, 2 throwable (`:12`, `:35-38`). It holds one `ProjectileWeapon m_projectile`. `activeKind()` (`:29-36`) maps slot 1 to `WeaponKind::Projectile`, slot 2 to `Throwable`, everything else to `Melee`; `active()` (`WeaponLoadout.cpp:58-63`) returns `m_projectile` only for slot 1. `selectSlot(int)` (`WeaponLoadout.cpp:73`) refuses `slot > 2`. `tick` (`:147`) ticks melee and the one projectile.
- Input: `content/entities/player.entity.input.json:46-48` binds `weapon_1` Digit1, `weapon_2` Digit2, `weapon_3` Digit3; none has a gamepad button. `Play/PlayerCombat.cpp:325-341` handles the three keys: `weapon_1` needs `playerOwnsWeapon(host, Melee)`, `weapon_2` needs `playerOwnsWeapon(host, Projectile)`, `weapon_3` uses the throwable belt.
- Ownership: `playerOwnsWeapon` (`Play/PlayerCombat.cpp:132-145`) maps Melee to `"sword"` and **every other kind to `"rifle"`**. `Sandbox/SandboxApp.cpp:1356-1368` `ownsWeapon` does the same.
- Items: `content/items/core.items.json:4` has `rifle` (`type: weapon, slot: none`) and no pistol. The starting kit is `content/player/loadout.json` (sword, rifle, medkits).
- Tuning: the rifle is the default `ProjectileWeaponDesc` (`Weapons/ProjectileWeapon.h:46`: cooldown 0.40 s, speed 42 m/s, gravity 6, recoil 3.5°/0.8°); `Play/CharacterAttach.cpp:400-403` and `:415-418` overwrite only `damage` and `maxRange` from `weaponTuning()`. `content/weapons/weapons.json` has a `weapons` array (`sword`, `rifle`) and `hostAttack`; host shared cooldown is `sharedCooldownTicks 6` (0.30 s at 20 Hz).
- Net: `NetWeaponSlot` (`Network/Replication.h:35-41`) is `Melee 0, Projectile 1, Throwable 2, Count 3` and "matches `WeaponLoadout::slot()`". The host **drops** a pawn payload with `weaponSlot >= Count` (`Network/NetReplicationApply.cpp:281`). `Play/PlayPawnWeapon.h:22-23` reports Melee when the slot is out of range, so an unmapped slot 3 would tell the host the player holds the sword. `HostAttack.cpp:141-147` accepts a Ranged request only when the reported hand is `Projectile` (or recently switched, or within the rifle flight window after the hand left the rifle, `:327-330` in `NetReplicationApply.cpp`). `Network/DESIGN.md:833`: the host drops any other value.
- Save: `Save/PersistCombat.cpp` reads `slot` with range 0..2 (`:424`), saves `slot`, `meleeCd`, `projectileCd` and `shots` (`:349-360`), and restores them (`:466-470`).
- Drawing and effects read `loadout->projectile()` directly: `Sandbox/SandboxFrame.cpp:163,184,188,210,213,408,410,995-996`, `Editor/EditorRender3D.cpp:145,147,167,183,196,216,963` (live shots and the impact emitter), `Play/CharacterAudio.cpp:408` (audio on the projectile), `Sandbox/SandboxHud.cpp:2080-2087` (recoil sliders), `Play/PlaySession.cpp:708-709` (host weapon stats), `Sandbox/SandboxApp.cpp:2357` and `Sandbox/SandboxBoot.cpp:398` (clear audio).
- HUD: `Play/CombatHud.h` `drawCrosshair` draws two cells (melee, gun) or three (plus throwable) under the reticle, keyed by `WeaponKind`. Callers: `Sandbox/SandboxFrame.cpp:1185-1192` and `Editor/EditorPlay.cpp:1244-1249`; PR 06 routes both through `drawAimHud(const AimHudState&)`.
- Combat: `Play/PlayerCombat.cpp:251-303` treats `activeKind() == Projectile` as the ranged weapon (skill, spread, recoil, "shoot" animation, `takeRecoil` at `:303`). `takeRecoil` reads `wFire->projectile()`, which is the rifle; with the pistol in hand it would read the wrong weapon. The same fire path gates the shot with `playerOwnsWeapon(host, wFire->activeKind())` (`:272`), and for `Projectile` that checks the `rifle` item. `hands.rifleOut` is `activeKind() == Projectile` (`Play/PlaySession.cpp:1101`). Hit reports map non-melee hits to `NetAttackKind::Ranged` (`PlayerCombat.cpp:107, 653`).
- `PlayerCombat.cpp:257-264` reads `runtime.aim`; PR 03 made aim data per archetype.

## Changes

### Add

- `UnitTests/Weapons/WeaponSlotTests.cpp`.

### Change

- `Weapons/WeaponLoadout.h/.cpp`
  - Add `ProjectileWeapon m_pistol` and a slot constant `kSlotPistol = 3`. `slot()`: 0 melee, 1 rifle, 2 throwable, 3 pistol.
  - `activeKind()`: slots 1 **and 3** return `WeaponKind::Projectile`, so every existing "ranged" branch (fire, skill, spread, recoil, HUD kind, hit reports) treats the pistol as ranged with no new `WeaponKind` value.
  - `active()`: slot 3 returns `m_pistol`.
  - `pistol()` accessors; `activeProjectile()` returns the pistol for slot 3, else the rifle. `projectile()` keeps meaning the rifle.
  - `std::string_view activeProjectileId() const`: `"pistol"` for slot 3, else `"rifle"`.
  - `selectSlot(int)` accepts 3. `selectPistol()`.
  - `tick`, `clear` and `setHitListener` include `m_pistol`. `tickSplit` (PR 02) ticks the pistol cooldown on player dt and its flight on world dt, like the rifle.
  - `fire` on slot 3 fires `m_pistol`.
- `Play/PlayerCombat.cpp` `firePlayerLoadout` — read the recoil kick from `wFire->activeProjectile().takeRecoil()` instead of `projectile()`, so the pistol's own recoil applies. Gate the shot by the active slot: on slot 3 require `playerOwnsPistol(host)`, otherwise keep `playerOwnsWeapon(host, activeKind())`. Also update the `weapon_2` log at `:335` only if it would print the wrong name (it is rifle-only).
- `Sandbox/SandboxHud.cpp:2080-2087` — the debug recoil sliders edit `projectile()` (rifle). Leave them on the rifle and label them "Rifle recoil"; do not add pistol sliders.
- `Weapons/WeaponTuning.h/.cpp` — add `pistolDamage` (14), `pistolRange` (40), `pistolReachSlack` (2.0), parsed from a `pistol` entry in the `weapons` array. After parsing, clamp `pistolDamage ≤ rifleDamage` and `pistolRange ≤ rifleRange` and log each clamp (the host validates ranged hits against rifle numbers). Extend `UnitTests/Weapons/WeaponTuningTests.cpp`.
- `content/weapons/weapons.json` — add `{ "id": "pistol", "damage": 14, "range": 40, "reachSlack": 2 }`.
- `Weapons/ProjectileWeapon.h/.cpp` — add `ProjectileWeaponDesc rifleDesc(const WeaponTuning&)` and `pistolDesc(const WeaponTuning&)`. Pistol: name "Pistol", cooldown 0.32 (≥ host 0.30), speed 55, gravity 5, recoil 2.2°/0.5°, maxRange `pistolRange`, same radius and maxLife as the rifle. Rifle values equal today's defaults (test asserts it).
- `Play/CharacterAttach.cpp` (both blocks at :400 and :415) — set the rifle desc through `rifleDesc` and the pistol desc through `pistolDesc`.
- `Play/CharacterAudio.cpp:408` — set the same audio on `pistol()`. `Sandbox/SandboxApp.cpp:2357` and `Sandbox/SandboxBoot.cpp:398` — clear audio on both.
- `content/items/core.items.json` — add `{ "id": "pistol", "name": "Pistol", "type": "weapon", "slot": "none", "maxStack": 1, "heal": 0, "armor": 0 }`. Do not add it to `content/player/loadout.json` or any world. For testing, add a Sandbox debug-menu grant next to the existing item grants (no Crisper content).
- Ownership — add `bool playerOwnsPistol(const PlayHost&)` (inventory holds `"pistol"`) in `Play/PlayerCombat.cpp` next to `playerOwnsWeapon`, and use it for slot 3. Leave `playerOwnsWeapon` as is for the other kinds. Mirror it in `Sandbox/SandboxApp::ownsWeapon` only if a Sandbox HUD path reads it. Neither maps a slot to the pistol today: `playerOwnsWeapon` (`Play/PlayerCombat.cpp:132-145`) returns "sword" for Melee and "rifle" otherwise, and `SandboxApp.cpp:1356-1368` does the same.
- Input — `content/entities/player.entity.input.json`: add `{ "action": "weapon_4", "key": "Digit4" }`. Digit4 is the editor's `type_point_light` in edit mode only (`content/editor.input.json:21`), the same overlap Digit1-3 already have with the editor's type keys. `Scene/ControlGuide.cpp` — add `{ "weapon_4", ControlList::Game, "Pistol", nullptr, nullptr }` after `weapon_3` (:219). No gamepad button is added (none of `weapon_1..3` has one).
- `Play/PlayerCombat.cpp` `switchPlayerWeapons` — `weapon_4` pressed, `playerOwnsPistol` and `selectPistol()`: store `wlc->slot`, click sound, log, as the other keys do. If the pistol is not owned, ignore the key.
- `Play/PlayPawnWeapon.h:22-23` — report slot 3 as `NetWeaponSlot::Projectile` (the pistol is a ranged hand). Do not add a net slot value and do not bump the protocol.
- `Play/HostAttack.cpp` — no logic change: the host sees `Projectile` and rifle-keyed limits, and the pistol is bounded by them. Add a test that pins it.
- `Play/PlaySession.cpp:708-709` — host weapon stats keep reading the rifle desc (the upper bound). Do not switch them to the active weapon.
- Drawing — add `WeaponLoadout` helpers that visit both ranged weapons (for example `forEachProjectile`) and use them in `Sandbox/SandboxFrame.cpp` and `Editor/EditorRender3D.cpp` for live shots and impact emitters, so pistol shots and impacts draw. Keep the shared behavior in the engine helper; the two apps only call it.
- Save — `Save/PersistCombat.cpp`: accept `slot` 0..3; save `pistolCd` and `pistolShots` as optional keys; restore them when present. A slot 3 save whose inventory has no pistol loads as the sword. Old saves (no pistol keys, slot ≤ 2) load unchanged.
- HUD — `Play/CombatHud.h` `drawCrosshair` (and `drawAimHud` from PR 06) gains a pistol cell, shown only while the pistol is owned, highlighted when slot 3 is active. `Play/AimHudState.h` gains `bool pistolOwned` and `bool pistolActive`. Fill them in `PlaySession::aimHud` (PR 06) from the inventory and the slot; the two app call sites stay unchanged.
- `Play/AimTuning.h/.cpp`, `content/weapons/aim.json` — add the `pistol` archetype: `ads.adsFovDeg 50`, `ads.raiseSeconds 0.12`, `spread.hipDeg 1.8`, `spread.adsDeg 0.35`, `recoil.adsScale 0.6`, `ads.moveSpeedScale 0.75`. [tune] values, ship as written.
- `Play/PlaySession.cpp`, `Play/PlayerCombat.cpp` — when the active slot changes between rifle and pistol, rebuild the `AimStance` settings via `aimTuning().forWeapon(loadout.activeProjectileId())`, keeping alpha.

## API, behavior and data

- Slot 3 is the pistol. Its `WeaponKind` is `Projectile`, so it aims, scopes, fires and reports hits exactly like the rifle; only its desc, aim archetype and cooldown state differ.
- Rifle and pistol keep **separate** cooldowns and live shots. Switching away does not reset either.
- The pistol cannot exceed the rifle's damage or range, and its cooldown is ≥ the host's 0.30 s, so the existing rifle-keyed host checks stay valid without per-weapon rules.
- Without the `pistol` item: no slot 3 selection, no HUD cell, no behavior change.

### JSON keys

```
// content/weapons/weapons.json, in the "weapons" array:
{ "id": "pistol", "damage": 14, "range": 40, "reachSlack": 2 }

// content/entities/player.entity.input.json:
{ "action": "weapon_4", "key": "Digit4" }
```

### Rules

- Do not add a `WeaponKind` value and do not add a `NetWeaponSlot` value.
- Do not report slot 3 to the network as 3: the host drops it.
- Hands/shield logic (`hands.rifleOut`) treats the pistol as ranged.
- Do not duplicate draw loops' new behavior between `Sandbox/` and `Editor/`; call the loadout helper.

## Tests

| Test | Asserts |
|---|---|
| `WeaponTuning.ParsesPistolEntry` | Pistol damage/range/reachSlack parse; missing entry keeps 14 / 40 / 2. |
| `WeaponTuning.PistolClampedToRifle` | A pistol damage 99 or range 500 is clamped to the rifle values and logged. |
| `WeaponDesc.RifleDescEqualsLegacyDefaults` | `rifleDesc(WeaponTuning{})` equals today's `ProjectileWeaponDesc{}` plus the damage/range overwrite, field by field. |
| `WeaponDesc.PistolCooldownNotBelowHostFloor` | `pistolDesc().cooldown ≥ sharedCooldownTicks / 20`. |
| `WeaponSlot.SlotThreeIsProjectileKind` | `selectSlot(3)`: `slot() == 3`, `activeKind() == Projectile`, `active()` is the pistol, `activeProjectileId() == "pistol"`. |
| `WeaponSlot.RifleAndPistolKeepSeparateCooldowns` | Fire the pistol, switch to the rifle: the rifle can fire at once; switching back finds the pistol still cooling down. |
| `WeaponSlot.SlotsZeroToTwoUnchanged` | Existing slot selection behavior and the throwable rules are unchanged. |
| `WeaponSlot.TickAdvancesBothRangedWeapons` | `tick` advances rifle and pistol shots and cooldowns. |
| `WeaponLoadout.PistolSlotReportedAsProjectile (MSVC)` | `publishLocalWeaponSlot` with slot 3 writes `NetWeaponSlot::Projectile`. |
| `Save.PistolSlotAndStateRoundTrip (MSVC)` | Slot 3, pistol cooldown and pistol shots survive save/load; an old save without pistol keys loads as before; slot 3 without the pistol item loads as the sword. |
| `AimTuning.PistolArchetypeParses` | Pistol aim keys parse; `forWeapon("pistol")` returns them. |
| `HostAttack.PistolRequestPassesRifleKeyedChecks (MSVC)` | A Ranged request at pistol damage/range with the hand reported as `Projectile` validates. |
| `PlaySession.PistolShotUsesPistolRecoilAndOwnership (MSVC)` | Firing on slot 3 returns the pistol's recoil kick and needs the `pistol` item, not the `rifle` item. |
| `PlaySession.PistolKeySelectsSlotOnlyWhenOwned (MSVC)` | With the pistol item, `weapon_4` selects slot 3; without it, the slot does not change. |
| `PlaySession.SwitchingToPistolSwapsAimArchetype (MSVC)` | FOV and spread curves change with the active ranged weapon; alpha is preserved. |
| `InputMap.Weapon4IsDigit4 (MSVC)` | The shipped input JSON binds `weapon_4` to Digit4. |

## Windows / MSVC manual checks

- Sandbox: grant the pistol from the debug menu. Digit4 selects it; Digit2 returns to the rifle; Digit1 and Digit3 still work. Scope with the pistol: wider FOV, faster raise, lower recoil. Fire: pistol shots and impacts draw in Sandbox and in Editor Play.
- Without the pistol item, Digit4 does nothing and the HUD shows no pistol cell.
- HUD cells: the pistol cell appears only when owned and highlights when active, with and without throwables carried.
- Fire the pistol, switch to the rifle and back: cooldowns are independent, and the pistol kick is the smaller pistol recoil. The debug recoil sliders change the rifle only.
- Net host/client session: pistol shots are accepted by the host; the remote pawn does not drop.
- Save with the pistol in hand, load: the pistol is still in hand.
- Editor Play: Digit4 in edit mode still picks the point-light type; in Play it selects the pistol.

## Out of scope

- Ammo types, per-weapon host table, a pistol mesh/animations (art), a gamepad weapon-select button, pistol pickups in Crisper content.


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
