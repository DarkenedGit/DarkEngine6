#include "EditorApp.h"
#include "Scene/SceneText.h"
#include "EditorCore/TranslateCommand.h"
#include "AI/Motive.h"

#include "Combat/StatusDef.h"
#include "ContentDb/ContentDb.h"
#include "Editor/EditorInternals.h"
#include "Gameplay/Item.h"
#include "Play/CharacterAudio.h"
#include "Editor/EditorObject.h"
#include "Scene/Building.h"
#include "Media/MovieCue.h"
#include "Scene/SceneFile.h"
#include "Water/WaterStream.h"
#include "Scene/SceneSpawn.h"
#include "Gameplay/PowerComponents.h"
#include "EditorUi/EditorFileDialog.h"
#include "ECS/Components.h"
#include "Network/Replication.h"
#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Save/PersistentId.h"
#include "Save/SaveSystem.h"
#include "Core/PathText.h"
#include "Core/UiPalette.h"
#include "Ui/Icons.h"
#include "Ui/ImGuiTheme.h"
#include "Input/InputCodes.h"
#include "Collision/StaticCollision.h"
#include "Math/AABox3f.h"
#include "Math/AABox2f.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Math/Quaternion.h"
#include "Math/Sphere3f.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"
#include "Math/Ray3f.h"
#include "Render/LineMesh.h"
#include "Render/MeshGen.h"
#include "Render/TaaJitter.h"
#include "Render/ModelDraw.h"
#include "Assets/Model.h"
#include "Animation/AnimGraphTick.h"
#include "Animation/AnimGraphComponent.h"
#include "Sky/CloudVolume.h"

#include <imgui.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace Dark;
using namespace Dark::EditorDetail;
using namespace Math;

bool EditorApp::saveSceneWithDialog()
{
    if (m_playMode)
    {
        static bool logged = false;
        if (!logged)
        {
            DE_LOG_INFO("Editor: scene save blocked during play");
            logged = true;
        }
        return false;
    }
    const std::filesystem::path suggested = m_scenePath.empty() ? defaultScenePath("untitled.json") : m_scenePath;
    std::filesystem::path       chosen;
    if (!pickEditorFile(window().nativeHandle(), true, L"Save Scene", L"Scene (*.json)\0*.json\0All files (*.*)\0*.*\0", L"json", suggested, chosen))
        return false;
    m_scenePath = chosen;
    m_sceneName = pathUtf8(chosen.stem());
    m_save.setWorldIdentity(m_scenePath, "", "");
    return saveScene();
}

bool EditorApp::loadSceneWithDialog(const std::filesystem::path& suggested)
{
    if (netSceneLocked())
        return false;
    const std::filesystem::path start = suggested.empty() ? m_scenePath : suggested;
    std::filesystem::path       chosen;
    if (!pickEditorFile(window().nativeHandle(), false, L"Load Scene", L"Scene (*.json)\0*.json\0All files (*.*)\0*.*\0", L"json", start, chosen))
        return false;
    // Keep the previous path until the load is applied. A save in the gap must not
    // write the old world into this file, and a failed load must not retarget saves.
    m_pendingScenePath = chosen;
    return loadScene();
}

