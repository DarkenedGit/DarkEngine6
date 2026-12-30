#include "Physics/PhysicsMath.h"
#include "Core/Log.h"
#include "Math/MathHelper.h"

#include <box3d/box3d.h>

#include <cmath>
#include "Physics/PhysicsConvert.h"

namespace Dark::Physics
{
    namespace
    {
        void warnNegativeScale(const char* geom, const Math::Vector3f& scale)
        {
            if (scale.x < 0.0f || scale.y < 0.0f || scale.z < 0.0f)
            {
                DE_LOG_WARN(LogCategory::Collision, "Physics: negative scale on {}; using absolute radius", geom);
            }
        }
    } // namespace

    Math::Vector3f rotate(const Math::Quaternion& q, const Math::Vector3f& v)
    {
        const b3Vec3 r = b3RotateVector(toB3(q), toB3(v));
        return fromB3(r);
    }

    Math::Quaternion roundTripQuat(const Math::Quaternion& q)
    {
        return fromB3(toB3(q));
    }

    Math::Vector3f bakeBoxHalfExtents(const Math::Vector3f& halfExtents, const Math::Vector3f& scale)
    {
        return Math::Vector3f(halfExtents.x * std::fabs(scale.x), halfExtents.y * std::fabs(scale.y), halfExtents.z * std::fabs(scale.z));
    }

    float bakeSphereRadius(float radius, const Math::Vector3f& scale)
    {
        warnNegativeScale("sphere", scale);
        const float s = Math::Max(Math::Max(std::fabs(scale.x), std::fabs(scale.y)), std::fabs(scale.z));
        return std::fabs(radius) * s;
    }

    float bakeCapsuleRadius(float radius, const Math::Vector3f& scale)
    {
        warnNegativeScale("capsule", scale);
        const float s = Math::Max(std::fabs(scale.x), std::fabs(scale.z));
        return std::fabs(radius) * s;
    }
} // namespace Dark::Physics
