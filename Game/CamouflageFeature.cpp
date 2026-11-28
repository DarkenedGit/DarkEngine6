#include "Game/CamouflageFeature.h"

#include "Core/Log.h"
#include "Render/FrameFeatures.h"
#include "Render/GraphTargets.h"
#include "Render/HdrDrawInputs.h"
#include "Render/HdrPassViews.h"
#include "Render/Renderer.h"
#include "Render/RgViews.h"

#include <utility>

namespace Dark
{

    bool CamouflageFeature::create(Renderer& renderer, const char* tag)
    {
        if (m_pipeline.create(renderer.device(), renderer.sceneColorFormat()))
            return true;
        DE_LOG_ERROR(LogCategory::Render, "{}: CamouflagePipeline create failed — camouflage disabled", tag);
        return false;
    }

    void CamouflageFeature::release()
    {
        m_pipeline.release();
    }

    void CamouflageFeature::addPasses(FeatureBuilder& b, Renderer& renderer, const WorldDrawContext& draws)
    {
        const Draw draw = std::exchange(m_draw, Draw{});
        if (!draw.fn || !m_pipeline.isValid())
            return;
        Renderer* const rr = &renderer;
        // The refracted copy is a graph transient, so only frames with the body hold memory for it.
        // It needs a transient heap; without one the opaque fallback below runs and the frame still renders.
        const GraphTargets* const targets = renderer.targets();
        HdrTransientCopy          copy;
        copy.name        = "DE.Camouflage.SceneCopy";
        copy.desc.format = static_cast<uint32_t>(m_pipeline.copyFormat());
        if (!(targets && targets->valid() && targets->transients().ready()) || !addHdrCopyDepthWritePasses(
                                                                                   b, "Camouflage.Copy", "Camouflage", copy, [](Rg::PassContext& c, const HdrCopyTargets& d) { copyHdr(c, d); },
                                                                                   [rr, draw, draws](Rg::PassContext& c, const HdrCopyTargets& d)
                                                                                   {
                                                                                       bindHdrDepthWrite(c, *rr, d.hdr, d.depth);
                                                                                       draw(c, rgSrvTable(c, { d.copy }), draws);
                                                                                   }))
            b.opaque("Camouflage", {}, {}, [](Rg::PassContext&) { logMissingSceneTargets("Camouflage"); });
    }

} // namespace Dark
