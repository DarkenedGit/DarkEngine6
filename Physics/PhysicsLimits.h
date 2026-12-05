#pragma once

namespace Dark::Physics
{
    // Accepted range for body settings. Loaders and the world clamp to these. A restitution
    // above 1 adds energy on every bounce, and a zero density on a dynamic body is massless.
    inline constexpr float kMinDensity        = 0.001f;
    inline constexpr float kMaxDensity        = 10000.0f;
    inline constexpr float kMaxFriction       = 5.0f;
    inline constexpr float kMaxDamping        = 100.0f;
    inline constexpr float kMinGravityScale   = -10.0f;
    inline constexpr float kMaxGravityScale   = 10.0f;

    inline float clampLimit(float v, float lo, float hi)
    {
        return v < lo ? lo : (v > hi ? hi : v);
    }
} // namespace Dark::Physics
