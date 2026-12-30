#include "Sandbox2DApp.h"
#include "Core/PathText.h"

#include "Sandbox2DGame/Sandbox2DSim.h"
#include "Sandbox2DGame/Sandbox2DCamera.h"

#include "Audio/MasterVolumePref.h"
#include "ContentDb/ArchetypeParams.h"
#include "ContentDb/ArchetypeNet.h"
#include "Core/EntityPins.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "Gameplay/Coin.h"
#include "Math/AABox2f.h"
#include "Math/MathHelper.h"
#include "Math/Matrix4f.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Network/NetTypes.h"
#include "Render/MeshGen.h"
#include "Render/DescriptorRingHeap.h"
#include "Render/Profile.h"
#include "Scene/EntityInput.h"
#include "Scene/SceneCatalog.h"
#include "Scene/SceneFile.h"
#include "Sprite/SpriteSheet.h"

#include <cmath>
#include <filesystem>
#include <vector>

using namespace Dark;
using namespace Math;
using namespace Collision;

namespace
{

void copyMatrix(float dst[16], const Matrix4f& m)
{
    m.store(dst);
}

bool createChecker(
    Renderer& renderer,
    Texture2D& out,
    uint8_t r0, uint8_t g0, uint8_t b0,
    uint8_t r1, uint8_t g1, uint8_t b1,
    uint32_t size = 32,
    uint32_t cell = 8)
{
    std::vector<uint8_t> px(static_cast<size_t>(size) * size * 4u);
    for (uint32_t y = 0; y < size; ++y)
    {
        for (uint32_t x = 0; x < size; ++x)
        {
            const bool alt = ((x / cell) + (y / cell)) & 1u;
            const size_t i = (static_cast<size_t>(y) * size + x) * 4u;
            px[i + 0] = alt ? r1 : r0;
            px[i + 1] = alt ? g1 : g0;
            px[i + 2] = alt ? b1 : b0;
            px[i + 3] = 255;
        }
    }
    return out.createFromRGBA(renderer, px.data(), size, size, size * 4u, Dark::Color::TextureUsage::Hud);
}

AABox2f playerBounds(const Vector2f& pos, const Vector2f& half)
{
    return AABox2f::FromCenterExtents(pos, half);
}

void unpackRgba8(uint32_t rgba, float out[4])
{
    out[0] = static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f;
    out[3] = static_cast<float>(rgba & 0xFFu) / 255.0f;
}

float facingFromRotation(const Quaternion& q)
{
    const Vector3f right = q.Rotate(Vector3f::X_AXIS);
    return right.x >= 0.0f ? 1.0f : -1.0f;
}

Quaternion rotationFromFacing(float facing)
{
    return Quaternion::FromAxisAngle(Vector3f::Y_AXIS, facing < 0.0f ? Pi : 0.0f);
}

} // namespace

Sandbox2DApp::Sandbox2DApp(const AppConfig& config)
    : Application(config)
    , m_sim(std::make_unique<Sandbox2DSim>())
{
}

Sandbox2DApp::~Sandbox2DApp() = default;

void Sandbox2DApp::registerActions()
{
    ActionMap& a = input().actions();
    a.clear();

    // App commands first. The player2d file loads second and replaces any action it names.
    if (!applySandbox2dInputFile(a))
        DE_LOG_ERROR(LogCategory::Input, "Sandbox2D: sandbox2d input file was not applied");

    if (!applyPlayer2dInputFile(a))
        DE_LOG_ERROR(LogCategory::Input, "Sandbox2D: player2d input file was not applied");

    DE_LOG_INFO(
        "Sandbox2D: move(A/D / arrows / LS / D-pad) jump(Space/W / A/B) fly(WASD in forward scroll) reset(R/Y) debug(F1/Start) quit(Esc/Back)");
    DE_LOG_INFO(LogCategory::Networking, "Sandbox2D net: F5 host :26160  F6 join 127.0.0.1:26160  F4 disconnect  F10 visual debugger");
}

uint32_t Sandbox2DApp::coinCount()
{
    uint32_t n = 0;
    world().each<CoinComponent>([&](Entity, CoinComponent&) { ++n; });
    return n;
}

bool Sandbox2DApp::tryLoadLevel(const std::filesystem::path& path)
{
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec) || ec)
        return false;

    SceneFileData data{};
    std::string err;
    if (!loadSceneFromJson(path, data, &err))
    {
        if (!err.empty())
            DE_LOG_WARN("Sandbox2D: scene load skipped — {}", err);
        return false;
    }
    if (data.mode == SceneMode::Scene2D)
    {
        m_worldMin = data.worldMin;
        m_worldMax = data.worldMax;
    }
    return sandbox2dApplyLevel(*m_sim, world(), network(), pins(), data);
}

void Sandbox2DApp::clearLevel()
{
    sandbox2dClearLevel(*m_sim, world(), network(), pins());
    m_levelReady = false;
    releaseUnreferencedAssets();
}

