#include "SandboxApp.h"
#include "Core/PathText.h"
#include "SandboxInternal.h"

#include "Audio/MasterVolumePref.h"

#include "Play/AttachedLights.h"
#include "Play/GuardVoice.h"
#include "Play/EnvironmentTick.h"
#include "Play/Carry.h"
#include "Play/CharacterAttach.h"
#include "Play/HunterCue.h"
#include "Play/ThrowableHost.h"
#include "Play/HunterTick.h"
#include "Gameplay/PowerSystem.h"
#include "Media/MovieCue.h"
#include "Scene/SceneId.h"
#include "Scene/SceneSpawn.h"
#include "ContentDb/SceneObjectSpawn.h"
#include "Play/PhysicsGround.h"
#include "Play/PlayBody.h"
#include "Play/ReplicatedProps.h"
#include "third_party/nlohmann/json.hpp"
#include "Play/ShoulderCamera.h"
#include "Render/ShadowFeature.h"
#include "Play/TerrainStream.h"

#include "ECS/Components.h"
#include "Water/WaterStream.h"

#include <memory>
#include "Core/EntityPins.h"
#include "Core/Log.h"
#include "Input/InputCodes.h"
#include "Scene/ControlGuide.h"
#include "Scene/EntityInput.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Math/Quaternion.h"
#include "Math/Sphere3f.h"
#include "Math/Vector3f.h"
#include "ContentDb/ArchetypeNet.h"
#include "Network/NetTypes.h"
#include "Network/Replication.h"
#include "Render/DebugRenderState.h"
#include "Render/Frustum3f.h"
#include "Render/Fog.h"
#include "Render/FrameFeatures.h"
#include "Water/Underwater.h"
#include "Render/ModelDraw.h"
#include "Render/GpuResourceCache.h"
#include "Render/GpuUpload.h"
#include "Save/PersistentId.h"
#include "Assets/Image.h"
#include "Terrain/WorldEngineMap.h"
#include "Assets/Material.h"
#include "Assets/Model.h"
#include "Animation/AnimGraphTick.h"
#include "Animation/AnimGraphComponent.h"
#include "AI/AiComponents.h"
#include "Scene/EntityMaster.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsFile.h"
#include "Audio/SoundComponents.h"
#include "Character/HealthComponent.h"
#include "Character/HealthDecalLife.h"
#include "Character/PlayerMotorComponent.h"
#include "Character/SkillCatalog.h"
#include "Character/ArmorView.h"
#include "Character/ItemView.h"
#include "Character/ThrowableView.h"
#include "Gameplay/Inventory.h"
#include "Gameplay/ThrowableBelt.h"
#include "Gameplay/ThrowableCatalog.h"
#include "Weapons/ThrowableFlight.h"
#include "Play/PlayerFlashlight.h"
#include "Play/Spawner.h"
#include "Character/ShieldView.h"
#include "Combat/CombatSystem.h"
#include "Combat/Shield.h"
#include "Combat/PlayerMode.h"
#include "Combat/RemoteAuthority.h"
#include "Play/ReplicatedActors.h"
#include "Combat/HitVolumes.h"
#include "Combat/JumpAttackResolve.h"
#include "Combat/StatusDot.h"
#include "Particles/ParticleScene.h"
#include "Particles/ParticleTick.h"
#include "Particles/StatusFxDriver.h"
#include "Ui/HudTagComponent.h"
#include "Render/LinePipeline.h"
#include "Scene/SceneCatalog.h"
#include "Scene/SceneFile.h"
#include "Sky/CloudVolume.h"
#include "Terrain/SplatMap.h"
#include "Terrain/TerrainGrid.h"
#include "Water/WaterWaves.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace Dark;
using namespace Math;
using namespace Terrain;
using namespace Audio;

bool useAcesTonemap(const Renderer& r)
{
    return r.debugState().aces && r.debugState().lightingActive();
}

AssetRef<Image> loadTerrainLayerMap(AssetManager& assets, const std::string& virtualPath, Dark::Color::ColorSpace space, bool fallbackWhenMissing = false)
{
    if (fallbackWhenMissing)
    {
        // Albedo only: the interned checker must not be uploaded as a normal or ORM map, because
        // GpuResourceCache keeps the first TextureUsage per image id.
        AssetRef<Image> img = assets.loadImageOrFallback(virtualPath);
        // The checker is shared by every missing albedo; its colour space stays as generated.
        if (img && img->valid() && img != assets.missingImage())
            img->setColorSpace(space);
        return img;
    }
    AssetRef<Image> img = assets.loadImage(virtualPath);
    if (!img || !img->valid())
        return {};
    img->setColorSpace(space);
    return img;
}

bool tryCreateTerrainFromContent(Renderer& renderer, AssetManager& assets, const Terrain::SplatMap& splat, TerrainMaterial& material)
{
    static constexpr const char* kLayerNames[Terrain::kMaxTerrainLayers] = { "dirt", "grass", "rock", "snow" };
    static constexpr float       kTiling[Terrain::kMaxTerrainLayers]     = { 24.0f, 20.0f, 16.0f, 12.0f };

    Terrain::TerrainSurfaceDesc desc{};
    for (int i = 0; i < Terrain::kMaxTerrainLayers; ++i)
    {
        desc.layers[i].tiling      = kTiling[i];
        const std::string prefix   = std::string("terrain/") + kLayerNames[i] + "/";
        desc.albedo[i]             = loadTerrainLayerMap(assets, prefix + "albedo.png", Dark::Color::ColorSpace::sRGB, /*fallbackWhenMissing*/ true);
        desc.normal[i]             = loadTerrainLayerMap(assets, prefix + "normal.png", Dark::Color::ColorSpace::Linear);
        desc.orm[i]                = loadTerrainLayerMap(assets, prefix + "orm.png", Dark::Color::ColorSpace::Linear);
        if (!desc.albedo[i] || !desc.albedo[i]->valid())
            return false;
    }

    Image     splatImg;
    Texture2D splatTex;
    if (!splatImg.createFromRGBA(splat.rgba(), splat.width(), splat.height(), splat.width() * 4u)
        || !splatTex.createFromImage(renderer, splatImg, Dark::Color::TextureUsage::Data))
    {
        DE_LOG_ERROR(LogCategory::Render, "SandboxApp: splat upload failed");
        return false;
    }
    return material.create(renderer, desc, std::move(splatTex));
}

void copyMatrix(float dst[16], const Math::Matrix4f& m)
{
    m.store(dst);
}

void fillMeshGBufferXforms(MeshGBufferConstants& cb, const Matrix4f& world, const Matrix4f& viewProj, const Matrix4f& prevViewProj, const Matrix4f& prevWorld)
{
    copyMatrix(cb.worldViewProj, world * viewProj);
    copyMatrix(cb.world, world);
    copyMatrix(cb.prevWorldViewProj, prevWorld * prevViewProj);
}

Math::Matrix4f makeWorldMatrix(const TransformComponent& xf)
{
    return worldMatrix(xf);
}

MeshData makeGrassPatch(float sizeX, float sizeZ, uint32_t seed)
{
    MeshData m;
    uint32_t h   = seed * 2654435761u + 1u;
    auto     rnd = [&]() {
        h ^= h << 13;
        h ^= h >> 17;
        h ^= h << 5;
        return static_cast<float>(h & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu);
    };
    auto tri = [&](const Vector3f& a, const Vector3f& b, const Vector3f& c) {
        Vector3f n = (b - a).Cross(c - a);
        if (n.MagnitudeSqrd() > 1.0e-12f)
            n.Normalize();
        for (const Vector3f& p : { a, b, c })
        {
            m.indices.push_back(static_cast<uint32_t>(m.positions.size()));
            m.positions.push_back(p);
            m.normals.push_back(n);
            m.uvs.emplace_back(0.0f, p.y);
        }
    };
    const int blades = static_cast<int>(sizeX * sizeZ * 16.0f);
    for (int i = 0; i < blades; ++i)
    {
        const float    x     = (rnd() - 0.5f) * sizeX;
        const float    z     = (rnd() - 0.5f) * sizeZ;
        const float    yaw   = rnd() * 6.2831853f;
        const float    width = 0.05f + 0.04f * rnd();
        const float    tall  = 0.75f + 0.45f * rnd();
        const float    lean  = (rnd() - 0.5f) * 0.4f;
        const Vector3f side{ std::cosf(yaw) * width, 0.0f, -std::sinf(yaw) * width };
        const Vector3f base{ x, 0.0f, z };
        const Vector3f tip{ x + std::sinf(yaw) * lean, tall, z + std::cosf(yaw) * lean };
        tri(base - side, base + side, tip);
        tri(base + side, base - side, tip);
    }
    return m;
}

// -scene:<file>, parsed once into AppConfig::cliScene.
std::string sceneFileArg(const AppConfig& cfg)
{
    return cfg.cliScene.empty() ? std::string("level.json") : cfg.cliScene;
}

AssetID loadSandboxClip(Audio::AudioSystem& audio, AssetManager& assets, const char* path, float freq, float dur, float amp)
{
    const auto clip = audio.loadOrBlip(assets, path, freq, dur, amp);
    return (clip && clip->id != NULL_ASSET) ? clip->id : NULL_ASSET;
}

void attachCameraSounds(World& world, AssetPinTable& pins, AssetManager& assets, Audio::AudioSystem& audio, Entity camera)
{
    SoundBankComponent bank;
    addSoundCue(bank, "click", loadSandboxClip(audio, assets, "audio/ui_click.wav", 1400.0f, 0.06f, 0.35f), 0.5f, false);
    addSoundCue(bank, "reset", loadSandboxClip(audio, assets, "audio/whoosh.wav", 180.0f, 0.22f, 0.35f), 0.7f, false);
    auto music = audio.loadWav(assets, "audio/ambient_loop.wav");
    if (!music)
        music = audio.createTone(assets, 110.0f, 2.0f, 0.12f);
    if (music && music->id != NULL_ASSET)
        addSoundCue(bank, "music", music->id, 0.10f, false);
    setSoundBank(world, pins, assets, camera, std::move(bank));
}

bool playSoundCueFallback(World& world, Audio::AudioSystem& audio, AssetManager& assets, Entity e, const char* primary, const char* fallback)
{
    if (playSoundCue(world, audio, assets, e, primary))
        return true;
    return fallback && playSoundCue(world, audio, assets, e, fallback);
}

void drawShadowCaster(ID3D12GraphicsCommandList* cmd, const ShadowPipeline& pipeline, const Matrix4f& lightViewProj, const Matrix4f& world, const Mesh& mesh)
{
    const Matrix4f wvp = world * lightViewProj;
    pipeline.setWvp(cmd, wvp.m_afEntry);
    mesh.draw(cmd);
}

void drawShadowCaster(ID3D12GraphicsCommandList* cmd, const ShadowSystem& shadows, int cascade, const Matrix4f& world, const Mesh& mesh)
{
    drawShadowCaster(cmd, shadows.pipeline(), shadows.cascade(cascade).viewProj, world, mesh);
}

void unpackRgba8(uint32_t rgba, float out[4])
{
    out[0] = static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f;
    out[3] = static_cast<float>(rgba & 0xFFu) / 255.0f;
}

const Mesh* sandboxPrimitiveMesh(PrimitiveMesh p, const Mesh& cube, const Mesh& cross)
{
    switch (p)
    {
    case PrimitiveMesh::Cube:
        return cube.valid() ? &cube : nullptr;
    case PrimitiveMesh::Cross:
        return cross.valid() ? &cross : nullptr;
    case PrimitiveMesh::Sphere:
    case PrimitiveMesh::None:
    default:
        return nullptr;
    }
}

// Local bounds of the meshes sandboxPrimitiveMesh returns. CreateCube(1) is ±0.5.
// CreateCross(1, 0.30, 0.22) is the union of those two cuboids.
AABox3f sandboxPrimitiveBounds(PrimitiveMesh p)
{
    switch (p)
    {
    case PrimitiveMesh::Cube:
        return AABox3f(Vector3f(-0.5f, -0.5f, -0.5f), Vector3f(0.5f, 0.5f, 0.5f));
    case PrimitiveMesh::Cross:
        return AABox3f(Vector3f(-0.5f, -0.5f, -0.11f), Vector3f(0.5f, 0.5f, 0.11f));
    case PrimitiveMesh::Sphere:
    case PrimitiveMesh::None:
    default:
        return AABox3f::Empty();
    }
}

