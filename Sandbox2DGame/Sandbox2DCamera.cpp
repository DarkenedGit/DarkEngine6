#include "Sandbox2DGame/Sandbox2DCamera.h"

#include "Math/MathHelper.h"

#include <cmath>

namespace Dark
{
    using namespace Math;

    namespace
    {
        float blendToward(float current, float target, float dt)
        {
            const float blend = 1.0f - std::exp(-kSandbox2DCameraBlend * dt);
            return current + (target - current) * blend;
        }

        float clampAxis(float value, float lo, float hi)
        {
            if (lo > hi)
                return value;
            return Clamp(value, lo, hi);
        }
    } // namespace

    Vector2f sandbox2dClampCameraToWorld(Vector2f cam, float halfW, float halfH, Vector2f worldMin, Vector2f worldMax, bool followMode)
    {
        cam.x = clampAxis(cam.x, worldMin.x + halfW, worldMax.x - halfW);
        const float minY = followMode ? worldMin.y + halfH * 0.35f : worldMin.y + halfH;
        cam.y            = clampAxis(cam.y, minY, worldMax.y - halfH);
        return cam;
    }

    Vector2f sandbox2dFollowCamera(Vector2f cam, Vector2f follow, float facing, float dt, float halfW, float halfH, Vector2f worldMin, Vector2f worldMax)
    {
        const Vector2f target(follow.x + facing * kSandbox2DFollowLead, follow.y + kSandbox2DFollowLift);
        cam.x = blendToward(cam.x, target.x, dt);
        cam.y = blendToward(cam.y, target.y, dt);
        return sandbox2dClampCameraToWorld(cam, halfW, halfH, worldMin, worldMax, true);
    }

    void sandbox2dBeginForwardCamera(Vector2f& cam, float& axisPos, const Vector2f& spawn, const Scene2DScrollDesc& scroll, float visibleW, float visibleH,
                                     Vector2f worldMin, Vector2f worldMax)
    {
        Scene2DScrollDesc desc = scroll;
        clampScene2DScroll(desc);
        const float sign = scene2dScrollSign(desc.direction);
        cam              = spawn;
        if (desc.axis == Scene2DScrollAxis::Y)
            cam.y = spawn.y + sign * visibleH * kSandbox2DForwardLead;
        else
            cam.x = spawn.x + sign * visibleW * kSandbox2DForwardLead;
        cam     = sandbox2dClampCameraToWorld(cam, visibleW * 0.5f, visibleH * 0.5f, worldMin, worldMax, false);
        axisPos = desc.axis == Scene2DScrollAxis::Y ? cam.y : cam.x;
    }

    Vector2f sandbox2dStepForwardCamera(Vector2f cam, float& axisPos, const Vector2f& follow, float dt, const Scene2DScrollDesc& scroll, float halfW, float halfH,
                                        Vector2f worldMin, Vector2f worldMax)
    {
        Scene2DScrollDesc desc = scroll;
        clampScene2DScroll(desc);
        if (dt > 0.0f)
            axisPos += scene2dScrollSign(desc.direction) * desc.speed * dt;
        if (desc.axis == Scene2DScrollAxis::Y)
        {
            cam.y = axisPos;
            cam.x = blendToward(cam.x, follow.x, dt);
        }
        else
        {
            cam.x = axisPos;
            cam.y = blendToward(cam.y, follow.y, dt);
        }
        cam     = sandbox2dClampCameraToWorld(cam, halfW, halfH, worldMin, worldMax, false);
        axisPos = desc.axis == Scene2DScrollAxis::Y ? cam.y : cam.x;
        return cam;
    }

    Vector2f sandbox2dClampPlayerToCamera(Vector2f pos, Vector2f half, Vector2f cam, float halfW, float halfH)
    {
        const float padX = half.x + kSandbox2DViewPad;
        const float padY = half.y + kSandbox2DViewPad;
        pos.x            = clampAxis(pos.x, cam.x - halfW + padX, cam.x + halfW - padX);
        pos.y            = clampAxis(pos.y, cam.y - halfH + padY, cam.y + halfH - padY);
        return pos;
    }

} // namespace Dark