void Sandbox2DApp::finishEnteredLevel(const MainMenuEntry& entry, bool loaded)
{
    m_loadedScenePath = loaded ? entry.path : std::filesystem::path{};
    if (!sandbox2dCreatePhysics(*m_sim))
    {
        DE_LOG_ERROR("Sandbox2D: physics init failed");
        requestQuit();
        return;
    }
    resetPlayer();
    m_worldMin = m_sim->worldMin;
    m_worldMax = m_sim->worldMax;
    if (scene2dForwardScroll(m_sim->scroll))
    {
        Vector2f cam{};
        sandbox2dBeginForwardCamera(cam, m_scrollAxisPos, m_sim->player.pos, m_sim->scroll, m_camera.GetVisibleWidth(), m_camera.GetVisibleHeight(), m_worldMin,
                                    m_worldMax);
        m_camera.SetPosition(cam);
    }
    else
        m_camera.SetPosition(m_sim->player.pos.x, m_sim->player.pos.y + 1.0f);
    m_sim->score = 0;
    registerLevelEntities();
    createLocalPlayerEntity();
    m_levelReady = true;
    m_menu.hide();
    DE_LOG_INFO("Sandbox2D: entered '{}'", entry.title);
}

void Sandbox2DApp::pollPendingLevel()
{
    if (!m_levelLoadPending)
        return;

    SceneLoadResult result;
    const bool terminal = pollSceneLoad(jobs(), m_levelLoadGeneration, result);
    if (!terminal && result.status == JobStatus::NotReady)
        return;

    m_levelLoadPending = false;
    const bool ok = terminal && result.status == JobStatus::Ok;
    if (!ok && !result.error.empty())
        DE_LOG_WARN("Sandbox2D: scene load skipped — {}", result.error);

    clearLevel();
    bool loaded = false;
    if (ok)
    {
        if (result.scene.mode == SceneMode::Scene2D)
        {
            m_worldMin = result.scene.worldMin;
            m_worldMax = result.scene.worldMax;
        }
        loaded = sandbox2dApplyLevel(*m_sim, world(), network(), pins(), result.scene);
    }
    if (!loaded)
        sandbox2dBuildLevel(*m_sim, world(), network(), pins());
    finishEnteredLevel(m_pendingEntry, loaded);
}

void Sandbox2DApp::enterScene(const MainMenuEntry& entry)
{
    if (entry.kind == MainMenuKind::Quit)
        return;

    if (m_levelLoadPending && entry.kind == MainMenuKind::Scene && entry.path == m_pendingEntry.path)
        return;

    if (m_levelReady && !m_levelLoadPending)
    {
        if (entry.kind == MainMenuKind::BuiltIn && m_loadedScenePath.empty())
        {
            m_menu.hide();
            return;
        }
        if (entry.kind == MainMenuKind::Scene && !entry.path.empty() && entry.path == m_loadedScenePath)
        {
            m_menu.hide();
            return;
        }
    }

    if (entry.kind == MainMenuKind::Scene && !entry.path.empty()
        && config().asyncSceneLoad && acceptJobPath(assets(), entry.path))
    {
        const uint64_t generation = ++m_levelGeneration;
        SceneLoadRequest request;
        request.path       = entry.path;
        request.generation = generation;
        if (enqueueSceneLoad(jobs(), assets(), request))
        {
            m_pendingEntry         = entry;
            m_levelLoadPending     = true;
            m_levelLoadGeneration  = generation;
            if (m_menu.visible())
                m_menu.setLoading(entry.title);
            return;
        }
    }

    m_levelLoadPending = false;
    clearLevel();
    bool loaded = false;
    if (entry.kind == MainMenuKind::Scene && !entry.path.empty())
        loaded = tryLoadLevel(entry.path);
    if (!loaded)
        sandbox2dBuildLevel(*m_sim, world(), network(), pins());
    finishEnteredLevel(entry, loaded);
}

void Sandbox2DApp::startDefaultScene()
{
    if (const MainMenuEntry* e = m_menu.selected(); e && e->kind != MainMenuKind::Quit)
    {
        enterScene(*e);
        return;
    }

    const auto scenes = listSceneFiles(SceneMode::Scene2D);
    if (const SceneFileInfo* def = findSceneByFileName(scenes, "level2d.json"))
    {
        MainMenuEntry e{};
        e.kind  = MainMenuKind::Scene;
        e.id    = def->fileName;
        e.title = def->displayName;
        e.path  = def->path;
        enterScene(e);
        return;
    }
    if (!scenes.empty())
    {
        MainMenuEntry e{};
        e.kind  = MainMenuKind::Scene;
        e.id    = scenes[0].fileName;
        e.title = scenes[0].displayName;
        e.path  = scenes[0].path;
        enterScene(e);
        return;
    }

    MainMenuEntry builtin{};
    builtin.kind  = MainMenuKind::BuiltIn;
    builtin.id    = "builtin";
    builtin.title = "Play";
    enterScene(builtin);
}

void Sandbox2DApp::populateMainMenu()
{
    m_menu.clearEntries();
    m_menu.setTitle(config().hostName ? config().hostName : "Sandbox2D");
    m_menu.setAccent(UiAccent::Sandbox2D);
    const auto scenes = listSceneFiles(SceneMode::Scene2D);
    if (scenes.empty())
        m_menu.addBuiltIn("builtin", "Play", "Procedural level");
    else
    {
        for (const SceneFileInfo& s : scenes)
            m_menu.addScene(s.fileName, s.displayName, s.path, s.fileName);
    }
    m_menu.addQuit();
    m_menu.selectById("level2d.json");
}

void Sandbox2DApp::resetPlayer()
{
    sandbox2dResetPlayer(*m_sim, world(), &network(), m_playerEntity);
    m_playerAnim.play("idle", true);
}