void attachSandboxCubeModel(World& world, AssetPinTable& pins, AssetManager& assets, Entity e, AssetID modelId)
{
    ModelComponent mc{};
    mc.modelAssetID = modelId;
    mc.castShadow   = true;
    setModelComponent(world, pins, assets, e, mc);
}

SandboxApp::SandboxApp(const Dark::AppConfig& cfg)
    : Application(cfg)
{
    m_demo.bind(this);
    m_frame.bind(this);
    m_hud.bind(this);
    m_play.bind(&SandboxApp::fillPlayHost, this);
    m_dialogue.bind(&SandboxApp::fillDialogueHost, this);
    m_movie.bind(&SandboxApp::fillMovieHost, this);
}

void SandboxApp::fillMovieHost(void* user, MovieHost& host)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;
    host.renderer = &app->renderer();
    host.audio    = &app->audio();
    host.assets   = &app->assets();
}

void SandboxApp::fillDialogueHost(void* user, DialogueHost& host)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;
    host.world      = &app->world();
    host.assets     = &app->assets();
    host.audio      = &app->audio();
    host.guardVoice = &app->m_play.guardVoice();
    host.quest      = &app->m_play.quest();
    host.player     = app->possessedBody();
    host.session    = app->m_play.session();
    host.look       = app->m_sceneWorld.camera.GetLook();
    host.cameraPos  = app->m_sceneWorld.camera.GetPosition();
    host.enabled    = true;
    host.uiBlocked  = app->m_showDevTools || app->m_showInventory || app->m_showProfiler || app->m_hud.m_showJournal || app->m_hud.m_lootTarget.valid();
}

void SandboxApp::fillPlayHost(void* user, PlayHost& host)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;

    SandboxPlayServices services;
    services.world     = &app->world();
    services.renderer  = &app->renderer();
    services.scene     = &app->m_frame.scene();
    services.assets    = &app->assets();
    services.pins      = &app->pins();
    services.audio     = &app->audio();
    services.physics   = app->m_sceneWorld.physics.valid() ? &app->m_sceneWorld.physics : nullptr;
    services.ai        = &app->m_chase.ai();
    services.camera    = &app->m_sceneWorld.camera;
    services.input     = &app->input();
    services.terrain   = &app->m_sceneWorld.terrain;
    services.ground    = &app->m_sceneWorld.ground;
    services.groundBody = app->m_sceneWorld.physicsGround;
    services.guardVoice = &app->m_play.guardVoice();
    services.crows     = &app->m_play.crows();
    services.foliageCollision = &app->m_sceneWorld.foliageCollision;
    services.foliage   = app->m_sceneWorld.foliage.empty() ? nullptr : &app->m_sceneWorld.foliage;

    services.player       = app->possessedBody();
    services.shield       = app->m_play.shield();
    services.cameraEntity = app->m_play.cameraEntity();
    services.muzzle       = app->m_play.muzzle();
    services.session      = app->m_play.session();

    services.waterLevel   = app->m_sceneWorld.water.params().waterLevel;
    services.sunElevation = app->m_sceneWorld.env.sunElevation();
    services.sunDir       = app->m_sceneWorld.env.sunDir();
    services.cloudTime    = app->m_sceneWorld.cloudTime;

    services.groundProbeY = &app->m_play.runtime().groundProbeY;
    services.groundIgnore = &app->m_sceneWorld.groundIgnore;
    services.camouflage   = app->m_vision.camouflage;

    const bool ui    = app->uiOpen();
    const bool imgui = app->m_hud.m_imgui.isReady();
    const bool dialogueUi = app->m_dialogue.choiceOpen() || app->m_dialogue.locksWorld();
    const bool rml        = app->m_hud.m_rml.capturesInput();
    const bool rmlCancel  = app->m_hud.m_rml.ateCancel();
    const bool rmlAction  = app->m_hud.m_rml.ateAction();
    services.uiKeys            = (ui && imgui && app->m_hud.m_imgui.wantCaptureKeyboard()) || dialogueUi || rml || rmlCancel || rmlAction;
    services.applyMouseLook    = !ui && !dialogueUi && !rml;
    services.allowMouseButtons = !ui && !dialogueUi && !rml;
    services.uiMouse           = (ui && imgui && app->m_hud.m_imgui.wantCaptureMouse()) || rml;
    services.chaseReady        = app->m_chaseOk;
    services.simAuthority      = app->network().role() != NetRole::Client;
    app->m_aiOtherPlayers.clear();
    if (app->network().role() == NetRole::Host)
    {
        const ClientId local = app->network().localClientId();
        app->world().each<NetworkedComponent>([&](Entity e, NetworkedComponent& nc) {
            if (nc.prefab == NetPrefab::PlayerPawn && nc.owner != local)
                app->m_aiOtherPlayers.push_back(e);
        });
    }
    services.otherPlayers     = app->m_aiOtherPlayers.empty() ? nullptr : app->m_aiOtherPlayers.data();
    services.otherPlayerCount = static_cast<int>(app->m_aiOtherPlayers.size());

    const std::vector<AABox3f>&  cubes   = app->m_chase.cubes();
    const std::vector<Sphere3f>& spheres = app->m_chase.spheres();
    services.cubes       = cubes.empty() ? nullptr : cubes.data();
    services.cubeCount   = static_cast<int>(cubes.size());
    services.spheres     = spheres.empty() ? nullptr : spheres.data();
    services.sphereCount = static_cast<int>(spheres.size());

    services.stepPhysics   = &SandboxApp::stepPlayPhysics;
    services.onQuestNote   = &SandboxApp::onPlayQuestNote;
    services.onDefenseText = &SandboxApp::onPlayDefenseText;
    services.onRemoteAttack = &SandboxApp::onPlayRemoteAttack;
    services.onActorHit     = &SandboxApp::onPlayActorHit;
    services.onPawnVital    = &SandboxApp::onPlayPawnVital;
    services.onLoot        = &SandboxApp::onPlayLoot;
    services.spawnUnit     = &SandboxApp::onPlaySpawnUnit;
    services.heightAt      = &SandboxApp::onPlayHeight;
    services.groundContact = &SandboxApp::onPlayGroundContact;
    services.user          = app;
    app->bindPlayFeedback();
    services.feedback = &app->m_play.feedback();
    sandboxFillPlayHost(services, host);
}

void SandboxApp::stepPlayPhysics(void* user, float dt)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;
    syncTerrainGround(app->m_sceneWorld.physics, app->m_sceneWorld.terrainCollision, app->m_sceneWorld.terrain);
    app->m_propDriver.drive(app->world(), dt);
    stepPossessedBody(app->m_sceneWorld.physics, app->world(), app->possessedBody(), dt);
}

void SandboxApp::bindPlayFeedback()
{
    m_play.feedback().world       = &world();
    m_play.feedback().camera      = &m_sceneWorld.camera;
    m_play.feedback().muzzle = &m_play.muzzle();
    m_play.feedback().height = m_sceneWorld.terrain.coarse().valid() ? &m_sceneWorld.terrain.coarse() : nullptr;
    m_play.feedback().afterRespawn = &SandboxApp::onPlayRespawn;
    m_play.feedback().afterUser   = this;
}

void SandboxApp::onPlayRespawn(void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;
    sandboxClearVisionOnRespawn(app->m_vision);
}

void SandboxApp::onPlayQuestNote(void* user, const QuestNoteEvent& note)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;
    if (note.kind != QuestNote::NewObjective || app->m_hud.m_questBanners.size() < 4)
        app->m_hud.m_questBanners.push_back(makeQuestBanner(note));
}

void SandboxApp::onPlayDefenseText(void* user, bool parried)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;
    app->m_hud.m_defenseText     = parried ? "PARRY!" : "BLOCKED";
    app->m_hud.m_defenseTextLeft = 0.7f;
    app->m_hud.m_defenseParry    = parried;
}

void SandboxApp::onPlayLoot(void* user, Entity loot)
{
    if (auto* app = static_cast<SandboxApp*>(user))
        app->m_hud.m_lootTarget = loot;
}

Entity SandboxApp::onPlaySpawnUnit(void* user, Entity spawner, const SpawnerRequest& req)
{
    auto* app = static_cast<SandboxApp*>(user);
    return app ? app->spawnSpawnerUnit(spawner, req) : Entity{};
}

float SandboxApp::onPlayHeight(void* user, float x, float z)
{
    auto* app = static_cast<SandboxApp*>(user);
    return app ? app->playerGroundHeight(x, z) : 0.0f;
}

Terrain::GroundContact SandboxApp::onPlayGroundContact(void* user, float x, float z)
{
    auto* app = static_cast<SandboxApp*>(user);
    return app ? app->groundContactAt(x, z) : Terrain::GroundContact{};
}

void SandboxApp::expandSceneBuildings(SceneFileData& scene)
{
    m_play.buildingContainers().clear();
    m_play.buildingHides().clear();
    m_play.buildingLabels().clear();
    m_play.buildingDoors().clear();
    m_play.buildingCameras().clear();
    Dark::expandSceneBuildings(scene, m_play.buildingContainers(), m_play.buildingHides(), &m_play.buildingDoors(), &m_play.buildingCameras());
}

bool SandboxApp::spawnBuildingExtras(BuildingFixtureSpawn& spawn)
{
    spawn.world    = &world();
    spawn.renderer = &renderer();
    spawn.assets   = &assets();
    spawn.pins     = &pins();
    spawn.ai       = &m_chase.ai();
    spawn.labels   = &m_play.buildingLabels();
    spawn.stampPrefix = "sandbox/level";
    return spawnBuildingFixtures(spawn, m_play.buildingContainers(), m_play.buildingHides(), m_play.buildingDoors(), m_play.buildingCameras());
}

void SandboxApp::startQuest(const std::string& id)
{
    m_play.startQuest(id);
}

void SandboxApp::updateQuest(float dt)
{
    if (m_hud.m_questBanners.empty())
        return;
    m_hud.m_questBanners.front().timeLeft -= dt;
    if (m_hud.m_questBanners.front().timeLeft <= 0.0f)
        m_hud.m_questBanners.erase(m_hud.m_questBanners.begin());
}

int SandboxApp::giveItem(InventoryComponent& inv, const ItemStack& item)
{
    return grantInventoryItem(world(), audio(), assets(), m_play.cameraEntity(), inv, item);
}

void SandboxApp::stockHunter(Entity hunter)
{
    m_play.stockHunter(hunter);
}

WeaponWorldQuery SandboxApp::makeWeaponQuery()
{
    return m_play.weaponQuery();
}

void SandboxApp::registerDefaultActions()
{
    ActionMap& a = input().actions();
    a.clear();

    // App commands first. The player file loads second and replaces any action it names.
    if (!applySandboxInputFile(a))
        DE_LOG_ERROR(LogCategory::Input, "Sandbox: sandbox input file was not applied");

    if (!applyPlayerInputFile(a, "sandbox"))
        DE_LOG_ERROR(LogCategory::Input, "Sandbox: player input file was not applied");

    DE_LOG_INFO(
        "Input: quit(Esc/Back) pause(F3/Start) freeze gameplay + fly cam  step(O)  reset(R/Y) speed(+/- / RB) "
        "possessed WASD/arrows/LS move, double-tap a direction to dodge, mouse+RS look, Space/A jump (tap again quickly for a higher jump), LMB/F/B attack, 1 melee  2 rifle, "
        "hold attack to charge, release to swing (tap = normal). Hold RMB/V/LT shield; hold longer then release to parry-slam. Ctrl crouch, C camouflage, G pickup / carry body, E takedown from behind, L flashlight, N night sight, H infrared, U ultraviolet, B echolocation, Shift/LB sprint, swim in water, "
        "Y/R3 walk the wiggle demo  T talk  F2 lighting  F5 quicksave  F9 quickload  M dev tools  P profiler  -no-menu skip the front menu  -no-debug-levels hides jump to level");
}

