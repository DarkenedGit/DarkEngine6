#pragma once

#include "Game/CamouflageFeature.h"
#include "Game/EchoFeature.h"
#include "Game/VisionModesFeature.h"

namespace Dark
{

    class FrameComposer;
    class Renderer;
    class SceneRenderer;

    struct SandboxFrameFeatures
    {
        EchoFeature        echo;
        CamouflageFeature  camouflage;
        VisionModesFeature vision;

        // False if any create or add returns false.
        bool create(Renderer& renderer, SceneRenderer& scene, FrameComposer& composer, const char* tag);
        void release(SceneRenderer& scene, FrameComposer& composer);
    };

} // namespace Dark