void Sandbox2DApp::registerLevelEntities()
{
    NetPrefab platformPrefab = NetPrefab::Platform;
    uint16_t platformIndex = 0;
    if (!archetypeNetRegistration("core:platform", platformPrefab, platformIndex))
    {
        platformPrefab = NetPrefab::Platform;
        platformIndex  = 0;
    }

    for (Sandbox2DPlatform& p : m_sim->platforms)
    {
        if (p.entity.valid() && world().alive(p.entity) && world().has<NetworkedComponent>(p.entity))
            continue;

        Entity e = world().createEntity();
        const Vector2f c = p.box.Center();
        const Vector2f s = p.box.Size();
        TransformComponent xf{};
        xf.position = Vector3f(c.x, c.y, 0.0f);
        xf.scale    = Vector3f(s.x, s.y, 1.0f);
        world().emplace<TagComponent>(e, "Platform");
        world().emplace<TransformComponent>(e, xf);
        if (!network().registerEntity(world(), e, platformPrefab, ClientId::Host, 0xFFFFFFFFu, platformIndex))
        {
            onEntityRemoved(world(), e, &pins());
            world().destroyEntity(e);
            DE_LOG_WARN(LogCategory::Networking, "Sandbox2D: failed to register platform");
            continue;
        }
        if (NetworkedComponent* nc = world().get<NetworkedComponent>(e))
            nc->replicateTransform = false;
        p.entity = e;
    }

    std::vector<Entity> coins;
    world().each<CoinComponent>([&](Entity e, CoinComponent&) { coins.push_back(e); });
    for (Entity e : coins)
    {
        if (e.valid() && world().alive(e) && world().has<NetworkedComponent>(e))
            continue;
        std::string coinId = "core:coin";
        if (const ArchetypeParamsComponent* params = world().get<ArchetypeParamsComponent>(e))
        {
            if (!params->archetype.empty())
                coinId = params->archetype;
        }
        NetPrefab coinPrefab = NetPrefab::Coin;
        uint16_t coinIndex = 0;
        if (!archetypeNetRegistration(coinId, coinPrefab, coinIndex))
        {
            coinPrefab = NetPrefab::Coin;
            coinIndex  = 0;
        }
        if (!network().registerEntity(world(), e, coinPrefab, ClientId::Host, 0xFFFFFFFFu, coinIndex))
        {
            onEntityRemoved(world(), e, &pins());
            world().destroyEntity(e);
            DE_LOG_WARN(LogCategory::Networking, "Sandbox2D: failed to register coin");
            continue;
        }
        if (NetworkedComponent* nc = world().get<NetworkedComponent>(e))
            nc->replicateTransform = false;
    }
}

void Sandbox2DApp::createLocalPlayerEntity()
{
    if (m_playerEntity.valid() && world().alive(m_playerEntity))
        return;

    Entity e = world().createEntity();
    TransformComponent xf{};
    xf.position = Vector3f(m_sim->player.pos.x, m_sim->player.pos.y, 0.0f);
    xf.rotation = rotationFromFacing(m_sim->player.facing);
    world().emplace<TagComponent>(e, "Player2D");
    world().emplace<TransformComponent>(e, xf);
    if (!network().registerEntity(world(), e, NetPrefab::Player2D, ClientId::Host, pawnPaletteColor(ClientId::Host)))
    {
        onEntityRemoved(world(), e, &pins());
        world().destroyEntity(e);
        DE_LOG_ERROR(LogCategory::Networking, "Sandbox2D: failed to register local Player2D");
        return;
    }
    m_playerEntity = e;
}

void Sandbox2DApp::unregisterIdleReplicas()
{
    std::vector<Entity> stale;
    world().each<NetworkedComponent>([&](Entity e, NetworkedComponent& nc) {
        if (nc.netId == NULL_NET_ID)
            stale.push_back(e);
    });
    for (Entity e : stale)
        network().unregisterEntity(world(), e);
}

void Sandbox2DApp::restoreLocalLevel()
{
    m_remotePawns.clear();
    m_playerEntity = {};
    MainMenuEntry e{};
    if (!m_loadedScenePath.empty())
    {
        e.kind  = MainMenuKind::Scene;
        e.id    = pathUtf8(m_loadedScenePath.filename());
        e.title = e.id;
        e.path  = m_loadedScenePath;
    }
    else
    {
        e.kind  = MainMenuKind::BuiltIn;
        e.id    = "builtin";
        e.title = "Play";
    }
    enterScene(e);
}

Entity Sandbox2DApp::findPawn(ClientId owner)
{
    Entity found{};
    world().each<NetworkedComponent>([&](Entity e, NetworkedComponent& nc) {
        if (!found.valid() && nc.prefab == NetPrefab::Player2D && nc.owner == owner)
            found = e;
    });
    return found;
}

void Sandbox2DApp::spawnOwnedPawn(ClientId owner, float offsetX)
{
    if (findPawn(owner).valid())
        return;

    const Vector2f pos(m_sim->spawn.x + offsetX, m_sim->spawn.y);
    Entity e = world().createEntity();
    TransformComponent xf{};
    xf.position = Vector3f(pos.x, pos.y, 0.0f);
    world().emplace<TagComponent>(e, "Player2D");
    world().emplace<TransformComponent>(e, xf);
    const uint32_t color = pawnPaletteColor(owner);
    if (!network().registerEntity(world(), e, NetPrefab::Player2D, owner, color))
    {
        onEntityRemoved(world(), e, &pins());
        world().destroyEntity(e);
        DE_LOG_ERROR(LogCategory::Networking, "Sandbox2D: failed to register pawn for client {}", static_cast<unsigned>(owner));
        return;
    }

    if (owner == ClientId::Host)
    {
        m_playerEntity = e;
        m_sim->player.pos   = pos;
        return;
    }

    RemotePawn rp{};
    rp.entity      = e;
    rp.colorRgba8  = color;
    m_remotePawns.push_back(rp);
}

