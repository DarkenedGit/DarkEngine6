#include "AI/HunterTarget.h"

#include <cmath>

namespace Dark::AI
{
    int pickHunterTarget(const Math::Vector3f& guardPos, EntityID current, const TargetCandidate* candidates, int count, float keepMetres)
    {
        if (!candidates || count <= 0)
            return -1;
        int   nearest     = -1;
        float nearestSq   = 0.0f;
        int   currentIdx  = -1;
        float currentSq   = 0.0f;
        bool  currentGood = false;
        for (int i = 0; i < count; ++i)
        {
            const TargetCandidate& c       = candidates[i];
            const Math::Vector3f   delta   = c.position - guardPos;
            const float            distSq  = delta.MagnitudeSqrd();
            const bool             eligible = c.alive && !c.inWater;
            if (current != 0 && c.id == current)
            {
                currentIdx  = i;
                currentSq   = distSq;
                currentGood = eligible;
            }
            if (eligible && (nearest < 0 || distSq < nearestSq))
            {
                nearest   = i;
                nearestSq = distSq;
            }
        }
        if (nearest < 0)
            return currentIdx >= 0 ? currentIdx : 0;
        if (currentGood && currentIdx != nearest)
        {
            const float keep = keepMetres > 0.0f ? keepMetres : 0.0f;
            const float near = std::sqrt(nearestSq);
            if (std::sqrt(currentSq) <= near + keep)
                return currentIdx;
        }
        return nearest;
    }
} // namespace Dark::AI