void SandboxApp::populateMainMenu()
{
    m_hud.m_menu.clearEntries();
    m_hud.m_menu.setTitle("CRISPER");
    m_hud.m_menu.setAccent(UiAccent::Sandbox);
    m_hud.m_menuPage = MainMenuPage::Front;
    m_hud.m_menu.addBuiltIn("continue", "CONTINUE", "SECTOR 04 - QUARANTINE PERIMETER");
    m_hud.m_menu.addBuiltIn("new_game", "NEW GAME");
    m_hud.m_menu.addBuiltIn("settings", "SETTINGS");
    m_hud.m_menu.addBuiltIn("credits", "CREDITS");
    m_hud.m_menu.addQuit("QUIT");
    // Sandbox is the 3D host. level2d.json stays on the Sandbox2D menu.
    if (shouldShowDebugLevelJump(config()))
    {
        const auto scenes = listSceneFiles(SceneMode::Scene3D);
        for (const SceneFileInfo& s : scenes)
            m_hud.m_menu.addScene(s.fileName, s.displayName, s.path, s.fileName, MainMenuRole::Level);
    }
    const std::string sceneArg = sceneFileArg(config());
    bool jumped = false;
    if (sceneArg != "level.json")
    {
        jumped = m_hud.m_menu.selectById(sceneArg) || m_hud.m_menu.selectById(pathUtf8(pathFromText(sceneArg).filename()));
        if (jumped && m_hud.m_menu.selected() && m_hud.m_menu.selected()->role != MainMenuRole::Level)
            jumped = false;
    }
    if (!jumped)
        m_hud.m_menu.selectById("continue");
}

void SandboxApp::handleRuntimeCommands(float wallDt, bool allowScale)
{
    // Splash teardown already ran. One slice here, then the main loop Presents.
    if (m_bootPolling && m_bootSlice != BootSlice::Done)
    {
        if (!advanceBootSlice())
        {
            m_bootPolling = false;
            m_hud.m_menu.clearLoading();
            return;
        }
        if (m_bootSlice == BootSlice::Done)
        {
            m_bootPolling = false;
            if (m_sceneStarted)
            {
                playMusicCue(world(), audio(), assets(), m_play.cameraEntity(), "music");
                m_hud.m_menu.hide();
            }
            else
                m_hud.m_menu.clearLoading();
        }
    }

    if (m_hud.m_menu.visible())
    {
        window().setCursorCaptured(false);
        if (!m_hud.m_imgui.isReady() && !m_hud.m_rml.frontActive() && !m_hud.m_rml.settingsActive() && !m_hud.m_rml.creditsActive())
            m_hud.m_menu.update(input(), renderer().width(), renderer().height());
        applyRmlFrontInput();
        applyRmlSettingsInput();
        applyRmlCreditsInput();
        switch (m_hud.m_menu.pollResult())
        {
        case MainMenuResult::Confirm:
        {
            const MainMenuEntry* picked = m_hud.m_menu.selected();
            if (picked && picked->id == "settings")
            {
                m_hud.m_menuPage = MainMenuPage::Settings;
                break;
            }
            if (picked && picked->id == "credits")
            {
                m_hud.m_menuPage = MainMenuPage::Credits;
                break;
            }
            // Esc reopens this menu. A different level, or New Game, tears the
            // session down and boots that file. The level already running resumes.
            if (m_sceneStarted)
            {
                const bool newGame = picked && picked->id == "new_game";
                const bool otherScene = picked && picked->kind == MainMenuKind::Scene && !picked->path.empty()
                    && !sameSceneId(picked->path, m_loadedScenePath);
                if (!newGame && !otherScene)
                {
                    m_hud.m_menuPage = MainMenuPage::Front;
                    m_hud.m_menu.hide();
                    break;
                }
                if (m_bootPolling || network().role() != NetRole::Idle || !leaveScene())
                    break;
            }
            if (!m_sceneStarted)
            {
                if (m_bootPolling)
                    break;
                std::filesystem::path path = defaultScenePath(sceneFileArg(config()));
                if (picked)
                {
                    if (picked->id == "new_game")
                        path = defaultScenePath("level.json");
                    else if (picked->kind == MainMenuKind::Scene && !picked->path.empty())
                        path = picked->path;
                    else if (picked->kind == MainMenuKind::BuiltIn && picked->id != "continue")
                        path = defaultScenePath("level.json");
                }
                if (!startScene(path))
                {
                    m_hud.m_menu.hide();
                    return;
                }
                // Slices still run. The menu stays on the picked row and ignores input until Done.
                if (!m_sceneStarted)
                {
                    if (m_bootPolling)
                        m_hud.m_menu.setLoading(picked ? picked->title : std::string{});
                    break;
                }
                // Splash already finished without a camera, so the usual cue never played.
                playMusicCue(world(), audio(), assets(), m_play.cameraEntity(), "music");
            }
            m_hud.m_menuPage = MainMenuPage::Front;
            m_hud.m_menu.hide();
            break;
        }
        case MainMenuResult::Quit:
            DE_LOG_INFO("Command: quit");
            requestQuit();
            return;
        default:
            break;
        }
        return;
    }

    handleNetHotkeys();
    applyNetRole();

    const bool uiKeys = (uiOpen() && m_hud.m_imgui.isReady() && m_hud.m_imgui.wantCaptureKeyboard()) || m_hud.m_rml.capturesInput() || m_hud.m_rml.ateCancel() || m_hud.m_rml.ateAction();
    // Dev tools and inventory become the keyboard-nav target, so WantCaptureKeyboard
    // is set and would swallow the same key that should close them. A text field still owns the key.
    const bool typing = m_hud.m_imgui.isReady() && m_hud.m_imgui.wantTextInput();
    if (input().actionPressed("pause") && !m_movie.blocksWorld() && !m_hud.m_rml.ateCancel())
    {
        const bool dialogueWasOpen = m_dialogue.active();
        if (!uiKeys || dialogueWasOpen)
        {
            if (dialogueWasOpen)
                m_dialogue.interrupt(DialogueInterrupt::Pause);
            const bool otherUi = m_showDevTools || m_showInventory || m_showProfiler || m_hud.m_showJournal || m_hud.m_lootTarget.valid();
            if (!uiKeys || !otherUi)
            {
                m_play.setSimPaused(!m_play.simPaused());
                playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
                DE_LOG_INFO("Sandbox: gameplay paused = {}", m_play.simPaused());
            }
        }
    }
    if (!typing && m_play.simPaused() && input().actionPressed("step") && (!uiKeys || !m_showDevTools))
        m_play.requestSimStep();

    applyRmlPauseInput();

    const bool talkHold = m_dialogue.locksWorld() || m_movie.blocksWorld();
    const bool stepThrough = allowScale && m_play.simStepPending() && !talkHold;
    m_simHeld = allowScale && m_play.simPaused() && !stepThrough;
    if (!allowScale)
        m_simDt = wallDt;
    else if (m_simHeld)
        m_simDt = 0.0f;
    else
        m_simDt = m_play.scaleDt(wallDt);
    m_simReady = true;

    // Playing swaps after the charge step. A held pause never reaches that step, so it still swaps here.
    if (!uiKeys && m_simHeld)
        m_play.switchWeapons();

    if (input().actionPressed("profiler") && !typing && (!uiKeys || m_showProfiler))
    {
        m_showProfiler = !m_showProfiler;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
        DE_LOG_INFO("Sandbox: profiler = {}", m_showProfiler);
    }
    if (input().actionPressed("dev_tools") && !typing && (!uiKeys || m_showDevTools))
    {
        m_showDevTools = !m_showDevTools;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
        DE_LOG_INFO("Sandbox: dev tools = {}", m_showDevTools);
    }
    if (input().actionPressed("inventory") && !typing && (!uiKeys || m_showInventory))
    {
        m_showInventory = !m_showInventory;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
    }
    if (input().actionPressed("journal") && !typing && (!uiKeys || m_hud.m_showJournal))
    {
        m_hud.m_showJournal = !m_hud.m_showJournal;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
    }
    if (input().actionPressed("upgrades") && !typing && (!uiKeys || m_hud.m_showUpgrades))
    {
        m_hud.m_showUpgrades = !m_hud.m_showUpgrades;
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
    }
    if (!uiKeys && input().actionPressed("camouflage"))
    {
        m_vision.camouflage = !m_vision.camouflage;
        DE_LOG_INFO("Sandbox: camouflage = {}", m_vision.camouflage);
    }
    {
        Health*    nightHp    = localHealth();
        const bool nightAlive = nightHp && nightHp->alive();
        sandboxTickVision(m_vision, input(), uiKeys, nightAlive, m_simDt, &m_frame.features.echo.chirp());
    }
    if (!uiKeys && input().actionPressed("toggle_lighting"))
    {
        DebugRenderState& dbg = renderer().debugState();
        dbg.lighting          = !dbg.lighting;
        DE_LOG_INFO("Sandbox: lighting = {}", dbg.lighting);
    }

    if (input().actionPressed("quit") && !m_hud.m_rml.ateCancel())
    {
        if (m_movie.blocksWorld())
        {
            m_movie.stop();
            return;
        }
        if (m_dialogue.active())
        {
            m_dialogue.interrupt(DialogueInterrupt::Cancel);
            return;
        }
        if (config().showMainMenu && m_hud.m_menu.isReady() && network().role() == NetRole::Idle)
        {
            m_dialogue.interrupt(DialogueInterrupt::Menu);
            m_hud.m_menuPage = MainMenuPage::Front;
            m_hud.m_menu.show();
            window().setCursorCaptured(false);
            return;
        }
        DE_LOG_INFO("Command: quit");
        requestQuit();
        return;
    }

    if (!uiKeys && input().actionPressed("quick_save"))
    {
        const Save::SaveResult result = m_save.requestSave(Save::SaveKind::Quick, "Quick Save");
        DE_LOG_INFO("Sandbox: quicksave {}", Save::toString(result));
    }
    if (!uiKeys && input().actionPressed("quick_load"))
    {
        const Save::SaveResult result = m_save.requestLoadNewest(Save::SaveKind::Quick);
        DE_LOG_INFO("Sandbox: quickload {}", Save::toString(result));
    }

    if (!uiKeys && input().actionPressed("reset"))
    {
        m_demo.spinSpeed()  = 0.8f;
        Vector3f pos{};
        if (m_demo.cube().valid())
        {
            if (auto* xf = world().get<TransformComponent>(m_demo.cube()))
            {
                xf->rotation = Quaternion::IDENTITY;
                pos          = xf->position;
            }
        }
        playSoundCueAt(world(), audio(), assets(), m_play.cameraEntity(), "reset", pos);
        DE_LOG_INFO("Command: reset cube");
    }

    if (!uiKeys && input().actionPressed("speed_up"))
    {
        m_demo.spinSpeed() += 0.2f;
        if (m_demo.spinSpeed() > 5.0f)
            m_demo.spinSpeed() = 5.0f;
        DE_LOG_INFO("Command: spin speed = {:.2f}", m_demo.spinSpeed());
    }

    if (!uiKeys && input().actionPressed("speed_down"))
    {
        m_demo.spinSpeed() -= 0.2f;
        if (m_demo.spinSpeed() < 0.0f)
            m_demo.spinSpeed() = 0.0f;
        DE_LOG_INFO("Command: spin speed = {:.2f}", m_demo.spinSpeed());
    }

    if (m_sceneStarted && !typing && input().keyPressed(Key::F8) && m_movie.state() == MoviePlayState::Closed)
    {
        audio().stopMusic();
        audio().stopClipVoices();
        if (m_movie.open("movies/sample.mp4") == MovieStatus::Ok)
            m_movie.play();
    }
    if (m_sceneStarted && !typing && input().keyPressed(Key::F6))
    {
        if (m_movie.state() == MoviePlayState::Paused)
            m_movie.play();
        else
            m_movie.pause();
    }
    if (m_sceneStarted && m_movie.blocksWorld() && !typing && input().keyPressed(Key::F7))
        m_movie.seek(m_movie.stats().clockSeconds - 5.0);
    if (m_sceneStarted && m_movie.blocksWorld() && !typing && input().keyPressed(Key::F10))
        m_movie.seek(m_movie.stats().clockSeconds + 5.0);

    if (!m_movie.blocksWorld() && !typing && input().actionPressed("talk"))
    {
        if (m_dialogue.active())
            m_dialogue.requestSkip();
        else if (!uiKeys)
            m_dialogue.tryBegin();
    }
    if (m_dialogue.choiceOpen() && !m_hud.m_rml.capturesInput())
    {
        if (input().keyPressed(Key::Up))
            m_dialogue.moveChoice(-1);
        if (input().keyPressed(Key::Down))
            m_dialogue.moveChoice(1);
        if (input().keyPressed(Key::Enter))
            m_dialogue.commitChoice();
    }

    window().setCursorCaptured(window().isFocused() && !uiOpen() && !m_hud.m_menu.visible() && !m_hud.m_rml.capturesInput());
    const bool talkNow = m_dialogue.locksWorld() || m_movie.blocksWorld();
    if (!talkNow)
    {
        if (m_simHeld)
            updateFlyCamera(wallDt);
    }

    if (m_simHeld)
    {
        m_sceneWorld.leafRustle.stopAll(audio());
        return;
    }

    if (auto* xf = m_demo.cube().valid() ? world().get<TransformComponent>(m_demo.cube()) : nullptr)
    {
        const NetRole role = network().role();
        // Host (and offline Idle) still spin the cube. Clients must not.
        if (role == NetRole::Host || role == NetRole::Idle)
        {
            const Quaternion spin = Quaternion::FromAxisAngle(Vector3f::Y_AXIS, m_demo.spinSpeed() * m_simDt);
            xf->rotation          = spin * xf->rotation;
            xf->rotation.Normalize();
        }

        xf->position.y = m_sceneWorld.terrain.heightAtWorld(xf->position.x, xf->position.z) + 0.5f;
    }
}