bool Sandbox2DApp::ensureClientPhysics()
{
    if (network().role() != NetRole::Client)
        return b2World_IsValid(m_sim->physWorld);
    if (!network().localPawn().valid())
        return false;
    if (b2Body_IsValid(m_sim->playerBody))
        return true;

    if (const TransformComponent* xf = world().get<TransformComponent>(network().localPawn()))
    {
        m_sim->spawn       = Vector2f(xf->position.x, xf->position.y);
        m_sim->player.pos  = m_sim->spawn;
        m_sim->player.facing = facingFromRotation(xf->rotation);
    }
    return sandbox2dCreatePhysics(*m_sim);
}

void Sandbox2DApp::handleNetHotkeys()
{
    if (input().actionPressed("net_host"))
    {
        if (network().host(kNetDefaultPort))
            DE_LOG_INFO(LogCategory::Networking, "Sandbox2D: hosting on port {}", kNetDefaultPort);
    }
    if (input().actionPressed("net_join"))
    {
        Address addr{};
        addr.port = kNetDefaultPort;
        parseIPv4("127.0.0.1", addr);
        if (network().join(addr))
            DE_LOG_INFO(LogCategory::Networking, "Sandbox2D: joining 127.0.0.1:{}", kNetDefaultPort);
    }
    if (input().actionPressed("net_disconnect"))
    {
        network().disconnect();
        DE_LOG_INFO(LogCategory::Networking, "Sandbox2D: disconnect");
    }
    if (input().actionPressed("debug_listen"))
    {
        if (debug().isListening())
        {
            debug().shutdown();
            DE_LOG_INFO(LogCategory::Debug, "Sandbox2D: Visual Debugger listen stopped");
        }
        else if (debug().listen(kDebugDefaultPort))
            DE_LOG_INFO(LogCategory::Debug, "Sandbox2D: Visual Debugger listening TCP {}", debug().boundAddress().port);
        else
            DE_LOG_ERROR(LogCategory::Debug, "Sandbox2D: Visual Debugger listen failed");
    }
}

void Sandbox2DApp::applyNetRole()
{
    const NetRole role = network().role();
    if (role != m_netRole)
    {
        DE_LOG_INFO(
            LogCategory::Networking,
            "Sandbox2D: role {} peers {} rtt {:.1f}ms pkts in/out {}/{}",
            netRoleName(role),
            network().peerCount(),
            network().rttMs(network().localClientId()),
            network().packetsIn(),
            network().packetsOut());

        if (role == NetRole::Client)
            sandbox2dDestroyPhysics(*m_sim);
        else if (role == NetRole::Idle && m_netRole == NetRole::Client)
            restoreLocalLevel();

        m_netRole = role;
    }

    if (role == NetRole::Client)
        unregisterIdleReplicas();

    if (role == NetRole::Host && !network().localPawn().valid())
        spawnOwnedPawn(ClientId::Host, 0.0f);

    if (role == NetRole::Client)
        ensureClientPhysics();
}

bool Sandbox2DApp::onNetSpawn(World& world, Entity e, NetPrefab wirePrefab, uint16_t archetypeIndex, const TransformComponent& xf, uint32_t colorRgba8, void* user)
{
    auto* app = static_cast<Sandbox2DApp*>(user);
    if (!app || !e.valid())
        return false;
    const NetSpawnResolution spawn = resolveNetSpawnArchetype(wirePrefab, archetypeIndex);
    if (spawn.kind == NetSpawnArchetype::Refused)
        return false;
    const NetPrefab prefab = spawn.prefab;

    if (prefab == NetPrefab::Platform)
    {
        Sandbox2DPlatform p;
        p.box = AABox2f::FromCenterExtents(
            Vector2f(xf.position.x, xf.position.y),
            Vector2f(0.5f * std::fabs(xf.scale.x), 0.5f * std::fabs(xf.scale.y)));
        p.entity = e;
        app->m_sim->platforms.push_back(p);
        sandbox2dAddPlatformBody(*app->m_sim, app->m_sim->platforms.back());
        return true;
    }
    if (prefab == NetPrefab::Coin)
    {
        if (!world.has<CoinComponent>(e))
        {
            CoinComponent c{};
            c.pos = Vector2f(xf.position.x, xf.position.y);
            world.emplace<CoinComponent>(e, c);
        }
        return true;
    }
    if (prefab == NetPrefab::Player2D)
    {
        const NetworkedComponent* nc = world.get<NetworkedComponent>(e);
        const ClientId owner = nc ? nc->owner : ClientId::Invalid;
        if (owner == app->network().localClientId())
        {
            app->m_playerEntity = e;
            app->m_sim->player.pos     = Vector2f(xf.position.x, xf.position.y);
            app->m_sim->player.facing  = facingFromRotation(xf.rotation);
            app->ensureClientPhysics();
            return true;
        }
        for (const RemotePawn& rp : app->m_remotePawns)
        {
            if (rp.entity == e)
                return true;
        }
        RemotePawn rp{};
        rp.entity     = e;
        rp.colorRgba8 = colorRgba8;
        app->m_remotePawns.push_back(rp);
        return true;
    }
    return true;
}

