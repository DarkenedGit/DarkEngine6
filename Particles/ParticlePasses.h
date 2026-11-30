#pragma once

#include "Particles/ParticleInputs.h"
#include "Render/HdrPassViews.h"
#include "Render/RgViews.h"

#include <utility>

namespace Dark
{

    class Renderer;

    // The Particles pass (PassId::Particles): `draw(Rg::PassContext&, D3D12_CPU_DESCRIPTOR_HANDLE
    // depthSrv, D3D12_CPU_DESCRIPTOR_HANDLE attribSrv)` with HDR + read-only depth bound. With an async
    // `sim` frame the pass only draws: no compute reads (a null attrib view) and the reads of what
    // ParticleSim wrote. Without the scene targets the entry only logs.
    template <class Draw> void addParticlesPasses(FeatureBuilder& b, Renderer& renderer, Draw&& draw, const ParticleSimFrame* sim = nullptr)
    {
        Renderer* const rr    = &renderer;
        const bool      async = sim && sim->plan.async;
        if (!addHdrDrawPass(
                b, "Particles", particlesUses(async),
                [rr, draw = std::forward<Draw>(draw)](Rg::PassContext& c, const HdrDrawTargets& d)
                {
                    bindHdrDepthRead(c, *rr, d.hdr, d.depth);
                    draw(c, rgSrvCpu(c, d.depth), rgSrvCpu(c, d.attrib));
                },
                [sim, async](Rg::PassBuilder& pb)
                {
                    if (async)
                        declareParticleDrawReads(pb, *sim);
                }))
            b.opaque("Particles", {}, {}, [](Rg::PassContext&) { logMissingSceneTargets("Particles"); });
    }

} // namespace Dark
