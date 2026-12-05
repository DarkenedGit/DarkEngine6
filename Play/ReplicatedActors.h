#pragma once

#include "Combat/DamageEvent.h"
#include "ECS/Entity.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Network/Replication.h"

namespace Dark
{
    class World;
    struct AnimGraphComponent;

    // Networked actors (hunters, wolves), host-authoritative. Only the host runs their AI, health
    // and damage. It sends health, planar velocity and animation inputs each net tick (ActorState);
    // a client mirrors them onto a replica that has the archetype's model but no AI. Damage a client
    // deals to a replica locally is dropped (RemoteAuthorityComponent); the host decides hits.

    // Client-side state of a host-simulated actor. Not saved.
    struct ReplicaActorComponent
    {
        static constexpr const char* kTypeName = "ReplicaActor";

        Math::Vector3f planarVelocity{ 0.0f, 0.0f, 0.0f };
        float          windup    = 0.0f;
        bool           dead      = false;
        bool           jumping   = false;
        bool           staggered = false;
        bool           wolf      = false;
        // Rising edges since the last animation drive. One-shot triggers fire once per edge.
        bool           jumpEdge    = false;
        bool           staggerEdge = false;
        uint32_t       tick        = 0;
    };

    // Inputs to an NPC animation graph. The host fills them from its AI agent, a client from ActorState.
    struct NpcAnimInputs
    {
        bool           alive = true;
        Math::Vector3f planarVelocity{ 0.0f, 0.0f, 0.0f };
        float          windup = 0.0f; // seconds before the melee swing lands; 0 when none
        bool           wolf   = false;
    };

    // Sets speed, strafe, dead and the windup and swing triggers. `facing` is the body rotation.
    void applyNpcAnimInputs(AnimGraphComponent& ag, const Math::Quaternion& facing, const NpcAnimInputs& in);

    // Host: true for an AI agent with health. Fills health, motion and animation inputs.
    bool sampleReplicatedActor(World& world, Entity e, NetActorSample& out);

    // Client: marks `e` as a host-simulated actor. Local damage to it is dropped from then on.
    void markReplicaActor(World& world, Entity e, bool wolf);
    bool isReplicaActor(World& world, Entity e);

    // Client: mirrors `state` onto a marked replica: health (and max) on its HealthComponent when it has
    // one, motion and animation inputs on its ReplicaActorComponent. Returns false for an unmarked entity.
    bool applyReplicatedActor(World& world, Entity e, const NetActorState& state);

    // NetworkSystem callbacks (NetActorReadFn / NetActorApplyFn). `user` is unused.
    bool netReadReplicatedActor(World& world, Entity e, NetActorSample& out, void* user);
    void netApplyReplicatedActor(World& world, Entity e, NetId id, const NetActorState& state, void* user);

    // Client: feeds every replica's animation graph. Call once per frame after ActorState is applied.
    void driveReplicaActorAnims(World& world);

    // Wire form of a DamageEvent aimed at a client's pawn. `source` is the attacker's NetId (0 = none).
    NetPawnDamage toNetPawnDamage(const Combat::DamageEvent& ev, NetId source);
    // The owner's DamageEvent for a PawnDamage. Enum fields outside their range fall back to defaults.
    Combat::DamageEvent fromNetPawnDamage(const NetPawnDamage& d, Entity target, Entity source);
} // namespace Dark