void SandboxApp::updateFlyCamera(float dt)
{
    const bool uiKeys  = (uiOpen() && m_hud.m_imgui.isReady() && m_hud.m_imgui.wantCaptureKeyboard()) || m_hud.m_rml.capturesInput();
    const bool uiMouse = (uiOpen() && m_hud.m_imgui.isReady() && m_hud.m_imgui.wantCaptureMouse()) || m_hud.m_rml.capturesInput();
    const bool typing  = m_hud.m_imgui.isReady() && m_hud.m_imgui.wantTextInput();
    const bool pauseCard = m_play.simPaused() && !m_showDevTools && !m_showInventory && !m_showProfiler && !m_hud.m_showJournal && !m_hud.m_showUpgrades
        && !m_hud.m_lootTarget.valid() && !typing;

    if (!uiKeys || pauseCard)
    {
        const float forward = input().actionAxis("fly_forward");
        const float strafe  = input().actionAxis("fly_strafe");
        const float climb   = input().actionAxis("fly_climb");
        const bool  sprint  = input().keyDown(Key::LeftShift) || input().actionDown("sprint");
        const float speed   = (sprint ? 2.5f : 1.0f) * m_flySpeed;

        if (forward != 0.0f)
            m_sceneWorld.camera.Walk(forward * speed * dt);
        if (strafe != 0.0f)
            m_sceneWorld.camera.Strafe(strafe * speed * dt);
        if (climb != 0.0f)
            m_sceneWorld.camera.Climb(climb * speed * dt);
    }

    constexpr float kSens    = 0.0045f;
    constexpr float kPadLook = 2.1f;
    if (!uiMouse)
    {
        if (!uiOpen() || input().mouseDown(MouseButton::Right))
        {
            m_sceneWorld.camera.RotateY(static_cast<float>(input().mouseDeltaX()) * kSens);
            m_sceneWorld.camera.Pitch(static_cast<float>(input().mouseDeltaY()) * kSens);
        }
    }

    const float lookYaw   = input().actionAxis("look_yaw");
    const float lookPitch = input().actionAxis("look_pitch");
    if (lookYaw != 0.0f)
        m_sceneWorld.camera.RotateY(lookYaw * kPadLook * dt);
    if (lookPitch != 0.0f)
        m_sceneWorld.camera.Pitch(lookPitch * kPadLook * dt);

    if (auto* xf = world().get<TransformComponent>(m_play.cameraEntity()))
        xf->position = m_sceneWorld.camera.GetPosition();
}

void SandboxApp::devNetHost()
{
    m_netBrowsing    = false;
    m_browseLogCount = ~0u;
    if (network().host(kNetDefaultPort))
        DE_LOG_INFO(LogCategory::Networking, "Sandbox: hosting on port {}", kNetDefaultPort);
}

void SandboxApp::devNetJoin(const Address& addr)
{
    m_netBrowsing    = false;
    m_browseLogCount = ~0u;
    if (network().join(addr))
    {
        const uint32_t ip = addr.ipv4;
        DE_LOG_INFO(LogCategory::Networking, "Sandbox: joining {}.{}.{}.{}:{}", (ip >> 24) & 255u, (ip >> 16) & 255u, (ip >> 8) & 255u, ip & 255u, addr.port);
    }
}

void SandboxApp::devNetDisconnect()
{
    m_netBrowsing    = false;
    m_browseLogCount = ~0u;
    network().disconnect();
    DE_LOG_INFO(LogCategory::Networking, "Sandbox: disconnect");
}

void SandboxApp::devNetBrowse()
{
    if (network().role() != NetRole::Idle)
        DE_LOG_WARN(LogCategory::Networking, "Sandbox: browse requires Idle (disconnect first)");
    else if (network().browse())
    {
        m_netBrowsing    = true;
        m_browseLogCount = ~0u;
        DE_LOG_INFO(LogCategory::Networking, "Sandbox: browsing LAN :{} (same-PC two binds of :{} is unreliable; join by IP)", kNetBeaconPort, kNetBeaconPort);
    }
    else
        DE_LOG_WARN(LogCategory::Networking, "Sandbox: browse bind failed; typed IP / CLI still work");
}

void SandboxApp::devToggleListen()
{
    if (debug().isListening())
    {
        debug().shutdown();
        DE_LOG_INFO(LogCategory::Debug, "Sandbox: Visual Debugger listen stopped");
    }
    else if (debug().listen(kDebugDefaultPort))
        DE_LOG_INFO(LogCategory::Debug, "Sandbox: Visual Debugger listening TCP {}", debug().boundAddress().port);
    else
        DE_LOG_ERROR(LogCategory::Debug, "Sandbox: Visual Debugger listen failed");
}

void SandboxApp::handleNetHotkeys()
{
    if (m_netBrowsing && network().role() == NetRole::Idle)
    {
        const uint32_t n = network().sessionCount();
        if (n != m_browseLogCount)
        {
            m_browseLogCount = n;
            DE_LOG_INFO(LogCategory::Networking, "Sandbox: {} LAN session(s)", n);
            for (uint32_t i = 0; i < n; ++i)
            {
                NetSessionInfo s{};
                if (!network().sessionAt(i, s))
                    continue;
                const uint32_t ip = s.address.ipv4;
                DE_LOG_INFO(LogCategory::Networking, "Sandbox: session '{}' {}.{}.{}.{}:{} peers {} mode {}",
                            s.name[0] ? s.name : "(unnamed)",
                            (ip >> 24) & 255u, (ip >> 16) & 255u, (ip >> 8) & 255u, ip & 255u,
                            s.address.port, s.peerCount, s.sceneMode);
            }
        }
    }
    else if (network().role() != NetRole::Idle)
        m_netBrowsing = false;
}

void SandboxApp::applyNetRole()
{
    const NetRole role = network().role();
    if (role != m_netRole)
    {
        DE_LOG_INFO(
            LogCategory::Networking,
            "Sandbox: role {} peers {} rtt {:.1f}ms pkts in/out {}/{}",
            netRoleName(role),
            network().peerCount(),
            network().rttMs(network().localClientId()),
            network().packetsIn(),
            network().packetsOut());
        m_netRole = role;
    }

    // Idle-tagged replicas (netId=0) must not sit beside the host's spawned cube/pawns.
    if (role == NetRole::Client)
    {
        std::vector<Entity> stale;
        world().each<NetworkedComponent>([&](Entity e, NetworkedComponent& nc) {
            if (nc.netId == NULL_NET_ID)
                stale.push_back(e);
        });
        for (Entity e : stale)
            network().unregisterEntity(world(), e);
        m_demo.cube() = {};
    }

    if (role == NetRole::Host && !network().localPawn().valid())
        spawnOwnedPawn(ClientId::Host, -2.0f);

    if (role == NetRole::Idle)
        ensureLocalCube();
}

void SandboxApp::updatePawnMotion(float dt)
{
    const Entity pawn = network().localPawn();
    if (!pawn.valid())
        return;
    TransformComponent* xf = world().get<TransformComponent>(pawn);
    if (!xf)
        return;

    const float ax = input().actionAxis("pawn_x");
    const float az = input().actionAxis("pawn_z");
    if (ax != 0.0f || az != 0.0f)
    {
        Vector3f delta{ ax, 0.0f, az };
        const float mag = delta.Magnitude();
        if (mag > 1.0f)
            delta *= (1.0f / mag);
        xf->position += delta * (kNetPawnMaxSpeed * dt);
    }

    xf->position.y = m_sceneWorld.terrain.heightAtWorld(xf->position.x, xf->position.z) + 0.5f;
}

Entity SandboxApp::possessedBody()
{
    const Entity pawn = network().localPawn();
    if (pawn.valid())
        return pawn;
    return m_chase.walker();
}

bool SandboxApp::camouflageHides(Entity e)
{
    if (!m_vision.camouflage || !e.valid())
        return false;
    const Entity body = possessedBody();
    return body.valid() && e.id() == body.id();
}

bool SandboxApp::skipShadowModel(void* user, Entity e)
{
    auto* ctx = static_cast<SandboxShadowUser*>(user);
    if (!ctx || !ctx->app)
        return false;
    return ctx->app->camouflageHides(e);
}

void SandboxApp::drawPrimitiveShadowCasters(void* user, ID3D12GraphicsCommandList* cmd, const Matrix4f& lightViewProj, const Frustum3f& frustum, bool recordThisView)
{
    auto* ctx = static_cast<SandboxShadowUser*>(user);
    if (!ctx || !ctx->app)
        return;
    if (!capturingShadowCasters() && !cmd)
        return;
    SandboxApp& app = *ctx->app;
    app.world().each<MeshComponent>([&](Entity e, MeshComponent& mc) {
        if (app.world().has<ModelComponent>(e))
            return;
        if (!mc.castShadow)
            return;
        if (const HealthComponent* hp = app.world().get<HealthComponent>(e); hp && !hp->health.alive())
            return;
        const Mesh* gpuMesh = sandboxPrimitiveMesh(mc.primitive, app.m_demo.cubeMesh(), app.m_demo.crossMesh());
        if (!gpuMesh)
            return;
        const TransformComponent* xf = app.world().get<TransformComponent>(e);
        if (!xf)
            return;
        const Matrix4f worldMat = makeWorldMatrix(*xf);
        const AABox3f local = sandboxPrimitiveBounds(mc.primitive);
        if (local.IsValid() && !frustum.Intersects(local.Transformed(worldMat)))
            return;
        if (recordThisView && ctx->acceptedMesh && ctx->acceptedMesh->contains(e.id()))
            return;
        if (capturingShadowCasters())
        {
            pushShadowCaster(gpuMesh, worldMat);
            return;
        }
        drawShadowCaster(cmd, app.m_frame.shadowFeature().shadowMaps().pipeline(), lightViewProj, worldMat, *gpuMesh);
    });
}

