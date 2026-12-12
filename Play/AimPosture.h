#pragma once

#include "Character/PlayerMotor.h"
#include "Play/AimSway.h"

namespace Dark
{

    // Below a real step (walk is 3.6 m/s) and above velocity noise.
    inline constexpr float kAimStillSpeed = 0.25f;

    // Footstep clock starts here. The arm arc uses the same gate.
    inline constexpr float kAimStrideSpeed = 2.0f;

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
        float still  = 0.75f;
        float walk   = 1.0f;
        float run    = 2.0f;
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

    // Upper-half arm arc. Pitch caps at a full walk. Extra speed widens yaw by yawSpeed at twice walk speed.
    // Below kAimStrideSpeed, or when striding is false, the result is zero.
    inline AimAngles sampleArmSwing(const SwingTuning& tuning, float stepU, int side, float horizontalSpeed, bool striding, float adsAlpha, float bodyScale)
    {
        AimAngles out;
        if (!striding)
            return out;
        float speed = horizontalSpeed;
        if (!(speed > 0.0f) || speed != speed)
            return out;
        const float span = kAimWalkSpeed - kAimStrideSpeed;
        float       presence = span > 1.0e-4f ? (speed - kAimStrideSpeed) / span : 1.0f;
        if (!(presence > 0.0f))
            return out;
        if (presence > 1.0f)
            presence = 1.0f;

        float gait = speed / kAimWalkSpeed;
        if (gait > 2.2f)
            gait = 2.2f;
        float yawSpeed = tuning.yawSpeed;
        if (!std::isfinite(yawSpeed))
            yawSpeed = 1.0f;
        float yawFactor = gait;
        if (gait > 1.0f)
            yawFactor = 1.0f + (yawSpeed - 1.0f) * (gait - 1.0f);
        if (yawFactor < 0.0f)
            yawFactor = 0.0f;
        const float pitchFactor = gait < 1.0f ? gait : 1.0f;

        float ads = adsAlpha;
        if (!std::isfinite(ads))
            ads = 0.0f;
        ads = Math::Clamp(ads, 0.0f, 1.0f);
        float adsScale = tuning.adsScale;
        if (!std::isfinite(adsScale))
            adsScale = 1.0f;
        float body = bodyScale;
        if (!std::isfinite(body))
            body = 1.0f;
        const float scale = Math::Lerp(1.0f, adsScale, ads) * body * presence;

        float yawDeg = tuning.yawDeg;
        float pitchDeg = tuning.pitchDeg;
        if (!std::isfinite(yawDeg) || yawDeg < 0.0f)
            yawDeg = 0.0f;
        if (!std::isfinite(pitchDeg) || pitchDeg < 0.0f)
            pitchDeg = 0.0f;

        const ArmArc arc = sampleArmArc(stepU, side);
        out.yaw   = arc.yaw * yawDeg * yawFactor * scale * Math::DegToRad;
        out.pitch = arc.pitch * pitchDeg * pitchFactor * scale * Math::DegToRad;
        return out;
    }

} // namespace Dark
