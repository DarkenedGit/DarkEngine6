#pragma once

// Shared non-finite rejection for swept tests. Included only by the SweptCollision and
// CapsuleCollision translation units, not by public headers.

#include "Math/AABox2f.h"
#include "Math/AABox3f.h"
#include "Math/Box2f.h"
#include "Math/Box3f.h"
#include "Math/Capsule2f.h"
#include "Math/Capsule3f.h"
#include "Math/Sphere2f.h"
#include "Math/Sphere3f.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"

#include <cmath>

namespace Dark::Collision
{
    // Non-finite shapes or motion never produce a hit: NaN compares false everywhere below, which would
    // otherwise read as "inside" and return t = NaN, and an infinite delta overflows the slab math.
    inline bool IsFinite(float v) { return std::isfinite(v); }
    inline bool IsFinite(const Math::Vector2f& v) { return std::isfinite(v.x) && std::isfinite(v.y); }
    inline bool IsFinite(const Math::Vector3f& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
    inline bool IsFinite(const Math::Sphere2f& s) { return IsFinite(s.Center) && std::isfinite(s.Radius); }
    inline bool IsFinite(const Math::Sphere3f& s) { return IsFinite(s.Center) && std::isfinite(s.Radius); }
    inline bool IsFinite(const Math::AABox2f& b) { return IsFinite(b.Min) && IsFinite(b.Max); }
    inline bool IsFinite(const Math::AABox3f& b) { return IsFinite(b.Min) && IsFinite(b.Max); }
    inline bool IsFinite(const Math::Box2f& b)
    {
        return IsFinite(b.Center) && IsFinite(b.Axis[0]) && IsFinite(b.Axis[1]) && std::isfinite(b.Extent[0]) && std::isfinite(b.Extent[1]);
    }
    inline bool IsFinite(const Math::Box3f& b)
    {
        return IsFinite(b.Center) && IsFinite(b.Axis[0]) && IsFinite(b.Axis[1]) && IsFinite(b.Axis[2]) &&
            std::isfinite(b.Extent[0]) && std::isfinite(b.Extent[1]) && std::isfinite(b.Extent[2]);
    }
    inline bool IsFinite(const Math::Capsule2f& c) { return IsFinite(c.PointA) && IsFinite(c.PointB) && std::isfinite(c.Radius); }
    inline bool IsFinite(const Math::Capsule3f& c) { return IsFinite(c.PointA) && IsFinite(c.PointB) && std::isfinite(c.Radius); }

    template <typename... Ts>
    inline bool AllFinite(const Ts&... values) { return (IsFinite(values) && ...); }
}