void SandboxApp::attachReplicaCombat(Entity e)
{
    if (!e.valid() || !world().alive(e))
        return;
    ensureHumanoidBody(world(), e, archetypeHealthSettings("core:player"), Vector3f{ 0.35f, 0.7f, 0.35f });
    // Another player's body: its owner resolves hits on it. A host forwards them; a client drops them.
    Combat::RemoteAuthorityComponent remote;
    if (network().role() == NetRole::Host)
    {
        remote.forward = &SandboxApp::onForwardPawnDamage;
        remote.user    = this;
    }
    world().emplace<Combat::RemoteAuthorityComponent>(e, remote);
    const std::string playerGltf = archetypeModelPath("core:player");
    if (playerGltf.empty())
        DE_LOG_WARN(LogCategory::Core, "Play: 'core:player' has no Model path");
    else
        attachAnimatedCharacter(e, playerGltf.c_str());
}

bool SandboxApp::attachReplicaActor(Entity e, const Archetype& archetype)
{
    bool npc  = false;
    bool wolf = false;
    for (const ArchetypeBehavior& behavior : archetype.behaviors)
    {
        if (behavior.name == "ai.hunter")
            npc = true;
        else if (behavior.name == "ai.wolf")
            npc = wolf = true;
    }
    if (!npc || !e.valid() || !world().alive(e))
        return false;
    ensureHumanoidBody(world(), e, archetypeHealthSettings(archetype.name), Vector3f{ 0.35f, 0.7f, 0.35f });
    markReplicaActor(world(), e, wolf);
    const std::string gltf = archetypeModelPath(archetype.name);
    if (gltf.empty() || !attachAnimatedCharacter(e, gltf.c_str()))
    {
        DE_LOG_WARN(LogCategory::Networking, "Sandbox: replica '{}' #{} has no animated model; showing a cube", archetype.name, e.id());
        return false;
    }
    return true;
}

void SandboxApp::attachLocalPlayer(Entity e)
{
    attachReplicaCombat(e);
    world().remove<Combat::RemoteAuthorityComponent>(e);
    m_play.stockPlayer(e);
    if (!world().has<HudTagComponent>(e))
    {
        HudTagComponent hud{};
        hud.kind = HudKind::HealthBar;
        world().emplace<HudTagComponent>(e, hud);
    }
    const CharacterHost host{ world(), renderer(), assets(), pins(), audio(), m_sceneWorld.ground };
    ensureLocalPlayerRig(host, e, &SandboxApp::onWeaponHitThunk, this);
    ensurePlayerProgress(e);
    ensurePlayerStealth(e);
}

void SandboxApp::ensurePlayerStealth(Entity e)
{
    if (!e.valid() || !world().alive(e) || world().has<PlayerStealthComponent>(e))
        return;
    PlayerStealthComponent& stealth = world().emplace<PlayerStealthComponent>(e);
    applyScenePrey(stealth.settings, m_sceneWorld.stealth);
}

PlayerStealthComponent* SandboxApp::localStealth()
{
    const Entity body = possessedBody();
    return body.valid() ? world().get<PlayerStealthComponent>(body) : nullptr;
}

bool SandboxApp::attachAnimatedCharacter(Entity e, const char* gltfPath)
{
    if (!e.valid() || !world().alive(e) || !gltfPath || gltfPath[0] == '\0')
        return false;
    if (world().has<AnimGraphComponent>(e) && world().has<ModelComponent>(e))
        return true;

    const CharacterHost host{ world(), renderer(), assets(), pins(), audio(), m_sceneWorld.ground };
    const ContentModelResult result = attachContentModel(host, e, gltfPath, ModelAttach::AnimatedOnly);
    return result.attached && result.skinned;
}


Health* SandboxApp::localHealth()
{
    const Entity body = possessedBody();
    HealthComponent* hc = body.valid() ? world().get<HealthComponent>(body) : nullptr;
    return hc ? &hc->health : nullptr;
}

HitReaction* SandboxApp::localHit()
{
    const Entity body = possessedBody();
    HitReactionComponent* hr = body.valid() ? world().get<HitReactionComponent>(body) : nullptr;
    return hr ? &hr->hit : nullptr;
}

PlayerMotor* SandboxApp::localMotor()
{
    const Entity body = possessedBody();
    PlayerMotorComponent* pm = body.valid() ? world().get<PlayerMotorComponent>(body) : nullptr;
    return pm ? &pm->motor : nullptr;
}

WeaponLoadout* SandboxApp::localWeapons()
{
    const Entity body = possessedBody();
    WeaponLoadoutComponent* wlc = body.valid() ? world().get<WeaponLoadoutComponent>(body) : nullptr;
    return (wlc && wlc->loadout) ? wlc->loadout.get() : nullptr;
}
















bool SandboxApp::questTarget(Vector3f& out)
{
    return m_play.quest().objectiveTarget(world(), possessedBody(), out);
}







TonemapSettings SandboxApp::playerPostFx()
{
    TonemapSettings s{};
    s.nearZ      = m_sceneWorld.camera.GetNearZ();
    s.farZ       = m_sceneWorld.camera.GetFarZ();
    s.focusRange = 12.0f;

    const Entity body = possessedBody();
    if (const TransformComponent* xf = body.valid() ? world().get<TransformComponent>(body) : nullptr)
    {
        const Vector3f focusPt{ xf->position.x, xf->position.y + 1.15f, xf->position.z };
        s.focusZ = (focusPt - m_sceneWorld.camera.GetPosition()).Magnitude();
    }

    Health* hpFx = localHealth();
    if (hpFx && !hpFx->alive())
    {
        const float t    = Clamp(m_play.runtime().deadTimer / kPlayDeathSeconds, 0.0f, 1.0f);
        s.blur           = SmoothStep(0.0f, 0.55f, t);
        s.uniformBlur    = SmoothStep(0.0f, 0.70f, t);
        s.fade           = SmoothStep(0.30f, 1.00f, t);
        s.nightSight     = 0.0f;
        return s;
    }

    const float u    = SmoothStep(0.0f, kPlaySpawnFocusSeconds, m_play.runtime().spawnAge);
    s.blur           = 1.0f - u;
    s.uniformBlur    = 1.0f - u;
    s.fade           = 0.0f;
    s.nightSight     = (m_vision.echo > 0.0f) ? 0.0f : m_vision.nightSight;
    return s;
}

bool SandboxApp::ownsWeapon(WeaponKind kind)
{
    const Entity body = possessedBody();
    if (kind == WeaponKind::Throwable)
    {
        if (!body.valid())
            return false;
        const ThrowableBeltComponent* belt = world().get<ThrowableBeltComponent>(body);
        return belt && belt->belt.any();
    }
    const InventoryComponent* inv = body.valid() ? world().get<InventoryComponent>(body) : nullptr;
    const char*               id  = kind == WeaponKind::Melee ? "sword" : "rifle";
    return !inv || hasItem(*inv, id);
}

bool SandboxApp::bindListedPhysics(void* user, Entity e, bool wolf)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return false;
    app->bindEntityPhysics(e, wolf ? "wolf" : "human");
    return true;
}

void SandboxApp::noteListedHunter(void* user, Entity e)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app || !e.valid())
        return;
    if (PathAgentComponent* path = app->world().get<PathAgentComponent>(e))
        path->repathAt = static_cast<float>(app->m_chase.hunterCount()) * (0.5f / 3.0f);
    app->m_chase.addHunter(e);
}

Entity SandboxApp::spawnSpawnerUnit(Entity spawner, const SpawnerRequest& req)
{
    if (!m_chaseOk)
        return {};
    ListedSpawnHost host{};
    host.world     = &world();
    host.renderer  = &renderer();
    host.assets    = &assets();
    host.pins      = &pins();
    host.audio     = &audio();
    host.ground    = &m_sceneWorld.ground;
    host.ai        = &m_chase.ai();
    host.crows     = &m_play.crows();
    host.terrain   = m_sceneWorld.terrain.valid() ? &m_sceneWorld.terrain : nullptr;
    host.play      = &m_play;
    host.bindPhysics = &SandboxApp::bindListedPhysics;
    host.noteHunter  = &SandboxApp::noteListedHunter;
    host.user        = this;
    return spawnListedUnit(host, spawner, req);
}

void SandboxApp::dropInventoryItem(int bagIndex)
{
    const Entity              body = possessedBody();
    InventoryComponent*       inv  = body.valid() ? world().get<InventoryComponent>(body) : nullptr;
    const TransformComponent* xf   = body.valid() ? world().get<TransformComponent>(body) : nullptr;
    if (!inv || !xf)
        return;
    const ItemStack item = takeItem(*inv, bagIndex);
    if (item.empty())
        return;

    Vector3f forward = m_sceneWorld.camera.GetLook();
    forward.y        = 0.0f;
    if (forward.MagnitudeSqrd() < 1.0e-6f)
        forward = Vector3f{ 0.0f, 0.0f, 1.0f };
    forward.Normalize();
    spawnItemPickup(world(), pins(), assets(), renderer(), m_sceneWorld.physics, item, xf->position + forward + Vector3f{ 0.0f, 0.6f, 0.0f },
                    forward * 2.0f + Vector3f{ 0.0f, 2.0f, 0.0f });
    DE_LOG_INFO("Inventory: dropped {} x{}", item.def->name, item.count);
}




void SandboxApp::onWeaponHitThunk(void* user, const WeaponHit& hit)
{
    if (auto* app = static_cast<SandboxApp*>(user))
        app->m_play.onWeaponHit(hit);
}


void SandboxApp::syncPlayerMode()
{
    const Entity body = possessedBody();
    if (!body.valid() || !world().alive(body))
        return;
    if (!m_godMode && !m_reaperMode)
    {
        if (world().has<Combat::PlayerModeComponent>(body))
            world().remove<Combat::PlayerModeComponent>(body);
        return;
    }
    Combat::PlayerModeComponent* mode = world().get<Combat::PlayerModeComponent>(body);
    if (!mode)
        mode = &world().emplace<Combat::PlayerModeComponent>(body);
    mode->godMode    = m_godMode;
    mode->reaperMode = m_reaperMode;
}














ImpactFxHost SandboxApp::impactHost()
{
    ImpactFxHost host;
    host.world       = &world();
    host.scene       = &m_frame.scene();
    host.renderer    = &renderer();
    host.terrain     = &m_sceneWorld.terrain;
    host.ground      = &m_sceneWorld.ground;
    host.contactGrid = &m_sceneWorld.terrain;
    host.targets     = &m_play.targets();
    return host;
}

bool SandboxApp::deferredDecals()
{
    return impactDecalsReady(impactHost());
}

bool SandboxApp::isStepCue(Entity e, const char* cue)
{
    return impactIsStepCue(impactHost(), e, cue);
}

void SandboxApp::spawnFootmark(const Vector3f& bodyPos, const Vector3f& facing)
{
    Dark::spawnFootmark(impactHost(), bodyPos, facing);
}

void SandboxApp::spawnHunterFootmark(Entity hunter)
{
    Dark::spawnHunterFootmark(impactHost(), hunter);
}

void SandboxApp::spawnWeaponImpact(const WeaponHit& hit)
{
    Dark::spawnWeaponImpact(impactHost(), hit);
}

void SandboxApp::spawnLivingBloodDecal(Entity victim, const Vector3f& point, const Vector3f& hitNormal)
{
    Dark::spawnLivingBloodDecal(impactHost(), victim, point, hitNormal);
}

void SandboxApp::spawnDeathBloodDecal(const Vector3f& point, const Vector3f& hitNormal)
{
    Dark::spawnDeathBloodDecal(impactHost(), point, hitNormal);
}








Entity SandboxApp::findPawn(ClientId owner)
{
    Entity found{};
    world().each<NetworkedComponent>([&](Entity e, NetworkedComponent& nc) {
        if (!found.valid() && nc.prefab == NetPrefab::PlayerPawn && nc.owner == owner)
            found = e;
    });
    return found;
}

