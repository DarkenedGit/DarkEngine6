#pragma once

#include <cmath>

namespace Dark
{

    // Recovering recoil. Goal is always 0. A kick adds to x; the step returns it.
    struct AimSpring
    {
        float x = 0.0f;
        float v = 0.0f;
    };

    struct AimOffset
    {
        AimSpring yaw;
        AimSpring pitch;
    };

    inline void stepAimSpring(AimSpring& spring, float halfLife, float dt)
    {
        if (!std::isfinite(spring.x) || !std::isfinite(spring.v))
        {
            spring.x = 0.0f;
            spring.v = 0.0f;
            return;
        }
        if (!(dt > 0.0f) || !std::isfinite(dt))
            return;
        if (!std::isfinite(halfLife) || halfLife <= 1.0e-4f)
        {
            spring.x = 0.0f;
            spring.v = 0.0f;
            return;
        }

        const float y  = (2.0f * std::log(2.0f)) / halfLife;
        const float j0 = spring.x;
        const float j1 = spring.v + j0 * y;
        const float e  = std::exp(-y * dt);
        spring.x       = e * (j0 + j1 * dt);
        spring.v       = e * (spring.v - j1 * y * dt);
    }

    inline void impulseAimSpring(AimSpring& spring, float kick)
    {
        if (!std::isfinite(kick))
            return;
        if (!std::isfinite(spring.x) || !std::isfinite(spring.v))
        {
            spring.x = 0.0f;
            spring.v = 0.0f;
        }
        spring.x += kick;
    }

    struct AimKickSplit
    {
        float climbYaw   = 0.0f;
        float climbPitch = 0.0f;
        float springYaw   = 0.0f;
        float springPitch = 0.0f;
    };

    inline float aimUnitFraction(float v)
    {
        if (!std::isfinite(v) || v <= 0.0f)
            return 0.0f;
        if (v >= 1.0f)
            return 1.0f;
        return v;
    }

    inline AimKickSplit splitKick(float yaw, float pitch, float climbFraction)
    {
        AimKickSplit out;
        if (!std::isfinite(yaw))
            yaw = 0.0f;
        if (!std::isfinite(pitch))
            pitch = 0.0f;
        const float climb = aimUnitFraction(climbFraction);
        out.climbYaw      = yaw * climb;
        out.climbPitch    = pitch * climb;
        out.springYaw     = yaw - out.climbYaw;
        out.springPitch   = pitch - out.climbPitch;
        return out;
    }

    // camera + fire = offset. Fraction 0 leaves the camera on look intent.
    struct AimViewFire
    {
        float cameraYaw   = 0.0f;
        float cameraPitch = 0.0f;
        float fireYaw     = 0.0f;
        float firePitch   = 0.0f;
    };

    inline AimViewFire splitViewFire(float offsetYaw, float offsetPitch, float viewFraction)
    {
        AimViewFire out;
        if (!std::isfinite(offsetYaw))
            offsetYaw = 0.0f;
        if (!std::isfinite(offsetPitch))
            offsetPitch = 0.0f;
        const float shown = aimUnitFraction(viewFraction);
        out.cameraYaw     = offsetYaw * shown;
        out.cameraPitch   = offsetPitch * shown;
        out.fireYaw       = offsetYaw - out.cameraYaw;
        out.firePitch     = offsetPitch - out.cameraPitch;
        return out;
    }

    inline AimViewFire composeAimOffset(float springYaw, float springPitch, float swayYaw, float swayPitch, float viewFraction)
    {
        if (!std::isfinite(springYaw))
            springYaw = 0.0f;
        if (!std::isfinite(springPitch))
            springPitch = 0.0f;
        if (!std::isfinite(swayYaw))
            swayYaw = 0.0f;
        if (!std::isfinite(swayPitch))
            swayPitch = 0.0f;
        return splitViewFire(springYaw + swayYaw, springPitch + swayPitch, viewFraction);
    }

} // namespace Dark