void Sandbox2DApp::onNetDespawn(World& world, Entity e, NetId, void* user)
{
    auto* app = static_cast<Sandbox2DApp*>(user);
    if (!app)
        return;
    onEntityRemoved(world, e, &app->pins());

    if (app->m_playerEntity == e)
        app->m_playerEntity = {};

    std::erase_if(app->m_sim->platforms, [&](Sandbox2DPlatform& p) {
        if (p.entity != e)
            return false;
        sandbox2dDestroyPlatformBody(*app->m_sim, p);
        return true;
    });
    std::erase_if(app->m_remotePawns, [&](const RemotePawn& rp) { return rp.entity == e; });
}

void Sandbox2DApp::onNetPeer(const NetPeerInfo& info, NetPeerEvent event, void* user)
{
    auto* app = static_cast<Sandbox2DApp*>(user);
    if (!app)
        return;

    if (event == NetPeerEvent::Joined && info.wantsPawn)
        app->spawnOwnedPawn(info.id, 1.5f * static_cast<float>(static_cast<uint8_t>(info.id)));
    else if (event == NetPeerEvent::Left)
    {
        const Entity pawn = app->findPawn(info.id);
        if (pawn.valid())
            app->network().unregisterEntity(app->world(), pawn);
    }
}

void Sandbox2DApp::onInit()
{
    DE_LOG_INFO("Sandbox2D: init");
    registerActions();

    renderer().setClearColor(0.38f, 0.62f, 0.86f, 1.0f);

    if (!m_spritePipe.create(renderer().device()))
    {
        DE_LOG_FATAL("Sandbox2D: SpritePipeline create failed");
        requestQuit();
        return;
    }
    if (!pumpBootFrame())
        return;
    if (!m_linePipe.create(renderer().device()))
    {
        DE_LOG_FATAL("Sandbox2D: LinePipeline create failed");
        requestQuit();
        return;
    }
    if (!pumpBootFrame())
        return;

    {
        MeshData mesh_data;
        CreateQuadXY(mesh_data, 1.0f, 1.0f);
        m_quad = Mesh::Create(renderer(), mesh_data);
    }
    {
        LineMeshData outline;
        CreateBoxOutlineXY(outline);
        m_boxOutline = LineMesh::Create(renderer(), outline);
    }
    if (!m_quad.valid())
    {
        DE_LOG_FATAL("Sandbox2D: quad mesh failed");
        requestQuit();
        return;
    }

    std::vector<SpriteClip> clips;
    if (loadSpriteSetFromJson(renderer(), assets(), "sprites/player.json", m_playerSheets, clips))
    {
        DE_LOG_INFO("Sandbox2D: imported {} player clip textures", m_playerSheets.size());
        m_playerAnim.setSheet(nullptr);
        m_playerAnim.clearClips();
        for (size_t i = 0; i < clips.size(); ++i)
        {
            const SpriteSheet* sheet = (i < m_playerSheets.size() && m_playerSheets[i].valid())
                ? &m_playerSheets[i]
                : nullptr;
            m_playerAnim.addClip(clips[i], sheet);
        }
    }
    else
    {
        if (!m_playerSheet.createProceduralHero(renderer()))
        {
            DE_LOG_FATAL("Sandbox2D: player sprite sheet failed");
            requestQuit();
            return;
        }
        clips = defaultHeroClips();
        m_playerAnim.setSheet(&m_playerSheet);
        m_playerAnim.clearClips();
        for (const SpriteClip& clip : clips)
            m_playerAnim.addClip(clip);
        DE_LOG_INFO("Sandbox2D: using procedural hero flipbook");
    }
    m_playerAnim.play("idle", true);

    if (!createChecker(renderer(), m_texPlatform, 118, 86, 52, 92, 66, 40)
        || !m_texCoin.createSolidColor(renderer(), 236, 196, 64, 255, Dark::Color::TextureUsage::Hud)
        || !createChecker(renderer(), m_texHillFar, 62, 92, 128, 54, 80, 116, 32, 16)
        || !createChecker(renderer(), m_texHillMid, 72, 122, 78, 58, 102, 64, 32, 16)
        || !m_texWhite.createSolidColor(renderer(), 255, 255, 255, 255, Dark::Color::TextureUsage::Hud))
    {
        DE_LOG_FATAL("Sandbox2D: textures failed");
        requestQuit();
        return;
    }

    const float aspect = (renderer().height() > 0)
        ? static_cast<float>(renderer().width()) / static_cast<float>(renderer().height())
        : 16.0f / 9.0f;
    m_camera.SetViewportSize(static_cast<float>(renderer().width()), static_cast<float>(renderer().height()));
    m_camera.SetOrthoHeight(12.0f);
    m_camera.SetAspect(aspect);
    m_camera.SetClipPlanes(0.0f, 80.0f);
    m_camera.SetZoom(1.0f);

    populateMainMenu();
    const bool menuGpu = m_menu.create(renderer(), UiAccent::Sandbox2D);
    if (!menuGpu)
        DE_LOG_ERROR(LogCategory::Render, "Sandbox2D: main menu GPU init failed");
    if (!m_menu.loadSounds(audio(), assets()))
        DE_LOG_WARN(LogCategory::Audio, "Sandbox2D: main menu sounds failed");

    network().setWantsPawn(true);
    network().setSceneMode(1);
    network().setPlayerName("Sandbox2D");
    network().setSpawnCallback(&Sandbox2DApp::onNetSpawn, this);
    network().setDespawnCallback(&Sandbox2DApp::onNetDespawn, this);
    network().setPeerCallback(&Sandbox2DApp::onNetPeer, this);
    m_sfxJump  = audio().loadOrBlip(assets(), "audio/jump.wav", 420.0f, 0.14f, 0.5f);
    m_sfxCoin  = audio().loadOrBlip(assets(), "audio/coin.wav", 880.0f, 0.16f, 0.45f);
    m_sfxReset = audio().loadOrBlip(assets(), "audio/whoosh.wav", 180.0f, 0.22f, 0.35f);
    audio().setMasterVolume(loadMasterVolume(0.85f));

    if (menuGpu && shouldShowMainMenu(config()))
        m_menu.show();
    else
        startDefaultScene();

    if (m_menu.visible())
        DE_LOG_INFO("Sandbox2D: main menu ({} entries)  -no-menu skips to default scene", m_menu.entries().size());
    else if (m_levelLoadPending)
        DE_LOG_INFO("Sandbox2D: scene load queued");
    else
        DE_LOG_INFO(
            "Sandbox2D: {} platforms, {} coins, camera ortho height {:.1f}",
            m_sim->platforms.size(),
            coinCount(),
            m_camera.GetOrthoHeight());
    DE_LOG_INFO(LogCategory::Networking, "Sandbox2D net: Sandbox2D.exe -host   and   Sandbox2D.exe -join 127.0.0.1");
}

