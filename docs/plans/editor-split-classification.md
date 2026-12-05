# Editor split classification (P0-A)

Base commit: `e75f095caae39d6bf7f36b01c13ef3904b08cf5d`.

Machine rules: [`scripts/layering/classification.csv`](../../scripts/layering/classification.csv). Columns are `pattern,tag,note`. The first matching row wins. Paths are repo-relative with `/`. `*` does not cross `/`. `**` does. A later row may also match; only the first hit is the tag.

Checked extensions: `.h` `.hpp` `.hh` `.inl` `.cpp` `.c` `.cc` `.cxx`. Every such file under the folders below matched one rule. `content/game/**` also matches the six shader files. `AI/PowerCheck.h` is a seeded row and matches nothing: the header on disk is `Gameplay/PowerCheck.h`, already **CR** via `Gameplay/Power*`.

No file is tagged `CW`, `CR?`, or `?`.

## Tag legend

| Tag | Meaning |
|---|---|
| **E** | Engine, game-agnostic |
| **GG** | Generic gameplay. Lives in the engine and is configured per game |
| **EC** | Editor core. Generic authoring, destined for an editor-core library |
| **EA** | Editor app glue. `EditorApp` and the translation units that are its members |
| **CR** | Crisper game code |
| **E+CR** | Engine or host file with an embedded Crisper coupling. Needs a seam later |

`CW` is unused. Nothing in the tree is crow-game code separate from Crisper. `CR?` is not used for anything section 2 of the P0/P1 brief already decided.

Section 2 decisions, applied here and not reopened: crow and wolf approach are **CR**; hunter, the player controller, combat, and weapons are **GG**; power and facility are **CR**; `Game/` and `content/game/` are **CR**; leaf crown files are **E**; quests and top-level `stealth` / `quest` / `buildings` stay engine; `Ui/` is **E** and is not editor-core.

## E+CR seams

These are the couplings a later Crisper move has to cut. The tag stays **E+CR** until that cut. One seam word: **data** (a field moves), **hook** (a callback or registered behavior replaces the direct call), or **move** (the Crisper symbol leaves this file).

