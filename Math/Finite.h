#pragma once

#include "Math/Quaternion.h"
#include "Math/Vector3f.h"

#include <cmath>

namespace Dark::Math
{
    inline bool finite3(const Vector3f& v)
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    inline bool finiteQuat(const Quaternion& q)
    {
        return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
    }
} // namespace Dark::Math
