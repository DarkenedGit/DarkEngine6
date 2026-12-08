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
        // Pawns only. The owning client writes its own hand here (publishLocalWeaponSlot) and PawnState sends it;
        // the host stores the owner's report. Nothing else writes it on the host.
        uint8_t   weaponSlot     = 0; // NetWeaponSlot
        uint32_t  weaponSlotTick = 0; // host tick the slot last changed
        // Host only: the last reported change away from the rifle. A round fired before it can still
        // be in the air (ProjectileWeaponDesc::maxLife), so a Ranged request is allowed until then.
        bool      riflePutAway     = false;
        uint32_t  riflePutAwayTick = 0;
    };

    // The weapon in a pawn owner's hand, as reported in PawnState. Matches WeaponLoadout::slot().
    namespace NetWeaponSlot
    {
        constexpr uint8_t Melee     = 0;
        constexpr uint8_t Projectile = 1;
        constexpr uint8_t Throwable = 2;
        constexpr uint8_t Count     = 3;
    }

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
    // (resolveNetSpawnArchetype in ContentDb/ArchetypeNet.h) before trusting it.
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

    // Host-simulated actors (NPCs). Only the host runs their AI and damage; clients see the result.
    struct NetActorSample
    {
        float health    = 0.f;
        float maxHealth = 0.f;
        Math::Vector3f planarVelocity{ 0.0f, 0.0f, 0.0f };
        float windup    = 0.f;
        bool  dead      = false;
        bool  jumping   = false;
        bool  staggered = false;
    };

    struct NetActorState
    {
        NetActorSample sample;
        uint32_t       tick = 0; // host tick the sample was taken on
    };

    // Host: fill `out` and return true for an entity whose state the host decides and clients mirror.
    using NetActorReadFn = bool (*)(World& world, Entity e, NetActorSample& out, void* user);
    // Client: mirror `state` onto the replica.
    using NetActorApplyFn = void (*)(World& world, Entity e, NetId id, const NetActorState& state, void* user);

    // A hit the host landed on a client's pawn. The owner resolves it against its own block, parry
    // and armor state. Entities are NetIds; NULL_NET_ID is none. Values are finite and bounded.
    struct NetPawnDamage
    {
        NetId          source = NULL_NET_ID;
        uint8_t        type   = 0;
        uint8_t        part   = 0;
        uint8_t        statusId   = 0;
        uint8_t        teamSource = 0;
        uint32_t       flags  = 0;
        bool           skipHitReaction = false;
        float          amount      = 0.f;
        float          poiseDamage = 0.f;
        float          armorPen    = 0.f;
        Math::Vector3f hitPoint{ 0.0f, 0.0f, 0.0f };
        Math::Vector3f hitDir{ 0.0f, 0.0f, 0.0f };
        float          statusMagnitude  = 0.f;
        float          statusDuration   = 0.f;
        float          knockbackMetres  = 0.f;
        float          knockbackSeconds = 0.f;
    };

    // Client: apply a host-landed hit to the local pawn `pawn`.
    using NetPawnDamageFn = void (*)(World& world, Entity pawn, const NetPawnDamage& damage, void* user);


    // Client attacks on host-simulated actors. The client asks; the host checks and applies.
    enum class NetAttackKind : uint8_t
    {
        None     = 0,
        Melee    = 1,
        Ranged   = 2,
        Takedown = 3,
        Parry    = 4, // the client parried a hit from `target`; the host punishes the attacker
        Count
    };

    namespace NetAttackFlags
    {
        constexpr uint8_t Charged = 1;
    }

    struct NetAttackRequest
    {
        NetAttackKind  kind  = NetAttackKind::None;
        uint8_t        part  = 0; // Combat::HitPart
        uint8_t        flags = 0; // NetAttackFlags
        Math::Vector3f aimOrigin{ 0.0f, 0.0f, 0.0f };
        Math::Vector3f aimDir{ 0.0f, 0.0f, 1.0f }; // unit length
        Math::Vector3f hitPoint{ 0.0f, 0.0f, 0.0f };
        float          amount = 0.f; // damage the client's weapon computed; the host refuses a claim above its own value and applies its own
        uint32_t       tick   = 0;   // host tick the client was looking at; set by sendAttackRequest
        uint8_t        seq    = 0;   // client's request number (1-255, wrapping); 0 when unnumbered
    };

    // What a hit on a host actor did. Every client plays the matching feedback.
    namespace NetHitResult
    {
        constexpr uint8_t Damaged   = 1;
        constexpr uint8_t Killed    = 2;
        constexpr uint8_t Blocked   = 4;
        constexpr uint8_t Staggered = 8;
        constexpr uint8_t Parried   = 16; // the target's attack was parried
    }

    struct NetHitEvent
    {
        NetAttackKind  kind   = NetAttackKind::None;
        uint8_t        part   = 0;
        uint8_t        result = 0; // NetHitResult
        float          amount = 0.f;
        float          health = 0.f; // target health after the hit
        Math::Vector3f hitPoint{ 0.0f, 0.0f, 0.0f };
        Math::Vector3f hitDir{ 0.0f, 0.0f, 0.0f };
        uint8_t        seq = 0; // the source client's request this answers; 0 when not a reply
    };

    // Sent to a client in place of a HitEvent when its request was refused.
    constexpr uint8_t kAttackRejectDropped = 255;

    // Host: a client's request passed the network checks (sender owns a live pawn, the target is a
    // replicated non-pawn entity, values finite and bounded, view tick recent). Gameplay checks are
    // the callback's. `hostTick` is the host tick the request arrived on.
    using NetAttackRequestFn = void (*)(World& world, ClientId from, Entity attacker, Entity target, const NetAttackRequest& request, uint32_t hostTick, void* user);
    // Client: a hit on `target` happened on the host. `source` is {} when the attacker is not replicated.
    using NetHitEventFn = void (*)(World& world, Entity target, Entity source, const NetHitEvent& hit, void* user);
    // Host: a new host tick began; called before that tick's snapshot is collected.
    using NetHostTickFn = void (*)(World& world, uint32_t hostTick, void* user);
    // Host: the owner of `pawn` reported hp `hp` (already validated and clamped). Write it onto
    // that pawn's HealthComponent for targeting; do not apply damage.
    using NetPawnVitalFn = void (*)(World& world, Entity pawn, float hp, void* user);
    // Client: the host refused request `seq` (`verdict` as in AttackReject).
    using NetAttackRejectFn = void (*)(World& world, uint8_t seq, uint8_t verdict, void* user);

} // namespace Dark
