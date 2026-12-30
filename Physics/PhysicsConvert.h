#pragma once

// Internal Box3D conversions. Do not include this from a public engine header.

#include "Math/Quaternion.h"
#include "Math/Vector3f.h"

#include <box3d/box3d.h>

namespace Dark::Physics
{
    inline b3Vec3 toB3(const Math::Vector3f& v)
    {
        return b3Vec3{ v.x, v.y, v.z };
    }

    inline Math::Vector3f fromB3(const b3Vec3& v)
    {
        return Math::Vector3f(v.x, v.y, v.z);
    }

    inline b3Quat toB3(const Math::Quaternion& q)
    {
        return b3Quat{ { q.x, q.y, q.z }, q.w };
    }

    inline Math::Quaternion fromB3(const b3Quat& q)
    {
        return Math::Quaternion(q.s, q.v.x, q.v.y, q.v.z);
    }

    inline Math::Vector3f fromB3Pos(const b3Pos& p)
    {
        return Math::Vector3f(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z));
    }
} // namespace Dark::Physics
