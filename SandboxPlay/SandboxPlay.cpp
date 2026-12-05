#include "SandboxPlay/SandboxPlay.h"

#include "Core/Log.h"
#include "Game/EchoChirpFile.h"
#include "Input/Input.h"
#include "Math/MathHelper.h"

namespace Dark
{

    namespace
    {
        constexpr float kNightSightBlendSeconds  = 0.5f;
        constexpr float kInfraredBlendSeconds    = 0.5f;
        constexpr float kUltravioletBlendSeconds = 0.5f;
        constexpr float kEchoBlendSeconds        = 0.5f;
    } // namespace

    void sandboxTickVision(SandboxPlayState& state, Input& input, bool uiKeys, bool playerAlive, float dt, const EchoChirpSettings* chirp)
    {
        if (!uiKeys && playerAlive && input.actionPressed("night_sight"))
        {
            state.nightSightOn = !state.nightSightOn;
            DE_LOG_INFO("Sandbox: night sight = {}", state.nightSightOn);
        }
        if (!uiKeys && playerAlive && input.actionPressed("infrared"))
        {
            state.infraredOn = !state.infraredOn;
            DE_LOG_INFO("Sandbox: infrared = {}", state.infraredOn);
            if (state.infraredOn)
            {
                state.ultravioletOn = false;
                state.ultraviolet   = 0.0f;
                state.echoOn        = false;
                state.echo          = 0.0f;
                state.echoHaveChirp = false;
                state.echoCapture   = false;
            }
        }
        if (!uiKeys && playerAlive && input.actionPressed("ultraviolet"))
        {
            state.ultravioletOn = !state.ultravioletOn;
            DE_LOG_INFO("Sandbox: ultraviolet = {}", state.ultravioletOn);
            if (state.ultravioletOn)
            {
                state.infraredOn    = false;
                state.infrared      = 0.0f;
                state.echoOn        = false;
                state.echo          = 0.0f;
                state.echoHaveChirp = false;
                state.echoCapture   = false;
            }
        }
        if (!uiKeys && playerAlive && input.actionPressed("echolocation"))
        {
            state.echoOn = !state.echoOn;
            DE_LOG_INFO("Sandbox: echolocation = {}", state.echoOn);
            if (state.echoOn)
            {
                state.infraredOn    = false;
                state.infrared      = 0.0f;
                state.ultravioletOn = false;
                state.ultraviolet   = 0.0f;
                state.echoHaveChirp = false;
                state.echoCapture   = true;
                state.echoChirpAge  = 0.0f;
            }
        }
        if (!playerAlive)
        {
            state.nightSightOn  = false;
            state.nightSight    = 0.0f;
            state.infraredOn    = false;
            state.infrared      = 0.0f;
            state.ultravioletOn = false;
            state.ultraviolet   = 0.0f;
            state.echoOn        = false;
            state.echo          = 0.0f;
            state.echoHaveChirp = false;
            state.echoCapture   = false;
        }
        else
        {
            const float target = state.nightSightOn ? 1.0f : 0.0f;
            const float step   = dt > 0.0f ? dt / kNightSightBlendSeconds : 0.0f;
            if (state.nightSight < target)
                state.nightSight = Math::Min(target, state.nightSight + step);
            else
                state.nightSight = Math::Max(target, state.nightSight - step);

            const float heatTarget = state.infraredOn ? 1.0f : 0.0f;
            const float heatStep   = dt > 0.0f ? dt / kInfraredBlendSeconds : 0.0f;
            if (state.infrared < heatTarget)
                state.infrared = Math::Min(heatTarget, state.infrared + heatStep);
            else
                state.infrared = Math::Max(heatTarget, state.infrared - heatStep);

            const float uvTarget = state.ultravioletOn ? 1.0f : 0.0f;
            const float uvStep   = dt > 0.0f ? dt / kUltravioletBlendSeconds : 0.0f;
            if (state.ultraviolet < uvTarget)
                state.ultraviolet = Math::Min(uvTarget, state.ultraviolet + uvStep);
            else
                state.ultraviolet = Math::Max(uvTarget, state.ultraviolet - uvStep);

            const float echoTarget = state.echoOn ? 1.0f : 0.0f;
            const float echoStep   = dt > 0.0f ? dt / kEchoBlendSeconds : 0.0f;
            if (state.echo < echoTarget)
                state.echo = Math::Min(echoTarget, state.echo + echoStep);
            else
                state.echo = Math::Max(echoTarget, state.echo - echoStep);

            if (state.echoOn || state.echo > 0.0f)
            {
                state.echoChirpAge += dt;
                if (chirp != nullptr && (!state.echoHaveChirp || state.echoChirpAge >= chirp->periodSeconds))
                {
                    state.echoCapture  = true;
                    state.echoChirpAge = 0.0f;
                }
            }
        }
    }

    void sandboxClearVisionOnRespawn(SandboxPlayState& state)
    {
        state.nightSightOn  = false;
        state.nightSight    = 0.0f;
        state.infraredOn    = false;
        state.infrared      = 0.0f;
        state.ultravioletOn = false;
        state.ultraviolet   = 0.0f;
        state.echoOn        = false;
        state.echo          = 0.0f;
        state.echoHaveChirp = false;
        state.echoCapture   = false;
    }

} // namespace Dark