void Sandbox2DApp::updatePlayer(float dt)
{
    if (!b2World_IsValid(m_sim->physWorld) || !b2Body_IsValid(m_sim->playerBody))
        return;

    Sandbox2DTickIn in;
    in.move      = input().actionAxis("move");
    in.moveY     = scene2dForwardScroll(m_sim->scroll) ? input().actionAxis("moveY") : 0.0f;
    in.jump      = scene2dForwardScroll(m_sim->scroll) ? false : input().actionPressed("jump");
    in.audio     = &audio();
    in.jumpClip  = m_sfxJump;
    in.coinClip  = m_sfxCoin;
    in.resetClip = m_sfxReset;
    in.network   = &network();
    in.localPawn = m_playerEntity;
    in.remotePawns.reserve(m_remotePawns.size());
    for (const RemotePawn& rp : m_remotePawns)
        in.remotePawns.push_back(rp.entity);

    // Fall respawn plays idle first so the following jump clip restarts.
    if (sandbox2dTick(*m_sim, world(), dt, in))
        m_playerAnim.play("idle", true);
}

void Sandbox2DApp::updatePlayerAnim(float dt)
{
    const char* clip = "idle";
    if (scene2dForwardScroll(m_sim->scroll))
    {
        if (std::fabs(m_sim->player.vel.x) > 0.45f || std::fabs(m_sim->player.vel.y) > 0.45f)
            clip = "run";
    }
    else if (!m_sim->player.grounded)
        clip = "jump";
    else if (std::fabs(m_sim->player.vel.x) > 0.45f)
        clip = "run";

    const bool restartJump = (!m_sim->player.grounded && m_sim->player.wasGrounded);
    m_playerAnim.play(clip, restartJump);
    m_playerAnim.update(dt);
    m_sim->player.wasGrounded = m_sim->player.grounded;
}

void Sandbox2DApp::updateCamera(float dt)
{
    m_camera.SetViewportSize(static_cast<float>(renderer().width()), static_cast<float>(renderer().height()));

    const float wheel = input().mouseWheel();
    if (wheel != 0.0f)
        m_camera.ZoomBy(wheel > 0.0f ? 1.12f : 1.0f / 1.12f);

    Vector2f follow = m_sim->player.pos;
    float    facing = m_sim->player.facing;
    const bool spectator = network().role() == NetRole::Client && !network().localPawn().valid();
    if (spectator)
    {
        follow = m_sim->spawn;
        facing = 1.0f;
        if (!m_remotePawns.empty())
        {
            if (const TransformComponent* xf = world().get<TransformComponent>(m_remotePawns.front().entity))
            {
                follow = Vector2f(xf->position.x, xf->position.y);
                facing = facingFromRotation(xf->rotation);
            }
        }
    }

    const float halfW = m_camera.GetVisibleWidth() * 0.5f;
    const float halfH = m_camera.GetVisibleHeight() * 0.5f;
    Vector2f    cam   = m_camera.GetPosition();
    if (scene2dForwardScroll(m_sim->scroll))
        cam = sandbox2dStepForwardCamera(cam, m_scrollAxisPos, follow, dt, m_sim->scroll, halfW, halfH, m_worldMin, m_worldMax);
    else
        cam = sandbox2dFollowCamera(cam, follow, facing, dt, halfW, halfH, m_worldMin, m_worldMax);
    m_camera.SetPosition(cam);
    if (!spectator)
        sandbox2dKeepPlayerInView(*m_sim, world(), &network(), m_playerEntity, cam, halfW, halfH);
}

