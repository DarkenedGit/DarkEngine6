#pragma once

#include "Math/Box2f.h"
#include "Math/Box3f.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"

#include <algorithm>
#include <utility>

namespace Dark::Collision
{
    using namespace Math;

    inline Vector3f ClosestPointOnObb(const Vector3f& p, const Box3f& box)
    {
        Vector3f d      = p - box.Center;
        Vector3f result = box.Center;
        for (int i = 0; i < 3; ++i)
        {
            float dist = d.Dot(box.Axis[i]);
            dist       = std::max(-box.Extent[i], std::min(dist, box.Extent[i]));
            result += box.Axis[i] * dist;
        }
        return result;
    }

    inline Vector2f ClosestPointOnObb2(const Vector2f& p, const Box2f& box)
    {
        Vector2f d      = p - box.Center;
        Vector2f result = box.Center;
        for (int i = 0; i < 2; ++i)
        {
            float dist = d.Dot(box.Axis[i]);
            dist       = std::max(-box.Extent[i], std::min(dist, box.Extent[i]));
            result += box.Axis[i] * dist;
        }
        return result;
    }

    // Conservative advancement: gapAt(t, closeOut) is the surface separation at time t
    // (0 if overlapping) and writes an upper bound on current closing speed along the
    // closest-feature normal. Under translation-only motion that rate cannot increase,
    // so the step stays safe. maxTravel (relative path length) still clamps the rate.
    // Stop when the gap is within 1e-5, or when the next safe step would pass t = 1
    // (a miss). A fixed iteration count is not used to decide a miss or a hit at t = 1.
    template <typename GapFn>
    inline bool ConservativeAdvanceToi(GapFn&& gapAt, float maxTravel, float& tOut)
    {
        const float hitGap = 1.0e-5f;
        float       close  = 0.0f;
        const float g0     = gapAt(0.0f, close);
        if (g0 <= hitGap)
        {
            tOut = 0.0f;
            return true;
        }
        if (!(maxTravel > hitGap))
            return false;

        float t = 0.0f;
        float g = g0;
        for (;;)
        {
            if (g <= hitGap)
            {
                tOut = t;
                return true;
            }
            float rate = close;
            if (rate > maxTravel)
                rate = maxTravel;
            if (!(rate > hitGap))
                rate = maxTravel;
            if (!(rate > hitGap))
                return false;
            const float dt = g / rate;
            if (!(dt > 0.0f) || t + dt == t || t + dt > 1.0f)
                return false;
            t += dt;
            g = gapAt(t, close);
        }
    }
} // namespace Dark::Collision
