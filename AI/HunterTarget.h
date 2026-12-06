#pragma once

#include "ECS/Entity.h"
#include "Math/Vector3f.h"

namespace Dark
{

    // A player the AI may notice, chase and attack.
    struct AiPlayerTarget
    {
        Entity e{};
        // Fully under water: not seen, heard or leapt at.
        bool inWater = false;
        // The local player of the simulating peer uses the exposure, motion, depth and swimming
        // already set on the AiSystem. Other players use the values below.
        bool  useSystemSense = false;
        float exposure       = 1.0f;
        float motion         = 0.0f;
        float depth          = 0.0f;
        bool  swimming       = false;
    };

    namespace AI
    {
        struct TargetCandidate
        {
            EntityID       id = 0;
            Math::Vector3f position{ 0.0f, 0.0f, 0.0f };
            bool           alive   = false;
            bool           inWater = false;
        };

        // A guard keeps its current target unless another eligible one is this much closer.
        constexpr float kTargetKeepMetres = 4.0f;

        // Index of the player a guard at `guardPos` pursues, or -1 when `count` is 0. Living players
        // above water come first, nearest wins, and the current target is kept within `keepMetres`
        // of the nearest. With no eligible player the current target (or the first) stays.
        int pickHunterTarget(const Math::Vector3f& guardPos, EntityID current, const TargetCandidate* candidates, int count, float keepMetres = kTargetKeepMetres);
    } // namespace AI

} // namespace Dark
