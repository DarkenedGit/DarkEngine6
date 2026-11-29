#pragma once

// Reads live combat state into a MotiveBodySample. Included from AiSystem.cpp, not AiSystem.h.

#include "AI/Motive.h"
#include "ECS/Entity.h"

namespace Dark
{
    class World;

    namespace AI
    {
        // False when health is missing or the agent is dead. out is zero in that case.
        // Missing poise, status, hit reaction, or hit volumes leave those fields false.
        // Does not tick, apply, or reset any of them.
        bool fillMotiveBodySample(const World& world, Entity e, MotiveBodySample& out);
    }
} // namespace Dark