void EditorApp::buildSceneData(SceneFileData& data)
{
    data.version         = kSceneVersion;
    data.name            = m_sceneName;
    data.mode            = SceneMode::Scene3D;
    data.environment     = m_sceneWorld.ibl.virtualPath;
    data.iblIntensity    = m_sceneWorld.ibl.intensity;
    data.iblRotationRadY = m_sceneWorld.ibl.rotationRadY;

    std::vector<Entity> saved;
    world().each<EditorObjectComponent>([&](Entity e, EditorObjectComponent& so) {
        if (so.generated)
            return;
        const auto* xf = world().get<TransformComponent>(e);
        if (!xf)
            return;
        SceneObjectData d = so.source;
        d.position = xf->position;
        d.rotation = xf->rotation;
        d.scale    = xf->scale;
        if (sceneIsPlaceholder(d))
        {
            sceneWritePlaceholderTransform(d);
            data.objects.push_back(std::move(d));
            saved.push_back(e);
            return;
        }
        sceneSetInt(d, "emissiveMesh", -1);
        copyColor(d.color, so.color);
        std::string circuit = sceneCircuit(so.source);
        if (const CircuitMemberComponent* member = world().get<CircuitMemberComponent>(e))
            circuit = member->circuit;
        if (ParticleEmitterComponent* pe = world().get<ParticleEmitterComponent>(e))
        {
            if (pe->runtime)
                sceneWriteParticleDiff(d, pe->runtime->desc());
            else
                sceneWriteParticleDiff(d, pe->desc);
        }
        // Searchlight, sweep, and circuit stay on the copied bag. They are not light-component fields.
        if (const auto* light = world().get<LocalLightComponent>(e))
        {
            SceneLightFields fields;
            fields.kind         = light->type == LocalLightType::Spot ? "spot" : "point";
            fields.intensity    = light->intensity;
            fields.range        = light->range;
            fields.innerDeg     = light->innerConeDeg;
            fields.outerDeg     = light->outerConeDeg;
            fields.sourceRadius = light->sourceRadius;
            fields.enabled      = light->enabled;
            fields.castShadow   = light->castShadow;
            sceneWriteLightDiff(d, fields);
            d.color[0] = light->color.x;
            d.color[1] = light->color.y;
            d.color[2] = light->color.z;
        }
        else if (const auto* dir = world().get<DirectionalLightComponent>(e))
        {
            SceneLightFields fields;
            fields.kind      = "directional";
            fields.intensity = dir->intensity;
            fields.enabled   = dir->enabled;
            sceneWriteLightDiff(d, fields);
            d.color[0] = dir->color.x;
            d.color[1] = dir->color.y;
            d.color[2] = dir->color.z;
        }
        else if (const auto* amb = world().get<AmbientLightComponent>(e))
        {
            SceneLightFields fields;
            fields.kind      = "ambient";
            fields.intensity = amb->intensity;
            fields.enabled   = amb->enabled;
            sceneWriteLightDiff(d, fields);
            d.color[0] = amb->color.x;
            d.color[1] = amb->color.y;
            d.color[2] = amb->color.z;
        }
        if (const auto* mc = world().get<MeshComponent>(e))
            sceneWriteEmissiveDiff(d, mc->emissive);
        if (const CloudVolumeComponent* cloud = world().get<CloudVolumeComponent>(e))
            sceneWriteCloudDiff(d, cloud->desc);
        if (const StreamComponent* stream = world().get<StreamComponent>(e))
        {
            sceneWriteStreamDiff(d, stream->width, stream->flowSpeed, stream->points);
            if (!stream->points.empty())
            {
                d.position.x = stream->points.front().x;
                d.position.z = stream->points.front().y;
            }
        }
        if (const SpawnerComponent* spawner = world().get<SpawnerComponent>(e))
            sceneWriteSpawnerDiff(d, spawner->desc);
        if (const MovieCueComponent* cue = world().get<MovieCueComponent>(e))
            sceneWriteMovieDiff(d, cue->path, cue->radius, cue->loop);
        sceneSetString(d, "pickup", so.pickup);
        sceneSetInt(d, "pickupCount", so.pickup.empty() ? 1 : (so.pickupCount > 0 ? so.pickupCount : 1));
        sceneSetString(d, "dialogue", so.dialogue);
        sceneSetString(d, "circuit", circuit);
        if (sceneHasBehavior(so.source, "model"))
        {
            std::string modelPath;
            if (const ModelComponent* modelComp = world().get<ModelComponent>(e))
            {
                if (const auto model = assets().getAs<Model>(modelComp->modelAssetID))
                {
                    const std::string virt = assets().virtualPathFromAbsolute(model->sourcePath());
                    modelPath = virt.empty() ? pathUtf8(model->sourcePath()) : virt;
                }
            }
            if (!modelPath.empty())
                sceneWriteModelDiff(d, std::move(modelPath));
        }
        data.objects.push_back(d);
        saved.push_back(e);
    });
    fillTerrainSceneDesc(data);
    captureSceneAtmosphere(m_sceneWorld.env, data);
    if (m_authoredWater.present)
    {
        data.water = m_authoredWater;
        const WaterParams& wp = m_sceneWorld.water.params();
        data.water.amplitudeScale = wp.amplitudeScale;
        data.water.speedScale     = wp.speedScale;
        data.water.flowSpeed      = wp.flowSpeed;
        data.water.foam           = wp.foam;
        data.water.foamWidthScale = wp.foamWidthScale;
        data.water.detail         = wp.detailAmount;
        data.water.flowDir[0]     = wp.flowDir.x;
        data.water.flowDir[1]     = wp.flowDir.y;
        data.water.flowStrength   = wp.flowStrength;
        data.water.steepness      = wp.steepness;
        data.water.waveCount      = kWaterWaveCount;
        for (int i = 0; i < kWaterWaveCount; ++i)
        {
            data.water.waves[i].angleFromFlow = wp.waves[i].angleFromFlow;
            data.water.waves[i].frequency     = wp.waves[i].frequency;
            data.water.waves[i].amplitude     = wp.waves[i].amplitude;
            data.water.waves[i].speed         = wp.waves[i].speed;
        }
    }
    if (m_authoredExposure.present)
        data.exposure = m_authoredExposure;
    if (m_sceneWorld.stealth.present)
        data.stealth = m_sceneWorld.stealth;
    for (size_t i = 0; i < data.objects.size(); ++i)
    {
        const auto* light = world().get<LocalLightComponent>(saved[i]);
        if (!light || !light->emissiveMesh.valid())
            continue;
        for (size_t j = 0; j < saved.size(); ++j)
        {
            if (saved[j].id() == light->emissiveMesh.id())
            {
                sceneSetInt(data.objects[i], "emissiveMesh", static_cast<int>(j));
                break;
            }
        }
    }

    data.quest     = m_play.sceneQuest();
    data.buildings = m_sceneBuildings;
}

