#pragma once

#include "Character/PlayerMotor.h"

namespace Dark
{

    // Below a real step (walk is 3.6 m/s) and above velocity noise.
    inline constexpr float kAimStillSpeed = 0.25f;

    enum class AimPosture
    {
        Still,
        Walk,
        Run,
        Crouch,
        Air,
    };

    struct AimPostureInput
    {
        PlayerMoveState state           = PlayerMoveState::Grounded;
        bool            sprint          = false;
        float           horizontalSpeed = 0.0f;
    };

    struct StanceTuning
    {
        float still  = 0.55f;
        float walk   = 1.0f;
        float run    = 1.65f;
        float crouch = 0.40f;
        float air    = 1.85f;
    };

    inline AimPosture classifyAimPosture(const AimPostureInput& in)
    {
        switch (in.state)
        {
        case PlayerMoveState::Crouch:
            return AimPosture::Crouch;
        case PlayerMoveState::Jumping:
        case PlayerMoveState::Falling:
            return AimPosture::Air;
        case PlayerMoveState::Dodge:
        case PlayerMoveState::WallRun:
            return AimPosture::Run;
        case PlayerMoveState::Swimming:
            return AimPosture::Walk;
        case PlayerMoveState::Hang:
            return AimPosture::Still;
        case PlayerMoveState::Grounded:
        default:
            break;
        }
        if (in.sprint)
            return AimPosture::Run;
        float speed = in.horizontalSpeed;
        if (!(speed > 0.0f) || speed != speed)
            speed = 0.0f;
        if (speed >= kAimStillSpeed)
            return AimPosture::Walk;
        return AimPosture::Still;
    }

    inline float stanceScale(AimPosture posture, const StanceTuning& tuning)
    {
        switch (posture)
        {
        case AimPosture::Walk:
            return tuning.walk;
        case AimPosture::Run:
            return tuning.run;
        case AimPosture::Crouch:
            return tuning.crouch;
        case AimPosture::Air:
            return tuning.air;
        case AimPosture::Still:
        default:
            return tuning.still;
        }
    }

    // A full walk. Faster than this speeds the wander up and grows it.
    inline constexpr float kAimWalkSpeed = 3.6f;

    // Amplitude and clock around a full walk. Both are 1 at kAimWalkSpeed.
    struct AimGait
    {
        float amplitude = 1.0f;
        float timeScale = 1.0f;
    };

    inline AimGait aimGait(float horizontalSpeed)
    {
        float speed = horizontalSpeed;
        if (!(speed > 0.0f) || speed != speed)
            speed = 0.0f;
        const float gait = speed / kAimWalkSpeed;
        const float capped = gait > 1.5f ? 1.5f : gait;
        float rate = 0.25f + gait * 0.75f;
        if (rate > 2.2f)
            rate = 2.2f;
        AimGait out;
        out.amplitude = 0.40f + 0.60f * capped;
        out.timeScale = rate;
        return out;
    }

} // namespace Dark
