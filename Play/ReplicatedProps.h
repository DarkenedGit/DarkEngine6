#pragma once

#include "ECS/Entity.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Network/Replication.h"

#include <unordered_map>

namespace Dark
{
    class World;
    namespace Physics
    {
        class PhysicsWorld;
    }

    // Networked physics props, host-authoritative. The host simulates every dynamic prop whose
    // archetype is marked replicate and sends its pose and velocity while it is awake, plus a final
    // rest pose when it falls asleep. A client keeps a kinematic body for each such prop and moves
    // it toward the host pose; pushPoses drives that body from the Transform with moveKinematicTo,
    // so the client's own player still collides with the prop and is pushed by it.

    // Host: true for a dynamic, bound, replicated-archetype prop. Fills pose, velocity and awake.
    bool sampleReplicatedProp(const Physics::PhysicsWorld& physics, World& world, Entity e, NetPhysicsSample& out);

    // Client: true when `e` has a valid kinematic body that the driver may move.
    bool replicatedPropDrivable(const Physics::PhysicsWorld& physics, World& world, Entity e);

    class ReplicatedPropDriver
    {
    public:
        // Seconds of host velocity applied past the last state. Bounds the overshoot after a lost packet.
        static constexpr float kMaxExtrapolateSec = 0.25f;
        // Per-second gain toward the target. A state every 50 ms closes most of the gap before the next.
        static constexpr float kFollowRate = 15.0f;
        // A target farther than this from the current pose snaps instead of sliding through the world.
        static constexpr float kSnapDistance = 3.0f;

        // Record the newest host state for `e`. Returns false (the entity is not driven) when it has
        // no kinematic body here.
        bool setTarget(const Physics::PhysicsWorld& physics, World& world, Entity e, const NetPhysicsState& state);
        // Move every driven Transform toward its target. Call before the physics step, which pushes
        // kinematic bodies to their Transforms.
        void drive(World& world, float dt);
        void remove(Entity e);
        void clear() { m_props.clear(); }

        bool     driving(Entity e) const { return m_props.contains(e.id()); }
        uint32_t count() const { return static_cast<uint32_t>(m_props.size()); }

    private:
        struct Target
        {
            Entity           entity{};
            Math::Vector3f   position{ 0.0f, 0.0f, 0.0f };
            Math::Quaternion rotation{};
            Math::Vector3f   velocity{ 0.0f, 0.0f, 0.0f };
            float            ageSec = 0.0f;
            bool             rest   = false;
        };
        std::unordered_map<EntityID, Target> m_props;
    };
} // namespace Dark