bool EditorApp::saveScene()
{
    SceneFileData data{};
    buildSceneData(data);
    if (data.hasTerrain)
    {
        if (!saveTerrainSidecars(m_scenePath))
        {
            DE_LOG_ERROR("Editor: terrain sidecar save failed");
            return false;
        }
        m_terrainHeightFile = data.terrain.heightFile;
        m_terrainSplatFile  = data.terrain.splatFile;
        if (data.terrain.hasGrid)
        {
            m_terrainCoarseFile = data.terrain.grid.coarseFile;
            m_terrainTileDir    = data.terrain.grid.tileDir;
            m_terrainSeed       = data.terrain.grid.seed;
            m_sceneWorld.terrainSeaLevel   = data.terrain.grid.seaLevel;
        }
    }
    std::string err;
    if (!saveSceneToJson(m_scenePath, data, &err))
    {
        DE_LOG_ERROR("Editor: save failed — {}", err);
        return false;
    }
    DE_LOG_INFO("Editor: saved {} objects → {}", data.objects.size(), pathUtf8(m_scenePath));
    audio().play2D(m_sfxSave, 0.45f);
    markSceneClean();
    return true;
}

bool EditorApp::loadScene()
{
    if (netSceneLocked())
        return false;
    const std::filesystem::path path = m_pendingScenePath.empty() ? m_scenePath : m_pendingScenePath;

    // A newer click bumps the generation so a stale result is ignored.
    if (config().asyncSceneLoad && acceptJobPath(assets(), path))
    {
        const uint64_t generation = ++m_sceneGeneration;
        SceneLoadRequest request;
        request.path       = path;
        request.generation = generation;
        if (enqueueSceneLoad(jobs(), assets(), request))
        {
            m_sceneLoadPending    = true;
            m_sceneLoadGeneration = generation;
            m_sceneLoadDocument   = m_documentGeneration;
            return true;
        }
    }

    m_sceneLoadPending = false;
    SceneFileData data{};
    std::string err;
    if (!loadSceneFromJson(path, data, &err))
    {
        m_pendingScenePath.clear();
        DE_LOG_ERROR("Editor: load failed — {}", err);
        return false;
    }
    return applyLoadedScene(data);
}

void EditorApp::invalidatePendingSceneLoad()
{
    ++m_documentGeneration;
    m_sceneLoadPending = false;
    m_pendingScenePath.clear();
    if (m_sceneLoadGeneration != 0)
        cancelSceneLoad(m_sceneLoadGeneration);
    m_sceneLoadGeneration = 0;
    m_sceneLoadDocument   = 0;
}

void EditorApp::pollSceneOpen()
{
    if (!m_sceneLoadPending)
        return;
    if (!sceneLoadMayApply(m_sceneLoadDocument, m_documentGeneration))
    {
        m_sceneLoadPending = false;
        m_pendingScenePath.clear();
        return;
    }

    SceneLoadResult result;
    const bool terminal = pollSceneLoad(jobs(), m_sceneLoadGeneration, result);
    if (!terminal)
    {
        if (result.status == JobStatus::NotReady)
            return;
        m_sceneLoadPending = false;
        m_pendingScenePath.clear();
        DE_LOG_ERROR("Editor: scene load did not finish — {}", result.error);
        return;
    }

    m_sceneLoadPending = false;
    if (result.status != JobStatus::Ok)
    {
        m_pendingScenePath.clear();
        DE_LOG_ERROR("Editor: load failed — {}", result.error);
        return;
    }
    if (!sceneLoadMayApply(m_sceneLoadDocument, m_documentGeneration))
    {
        m_pendingScenePath.clear();
        return;
    }
    applyLoadedScene(result.scene);
}

bool EditorApp::applyLoadedScene(SceneFileData& data)
{
    const bool ok = applyLoadedSceneInner(data);
    if (ok)
        markSceneClean();
    return ok;
}

