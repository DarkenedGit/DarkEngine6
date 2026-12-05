#pragma once

#include "ECS/Components.h"
#include "ECS/Entity.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Network/NetTypes.h"

namespace Dark
{

    class World;

    struct NetworkedComponent
    {
        static constexpr const char* kTypeName = "Networked";

        NetId     netId              = NULL_NET_ID; // 0 until host() if registered while Idle
        ClientId  owner              = ClientId::Host;
        NetPrefab prefab             = NetPrefab::Unknown;
        uint16_t  archetypeIndex     = 0;
        uint32_t  colorRgba8         = 0xFFFFFFFFu;
        bool      replicateTransform = true;
    };

    // ─── Draw / spawn contract (apps, not NetworkSystem) ─────────────────────────
    // NetworkSystem never submits draws. Hosts must make replicas visible:
    //
    // * Sandbox / Sandbox2D: draw path iterates ECS (`each<NetworkedComponent>` or
    //   the 2D parallel arrays filled by NetSpawnFn). NetSpawnFn must attach any
    //   components the draw path expects (e.g. MeshComponent).
    // * Editor: World is the only live graph. NetSpawnFn must attach MeshComponent
    //   (draw) and EditorObjectComponent (selection / outliner / type / tint).
    //   Do not maintain a parallel m_objects vector.
    //
    // Spawning into World without satisfying the above produces an invisible replica.

    // archetypeIndex is the Spawn's 1-based index into the session's replication table (0 = the
    // legacy prefab only). It is unvalidated wire data: resolve it against the client's own table
    // (resolveNetSpawnArchetype in Network/ArchetypeNet.h) before trusting it.
    using NetSpawnFn   = bool (*)(World& world, Entity e, NetPrefab prefab, uint16_t archetypeIndex, const TransformComponent& xf, uint32_t colorRgba8, void* user);
    using NetDespawnFn = void (*)(World& world, Entity e, NetId id, void* user);

    // Physics props (host-simulated). The network layer knows nothing about the physics engine:
    // the app samples bodies and drives replicas through these callbacks.
    struct NetPhysicsSample
    {
        Math::Vector3f   position{ 0.0f, 0.0f, 0.0f };
        Math::Quaternion rotation{};
        Math::Vector3f   linearVelocity{ 0.0f, 0.0f, 0.0f };
        bool             awake = false;
    };

    struct NetPhysicsState
    {
        Math::Vector3f   position{ 0.0f, 0.0f, 0.0f };
        Math::Quaternion rotation{};
        Math::Vector3f   linearVelocity{ 0.0f, 0.0f, 0.0f };
        bool             rest = false; // final pose of a prop that fell asleep on the host
        uint32_t         tick = 0;     // host tick the sample was taken on
    };

    // Host: fill `out` and return true for an entity that the host physics simulates and replicates.
    // False means the entity is not a physics prop, and only the snapshot carries its pose.
    using NetPhysicsReadFn = bool (*)(World& world, Entity e, NetPhysicsSample& out, void* user);
    // Client: drive the replica toward `state`. Return true when the app drives this entity
    // (the network layer then stops writing snapshot poses to it); false leaves the snapshot path.
    using NetPhysicsApplyFn = bool (*)(World& world, Entity e, NetId id, const NetPhysicsState& state, void* user);

} // namespace Dark