void Sandbox2DApp::onUpdate(float dt)
{
    pollPendingLevel();
    if (m_menu.visible())
    {
        m_menu.setDpiScale(window().dpiScale());
        m_menu.update(input(), renderer().width(), renderer().height());
        switch (m_menu.pollResult())
        {
        case MainMenuResult::Confirm:
            if (const MainMenuEntry* e = m_menu.selected())
                enterScene(*e);
            break;
        case MainMenuResult::Quit:
            requestQuit();
            return;
        default:
            break;
        }
        return;
    }

    handleNetHotkeys();
    applyNetRole();

    if (input().actionPressed("quit"))
    {
        if (config().showMainMenu && m_menu.isReady() && network().role() == NetRole::Idle)
        {
            m_menu.show();
            return;
        }
        requestQuit();
        return;
    }
    if (input().actionPressed("reset"))
    {
        if (network().role() == NetRole::Idle)
        {
            world().each<CoinComponent>([&](Entity, CoinComponent& c) { c.collected = false; });
            m_sim->score = 0;
        }
        resetPlayer();
        if (scene2dForwardScroll(m_sim->scroll))
        {
            Vector2f cam{};
            sandbox2dBeginForwardCamera(cam, m_scrollAxisPos, m_sim->player.pos, m_sim->scroll, m_camera.GetVisibleWidth(), m_camera.GetVisibleHeight(),
                                        m_worldMin, m_worldMax);
            m_camera.SetPosition(cam);
        }
        audio().play2D(m_sfxReset, 0.5f);
        DE_LOG_INFO("Sandbox2D: reset");
    }
    if (input().actionPressed("debug"))
    {
        m_showCollision = !m_showCollision;
        DE_LOG_INFO("Sandbox2D: collision debug {}", m_showCollision);
    }

    Audio::AudioListener lis{};
    lis.position = Vector3f(m_camera.GetPosition().x, m_camera.GetPosition().y, 0.0f);
    lis.forward  = Vector3f(0.0f, 0.0f, 1.0f);
    lis.up       = Vector3f(0.0f, 1.0f, 0.0f);
    audio().setListener(lis);

    if (!m_levelReady)
        return;

    updatePlayer(dt);
    updatePlayerAnim(dt);
    updateCamera(dt);
}

void Sandbox2DApp::drawSprite(
    ID3D12GraphicsCommandList* cmd,
    const Texture2D& texture,
    const Vector2f& pos,
    const Vector2f& size,
    float z,
    float tintR,
    float tintG,
    float tintB,
    float tintA,
    float uvScaleX,
    float uvScaleY,
    float flipX,
    float uvOffX,
    float uvOffY)
{
    if (!cmd || !texture.valid() || !m_quad.valid())
        return;

    const float sx = size.x * flipX;
    const Matrix4f world = Matrix4f::ScaleMatrixXYZ(sx, size.y, 1.0f)
        * Matrix4f::TranslationMatrix(pos.x, pos.y, z);
    const Matrix4f wvp = world * m_camera.GetViewProj();

    SpriteConstants cb{};
    copyMatrix(cb.worldViewProj, wvp);
    cb.color[0]    = tintR;
    cb.color[1]    = tintG;
    cb.color[2]    = tintB;
    cb.color[3]    = tintA;
    cb.uvScale[0]  = uvScaleX;
    cb.uvScale[1]  = uvScaleY;
    cb.uvOffset[0] = uvOffX;
    cb.uvOffset[1] = uvOffY;

    texture.bind(cmd, SpritePipeline::kRootAlbedoSrv);
    m_spritePipe.setConstants(cmd, cb);
    m_quad.draw(cmd);
}

void Sandbox2DApp::drawPawnSprite(
    ID3D12GraphicsCommandList* cmd,
    const Vector2f& pos,
    float facing,
    float tintR,
    float tintG,
    float tintB)
{
    const Texture2D* playerTex = m_playerAnim.currentTexture();
    if (!playerTex)
        return;
    const SpriteUvRect uv = m_playerAnim.currentUv();
    const SpriteSheet* sheet = m_playerAnim.currentSheet();
    const float fw = (sheet && sheet->frameWidth() > 0) ? static_cast<float>(sheet->frameWidth()) : 32.0f;
    const float fh = (sheet && sheet->frameHeight() > 0) ? static_cast<float>(sheet->frameHeight()) : 32.0f;
    constexpr float kSpriteHeight = 1.50f;
    const Vector2f playerSize(kSpriteHeight * (fw / fh), kSpriteHeight);
    const Vector2f spritePos(pos.x, pos.y - m_sim->player.half.y + kSpriteHeight * 0.5f);
    drawSprite(cmd, *playerTex, spritePos, playerSize, 1.0f, tintR, tintG, tintB, 1, uv.du, uv.dv, facing, uv.u, uv.v);
}

