#pragma once

#include "Math/Vector3f.h"

#include <cmath>

namespace Dark
{
    inline Math::Vector3f normalizeSafe(const Math::Vector3f& v, const Math::Vector3f& fallback)
    {
        const float lenSq = v.MagnitudeSqrd();
        if (lenSq < 1.0e-10f)
            return fallback;
        const float inv = 1.0f / std::sqrt(lenSq);
        return Math::Vector3f(v.x * inv, v.y * inv, v.z * inv);
    }

    inline void lerpColor(const float a[4], const float b[4], float t, float out[4])
    {
        out[0] = a[0] + (b[0] - a[0]) * t;
        out[1] = a[1] + (b[1] - a[1]) * t;
        out[2] = a[2] + (b[2] - a[2]) * t;
        out[3] = a[3] + (b[3] - a[3]) * t;
    }
} // namespace Dark
