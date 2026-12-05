#pragma once

#include "ECS/Entity.h"

namespace Dark
{

    class World;

    namespace Physics
    {
        class PhysicsWorld;
    }

    // Drives the possessed kinematic body to the motor pose over the fixed steps this frame runs,
    // so it pushes dynamic props, then steps. Does not sweep and does not restore a previous pose.
    void stepPossessedBody(Physics::PhysicsWorld& physics, World& world, Entity player, float dt);

} // namespace Dark