void SandboxApp::spawnOwnedPawn(ClientId owner, float offsetX)
{
    if (findPawn(owner).valid())
        return;

    Vector3f pos{ offsetX, 0.0f, 0.0f };
    if (m_demo.cube().valid())
    {
        if (const TransformComponent* xf = world().get<TransformComponent>(m_demo.cube()))
        {
            pos.x = xf->position.x + offsetX;
            pos.z = xf->position.z;
        }
    }
    pos.y = m_sceneWorld.terrain.heightAtWorld(pos.x, pos.z) + 0.5f;

    Entity e = world().createEntity();
    world().emplace<TagComponent>(e, "PlayerPawn");
    world().emplace<TransformComponent>(e, pos, Quaternion::IDENTITY, Vector3f{ 1, 1, 1 });
    attachSandboxCubeModel(world(), pins(), assets(), e, m_demo.cubeModelId());
    if (!network().registerEntity(world(), e, NetPrefab::PlayerPawn, owner, pawnPaletteColor(owner)))
    {
        onEntityRemoved(world(), e, &pins());
        world().destroyEntity(e);
        DE_LOG_ERROR(LogCategory::Networking, "Sandbox: failed to register pawn for client {}", static_cast<unsigned>(owner));
        return;
    }
    if (owner == network().localClientId())
        attachLocalPlayer(e);
    else
        attachReplicaCombat(e);
}

void SandboxApp::ensureLocalCube()
{
    if (m_demo.cube().valid() && world().alive(m_demo.cube()))
        return;

    const float groundY = m_sceneWorld.terrain.heightAtWorld(0.0f, 0.0f) + 0.5f;
    m_demo.cube()              = world().createEntity();
    world().emplace<TagComponent>(m_demo.cube(), "Cube");
    world().emplace<TransformComponent>(m_demo.cube(), Vector3f{ 0.0f, groundY, 0.0f }, Quaternion::IDENTITY, Vector3f{ 1, 1, 1 });
    attachSandboxCubeModel(world(), pins(), assets(), m_demo.cube(), m_demo.cubeModelId());
    if (!network().registerEntity(world(), m_demo.cube(), NetPrefab::Cube))
    {
        onEntityRemoved(world(), m_demo.cube(), &pins());
        world().destroyEntity(m_demo.cube());
        m_demo.cube() = {};
        DE_LOG_ERROR(LogCategory::Networking, "Sandbox: failed to register local cube");
    }
}

bool SandboxApp::onNetSpawn(World& world, Entity e, NetPrefab wirePrefab, uint16_t archetypeIndex, const TransformComponent&, uint32_t, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app || !e.valid())
        return false;
    const NetSpawnResolution spawn = resolveNetSpawnArchetype(wirePrefab, archetypeIndex);
    if (spawn.kind == NetSpawnArchetype::Refused)
        return false;
    const NetPrefab prefab = spawn.prefab;
    const bool      actorModel = spawn.archetype && app->attachReplicaActor(e, *spawn.archetype);
    if (!actorModel && !world.has<ModelComponent>(e))
        attachSandboxCubeModel(world, app->pins(), app->assets(), e, app->m_demo.cubeModelId());
    if (spawn.archetype)
        app->bindReplicaPropBody(e, *spawn.archetype);
    if (prefab == NetPrefab::PlayerPawn)
    {
        const NetworkedComponent* nc = world.get<NetworkedComponent>(e);
        const bool local = nc && nc->owner == app->network().localClientId();
        if (local)
            app->attachLocalPlayer(e);
        else
            app->attachReplicaCombat(e);
    }
    return true;
}

void SandboxApp::onNetDespawn(World& world, Entity e, NetId, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;
    clearPlayerFlashlight(world, e);
    app->m_propDriver.remove(e);
    if (app->m_sceneWorld.physics.isBound(e))
        app->m_sceneWorld.physics.destroyBody(world, e);
    onEntityRemoved(world, e, &app->pins());
    if (app->m_demo.cube() == e)
        app->m_demo.cube() = {};
}

// Client: a replicated archetype whose physics card is dynamic gets a kinematic body here. The host
// simulates it; this body only follows the host pose, so the local player collides with the prop.
void SandboxApp::bindReplicaPropBody(Entity e, const Archetype& archetype)
{
    if (!m_sceneWorld.physics.valid() || !archetype.replicate)
        return;
    std::string file;
    for (const ArchetypeComponent& component : archetype.components)
    {
        if (component.name != "Physics")
            continue;
        const nlohmann::json params = nlohmann::json::parse(component.paramsJson, nullptr, false);
        if (!params.is_discarded() && params.is_object() && params.contains("file") && params["file"].is_string())
            file = params["file"].get<std::string>();
    }
    if (file.empty())
        return;
    const std::filesystem::path path = resolveContentFile(file);
    PhysicsComponent            settings;
    if (path.empty() || !Physics::loadPhysicsSettingsFile(path, settings) || !settings.enabled || settings.mode != PhysicsBodyMode::Dynamic)
        return;
    settings.mode = PhysicsBodyMode::Kinematic;
    if (world().has<PhysicsComponent>(e))
        world().remove<PhysicsComponent>(e);
    world().emplace<PhysicsComponent>(e, std::move(settings));
    const Model* model = nullptr;
    if (const ModelComponent* mc = world().get<ModelComponent>(e))
        model = assets().find<Model>(mc->modelAssetID);
    if (!Physics::bindPhysicsEntity(m_sceneWorld.physics, world(), e, model))
        DE_LOG_WARN(LogCategory::Networking, "Sandbox: replica prop body failed for '{}' #{}", archetype.name, e.id());
}

bool SandboxApp::onNetPhysicsRead(World& world, Entity e, NetPhysicsSample& out, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    return app && sampleReplicatedProp(app->m_sceneWorld.physics, world, e, out);
}

bool SandboxApp::onNetPhysicsApply(World& world, Entity e, NetId, const NetPhysicsState& state, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    return app && app->m_propDriver.setTarget(app->m_sceneWorld.physics, world, e, state);
}

void SandboxApp::onNetPawnDamage(World& world, Entity pawn, const NetPawnDamage& damage, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app || pawn != app->possessedBody())
        return;
    const Entity source = app->network().entityFor(damage.source);
    app->m_play.applyHostHit(fromNetPawnDamage(damage, pawn, world.alive(source) ? source : Entity{}));
}

void SandboxApp::onForwardPawnDamage(World& world, const Combat::DamageEvent& ev, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;
    const NetId source = ev.source.valid() ? app->network().netIdFor(ev.source) : NULL_NET_ID;
    if (!app->network().sendPawnDamage(world, ev.target, toNetPawnDamage(ev, source)))
    {
        DE_LOG_WARN(LogCategory::Networking, "Sandbox: hit on remote pawn #{} not sent", ev.target.id());
        return;
    }
    if (ev.source.valid())
        app->m_play.noteHitOnRemotePawn(ev.target, ev.source, app->network().serverTick());
}

bool SandboxApp::onPlayRemoteAttack(void* user, Entity target, const NetAttackRequest& request)
{
    auto* app = static_cast<SandboxApp*>(user);
    return app && app->network().sendAttackRequest(app->world(), target, request);
}

void SandboxApp::onPlayActorHit(void* user, Entity target, Entity source, const NetHitEvent& hit)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (app && app->network().role() == NetRole::Host)
        app->network().broadcastHitEvent(app->world(), target, source, hit);
}

void SandboxApp::onNetAttackRequest(World&, ClientId from, Entity attacker, Entity target, const NetAttackRequest& request, uint32_t hostTick, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;
    const AttackVerdict verdict = app->m_play.applyRemoteAttack(attacker, target, request, hostTick);
    if (verdict != AttackVerdict::Accepted)
    {
        DE_LOG_INFO(LogCategory::Networking, "Sandbox: client {} attack on #{} refused: {}", static_cast<unsigned>(from), target.id(), attackVerdictName(verdict));
        app->network().sendAttackReject(from, request.seq, static_cast<uint8_t>(verdict));
    }
}

void SandboxApp::onNetAttackReject(World&, uint8_t seq, uint8_t verdict, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (app && app->m_play.rejectPrediction(seq))
        DE_LOG_INFO(LogCategory::Networking, "Sandbox: host refused attack {}: {}", static_cast<unsigned>(seq),
                    verdict == kAttackRejectDropped ? "dropped" : attackVerdictName(static_cast<AttackVerdict>(verdict)));
}

void SandboxApp::onNetHostTick(World&, uint32_t hostTick, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (app)
        app->m_play.recordActorPoses(hostTick);
}

void SandboxApp::onNetPawnVital(World& world, Entity pawn, float hp, void*)
{
    applyPawnVital(world, pawn, hp);
}

void SandboxApp::onPlayPawnVital(void* user, Entity pawn, float hp)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (app)
        app->network().reportPawnVital(app->world(), pawn, hp);
}

void SandboxApp::onNetHitEvent(World&, Entity target, Entity source, const NetHitEvent& hit, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (app)
        app->m_play.playActorHitFeedback(target, source, hit);
}

void SandboxApp::onNetPeer(const NetPeerInfo& info, NetPeerEvent event, void* user)
{
    auto* app = static_cast<SandboxApp*>(user);
    if (!app)
        return;

    if (event == NetPeerEvent::Joined && info.wantsPawn)
        app->spawnOwnedPawn(info.id, 2.0f * static_cast<float>(static_cast<uint8_t>(info.id)));
    else if (event == NetPeerEvent::Left)
    {
        const Entity pawn = app->findPawn(info.id);
        if (pawn.valid())
        {
            app->m_play.forgetRemoteAttacker(pawn);
            app->network().unregisterEntity(app->world(), pawn);
        }
    }
}

void SandboxApp::syncTerrainLod()
{
    const Entity body = possessedBody();
    const TransformComponent* anchor = body.valid() ? world().get<TransformComponent>(body) : nullptr;
    updatePinnedTerrainStream(m_sceneWorld.terrain, m_sceneWorld.camera.GetPosition(), renderer(), m_frame.terrainMaterial(), !body.valid(), anchor);
    if (m_sceneWorld.terrain.heightTexture().valid())
        renderer().setHeightSrv(m_sceneWorld.terrain.heightTexture().cpuHandle());
    if (!flushDirtyWater(m_sceneWorld.water, renderer()))
        DE_LOG_ERROR("SandboxApp: water upload failed");
}

void SandboxApp::createPhysicsWorld()
{
    Physics::PhysicsWorldDesc desc;
    desc.enabled = true;
    desc.gravity = 24.0f;
    if (!m_sceneWorld.physics.create(desc))
    {
        DE_LOG_ERROR(LogCategory::Collision, "SandboxApp: physics world create failed");
        return;
    }

    const HeightMap& coarse = m_sceneWorld.terrain.coarse();
    if (!coarse.valid())
    {
        DE_LOG_WARN(LogCategory::Collision, "SandboxApp: no terrain height map; physics has no ground");
        return;
    }

    m_sceneWorld.physicsGround = bindTerrainGround(m_sceneWorld.physics, m_sceneWorld.terrainCollision, coarse, "SandboxApp");
    if (m_sceneWorld.physicsGround == Physics::kNullPhysicsBody)
        DE_LOG_WARN(LogCategory::Collision, "SandboxApp: terrain height field failed");
}

void SandboxApp::addChaseObstaclesToPhysics()
{
    if (!m_sceneWorld.physics.valid())
        return;

    for (const AABox3f& box : m_chase.cubes())
    {
        Physics::PhysicsBoxDesc desc;
        desc.position    = box.Center();
        desc.halfExtents = box.Extents();
        desc.dynamic     = false;
        desc.friction    = 0.6f;
        if (m_sceneWorld.physics.createBox(desc) == Physics::kNullPhysicsBody)
            DE_LOG_WARN(LogCategory::Collision, "SandboxApp: chase obstacle body failed");
    }
}

void SandboxApp::bindEntityPhysics(Entity e, const char* entityType)
{
    if (!m_sceneWorld.physics.valid() || !e.valid() || !world().alive(e))
        return;

    if (!world().has<PhysicsComponent>(e))
    {
        const EntityMaster master = loadEntityMasterType(entityType);
        if (master.physics.empty())
        {
            DE_LOG_WARN(LogCategory::Collision, "SandboxApp: '{}' has no physics card", entityType);
            return;
        }

        const std::filesystem::path file = resolveContentFile(master.physics);
        PhysicsComponent settings;
        if (file.empty() || !Physics::loadPhysicsSettingsFile(file, settings))
        {
            DE_LOG_WARN(LogCategory::Collision, "SandboxApp: physics card '{}' for '{}' missing or invalid", master.physics, entityType);
            return;
        }
        world().emplace<PhysicsComponent>(e, std::move(settings));
    }

    const Model* model = nullptr;
    if (const ModelComponent* mc = world().get<ModelComponent>(e))
        model = assets().find<Model>(mc->modelAssetID);
    if (!Physics::bindPhysicsEntity(m_sceneWorld.physics, world(), e, model))
        DE_LOG_WARN(LogCategory::Collision, "SandboxApp: physics bind failed for '{}' #{}", entityType, e.id());
}