bool EditorApp::applyLoadedSceneInner(SceneFileData& data)
{
    if (data.mode == SceneMode::Scene2D)
    {
        const std::filesystem::path refused = m_pendingScenePath.empty() ? m_scenePath : m_pendingScenePath;
        DE_LOG_WARN("Editor: refusing 2D scene '{}'", pathUtf8(refused));
        m_pendingScenePath.clear();
        return false;
    }
    if (!m_pendingScenePath.empty())
    {
        m_scenePath = std::move(m_pendingScenePath);
        m_pendingScenePath.clear();
        m_save.setWorldIdentity(m_scenePath, "", "");
    }
    clearScene();
    m_play.sceneQuest()      = data.quest;
    m_sceneBuildings  = data.buildings;
    m_play.buildingLabels().clear();
    const size_t authoredCount = data.objects.size();
    expandSceneBuildings(data, m_play.buildingContainers(), m_play.buildingHides(), &m_play.buildingDoors(), &m_play.buildingCameras());
    removeEditorTerrain();
    releaseUnreferencedAssets();
    m_authoredWater = {};
    m_authoredExposure = {};
    m_sceneWorld.stealth = {};
    m_authoredGrass = {};
    m_sceneWorld.wind          = Terrain::defaultWindSettings();
    applyAuthoredGrass();
    applySceneAtmosphere(m_sceneWorld.env, data);
    if (data.water.present)
        m_authoredWater = data.water;
    if (data.exposure.present)
        m_authoredExposure = data.exposure;
    if (data.stealth.present)
        m_sceneWorld.stealth = data.stealth;
    applyAuthoredStealth();
    m_sceneWorld.ibl.virtualPath  = data.environment;
    m_sceneWorld.ibl.intensity    = data.iblIntensity;
    m_sceneWorld.ibl.rotationRadY = data.iblRotationRadY;
    applySceneMode();
    m_sceneName = sceneNameFor(data.name, m_scenePath);
    if (m_sceneName.empty())
        m_sceneName = "level";

    std::vector<Entity> spawned;
    spawned.reserve(data.objects.size());
    m_suspendLiveStamp = true;
    for (size_t i = 0; i < data.objects.size(); ++i)
    {
        const SceneObjectData& d = data.objects[i];
        const bool generated = i >= authoredCount;
        ParticleEmitterDesc pdesc = makeDefaultParticleDesc();
        if (sceneCarriesComponent(d, "ParticleEmitter"))
            descFromSceneData(d, pdesc);
        Entity e{};
        if (sceneIsPlaceholder(d))
            e = spawnPlaceholder(d);
        else
            e = spawnObject(d.archetype, d.position, d.scale, d.rotation, d.color,
                    sceneCarriesComponent(d, "ParticleEmitter") ? &pdesc : nullptr, &d, !generated, true);
        if (generated && e.valid())
        {
            if (EditorObjectComponent* so = world().get<EditorObjectComponent>(e))
                so->generated = true;
        }
        spawned.push_back(e);
    }
    m_suspendLiveStamp = false;
    for (size_t i = 0; i < authoredCount && i < spawned.size(); ++i)
    {
        if (!spawned[i].valid())
            continue;
        const SceneObjectData& spawnedObject = data.objects[i];
        if (editorPointOrSpot(spawnedObject) || editorGlobalLight(spawnedObject) || sceneHasComponent(spawnedObject, "CloudVolume"))
            continue;
        stampSceneAuthoredId(world(), spawned[i], m_scenePath, static_cast<int>(i), spawnedObject.archetype.c_str());
    }
    {
        SceneSpawnHost host{};
        host.world       = &world();
        host.physics     = m_sceneWorld.physics.valid() ? &m_sceneWorld.physics : nullptr;
        host.pins        = &pins();
        host.assets      = &assets();
        host.renderer    = &renderer();
        host.stampPrefix = "editor/scene";
        instantiateSceneObjects(data.objects.data(), static_cast<int>(data.objects.size()), host);
    }
    {
        BuildingFixtureSpawn fixtures;
        fixtures.world    = &world();
        fixtures.renderer = &renderer();
        fixtures.assets   = &assets();
        fixtures.pins     = &pins();
        fixtures.ai       = &m_ai;
        fixtures.labels   = &m_play.buildingLabels();
        fixtures.stampPrefix = "editor/scene";
        spawnBuildingFixtures(fixtures, m_play.buildingContainers(), m_play.buildingHides(), m_play.buildingDoors(), m_play.buildingCameras());
    }
    for (size_t i = 0; i < data.objects.size() && i < spawned.size(); ++i)
    {
        const int idx = sceneEmissiveMeshIndex(data.objects[i]);
        if (idx < 0 || idx >= static_cast<int>(spawned.size()) || !spawned[i].valid())
            continue;
        if (auto* light = world().get<LocalLightComponent>(spawned[i]))
            light->emissiveMesh = spawned[static_cast<size_t>(idx)];
    }
    if (m_sceneMode == SceneMode::Scene3D)
    {
        ensureGlobalLights();
        applySkyToLights();
    }
    if (data.hasTerrain)
    {
        if (!loadTerrainFromScene(data, m_scenePath))
            DE_LOG_ERROR("Editor: terrain load failed — using ground plane");
    }
    else
        resetFoliageAuthoring();
    if (m_authoredWater.present)
    {
        float level = m_authoredWater.level;
        if (!m_authoredWater.hasLevel && m_haveTerrain && m_sceneWorld.terrain.valid())
        {
            const AABox3f terrainBox = m_sceneWorld.terrain.bounds();
            level = Lerp(terrainBox.Min.y, terrainBox.Max.y, m_authoredWater.levelFraction);
        }
        m_sceneWorld.water.params() = sceneWaterParams(m_authoredWater, level);
        createEditorWaterSheet();
    }
    // Same actor load as Sandbox, without baking terrain height into the saved transform.
    for (size_t i = 0; i < data.objects.size() && i < spawned.size(); ++i)
    {
        if (spawned[i].valid())
            applySceneActor(world(), spawned[i], data.objects[i], nullptr, nullptr);
    }
    m_selected = {};
    DE_LOG_INFO("Editor: loaded {} objects", editorObjectCount());
    if (renderer().debugState().showWalkability)
        bakePlayWalkability();
    return true;
}

