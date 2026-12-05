#pragma once

#include "Math/Matrix4f.h"
#include "Math/Vector3f.h"

namespace Dark
{

    class Input;
    struct EchoChirpSettings;

    struct SandboxPlayState
    {
        bool           camouflage    = false;
        bool           nightSightOn  = false;
        float          nightSight    = 0.0f;
        bool           infraredOn    = false;
        float          infrared      = 0.0f;
        bool           ultravioletOn = false;
        float          ultraviolet   = 0.0f;
        bool           echoOn        = false;
        float          echo          = 0.0f;
        float          echoChirpAge  = 0.0f;
        bool           echoCapture   = false;
        bool           echoHaveChirp = false;
        Math::Matrix4f echoChirpViewProj{};
        Math::Vector3f echoChirpPos{ 0.0f, 0.0f, 0.0f };
    };

    // dt is scaled sim time. Zero holds the blends. A null chirp does not fire a capture.
    void sandboxTickVision(SandboxPlayState& state, Input& input, bool uiKeys, bool playerAlive, float dt, const EchoChirpSettings* chirp);

    // Picture flags only. Does not clear camouflage.
    void sandboxClearVisionOnRespawn(SandboxPlayState& state);

} // namespace Dark