void SandboxApp::bindCharacterPhysics()
{
    bindEntityPhysics(m_chase.walker(), "player");
    for (int i = 0; i < m_chase.hunterCount(); ++i)
    {
        const Entity e = m_chase.hunterEntity(i);
        if (!world().has<PhysicsComponent>(e))
        {
            DE_LOG_WARN(LogCategory::Collision, "Sandbox: actor #{} has no physics card", e.id());
            continue;
        }
        bindEntityPhysics(e, "actor");
    }
}

float SandboxApp::playerGroundHeight(float x, float z) const
{
    return raisedGroundY(m_sceneWorld.physics, m_sceneWorld.groundIgnore, m_sceneWorld.physicsGround, m_sceneWorld.terrain.heightAtWorld(x, z), x, z, m_play.runtime().groundProbeY);
}

Terrain::GroundContact SandboxApp::groundContactAt(float x, float z) const
{
    return Terrain::groundContactAt(m_sceneWorld.ground, &m_sceneWorld.terrain, x, z);
}

void SandboxApp::onInit()
{
    DE_LOG_INFO("SandboxApp: init");
    m_frame.features.echo.loadChirp();

    m_sceneWorld.ground.loadFromContent();
    skillCatalog().loadFromContent();
    throwableCatalog().loadFromContent();
    m_chase.setGround(&m_sceneWorld.ground);
    registerDefaultActions();
    audio().setMasterVolume(loadMasterVolume(0.85f));

    if (!createSceneTargets())
        return;
    renderer().debugState().decalsEnabled = true;

    {
        SceneRendererDesc sceneDesc{};
        sceneDesc.createAutoExposure     = true;
        sceneDesc.featuresRequired       = true;
        sceneDesc.logTag = "SandboxApp";
        registerCoreFeatures(m_frame.scene().features(), m_frame.scene());
        registerSkyFeatures(m_frame.scene().features(), m_frame.sky());
        registerShadowFeature(m_frame.scene(), m_frame.shadowFeature());
        if (!m_frame.scene().init(renderer(), sceneDesc))
        {
            requestQuit();
            return;
        }
        if (!m_frame.features.create(renderer(), m_frame.scene(), m_frame.composer(), "SandboxApp"))
        {
            m_frame.features.release(m_frame.scene(), m_frame.composer());
            requestQuit();
            return;
        }
        if (!m_frame.water().create(renderer(), "SandboxApp", true))
        {
            requestQuit();
            return;
        }
        if (!m_frame.terrainPipeline().create(renderer().device()))
        {
            DE_LOG_FATAL("SandboxApp: TerrainPipeline create failed");
            requestQuit();
            return;
        }
        m_frame.foliagePipeline().create(renderer().device());
        if (!m_frame.drawList().create(renderer().device()))
            DE_LOG_ERROR(LogCategory::Render, "SandboxApp: instanced mesh pipeline failed; static draws stay immediate");
        if (!m_frame.skinnedInstances().create(renderer().device(), &renderer()))
            DE_LOG_ERROR(LogCategory::Render, "SandboxApp: skinned instancing unavailable; skinned draws stay immediate");
        if (!m_frame.grassPipeline().create(renderer()))
        {
            DE_LOG_ERROR(LogCategory::Render, "SandboxApp: grass pipeline create failed");
            GrassParams grassOff = m_sceneWorld.grassField.params();
            grassOff.enabled     = false;
            m_sceneWorld.grassField.setParams(grassOff);
        }
        m_frame.foliagePrototypes().create(renderer(), assets());
        if (!m_demo.skeletonPipeline().create(renderer().device(), renderer().sceneColorFormat(), false))
            DE_LOG_ERROR(LogCategory::Render, "SandboxApp: skeleton LinePipeline create failed");
        else if (!m_demo.createSkeletonLineBuffers())
            DE_LOG_ERROR(LogCategory::Render, "SandboxApp: skeleton line buffers failed");
    }

    if (!m_frame.particles().create(renderer(), assets()))
        DE_LOG_ERROR("SandboxApp: particle renderer failed");
    if (!m_frame.gpuParticles().create(renderer()))
        DE_LOG_ERROR(LogCategory::Render, "SandboxApp: GPU particle system failed");
    if (!m_frame.leafRenderer().create(renderer(), assets()))
        DE_LOG_ERROR(LogCategory::Render, "SandboxApp: leaf renderer failed");
    if (!m_play.feedback().splats.create(renderer()))
        DE_LOG_ERROR("SandboxApp: blood splat pool failed");
    m_play.feedback().blood.setDesc(playBloodBurstDesc());
    m_play.feedback().blood.stop(true);
    if (!pumpBootFrame())
        return;
    if (!pumpBootFrame())
        return;
    if (!pumpBootFrame())
        return;
    if (!pumpBootFrame())
        return;
    if (!pumpBootFrame())
        return;
    populateMainMenu();
    if (!m_hud.m_menu.create(renderer(), UiAccent::Sandbox))
        DE_LOG_ERROR(LogCategory::Render, "SandboxApp: main menu GPU init failed");
    else if (shouldShowMainMenu(config()))
    {
        m_hud.m_menu.show();
        DE_LOG_INFO("Sandbox: main menu ({} entries), jump-to-level {}", m_hud.m_menu.entries().size(), shouldShowDebugLevelJump(config()) ? "on" : "off");
    }
    if (!m_hud.m_menu.loadSounds(audio(), assets()))
        DE_LOG_WARN(LogCategory::Audio, "SandboxApp: main menu sounds failed");

    if (!m_hud.m_imgui.init(window(), renderer(), "sandbox_imgui.ini", false, UiAccent::Sandbox, false))
        DE_LOG_WARN("SandboxApp: ImGui init failed — Dev Tools (M) disabled");
    else
        m_hud.loadMenuBackground();
    if (!m_hud.m_rml.init(renderer()))
        DE_LOG_WARN("SandboxApp: RmlUi init failed");
    if (!pumpBootFrame())
        return;

    // Menu keys are polled in the main loop, after onInit returns. Load now only
    // when the picker will not be shown (-no-menu, net host, or menu GPU failed).
    prepareBoot(!m_hud.m_menu.visible(), defaultScenePath(sceneFileArg(config())));
    if (!bootSceneLoop())
        return;
}

void SandboxApp::onSplashFinished()
{
    m_play.runtime().spawnAge = 0.0f;
    playMusicCue(world(), audio(), assets(), m_play.cameraEntity(), "music");
}

void SandboxApp::tickLeaves(float dt)
{
    const AssetRef<Model>& treeModel = m_frame.foliagePrototypes().spawnExtentModel(Terrain::FoliageKind::Tree);
    FallingLeafTick        tick;
    tick.field      = &m_sceneWorld.leafField;
    tick.rustle     = &m_sceneWorld.leafRustle;
    tick.terrain    = &m_sceneWorld.terrain;
    tick.foliage    = m_sceneWorld.foliage.empty() ? nullptr : &m_sceneWorld.foliage;
    tick.treeModel  = treeModel ? treeModel.get() : nullptr;
    tick.audio      = &audio();
    tick.assets     = &assets();
    tick.camera     = &m_sceneWorld.camera;
    tick.simSeconds = &m_sceneWorld.leafSimSeconds;
    tick.shedScale  = m_sceneWorld.leafShedScale;
    tick.lake       = m_sceneWorld.water.chunksX() > 0;
    tick.lakeLevel  = m_sceneWorld.water.params().waterLevel;
    stepFallingLeaves(tick, dt);
}

namespace
{
    void fillRmlSettings(RmlSettingsMenu& menu);
}

void SandboxApp::syncRmlFront()
{
    RmlFrontMenu menu;
    menu.show          = m_hud.m_menu.visible() && m_hud.m_menuPage == MainMenuPage::Front;
    menu.loading       = m_hud.m_menu.loading();
    menu.loadingLabel  = m_hud.m_menu.loadingLabel();
    menu.title         = m_hud.m_menu.title();
    const float viewH  = static_cast<float>(renderer().height());
    const float dpi    = viewH > 1.0f ? viewH / 1080.0f : 1.0f;
    menu.dpi           = dpi > 0.1f ? dpi : 1.0f;
    if (const MainMenuEntry* selected = m_hud.m_menu.selected())
        menu.selectedId = selected->id;
    if (menu.show)
    {
        const std::vector<MainMenuEntry>& entries = m_hud.m_menu.entries();
        menu.rows.reserve(entries.size());
        for (const MainMenuEntry& entry : entries)
        {
            RmlFrontRow row;
            row.id    = entry.id;
            row.level = entry.role == MainMenuRole::Level;
            if (row.level)
            {
                row.title = entry.title.empty() ? entry.id : entry.title;
                for (char& c : row.title)
                {
                    if (c >= 'a' && c <= 'z')
                        c = static_cast<char>(c - 'a' + 'A');
                }
            }
            else
            {
                row.title    = entry.title;
                row.subtitle = entry.subtitle;
            }
            menu.rows.push_back(std::move(row));
        }
    }
    m_hud.m_rml.presentFront(menu);

    RmlSettingsMenu settings;
    settings.show         = m_hud.m_menu.visible() && m_hud.m_menuPage == MainMenuPage::Settings;
    settings.loading      = m_hud.m_menu.loading();
    settings.dpi          = menu.dpi;
    settings.title        = m_hud.m_menu.title();
    settings.masterVolume = audio().masterVolume();
    if (settings.show)
        fillRmlSettings(settings);
    m_hud.m_rml.presentSettings(settings);
    m_hud.m_rml.presentCredits(m_hud.m_menu.visible() && m_hud.m_menuPage == MainMenuPage::Credits, menu.dpi);

    RmlPauseMenu pause;
    pause.show = m_sceneStarted && m_play.simPaused() && !m_hud.m_menu.visible() && !m_movie.blocksWorld();
    pause.dpi  = menu.dpi;
    m_hud.m_rml.presentPause(pause);

    RmlStealthHud stealth;
    stealth.show = m_sceneStarted && !m_hud.m_menu.visible() && !m_movie.blocksWorld();
    stealth.dpi  = menu.dpi;
    if (stealth.show)
        m_hud.fillStealthHud(stealth);
    m_hud.m_rml.presentStealth(stealth);
}

namespace
{

    void fillRmlSettings(RmlSettingsMenu& menu)
    {
        static Dark::ControlGuide guide;
        static bool               ready  = false;
        static bool               logged = false;
        if (!ready)
        {
            Dark::ControlGuide next;
            if (Dark::loadSandboxControlGuide(next))
            {
                guide = std::move(next);
                ready = true;
            }
            else if (!logged)
            {
                logged = true;
                DE_LOG_ERROR(Dark::LogCategory::Input, "Settings: could not load the control lists");
            }
        }
        menu.controlsLoaded = ready;
        if (!ready)
            return;
        menu.game.reserve(guide.game.size());
        menu.engine.reserve(guide.engine.size());
        for (const Dark::ControlRow& row : guide.game)
            menu.game.push_back(RmlControlRow{ row.keys, row.what });
        for (const Dark::ControlRow& row : guide.engine)
            menu.engine.push_back(RmlControlRow{ row.keys, row.what });
    }

} // namespace