float EditorApp::sceneGroundY(void* user, float x, float z)
{
    const EditorApp* app = static_cast<const EditorApp*>(user);
    if (!app || !app->m_haveTerrain || !app->m_sceneWorld.terrain.valid())
        return 0.0f;
    return app->m_sceneWorld.terrain.heightAtWorld(x, z);
}

bool EditorApp::undoEdit()
{
    if (m_playMode || netClientLocked())
        return false;
    m_propGesture.commit();
    if (!m_undo.undo())
        return false;
    syncEditedEntity(m_undo.redoTop());
    return true;
}

bool EditorApp::redoEdit()
{
    if (m_playMode || netClientLocked())
        return false;
    m_propGesture.commit();
    if (!m_undo.redo())
        return false;
    syncEditedEntity(m_undo.undoTop());
    return true;
}

// Brings state derived from a transform back in line with the entity after undo or redo wrote it.
void EditorApp::syncEditedEntity(EditorCommand* applied)
{
    if (!applied)
        return;
    const Entity entity = applied->entity();
    if (!entity.valid() || !world().alive(entity))
        return;
    syncGlowPairPosition(world(), entity);
    const TransformComponent* xf = world().get<TransformComponent>(entity);
    if (!xf)
        return;
    if (ParticleEmitterComponent* pe = world().get<ParticleEmitterComponent>(entity); pe && pe->runtime)
        pe->runtime->setTransform(xf->position, xf->rotation);
}

