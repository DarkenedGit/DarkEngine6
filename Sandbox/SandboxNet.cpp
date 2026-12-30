#include "SandboxApp.h"
#include "SandboxInternal.h"

#include "Assets/Model.h"
#include "Combat/DamageEvent.h"
#include "Combat/RemoteAuthority.h"
#include "ContentDb/ArchetypeNet.h"
#include "ContentDb/ContentDb.h"
#include "ContentDb/SceneObjectSpawn.h"
#include "Core/EntityPins.h"
#include "Core/Log.h"
#include "Debug/DebugTypes.h"
#include "ECS/Components.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Network/NetTypes.h"
#include "Network/Replication.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsFile.h"
#include "Play/CharacterAttach.h"
#include "Play/HostAttack.h"
#include "Play/PlayerFlashlight.h"
#include "Play/ReplicatedActors.h"
#include "Play/ReplicatedProps.h"
#include "Scene/EntityMaster.h"
#include "third_party/nlohmann/json.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace Dark;
using namespace Math;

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
