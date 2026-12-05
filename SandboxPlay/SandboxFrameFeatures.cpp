#include "SandboxPlay/SandboxFrameFeatures.h"

#include "Render/FrameComposer.h"
#include "Render/SceneRenderer.h"

namespace Dark
{

    bool SandboxFrameFeatures::create(Renderer& renderer, SceneRenderer& scene, FrameComposer& composer, const char* tag)
    {
        if (!echo.create(renderer, tag))
            return false;
        // Vision first in the game slot, so the camouflaged body draws over the heat picture.
        if (!vision.create(renderer, tag))
            return false;
        if (!scene.addGameFeature(&vision))
            return false;
        if (!composer.setupHooks().add(&vision))
            return false;
        if (!camouflage.create(renderer, tag))
            return false;
        return scene.addGameFeature(&camouflage);
    }

    void SandboxFrameFeatures::release(SceneRenderer& scene, FrameComposer& composer)
    {
        echo.release();
        camouflage.release();
        composer.setupHooks().remove(&vision);
        scene.removeGameFeature(&vision);
        vision.release();
    }

} // namespace Dark