void EditorApp::handleEditorCommands(float dt)
{
    if (!m_playMode)
    {
        m_contentPoll += dt;
        if (m_contentPoll >= 1.0f)
        {
            m_contentPoll = 0.0f;
            // Peers agree on the replication table through the content hash sent at connect. A host
            // holds the reload back until its last peer slot is gone, counting a slot that has not
            // echoed its token yet; Joining and Client hold it back until they disconnect.
            const bool inSession = contentReloadHeldBySession(network().role(), network().hostPeerSlotCount());
            if (!inSession)
                m_contentReloadBlockedLogged = false;
            if (inSession && contentFilesChanged())
            {
                if (!m_contentReloadBlockedLogged)
                {
                    m_contentReloadBlockedLogged = true;
                    DE_LOG_WARN("Editor: content changed on disk during a network session ({}); reload deferred until no peer holds the session",
                                netRoleName(network().role()));
                }
            }
            else if (!inSession && pollContentChanges())
            {
                reloadItemCatalog();
                Combat::reloadStatusCatalog();
                AI::reloadMotiveTables();
                reloadCueStimuli();
                remountAssetRoots();
                // Spawn sends the index stored on the entity. The rebuilt table can renumber it,
                // so each registered editor object takes its index from the new table.
                std::vector<Entity> unreplicated;
                world().each<NetworkedComponent>([&](Entity e, NetworkedComponent& nc) {
                    const EditorObjectComponent* so = world().get<EditorObjectComponent>(e);
                    if (!so)
                        return;
                    const uint16_t index = replicationIndex(sceneArchetypeId(so->source));
                    // Index 0 on an entity that had one: its archetype is no longer replicated.
                    // A legacy prefab registered with index 0 keeps 0 and stays registered.
                    if (index == 0 && nc.archetypeIndex != 0)
                        unreplicated.push_back(e);
                    else
                        nc.archetypeIndex = index;
                });
                for (Entity e : unreplicated)
                    network().unregisterEntityKeepAlive(world(), e);
                network().setContentHash(contentSetHash());
                DE_LOG_INFO("Editor: content reloaded");
            }
        }
    }
    if (m_queuePlaceAtCursor)
    {
        m_queuePlaceAtCursor = false;
        if (!netClientLocked())
        {
            placeAtCursor();
        }
    }
    if (m_queueGlowProp)
    {
        m_queueGlowProp = false;
        if (!netClientLocked())
            placeGlowProp();
    }
    if (m_queueAssetPlace)
    {
        m_queueAssetPlace = false;
        if (!netClientLocked() && !m_playMode)
            flushQueuedAssetPlace();
    }

    const bool uiKey = m_imgui.wantCaptureKeyboard() || m_rml.capturesInput() || m_rml.ateCancel();
    const bool uiMouse = m_imgui.wantCaptureMouse() || m_rml.capturesInput();
    const bool typing = m_imgui.isReady() && m_imgui.wantTextInput();
    if (m_playMode && input().actionPressed("upgrades") && !typing && (!uiKey || m_showUpgrades))
        m_showUpgrades = !m_showUpgrades;
    if (m_playMode && !m_movie.blocksWorld() && !typing && input().actionPressed("talk"))
    {
        if (m_dialogue.active())
            m_dialogue.requestSkip();
        else if (!uiKey)
            m_dialogue.tryBegin();
    }
    if (m_playMode && m_dialogue.choiceOpen() && !typing)
    {
        if (input().keyPressed(Key::Up))
            m_dialogue.moveChoice(-1);
        if (input().keyPressed(Key::Down))
            m_dialogue.moveChoice(1);
        if (input().keyPressed(Key::Enter))
            m_dialogue.commitChoice();
    }

    if (m_playMode && m_movie.blocksWorld() && input().actionPressed("quit") && !m_rml.ateCancel())
    {
        m_movie.stop();
        return;
    }

    if (!uiKey && input().actionPressed("quit"))
    {
        if (m_playMode)
        {
            setPlayMode(false);
            return;
        }
        if (m_selected.valid())
        {
            m_selected = {};
            m_dragging = false;
            m_gizmoDragAxis    = TranslateGizmoAxis::None;
            m_gizmoHover       = TranslateGizmoAxis::None;
            m_gizmoHoverEntity = {};
        }
        else
            requestDiscardGuard(DiscardAction::Quit);
        return;
    }

    if (!uiKey)
    {
        if (input().actionPressed("play"))
            togglePlayMode();
        if (m_playMode && input().actionPressed("quick_save"))
        {
            const Save::SaveResult result = m_save.requestSave(Save::SaveKind::Quick, "Quick Save");
            DE_LOG_INFO("Editor: quicksave {}", Save::toString(result));
        }
        else if (m_playMode && input().actionPressed("quick_load"))
        {
            const Save::SaveResult result = m_save.requestLoadNewest(Save::SaveKind::Quick);
            DE_LOG_INFO("Editor: quickload {}", Save::toString(result));
        }
        else if (!m_playMode && input().actionPressed("save_scene"))
            saveSceneWithDialog();
        if (!m_playMode && input().actionPressed("load_scene") && !netSceneLocked())
            requestDiscardGuard(DiscardAction::LoadScene, m_scenePath);
        if (input().actionPressed("toggle_particle_ui"))
            m_showParticlePanel = !m_showParticlePanel;
        if (input().actionPressed("toggle_anim_ui"))
            m_showAnimPanel = !m_showAnimPanel;
        if (input().actionPressed("toggle_hsm_ui"))
            m_showHsmPanel = !m_showHsmPanel;
        if (input().actionPressed("toggle_assets_ui"))
            m_showAssetBrowser = !m_showAssetBrowser;
        if (input().actionPressed("debug_fill"))
        {
            renderer().debugState().cycleFill();
            DE_LOG_INFO("Editor: fill = {}", toString(renderer().debugState().fill));
        }
        if (input().actionPressed("debug_lighting"))
        {
            renderer().debugState().lighting = !renderer().debugState().lighting;
            DE_LOG_INFO("Editor: lighting = {}", renderer().debugState().lighting);
        }
        if (input().actionPressed("debug_shadow_enable"))
        {
            renderer().debugState().shadows = !renderer().debugState().shadows;
            const bool shadowsOn = renderer().debugState().shadows;
            m_shadowFeature.setDebugEnabled(shadowsOn);
            DE_LOG_INFO("Editor: shadows = {}", shadowsOn);
        }
        if (input().actionPressed("debug_gbuffer"))
        {
            m_showGBuffer = !m_showGBuffer;
            DE_LOG_INFO("Editor: G-buffer overlay = {}", m_showGBuffer);
        }
        if (input().actionPressed("toggle_grid"))
            m_showGrid = !m_showGrid;
        if (!m_playMode && input().actionPressed("toggle_solid"))
            m_showSolid = !m_showSolid;
        if (input().actionPressed("toggle_snap"))
            m_gridSnap = (m_gridSnap > 0.0f) ? 0.0f : 1.0f;
        if (input().actionPressed("select_next"))
            selectNext(+1);
        if (input().actionPressed("select_prev"))
            selectNext(-1);
        if (!m_playMode)
        {
            if (!typing && (input().keyDown(Key::LeftControl) || input().keyDown(Key::RightControl)))
            {
                const bool shift = input().keyDown(Key::LeftShift) || input().keyDown(Key::RightShift);
                if (input().keyPressed(Key::Z))
                {
                    if (shift)
                        redoEdit();
                    else
                        undoEdit();
                }
                if (input().keyPressed(Key::Y))
                    redoEdit();
            }
            if (!typing && !netClientLocked())
            {
                const char* modeName = "3d";
                for (const Archetype& archetype : archetypes())
                {
                    if (!archetypeVisibleInMode(archetype, modeName) || archetype.editor.hotkey.size() != 1)
                        continue;
                    const unsigned char ch = static_cast<unsigned char>(archetype.editor.hotkey[0]);
                    Key key = Key::Unknown;
                    if (ch >= '0' && ch <= '9')
                        key = static_cast<Key>(ch);
                    else if (ch >= 'a' && ch <= 'z')
                        key = static_cast<Key>(ch - 'a' + 'A');
                    else if (ch >= 'A' && ch <= 'Z')
                        key = static_cast<Key>(ch);
                    if (key == Key::Unknown || !input().keyPressed(key))
                        continue;
                    m_placeArchetype = archetype.name;
                    break;
                }
            }
            if (input().actionPressed("cycle_type"))
                cyclePlaceType(+1);
            if (input().actionPressed("cycle_color"))
                cycleSelectedColor();
            const bool trailKeys = !typing && handleTrailKeys();
            if (!trailKeys && input().actionPressed("delete") && !netClientLocked())
                deleteSelected();
            if (!trailKeys && input().actionPressed("place") && !netClientLocked())
            {
                if (!m_placeArchetype.empty())
                    placeArchetypeAtCursor();
                else
                    placeAtCursor();
            }
        }
    }

    if (!m_dragging)
    {
        if (uiMouse)
        {
            m_gizmoHoverEntity = {};
            m_gizmoHover       = TranslateGizmoAxis::None;
        }
        else
        {
            const Vector2f mouse(static_cast<float>(input().mouseX()), static_cast<float>(input().mouseY()));
            TranslateGizmoAxis hover = TranslateGizmoAxis::None;
            Entity hoverEnt = pickSelectedGizmo(mouse, hover);
            m_gizmoHoverEntity = hoverEnt;
            m_gizmoHover       = hover;
        }
    }

    if (!m_playMode && m_trailDraw)
        handleTrailPointer(uiMouse);
    const bool trailBlocksPick = !m_playMode && m_trailDraw;

    if (!m_playMode && !uiMouse && !trailBlocksPick && input().mousePressed(MouseButton::Left))
    {
        m_lmbDownX = input().mouseX();
        m_lmbDownY = input().mouseY();
        Entity hit{};
        TranslateGizmoAxis gizmoAxis = TranslateGizmoAxis::None;
        const Vector2f mouse(static_cast<float>(input().mouseX()), static_cast<float>(input().mouseY()));
        hit = pickSelectedGizmo(mouse, gizmoAxis);
        if (!hit.valid())
        {
            const Ray3f ray = m_camera.ScreenPointToRay(
                static_cast<float>(input().mouseX()),
                static_cast<float>(input().mouseY()),
                static_cast<float>(renderer().width()),
                static_cast<float>(renderer().height()));
            hit = pickObject(ray);
        }
        if (hit.valid())
        {
            m_selected = hit;
            m_gizmoDragAxis = TranslateGizmoAxis::None;
            if (gizmoAxis != TranslateGizmoAxis::None && !netClientLocked())
            {
                if (const auto* xf = world().get<TransformComponent>(hit))
                {
                    const Ray3f ray = m_camera.ScreenPointToRay(
                        static_cast<float>(input().mouseX()),
                        static_cast<float>(input().mouseY()),
                        static_cast<float>(renderer().width()),
                        static_cast<float>(renderer().height()));
                    Vector3f grab{};
                    if (translateDragPoint(gizmoAxis, ray, xf->position, m_camera.GetLook(), grab))
                    {
                        m_dragging         = true;
                        m_gizmoDragAxis    = gizmoAxis;
                        m_gizmoHover       = gizmoAxis;
                        m_gizmoHoverEntity = hit;
                        m_gizmoDragStart   = xf->position;
                        m_gizmoGrabPoint   = grab;
                    }
                }
            }
            else
            {
                m_dragging = false;
            }
        }
        else
        {
            m_selected = {};
            m_dragging = false;
            m_gizmoDragAxis    = TranslateGizmoAxis::None;
            m_gizmoHover       = TranslateGizmoAxis::None;
            m_gizmoHoverEntity = {};
        }
    }
    if (input().mouseReleased(MouseButton::Left))
    {
        if (m_dragging && m_gizmoDragAxis != TranslateGizmoAxis::None && m_selected.valid())
        {
            if (const TransformComponent* xf = world().get<TransformComponent>(m_selected))
            {
                const Vector3f written = xf->position;
                if (written.x != m_gizmoDragStart.x || written.y != m_gizmoDragStart.y || written.z != m_gizmoDragStart.z)
                    m_undo.push(std::make_unique<TranslateCommand>(world(), m_selected, m_gizmoDragStart, written));
            }
        }
        m_dragging      = false;
        m_gizmoDragAxis = TranslateGizmoAxis::None;
    }

    if (!uiMouse && !trailBlocksPick && m_dragging && m_selected.valid() && input().mouseDown(MouseButton::Left)
        && !netClientLocked())
    {
        if (m_gizmoDragAxis != TranslateGizmoAxis::None)
        {
            const Ray3f ray = m_camera.ScreenPointToRay(
                static_cast<float>(input().mouseX()),
                static_cast<float>(input().mouseY()),
                static_cast<float>(renderer().width()),
                static_cast<float>(renderer().height()));
            applyGizmoDrag(ray);
        }
        else
        {
            Vector3f hit{};
            if (groundHitFromMouse(hit))
            {
                if (m_gridSnap > 0.0f)
                {
                    hit.x = snap(hit.x, m_gridSnap);
                    hit.z = snap(hit.z, m_gridSnap);
                }
                if (auto* xf = world().get<TransformComponent>(m_selected))
                {
                    xf->position.x = hit.x;
                    xf->position.z = hit.z;
                    EditorObjectComponent* so = findObject(m_selected);
                    if (!keepsPlacedHeight(world(), so, m_selected))
                        xf->position.y = 0.5f * xf->scale.y;
                    syncGlowPairPosition(world(), m_selected);
                }
            }
        }
    }
}

