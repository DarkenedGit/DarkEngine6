#pragma once

#include "Math/Vector3f.h"

#include <cmath>

namespace Dark
{

    // Yaw and pitch are radians in the direction's frame. Positive yaw goes to the view's right.
    // A zero offset, or a zero direction, is unchanged (a zero direction becomes +Z).
    inline Math::Vector3f deflectAimDirection(Math::Vector3f dir, float yawRad, float pitchRad)
    {
        if (dir.MagnitudeSqrd() < 1.0e-8f)
            dir = Math::Vector3f{ 0.0f, 0.0f, 1.0f };
        else
            dir.Normalize();
        if (yawRad == 0.0f && pitchRad == 0.0f)
            return dir;

        const Math::Vector3f worldUp{ Math::Vector3f::Y_AXIS };
        Math::Vector3f side = worldUp.Cross(dir);
        if (side.MagnitudeSqrd() < 1.0e-8f)
            side = Math::Vector3f{ Math::Vector3f::X_AXIS };
        side.Normalize();
        Math::Vector3f up = dir.Cross(side);
        up.Normalize();

        Math::Vector3f out = dir + side * std::tan(yawRad) + up * std::tan(pitchRad);
        if (out.MagnitudeSqrd() < 1.0e-8f)
            return dir;
        out.Normalize();
        return out;
    }

} // namespace Dark