| File | Crisper symbols | Seam |
|---|---|---|
| `Play/PlaySession.*` | `CrowModels` via `crows()` / `m_crowModels`; `PlayHost::crows`; `FacilityState m_facility`, `facility()`, `clearFacility()`; `onPowerClick`; cpp includes `Play/Crow.h`, `Gameplay/PowerSystem.h`, `Gameplay/PowerComponents.h`. `PlayHost::camouflage` is the vision flag copied from the host and passed into exposure | hook |
| `Play/Interaction.*` | `InteractKind::Power`, `PlayInteract::Power`, `kInteractPowerRange`. `pickInteractable` reads `PowerBoxComponent` | hook |
| `Scene/Building*` | `BuildingPowerDef`, `BuildingDef::powerBoxes`, camera `circuit`. Default kit string is `"facility"`. Buildings themselves stay engine schema | hook |
| `Scene/SceneSpawn.*` | cpp includes `Gameplay/PowerComponents.h` and spawns `PowerBoxComponent` from a circuit id (`powerStamp`). `ai.wolf` only selects pawn foot height | hook |
| `ContentDb/ContentBuiltin.cpp` | includes `Play/Crow.h`; `attachCrowBehavior`; `attachAnimal` uses `NpcKind::Wolf`; `registerBehavior` for `ai.wolf` and `ai.crow` next to `ai.hunter` and `player.controller` | hook |
| `ContentDb/ContentDb.h` | `ArchetypeSpawnHost` fields `crows`, `crowTerrain`, `crowHomeSet`, `crowHomeX`, `crowHomeZ`, `crowSeed`, `crowSlot`. `CrowModels` is forward-declared | data |
| `AI/AiSystem.*` | `entityIsWolf`, `wolfPackNear`, `nudgeWolfPoint`, `updateWolfApproach`, `wolfApproachDest`, `m_wolfAttacks`. cpp includes `Play/Crow.h` and calls `beginCrowLure` | hook |
| `AI/AiComponents.h` | includes `AI/WolfApproach.h`. `AiAgentComponent::stalk` is `WolfStalk`; `stalkSide` is `WolfApproachSide` | data |
| `Play/Spawner.h` | `ListedSpawnHost::crows`; `bindPhysics(..., bool wolf)`. `Spawner.cpp` does not include a Crisper header and stays **GG** | data |
| `Play/SpawnHost.*` | `SpawnServices` copies the same crow fields onto `ArchetypeSpawnHost` | data |
| `Play/SpawnListed.cpp` | branches on behavior names `ai.crow` and `ai.wolf` (`ai.animal` shares the wolf branch) and fills the crow services | hook |
| `Play/CharacterAttach.*` | `NpcKind::Wolf`; wolf tag, skill profile `"wolf"`, and movement profile beside the hunter path. No include of `AI/WolfApproach.h` | hook |
| `Save/PersistPlay.cpp` | `PowerBoxComponent::kPersist` (`capturePower` / `applyPower` / `bindPower`) beside other play components | move |
| `Save/PersistAi.cpp` | includes `AI/WolfApproach.h`. Saves `WolfStalk` and `WolfApproachSide` on the agent | move |
| `Save/ProgressComponents.h` | `FacilityProgressComponent` (owned upgrades, alarm, hide spot). `PersistFacility.cpp` is the **CR** persist for this type. Clocks and `QuestProgressComponent` stay | move |
| `Sandbox/SandboxApp.*` | includes `Gameplay/PowerSystem.h`. Fills `PlayHost::crows` and `PlayHost::camouflage` from vision state. `bindListedPhysics` takes the wolf flag | hook |
| `Sandbox/SandboxBoot.cpp` | writes crow services, calls `clearFacility`, stamps `ai.wolf` spawns | hook |
| `Sandbox/SandboxFrame.*` | includes `Game/CamouflageFeature.h`, `Game/EchoFeature.h`, `Game/VisionModesFeature.h`, and the power headers. Reads `FacilityState` | move |
| `Sandbox/SandboxHud.cpp` | includes `Game/EchoChirpFile.h` and `Gameplay/PowerComponents.h`. Draws facility state and power boxes. `SandboxHud.h` has no Crisper include and stays **E** | hook |
| `Sandbox/SandboxSave.cpp` | includes `Gameplay/PowerSystem.h`. Calls facility save capture/apply and passes crow services | hook |
| `Core/FrameCapture.*` | `CaptureVision` (NightSight, Infrared, Ultraviolet, Echo) plus `CapturePreset::echoAgeSeconds` and `CapturePreset::camouflage` | data |
| `Scene/ControlGuide.cpp` | Label table entries `camouflage`, `night_sight`, `infrared`, `ultraviolet`, `echolocation`, and `upgrades`. `ControlGuide.h` has none of those strings and stays **E** | data |
| `Character/SkillCatalog.*` | Fixed profile slot `"wolf"` (`kProfileNames` index 2). A missing `"wolf"` profile is a load error. Player and hunter slots stay | data |

### Couplings that keep the decided tag

Not retagged. Not open questions.

