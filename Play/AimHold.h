#pragma once

#include <cmath>

namespace Dark
{

    // Rifle steady-aim meter. Not the swim oxygen meter on PlayerMotor.
    struct HoldTuning
    {
        float seconds         = 4.0f;
        float swayScale       = 0.25f;
        float exhaleSeconds   = 1.2f;
        float exhaleScale     = 1.5f;
        float regenPerSecond  = 0.35f;
        float minToStart      = 0.25f;
    };

    struct HoldState
    {
        float meter   = 1.0f;
        float exhale  = 0.0f;
        bool  holding = false;
    };

    struct HoldStep
    {
        float swayScale = 1.0f;
        float meter01   = 1.0f;
        bool  showMeter = false;
    };

    inline HoldStep stepAimHold(HoldState& state, const HoldTuning& tuning, bool want, float dt)
    {
        auto finish = [&](float scale) {
            HoldStep out;
            out.swayScale = scale;
            if (!std::isfinite(state.meter) || state.meter < 0.0f)
                state.meter = 0.0f;
            if (state.meter > 1.0f)
                state.meter = 1.0f;
            if (!std::isfinite(state.exhale) || state.exhale < 0.0f)
                state.exhale = 0.0f;
            out.meter01   = state.meter;
            out.showMeter = state.holding || state.exhale > 0.0f || state.meter < 1.0f - 1.0e-4f;
            return out;
        };

        if (!(dt > 0.0f) || !std::isfinite(dt))
        {
            HoldStep out;
            out.meter01 = state.meter;
            float scale = 1.0f;
            if (state.exhale > 0.0f)
                scale = tuning.exhaleScale;
            else if (state.holding)
                scale = tuning.swayScale;
            out.swayScale = scale;
            out.showMeter = state.holding || state.exhale > 0.0f || state.meter < 1.0f - 1.0e-4f;
            return out;
        }

        if (state.holding && !want)
            state.holding = false;

        const float seconds = tuning.seconds > 1.0e-4f ? tuning.seconds : 1.0e-4f;
        float       scale   = 1.0f;

        if (state.exhale > 0.0f)
        {
            scale = tuning.exhaleScale;
            state.exhale -= dt;
            if (state.exhale < 0.0f)
                state.exhale = 0.0f;
            state.holding = false;
        }
        else if (state.holding || (want && state.meter >= tuning.minToStart))
        {
            state.holding = true;
            scale         = tuning.swayScale;
            state.meter -= dt / seconds;
            // 240 steps of 1/60 across a 4 s meter leave a positive float remainder.
            if (state.meter <= 1.0e-4f)
            {
                state.meter   = 0.0f;
                state.holding = false;
                state.exhale  = tuning.exhaleSeconds > 0.0f ? tuning.exhaleSeconds : 0.0f;
                scale         = tuning.exhaleScale;
            }
        }
        else
        {
            float regen = tuning.regenPerSecond;
            if (!std::isfinite(regen) || regen < 0.0f)
                regen = 0.0f;
            state.meter += regen * dt;
            if (state.meter > 1.0f)
                state.meter = 1.0f;
        }

        return finish(scale);
    }

} // namespace Dark