void EditorApp::drawStatusBar()
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float          h  = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x, vp->Pos.y + vp->Size.y - h));
    ImGui::SetNextWindowSize(ImVec2(vp->Size.x, h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, toImVec4(UiPalette::kRaised));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNav
        | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::Begin("##statusbar", nullptr, flags))
    {
        const std::string sceneName = m_scenePath.empty() ? std::string("(unsaved)") : pathUtf8(m_scenePath.filename());
        char info[384];
        std::snprintf(info, sizeof(info), "3D  |  %d objects  |  place: %s  |  %s%s",
                      static_cast<int>(editorObjectCount()), m_placeArchetype.c_str(), netRoleLabel(network().role()), m_playMode ? "  |  PLAY" : "");
        char fps[32];
        std::snprintf(fps, sizeof(fps), "%.0f fps", static_cast<double>(ImGui::GetIO().Framerate));
        ImFont* mono = m_imgui.fonts().mono;
        if (mono)
            ImGui::PushFont(mono);
        const float fpsW = ImGui::CalcTextSize(fps).x + uiPx(12.0f);
        if (mono)
            ImGui::PopFont();

        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(uiPx(8.0f), 0.0f));
        if (ImGui::BeginTable("##statuscols", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoPadOuterX))
        {
            ImGui::TableSetupColumn("scene", ImGuiTableColumnFlags_WidthStretch, 0.34f);
            ImGui::TableSetupColumn("info", ImGuiTableColumnFlags_WidthStretch, 0.66f);
            ImGui::TableSetupColumn("fps", ImGuiTableColumnFlags_WidthFixed, fpsW);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(sceneName.c_str());
            if (const size_t issues = catalogIssues().size(); issues > 0)
            {
                ImGui::SameLine();
                ImGui::TextColored(toImVec4(UiPalette::kDanger), "%zu catalog issue%s", issues, issues == 1 ? "" : "s");
                ImGui::SetItemTooltip("A required catalog did not load. Window > Content lists them.");
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(info);
            ImGui::TableSetColumnIndex(2);
            if (mono)
                ImGui::PushFont(mono);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(fps);
            if (mono)
                ImGui::PopFont();
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(4);
}
