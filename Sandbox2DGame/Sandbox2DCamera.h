#pragma once

#include "Math/Vector2f.h"
#include "Scene/Scene2DScroll.h"

namespace Dark
{

    inline constexpr float kSandbox2DFollowLead   = 2.4f;
    inline constexpr float kSandbox2DFollowLift   = 1.1f;
    inline constexpr float kSandbox2DCameraBlend  = 7.0f;
    inline constexpr float kSandbox2DViewPad      = 0.35f;
    inline constexpr float kSandbox2DForwardLead  = 0.28f;

    Math::Vector2f sandbox2dClampCameraToWorld(Math::Vector2f cam, float halfW, float halfH, Math::Vector2f worldMin, Math::Vector2f worldMax, bool followMode);

    Math::Vector2f sandbox2dFollowCamera(Math::Vector2f cam, Math::Vector2f follow, float facing, float dt, float halfW, float halfH, Math::Vector2f worldMin,
                                         Math::Vector2f worldMax);

    void sandbox2dBeginForwardCamera(Math::Vector2f& cam, float& axisPos, const Math::Vector2f& spawn, const Scene2DScrollDesc& scroll, float visibleW,
                                     float visibleH, Math::Vector2f worldMin, Math::Vector2f worldMax);

    Math::Vector2f sandbox2dStepForwardCamera(Math::Vector2f cam, float& axisPos, const Math::Vector2f& follow, float dt, const Scene2DScrollDesc& scroll,
                                              float halfW, float halfH, Math::Vector2f worldMin, Math::Vector2f worldMax);

    Math::Vector2f sandbox2dClampPlayerToCamera(Math::Vector2f pos, Math::Vector2f half, Math::Vector2f cam, float halfW, float halfH);

} // namespace Dark
