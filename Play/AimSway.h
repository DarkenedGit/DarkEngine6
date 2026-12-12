#pragma once

#include "Math/MathHelper.h"

#include <cmath>
#include <cstdint>

namespace Dark
{

    struct SwayTuning
    {
        float ampYawDeg    = 1.0f;
        float ampPitchDeg  = 0.5f;
        float freqHz       = 0.50f;
        int   octaves      = 2;
        float breathHz     = 0.25f;
        float breathAmpDeg = 0.5f;
        float adsScale     = 0.45f;
    };

    // Arm arc while steps are playing. Degrees at a full walk. yawSpeed is the
    // horizontal multiplier at twice walk speed. Pitch does not grow past a walk.
    struct SwingTuning
    {
        float yawDeg   = 1.1f;
        float pitchDeg = 0.45f;
        float yawSpeed = 1.8f;
        float adsScale = 0.45f;
    };

    struct SwayState
    {
        float    t    = 0.0f;
        uint32_t seed = 1;
    };

    struct AimAngles
    {
        float yaw   = 0.0f; // radians
        float pitch = 0.0f;
    };

    inline uint32_t swayHash(uint32_t x)
    {
        x ^= x >> 16;
        x *= 0x7feb352du;
        x ^= x >> 15;
        x *= 0x846ca68bu;
        x ^= x >> 16;
        return x;
    }

    // Lattice value in [-1, 1]. Deterministic in (index, seed).
    inline float swayLattice(int index, uint32_t seed)
    {
        const uint32_t h = swayHash(static_cast<uint32_t>(index) ^ (seed * 0x9e3779b9u));
        const float    u = static_cast<float>(h & 0x00ffffffu) / static_cast<float>(0x00ffffffu);
        return u * 2.0f - 1.0f;
    }

    inline float swaySmooth(float t)
    {
        if (t <= 0.0f)
            return 0.0f;
        if (t >= 1.0f)
            return 1.0f;
        return t * t * (3.0f - 2.0f * t);
    }

    inline float swayNoise(float t, uint32_t seed)
    {
        if (!std::isfinite(t))
            return 0.0f;
        const float base = std::floor(t);
        const int   i0   = static_cast<int>(base);
        const float u    = swaySmooth(t - base);
        const float a    = swayLattice(i0, seed);
        const float b    = swayLattice(i0 + 1, seed);
        return a + (b - a) * u;
    }

    inline float swayFbm(float t, uint32_t seed, int octaves)
    {
        int n = octaves;
        if (n < 1)
            n = 1;
        if (n > 4)
            n = 4;
        float sum  = 0.0f;
        float wsum = 0.0f;
        float freq = 1.0f;
        float amp  = 1.0f;
        for (int i = 0; i < n; ++i)
        {
            sum += amp * swayNoise(t * freq, seed + static_cast<uint32_t>(i) * 0x9e3779b9u);
            wsum += amp;
            freq *= 2.0f;
            amp *= 0.5f;
        }
        if (!(wsum > 0.0f))
            return 0.0f;
        return sum / wsum;
    }

    // Advances t on a positive finite dt. Amplitudes are degrees. The result is radians.
    inline AimAngles sampleSway(SwayState& state, const SwayTuning& tuning, float adsAlpha, float stanceScale, float dt)
    {
        if (std::isfinite(dt) && dt > 0.0f)
            state.t += dt;
        if (!std::isfinite(state.t))
            state.t = 0.0f;

        float ampYaw = tuning.ampYawDeg;
        float ampPitch = tuning.ampPitchDeg;
        float breath = tuning.breathAmpDeg;
        if (!std::isfinite(ampYaw) || ampYaw < 0.0f)
            ampYaw = 0.0f;
        if (!std::isfinite(ampPitch) || ampPitch < 0.0f)
            ampPitch = 0.0f;
        if (!std::isfinite(breath) || breath < 0.0f)
            breath = 0.0f;

        AimAngles out;
        if (ampYaw == 0.0f && ampPitch == 0.0f && breath == 0.0f)
            return out;

        float freq = tuning.freqHz;
        float breathHz = tuning.breathHz;
        if (!std::isfinite(freq) || freq < 0.0f)
            freq = 0.0f;
        if (!std::isfinite(breathHz) || breathHz < 0.0f)
            breathHz = 0.0f;

        float ads = adsAlpha;
        if (!std::isfinite(ads))
            ads = 0.0f;
        ads = Math::Clamp(ads, 0.0f, 1.0f);
        float adsScale = tuning.adsScale;
        if (!std::isfinite(adsScale))
            adsScale = 1.0f;
        float stance = stanceScale;
        if (!std::isfinite(stance))
            stance = 1.0f;
        const float scale = Math::Lerp(1.0f, adsScale, ads) * stance;

        const float yawDeg = ampYaw * swayFbm(state.t * freq, state.seed, tuning.octaves);
        const float pitchDeg = ampPitch * swayFbm(state.t * freq, state.seed + 101u, tuning.octaves)
                             + breath * std::sin(Math::TwoPi * breathHz * state.t);
        out.yaw   = yawDeg * scale * Math::DegToRad;
        out.pitch = pitchDeg * scale * Math::DegToRad;
        return out;
    }

    // One step traces the upper half of a circle. u is 0 at a footstep and 1 at the next.
    // side +1 travels left to right. side -1 travels back. Pitch is 0 at the footstep and 1 on the push-off.
    struct ArmArc
    {
        float yaw   = 0.0f;
        float pitch = 0.0f;
    };

    inline ArmArc sampleArmArc(float stepU, int side)
    {
        float u = stepU;
        if (!std::isfinite(u))
            u = 0.0f;
        if (u < 0.0f)
            u = 0.0f;
        if (u > 1.0f)
            u = 1.0f;
        const float p = Math::Pi * u;
        ArmArc      arc;
        arc.yaw   = side < 0 ? std::cos(p) : -std::cos(p);
        arc.pitch = std::sin(p);
        return arc;
    }

} // namespace Dark