void SandboxApp::applyRmlFrontInput()
{
    if (!m_hud.m_rml.frontActive())
        return;
    const RmlFrontEvent event = m_hud.m_rml.pollFront();
    if (m_hud.m_menu.loading())
        return;
    const std::string& id = !event.activateId.empty() ? event.activateId : event.focusId;
    if (!id.empty())
    {
        const std::vector<MainMenuEntry>& entries = m_hud.m_menu.entries();
        for (size_t i = 0; i < entries.size(); ++i)
        {
            if (entries[i].id == id)
            {
                m_hud.m_menu.moveTo(i);
                break;
            }
        }
    }
    if (event.activate)
        m_hud.m_menu.confirm();
    else if (event.cancel)
    {
        if (m_sceneStarted)
            m_hud.m_menu.hide();
        else
            m_hud.m_menu.quit();
    }
}

void SandboxApp::applyRmlSettingsInput()
{
    if (!m_hud.m_rml.settingsActive())
        return;
    const RmlSettingsEvent event = m_hud.m_rml.pollSettings();
    if (m_hud.m_menu.loading())
        return;
    if (event.volumeChanged)
        audio().setMasterVolume(event.masterVolume);

    static float savedVolume = -1.0f;
    if (savedVolume < 0.0f)
        savedVolume = audio().masterVolume();
    const float delta = audio().masterVolume() - savedVolume;
    const float gap   = delta < 0.0f ? -delta : delta;
    if (!input().mouseDown(Dark::MouseButton::Left) && gap > 0.0001f)
    {
        // A failed write is remembered as this value so the menu does not retry every frame.
        (void)Dark::saveMasterVolume(audio().masterVolume());
        savedVolume = audio().masterVolume();
    }
    if (event.back || event.cancel)
        m_hud.m_menuPage = MainMenuPage::Front;
}

void SandboxApp::applyRmlCreditsInput()
{
    if (!m_hud.m_rml.creditsActive())
        return;
    const RmlCreditsEvent event = m_hud.m_rml.pollCredits();
    if (m_hud.m_menu.loading())
        return;
    if (event.cancel)
        m_hud.m_menuPage = MainMenuPage::Front;
}

void SandboxApp::applyRmlPauseInput()
{
    if (!m_hud.m_rml.pauseActive())
        return;
    const RmlPauseEvent event = m_hud.m_rml.pollPause();
    if (event.resume)
    {
        m_play.setSimPaused(false);
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
        RmlPauseMenu hidden;
        hidden.dpi = window().dpiScale();
        m_hud.m_rml.presentPause(hidden);
        DE_LOG_INFO("Sandbox: gameplay paused = {}", m_play.simPaused());
    }
    else if (event.step)
    {
        m_play.requestSimStep();
        playSoundCue(world(), audio(), assets(), m_play.cameraEntity(), "click", true);
    }
}

void SandboxApp::onUpdate(float dt)
{
    syncRmlFront();
    m_hud.m_rml.update(renderer(), input(), m_hud.m_imgui.isReady() && m_hud.m_imgui.wantCaptureMouse(),
        m_hud.m_imgui.isReady() && m_hud.m_imgui.wantCaptureKeyboard(), dt);
    m_movie.tick(dt);
    tickMovieCues(world(), m_movie, possessedBody());
    if (m_movie.takeBeganBlocking())
    {
        audio().stopMusic();
        audio().stopClipVoices();
    }

    m_frameDt = dt;
    const bool menuFrame = m_hud.m_menu.visible();
    m_simReady = false;
    m_simHeld  = false;
    m_simDt    = dt;
    handleRuntimeCommands(dt, !menuFrame);
    if (!m_simReady && !menuFrame)
        m_simDt = m_play.scaleDt(dt);
    if (m_movie.takeBeganBlocking())
    {
        audio().stopMusic();
        audio().stopClipVoices();
    }
    if (menuFrame || m_hud.m_menu.visible())
    {
        m_sceneWorld.leafRustle.stopAll(audio());
        m_save.service(world());
        audio().setWorldHeld(m_play.simPaused());
        return;
    }
    if (!m_sceneStarted)
    {
        m_sceneWorld.leafRustle.stopAll(audio());
        audio().setWorldHeld(m_play.simPaused());
        return;
    }
    const bool talkHold = m_dialogue.locksWorld() || m_movie.blocksWorld();
    if (talkHold)
    {
        // This conversation or movie waits. Pawns and barks stay where they are.
        // Wind and the other clocks still take the scaled step unless pause is holding them.
    }
    else if (!m_simHeld)
    {
        syncPlayerMode();
        m_sceneWorld.cloudTime += m_simDt;
        m_sceneWorld.env.tick(m_simDt);
        m_sceneWorld.water.tick(m_simDt);
        bindPlayFeedback();
        tickPlayMuzzle(m_play.feedback(), m_simDt);
        m_play.tickSimulation(m_simDt);
        updateQuest(m_simDt);
        if (m_hud.m_defenseTextLeft > 0.0f)
        {
            m_hud.m_defenseTextLeft -= m_simDt;
            if (m_hud.m_defenseTextLeft < 0.0f)
                m_hud.m_defenseTextLeft = 0.0f;
        }
        m_play.feedback().blood.update(m_simDt);
        m_frame.gpuParticles().applyIntegratorFallback(world(), renderer().debugState().gpuParticles);
        tickParticleEmitters(world(), m_simDt);
        m_frame.gpuParticles().prepare(world(), m_simDt);
        m_demo.updateWiggleAnim();
        tickAnimGraphs(world(), assets(), m_simDt);
        m_play.tickHeldItems();
        tickLeaves(m_simDt);
        m_play.consumeSimStep();
    }
    else
    {
        m_sceneWorld.leafRustle.stopAll(audio());
    }
    if (!m_movie.blocksWorld() && !m_simHeld)
        m_dialogue.tick(m_simDt);
    m_save.service(world());
    m_sceneWorld.water.updateLod(m_sceneWorld.camera.GetPosition(), &renderer());
    syncTerrainLod();
    if (!m_simHeld)
    {
        m_sceneWorld.windClock.tick(m_simDt);
        if (const Entity body = possessedBody(); body.valid())
        {
            float             x = 0.0f;
            float             z = 0.0f;
            GrassPlayerSample sample;
            if (fillGrassPlayerSample(world(), body, x, z, sample))
                m_sceneWorld.grassField.update(m_sceneWorld.terrain, x, z, m_sceneWorld.windClock.time, m_sceneWorld.water.params().waterLevel, sample);
        }
        if (!m_movie.blocksWorld())
            tickSoundEmitters(world(), audio(), assets());
        m_frame.scene().tickDecals(world(), m_simDt, &healthDecalLife());
    }
    if (!m_movie.blocksWorld())
        syncPlayerFlashlight(world(), possessedBody(), m_sceneWorld.camera.GetPosition(), m_sceneWorld.camera.GetLook(), m_sceneWorld.camera.GetRight(), m_sceneWorld.camera.GetUp(), m_play.runtime().offhand.lightOn);

    setViewAudioListener(audio(), m_sceneWorld.camera, &world(), possessedBody(), skillCatalog().enabled());
    audio().setWorldHeld(m_play.simPaused());
}







void SandboxApp::onRender()
{
    syncRmlFront();
    m_frame.render();
}

void SandboxApp::onShutdown()
{
    // Join MovieDecode before the device and stopAll. LoadingScreen closes later.
    m_movie.close();
    jobs().shutdown();
    resetMovieCues(world());
    m_play.guardVoice().stop();
    network().shutdown();
    renderer().waitForGpu();
    m_frame.foliagePipeline().destroy();
    m_frame.grassPipeline().destroy();
    m_hud.m_menu.shutdown(renderer());
    m_frame.terrainPipeline() = TerrainPipeline{};
    m_frame.water().release();
    m_frame.features.release(m_frame.scene(), m_frame.composer());
    m_frame.scene().shutdown();
    m_hud.m_rml.shutdown(renderer());
    m_hud.m_imgui.shutdown(renderer());
    m_hud.m_menuBackground   = Dark::Texture2D{};
    m_hud.m_menuBackgroundId = 0;
    m_sceneWorld.water = WaterWorld{};
    m_frame.terrainMaterial() = TerrainMaterial{};
    Physics::destroyFoliageCollision(m_sceneWorld.physics, m_sceneWorld.foliageCollision);
    m_sceneWorld.physics.destroy();
    m_sceneWorld.physicsGround = Physics::kNullPhysicsBody;
    m_sceneWorld.terrainCollision.forget();
    m_sceneWorld.terrain.clear();
    audio().stopAll();
    if (WeaponLoadout* w = localWeapons())
    {
        w->projectile().setAudio(nullptr, nullptr);
        w->clear();
    }
    m_frame.gpuParticles().destroy(renderer());
    m_frame.particles().destroy(renderer());
    m_frame.leafRenderer().destroy(renderer());
    m_play.feedback().splats.destroy(renderer());
    DE_LOG_INFO("SandboxApp: shutdown");
}

// Frame capture (render graph Phase 0 baselines). The world is held with the gameplay pause so
// frame N is the same image on every run, and the preset is re-applied after each update so
// the fly camera, input and fades cannot move it.
bool SandboxApp::captureSceneReady() const
{
    return m_sceneStarted && !m_bootPolling && m_bootSlice == BootSlice::Done && !m_hud.m_menu.visible();
}

uint32_t SandboxApp::capturePassSequenceFailures() const
{
    return hostPassSequenceFailures();
}

void SandboxApp::applyCapturePreset(const CapturePreset& preset, bool firstFrame)
{
    if (firstFrame)
    {
        m_play.setSimPaused(true);
        m_showDevTools        = false;
        m_showInventory       = false;
        m_showProfiler        = false;
        m_hud.m_showJournal   = false;
        m_hud.m_showUpgrades  = false;
        m_vision.camouflage    = preset.camouflage;
        m_vision.nightSightOn  = preset.vision == CaptureVision::NightSight;
        m_vision.infraredOn    = preset.vision == CaptureVision::Infrared;
        m_vision.ultravioletOn = preset.vision == CaptureVision::Ultraviolet;
        m_vision.echoOn        = preset.vision == CaptureVision::Echo;
        m_vision.echoHaveChirp = false;
        m_vision.echoCapture   = m_vision.echoOn;
        m_frame.scene().discardTemporalHistory();
    }

    Vector3f eye{ preset.eye[0], preset.eye[1], preset.eye[2] };
    Vector3f target{ preset.target[0], preset.target[1], preset.target[2] };
    if (preset.anchor == CaptureAnchor::Player)
    {
        const Entity body = possessedBody();
        if (const TransformComponent* xf = body.valid() ? world().get<TransformComponent>(body) : nullptr)
        {
            eye    = eye + xf->position;
            target = target + xf->position;
        }
        else if (firstFrame)
            DE_LOG_WARN(LogCategory::Render, "Frame capture: preset '{}' is player-anchored but there is no possessed body; using world positions", preset.name);
    }
    const float waterLevel = m_sceneWorld.water.params().waterLevel;
    if (preset.underwater)
    {
        // Heights are relative to the water surface, whatever the anchor.
        eye.y    = preset.eye[1] + waterLevel;
        target.y = preset.target[1] + waterLevel;
    }

    Camera3D& camera = m_sceneWorld.camera;
    if (preset.fovYDegrees > 0.0f)
        camera.SetLens(preset.fovYDegrees * (Math::Pi / 180.0f), camera.GetAspect(), camera.GetNearZ(), camera.GetFarZ());
    camera.LookAt(eye, target, Vector3f::Y_AXIS);
    if (auto* xf = world().get<TransformComponent>(m_play.cameraEntity()))
        xf->position = camera.GetPosition();

    const float amount     = preset.visionAmount;
    m_vision.nightSight    = preset.vision == CaptureVision::NightSight ? amount : 0.0f;
    m_vision.infrared      = preset.vision == CaptureVision::Infrared ? amount : 0.0f;
    m_vision.ultraviolet   = preset.vision == CaptureVision::Ultraviolet ? amount : 0.0f;
    m_vision.echo          = preset.vision == CaptureVision::Echo ? amount : 0.0f;
    if (preset.vision == CaptureVision::Echo)
        m_vision.echoChirpAge = preset.echoAgeSeconds;
    m_vision.camouflage = preset.camouflage;
    if (preset.underwater)
        m_play.runtime().underAmount = underwaterAmount(true, eye.y, waterLevel);
}