void Sandbox2DApp::onRender()
{
    renderer().beginFrame();
    auto* cmd = renderer().commandList();
    if (DescriptorRingHeap* ring = renderer().descriptorRing())
        ring->bind(cmd);

    m_spritePipe.bind(cmd);

    const Vector2f cam = m_camera.GetPosition();

    {
        const GpuScope background(cmd, "Background", ProfileColor::Background);
        // Far / mid parallax hills (scroll slower than the camera).
        const bool  vertical = m_sim && scene2dForwardScroll(m_sim->scroll) && m_sim->scroll.axis == Scene2DScrollAxis::Y;
        const float farSlide = vertical ? cam.y * 0.12f : cam.x * 0.12f;
        const float midSlide = vertical ? cam.y * 0.35f : cam.x * 0.35f;
        const float farY     = vertical ? cam.y : 4.0f;
        const float midY     = vertical ? cam.y - 1.6f : 2.4f;
        drawSprite(cmd, m_texHillFar, Vector2f(vertical ? cam.x : farSlide + 20.0f, vertical ? farSlide + 20.0f : farY), Vector2f(70.0f, 10.0f), 40.0f, 1, 1, 1,
                   1, 8.0f, 1.4f);
        drawSprite(cmd, m_texHillFar, Vector2f(vertical ? cam.x + 4.0f : farSlide + 70.0f, vertical ? farSlide + 70.0f : 3.2f), Vector2f(50.0f, 8.0f), 39.0f, 1, 1,
                   1, 1, 6.0f, 1.2f);
        drawSprite(cmd, m_texHillMid, Vector2f(vertical ? cam.x - 2.0f : midSlide + 12.0f, vertical ? midSlide + 12.0f : midY), Vector2f(36.0f, 6.0f), 25.0f, 1, 1,
                   1, 1, 5.0f, 1.0f);
        drawSprite(cmd, m_texHillMid, Vector2f(vertical ? cam.x + 3.0f : midSlide + 48.0f, vertical ? midSlide + 48.0f : 2.0f), Vector2f(40.0f, 5.2f), 24.0f, 1, 1,
                   1, 1, 5.5f, 0.9f);
    }

    {
        const GpuScope sprites(cmd, "Sprites", ProfileColor::Sprites);
        if (m_levelReady)
    {
        for (const Sandbox2DPlatform& p : m_sim->platforms)
        {
            const Vector2f c = p.box.Center();
            const Vector2f s = p.box.Size();
            drawSprite(cmd, m_texPlatform, c, s, p.z, 1, 1, 1, 1, s.x, s.y);
        }

        world().each<CoinComponent>([&](Entity, CoinComponent& c) {
            if (c.collected)
                return;
            drawSprite(cmd, m_texCoin, c.pos, Vector2f(0.45f, 0.45f), 1.2f, 1, 1, 1, 1, 1, 1);
        });

        const bool drawLocal = network().role() != NetRole::Client || network().localPawn().valid();
        if (drawLocal)
            drawPawnSprite(cmd, m_sim->player.pos, m_sim->player.facing, 1.0f, 1.0f, 1.0f);
    }

    for (const RemotePawn& rp : m_remotePawns)
    {
        if (!rp.entity.valid() || rp.entity == m_playerEntity)
            continue;
        const TransformComponent* xf = world().get<TransformComponent>(rp.entity);
        if (!xf)
            continue;
        float tint[4]{};
        unpackRgba8(rp.colorRgba8, tint);
        drawPawnSprite(
            cmd,
            Vector2f(xf->position.x, xf->position.y),
            facingFromRotation(xf->rotation),
            tint[0],
            tint[1],
            tint[2]);
    }
    }

    if (m_showCollision && m_boxOutline.valid())
    {
        const GpuScope collision(cmd, "Collision Debug", ProfileColor::Collision);
        m_linePipe.bind(cmd);
        auto drawBox = [&](const AABox2f& box, float r, float g, float b) {
            const Vector2f c = box.Center();
            const Vector2f s = box.Size();
            const Matrix4f world = Matrix4f::ScaleMatrixXYZ(s.x, s.y, 1.0f)
                * Matrix4f::TranslationMatrix(c.x, c.y, 0.4f);
            const Matrix4f wvp = world * m_camera.GetViewProj();
            LineFrameConstants lc{};
            copyMatrix(lc.worldViewProj, wvp);
            lc.color[0] = r;
            lc.color[1] = g;
            lc.color[2] = b;
            lc.color[3] = 1.0f;
            m_linePipe.setConstants(cmd, lc);
            m_boxOutline.draw(cmd);
        };

        drawBox(playerBounds(m_sim->player.pos, m_sim->player.half), 0.2f, 1.0f, 0.4f);
        for (const Sandbox2DPlatform& p : m_sim->platforms)
            drawBox(p.box, 1.0f, 0.85f, 0.2f);
        world().each<CoinComponent>([&](Entity, CoinComponent& c) {
            if (c.collected)
                return;
            drawBox(AABox2f::FromCenterExtents(c.pos, Vector2f(0.28f, 0.28f)), 1.0f, 0.9f, 0.2f);
        });
    }

    renderer().stats().drawCalls = static_cast<uint32_t>(m_sim->platforms.size() + coinCount() + m_remotePawns.size() + 6);
    m_menu.setDpiScale(window().dpiScale());
    m_menu.draw(renderer());
    renderer().endFrame();
}

void Sandbox2DApp::onShutdown()
{
    network().shutdown();
    renderer().waitForGpu();
    m_menu.shutdown(renderer());
    sandbox2dDestroyPhysics(*m_sim);
    m_playerAnim.setSheet(nullptr);
    m_playerAnim.clearClips();
    m_playerSheets.clear();
    m_playerSheet = SpriteSheet{};
    m_texPlatform = Texture2D{};
    m_texCoin     = Texture2D{};
    m_texHillFar  = Texture2D{};
    m_texHillMid  = Texture2D{};
    m_texWhite    = Texture2D{};
    m_quad        = Mesh{};
    m_boxOutline  = LineMesh{};
    audio().stopAll();
    m_sfxJump.reset();
    m_sfxCoin.reset();
    m_sfxReset.reset();
    DE_LOG_INFO("Sandbox2D: shutdown (score {})", m_sim->score);
}
