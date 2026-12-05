#include "Play/ReplicatedProps.h"

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Physics/PhysicsBodyComponent.h"
#include "Physics/PhysicsWorld.h"

#include <cmath>

namespace Dark
{
    bool sampleReplicatedProp(const Physics::PhysicsWorld& physics, World& world, Entity e, NetPhysicsSample& out)
    {
        const NetworkedComponent* nc = world.get<NetworkedComponent>(e);
        if (!nc || nc->archetypeIndex == 0 || !nc->replicateTransform)
            return false;
        const PhysicsBodyComponent* body = world.get<PhysicsBodyComponent>(e);
        if (!body || !body->valid || body->mode != PhysicsBodyMode::Dynamic || !physics.bodyValid(body->body))
            return false;
        Math::Vector3f angular;
        if (!physics.getBodyPose(body->body, out.position, out.rotation) || !physics.getBodyVelocity(body->body, out.linearVelocity, angular))
            return false;
        out.awake = physics.bodyAwake(body->body);
        return true;
    }

    bool replicatedPropDrivable(const Physics::PhysicsWorld& physics, World& world, Entity e)
    {
        const PhysicsBodyComponent* body = world.get<PhysicsBodyComponent>(e);
        return world.alive(e) && world.has<TransformComponent>(e) && body && body->valid && body->mode == PhysicsBodyMode::Kinematic && physics.bodyValid(body->body);
    }

    bool ReplicatedPropDriver::setTarget(const Physics::PhysicsWorld& physics, World& world, Entity e, const NetPhysicsState& state)
    {
        if (!replicatedPropDrivable(physics, world, e))
        {
            m_props.erase(e.id());
            return false;
        }
        Target& t  = m_props[e.id()];
        t.entity   = e;
        t.position = state.position;
        t.rotation = state.rotation;
        t.velocity = state.rest ? Math::Vector3f::ZERO : state.linearVelocity;
        t.rest     = state.rest;
        t.ageSec   = 0.0f;
        return true;
    }

    void ReplicatedPropDriver::drive(World& world, float dt)
    {
        if (!(dt > 0.0f))
            return;
        const float k = 1.0f - std::exp(-kFollowRate * dt);
        for (auto it = m_props.begin(); it != m_props.end();)
        {
            Target&             t  = it->second;
            TransformComponent* xf = world.alive(t.entity) ? world.get<TransformComponent>(t.entity) : nullptr;
            if (!xf)
            {
                it = m_props.erase(it);
                continue;
            }
            t.ageSec += dt;
            const float          lead   = t.ageSec < kMaxExtrapolateSec ? t.ageSec : kMaxExtrapolateSec;
            const Math::Vector3f goal   = t.position + t.velocity * lead;
            const Math::Vector3f offset = goal - xf->position;
            if (offset.MagnitudeSqrd() > kSnapDistance * kSnapDistance)
            {
                xf->position = goal;
                xf->rotation = t.rotation;
            }
            else
            {
                xf->position = xf->position + offset * k;
                xf->rotation = Math::Quaternion::Slerp(xf->rotation, t.rotation, k);
            }
            ++it;
        }
    }

    void ReplicatedPropDriver::remove(Entity e)
    {
        m_props.erase(e.id());
    }
} // namespace Dark