| File | Tag | What was found | Later seam |
|---|---|---|---|
| `Gameplay/QuestRuntime.cpp` | **GG** | Only **E**/**GG** file that directly includes a **CR** header (`Gameplay/PowerComponents.h`). Objective target `"power_off"` scans `PowerBoxComponent`. Quests stay engine | hook |
| `AI/HunterJump.*` | **GG** | `applySpeciesCombat` returns unless the tag is `"Wolf"`, then loads `ai/wolf.attacks.json` and selects `core:wolf`. Hunter jump stays generic | hook |
| `Play/CharacterAudio.*` | **GG** | `attachHunterSounds(..., bool wolf)` loads clips under `audio/wolf/`. No Crisper header | data |
| `Editor/EditorPlay.cpp` | **EA** | includes `Gameplay/PowerComponents.h` and `Gameplay/PowerSystem.h` (also **GG** `Play/HunterCue.h` and `Play/HunterTick.h`) | hook, inside the app glue |
| `Editor/EditorSave.cpp` | **EA** | includes `Gameplay/PowerSystem.h` | hook |
| `Editor/EditorSceneFile.cpp` | **EA** | includes `Gameplay/PowerComponents.h` | hook |
| `Editor/EditorSpawn.cpp` | **EA** | includes `Gameplay/PowerComponents.h` | hook |

`EditorApp` members stay **EA**. The leaf editor files below do not include those headers.

ImGui outside `Editor/`, `EditorUi/`, `Ui/`, `Sandbox/`, and `VisualDebugger/` is still only `Media/MovieHud.h`, `Play/DialogueHud.h`, `Play/LootHud.h`, `Play/MotiveHud.h`, and `Play/CombatHud.h`. No new engine HUD header includes `<imgui.h>`.

## Editor/

| Pattern | Tag | Files |
|---|---|---|
| `Editor/Translate*` | EC | `TranslateGizmo.cpp`, `TranslateGizmo.h` |
| `EditorUi/EditorImGui.*` | EA | `EditorImGui.cpp`, `EditorImGui.h` |
| `EditorUi/EditorFileDialog.*` | EA | `EditorFileDialog.cpp`, `EditorFileDialog.h` |
| `Editor/EditorTypeIcon.h` | EC | `EditorTypeIcon.h` |
| `Editor/LocalLightAuthoring.h` | EC | `LocalLightAuthoring.h` |
| `Editor/AudioPreview*` | EC | `AudioPreviewListing.h`, `AudioPreviewPanel.cpp`, `AudioPreviewPanel.h` |
| `EditorUi/Hsm*` | EA | `HsmEditorPanel.cpp`, `HsmEditorPanel.h`, `HsmEditorPanel_More.inl`, `HsmStatechart.cpp`, `HsmStatechart.h` |
| `EditorUi/Dialogue*` | EA | `DialogueChart.cpp`, `DialogueChart.h`, `DialogueEditorPanel.cpp`, `DialogueEditorPanel.h` |
| `EditorUi/AnimEditorPanel*` | EA | `AnimEditorPanel.cpp`, `AnimEditorPanel.h`, `AnimEditorPanel_More.inl` |
| `EditorUi/ParticleEditorPanel.*` | EA | `ParticleEditorPanel.cpp`, `ParticleEditorPanel.h` |
| `Editor/*` | EA | `EditorApp.cpp`, `EditorApp.h`, `EditorAppInit.cpp`, `EditorAssetBrowser.cpp`, `EditorInternals.cpp`, `EditorInternals.h`, `EditorModel.cpp`, `EditorNet.cpp`, `EditorObject.h`, `EditorPhysics.cpp`, `EditorPlay.cpp`, `EditorRender.cpp`, `EditorRender3D.cpp`, `EditorSave.cpp`, `EditorScene.cpp`, `EditorSceneFile.cpp`, `EditorSpawn.cpp`, `EditorTerrain.cpp`, `EditorTrails.cpp`, `EditorUi.cpp`, `main.cpp` |

`EditorCore/*` is **EC** (no ImGui). `EditorUi/*` is **EA** (ImGui panels). `EditorUi/EditorImGui.cpp`, `EditorAssetBrowser.cpp`, `AnimEditorPanel.cpp`, `HsmEditorPanel.h`, `HsmEditorPanel.cpp`, `HsmStatechart.h`, `DialogueChart.h`, `DialogueEditorPanel.h`, `DialogueEditorPanel.cpp`, `AudioPreviewPanel.cpp`, and `ParticleEditorPanel.cpp` include `imgui.h`. `EditorUi/EditorUi.cpp` does not.

## Ui/

| Pattern | Tag | Files |
|---|---|---|
| `Ui/*` | E | All 29 `Ui/` sources. Host helpers for Sandbox, Editor, and VisualDebugger, including the in-game profiler. Not an editor-core library |

## Game/ and content/game/

| Pattern | Tag | Files |
|---|---|---|
| `Game/*` | CR | All 20 sources: camouflage (`CamouflageCopyRect`, `CamouflageFeature`, `CamouflagePipeline`), echo (`EchoChirpFile`, `EchoFeature`, `EchoPipeline`), `GameShaders`, vision modes (`VisionModes`, `VisionModesFeature`, `VisionModesPipeline`) |
| `content/game/**` | CR | `shaders/Camouflage.hlsl`, `Echo.hlsl`, `Thermal.hlsli`, `Ultraviolet.hlsli`, `VisionModes.hlsl`, `shaders.manifest` |

## Play/

| Pattern | Tag | Files |
|---|---|---|
| `Play/Crow*` | CR | `Crow.cpp`, `Crow.h`, `CrowMesh.cpp` |
| `Play/Facility.*` | CR | `Facility.cpp`, `Facility.h` |
| `Play/Hunter*` | GG | `HunterCue.cpp`, `HunterCue.h`, `HunterTick.h` |
| `Play/PlaySession.*` | E+CR | `PlaySession.cpp`, `PlaySession.h` |
| `Play/Interaction.*` | E+CR | `Interaction.cpp`, `Interaction.h` |
| `Play/Spawner.h` | E+CR | `Spawner.h` only |
| `Play/SpawnHost.*` | E+CR | `SpawnHost.cpp`, `SpawnHost.h` |
| `Play/SpawnListed.cpp` | E+CR | `SpawnListed.cpp` |
| `Play/CharacterAttach.*` | E+CR | `CharacterAttach.cpp`, `CharacterAttach.h` |
| `Play/EnvironmentTick.*` | E | `EnvironmentTick.cpp`, `EnvironmentTick.h` |
| `Play/PhysicsGround.*` | E | `PhysicsGround.cpp`, `PhysicsGround.h` |
| `Play/ShadowCasters.*` | E | `ShadowCasters.cpp`, `ShadowCasters.h` |
| `Play/SimTicks.*` | E | `SimTicks.cpp`, `SimTicks.h` |
| `Play/TerrainStream.*` | E | `TerrainStream.cpp`, `TerrainStream.h` |
| `Play/*` | GG | The other 55 sources: dialogue, carry, guard voice, combat and loot HUDs, motive HUD, aim, player body/combat/flashlight/lean/look/motor, shoulder camera, impact FX, throwables, weapon fire and targets, quest banner, attached lights, contact grind, play feedback, `Spawner.cpp`, and `CharacterAudio` (wolf clip list noted above) |

## AI/

| Pattern | Tag | Files |
|---|---|---|
| `AI/WolfApproach.*` | CR | `WolfApproach.cpp`, `WolfApproach.h` |
| `AI/Brain.*` | GG | `Brain.cpp`, `Brain.h` |
| `AI/HunterJump.*` | GG | `HunterJump.cpp`, `HunterJump.h`. Wolf branch is the couplings row above. Tag stays GG |
| `AI/AiSystem.*` | E+CR | `AiSystem.cpp`, `AiSystem.h` |
| `AI/AiComponents.h` | E+CR | `AiComponents.h` |
| `AI/Hsm*` | E | `Hsm.h`, `HsmTypes.h`, `HsmState.*`, `HsmMachine.*`, `HsmGraph.*`, `HsmGraphComponent.*`, `HsmGraphJson.*`, `HsmStatechartLayout.*` |
| `AI/PowerCheck.h` | CR | No file. See `Gameplay/PowerCheck.h` |
| `AI/*` | E | `AttackPattern`, `Awareness`, `DebugColorMesh.h`, `Exposure`, `Motive`, `MotiveSample`, `Pathfinder`, `Sight`, `Walkability` (including debug and mesh), `WaterPeek` |

## Gameplay/

| Pattern | Tag | Files |
|---|---|---|
| `Gameplay/Power*` | CR | `PowerCheck.h`, `PowerComponents.h`, `PowerSystem.cpp`, `PowerSystem.h` |
| `Gameplay/Quest*` | GG | `Quest.cpp`, `Quest.h`, `QuestRuntime.cpp`, `QuestRuntime.h`, `QuestZone.h` |
| `Gameplay/Inventory*` | GG | `Inventory.cpp`, `Inventory.h` |
| `Gameplay/Item*` | GG | `Item.cpp`, `Item.h` |
| `Gameplay/*` | GG | `Coin.h`, `Platform.h`, `HealthPack.*`, `LootMark.h`, `ThrowableBelt.*`, `ThrowableCatalog.*`, `Upgrades.*` |

`Coin` and `Platform` stay in this gameplay set. They are not Crisper.

## Combat/ and Weapons/

| Pattern | Tag | Files |
|---|---|---|
| `Combat/*` | GG | All 38 sources. No per-file Crisper split |
| `Weapons/*` | GG | All 13 sources (`AimCone`, `HittableComponent`, melee, projectile, throwable flight, `Weapon`, `WeaponLoadout`). No per-file Crisper split |

## Character/

| Pattern | Tag | Files |
|---|---|---|
| `Character/SkillCatalog.*` | E+CR | `SkillCatalog.cpp`, `SkillCatalog.h`. Wolf profile slot only |
| `Character/*` | E | The other 34 sources. Body, health, hit reaction, views, and `PlayerMotor`. `player.controller` drives `PlayerMotor` from Play and `ContentBuiltin` |

## Scene/

| Pattern | Tag | Files |
|---|---|---|
| `Scene/Building*` | E+CR | `Building.cpp`, `Building.h` |
| `Scene/SceneSpawn.*` | E+CR | `SceneSpawn.cpp`, `SceneSpawn.h` |
| `Scene/SceneFile.*` | E | `SceneFile.cpp`, `SceneFile.h` |
| `Scene/SceneTypes.h` | E | `SceneTypes.h` |
| `Scene/ControlGuide.cpp` | E+CR | `ControlGuide.cpp` only |
| `Scene/*` | E | `ControlGuide.h`, `EntityCombat`, `EntityInput`, `EntityMaster`, `EntityMovement`, `SceneCatalog`, `SceneId`, `SceneWorld.h`, `WalkObstacles` |

## Save/

| Pattern | Tag | Files |
|---|---|---|
| `Save/PersistFacility.*` | CR | `PersistFacility.cpp` (no header) |
| `Save/PersistPlay.cpp` | E+CR | `PersistPlay.cpp` |
| `Save/PersistAi.cpp` | E+CR | `PersistAi.cpp` |
| `Save/ProgressComponents.h` | E+CR | `ProgressComponents.h` |
| `Save/*` | E | The other 25 sources: ids, paths, migrations, binding, clocks, and persist for anim, combat, core, dialogue, and physics |

## ContentDb/

| Pattern | Tag | Files |
|---|---|---|
| `ContentDb/ContentBuiltin.cpp` | E+CR | `ContentBuiltin.cpp` |
| `ContentDb/ContentDb.h` | E+CR | `ContentDb.h` |
| `ContentDb/*` | E | `ArchetypeParams.h`, `ArchetypeSpawn.h`, `ContentDb.cpp`, `ContentId.*`, `SceneObjectSpawn.*` |

## Media/

| Pattern | Tag | Files |
|---|---|---|
| `Media/*` | E | All 35 sources. `MovieHud.h` is the exe-only movie HUD |

## Particles/ and Terrain/

| Pattern | Tag | Files |
|---|---|---|
| `Particles/LeafRenderer.*` | E | `LeafRenderer.cpp`, `LeafRenderer.h`. Tree crowns, not the bird |
| `Particles/*` | E | The other particle sources |
| `Terrain/LeafField.*` | E | `LeafField.cpp`, `LeafField.h` |
| `Terrain/LeafRustle.*` | E | `LeafRustle.cpp`, `LeafRustle.h` |
| `Terrain/*` | E | The other 55 terrain sources, including grass, foliage, height, and wind |

## Sandbox/ and VisualDebugger/

| Pattern | Tag | Files |
|---|---|---|
| `Sandbox/SandboxApp.*` | E+CR | `SandboxApp.cpp`, `SandboxApp.h` |
| `Sandbox/SandboxBoot.cpp` | E+CR | `SandboxBoot.cpp` |
| `Sandbox/SandboxFrame.*` | E+CR | `SandboxFrame.cpp`, `SandboxFrame.h` |
| `Sandbox/SandboxHud.cpp` | E+CR | `SandboxHud.cpp` |
| `Sandbox/SandboxSave.cpp` | E+CR | `SandboxSave.cpp` |
| `Sandbox/*` | E | `main.cpp`, `PathChase.*`, `SandboxDemo.*`, `SandboxHud.h`, `SandboxInternal.h` |
| `VisualDebugger/*` | E | `DebuggerApp.cpp`, `DebuggerApp.h`, `main.cpp` |

## Other engine folders

One **E** row each, except `Core/FrameCapture.*`, which is **E+CR** and is listed before `Core/*`. Every source file in these folders matched one of these rows.

| Pattern | Tag |
|---|---|
| `Math/*` | E |
| `Collision/*` | E |
| `ECS/*` | E |
| `Core/FrameCapture.*` | E+CR |
| `Core/*` | E |
| `Assets/*` | E |
| `Render/*` | E |
| `Network/*` | E |
| `Animation/*` | E |
| `Audio/*` | E |
| `Debug/*` | E |
| `Input/*` | E |
| `Physics/*` | E |
| `Sky/*` | E |
| `Sprite/*` | E |
| `Water/*` | E |
| `Sandbox2D/*` | E |

## Open questions

None. The file pass did not add a `?` or `CR?` file. Items already decided in the P0/P1 brief stay decided.
