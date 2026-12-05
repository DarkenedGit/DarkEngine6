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
        const bool deferred = std::exchange(m_copyDeferred, false);
        const CamouflageBodyBounds* const bodies = std::exchange(m_copyBodies, nullptr);
        const uint32_t                    count  = std::exchange(m_copyBodyCount, 0u);
        const Math::Matrix4f* const       viewProj = std::exchange(m_copyViewProj, nullptr);
        const uint32_t                    width  = std::exchange(m_copyWidth, 0u);
        const uint32_t                    height = std::exchange(m_copyHeight, 0u);
        const bool                        skinned = std::exchange(m_copySkinned, false);
        const CamouflageCopyRect          fixed = std::exchange(m_copyRect, CamouflageCopyRect{ CamouflageCopyKind::Full });
        if (!draw.fn || !m_pipeline.isValid())
            return;
        Renderer* const rr = &renderer;
        // The refracted copy is a graph transient, so only frames with the body hold memory for it.
        // It needs a transient heap; without one the opaque fallback below runs and the frame still renders.
        const GraphTargets* const targets = renderer.targets();
        HdrTransientCopy          copy;
        copy.name        = "DE.Camouflage.SceneCopy";
        copy.desc.format = static_cast<uint32_t>(m_pipeline.copyFormat());
        const auto copyExec = [deferred, bodies, count, viewProj, width, height, skinned, fixed](Rg::PassContext& c, const HdrCopyTargets& d)
        {
            // viewProj is written by the G-buffer execute body; this runs after that pass.
            CamouflageCopyRect rect = fixed;
            if (deferred)
            {
                if (!viewProj && !skinned)
                {
                    rect      = CamouflageCopyRect{};
                    rect.kind = CamouflageCopyKind::Full;
                }
                else
                    rect = camouflageBodyCopyRect(bodies, count, skinned, viewProj ? *viewProj : Math::Matrix4f(), width, height);
            }
            if (rect.kind == CamouflageCopyKind::Empty)
                return;
            if (rect.kind == CamouflageCopyKind::Region)
                copyHdrRegion(c, d, rect.x, rect.y, rect.width, rect.height);
            else
                copyHdr(c, d);
        };
        const auto drawExec = [rr, draw, draws](Rg::PassContext& c, const HdrCopyTargets& d)
        {
            bindHdrDepthWrite(c, *rr, d.hdr, d.depth);
            draw(c, rgSrvTable(c, { d.copy }), draws);
        };
        if (!(targets && targets->valid() && targets->transients().ready()) || !addHdrCopyDepthWritePasses(b, "Camouflage.Copy", "Camouflage", copy, copyExec, drawExec))
            b.opaque("Camouflage", {}, {}, [](Rg::PassContext&) { logMissingSceneTargets("Camouflage"); });
    }

} // namespace Dark
