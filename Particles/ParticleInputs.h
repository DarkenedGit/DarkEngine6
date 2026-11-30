#pragma once

#include "Render/HdrDrawInputs.h"
#include "Render/Profile.h"

#include <cstdint>
#include <utility>
#include <vector>

struct ID3D12Resource;

// What the GPU particle passes use. CPU only, so the native graph tests drive the same declarations
// the hosts use.
//
// The sim steps the emitters in the Particles pass on the graphics queue, against this frame's
// depth. With async compute on and the compute queue ready it runs in ParticleSim on the async
// compute queue instead, ahead of the G-buffer, against last frame's depth: the Particles entry
// copies depth into the ParticleDepthHistory pair (after the Game slot, so a body drawn there is in
// it) and the next frame's sim reads that copy with the camera that drew it. A frame without a valid
// copy (the first one, a resize, a camera cut) steps its emitters in Particles as before.
//
// The pools are not graph resources on the graphics path. On the async path each pool's buffers are
// imported for the frame: ParticleSim writes them (Uav) and Particles reads them (AnySrv), so the
// graph puts the compute-to-graphics wait in front of Particles and none in front of the G-buffer.
// The history read makes the sim wait for this frame's graphics prologue, so last frame's graphics
// work on the copy and on the pools has finished before it starts.

namespace Dark
{

    // HDR and read-only depth, like the other HDR draws. A sim recorded in the pass samples depth and
    // the G-buffer attrib from compute, so both are declared for compute as well; with the sim on the
    // async queue the pass only draws.
    inline HdrDrawUses particlesUses(bool asyncSim = false)
    {
        HdrDrawUses u;
        u.computeDepth  = !asyncSim;
        u.computeAttrib = !asyncSim;
        return u;
    }

    struct ParticleSimInputs
    {
        bool asyncCompute = false; // the frame graph's CompileOptions::asyncCompute
        bool ready        = false; // the GPU particle pipeline and its views exist
        bool simulate     = false; // a prepared frame with GPU emitters to step
        bool historyValid = false; // last frame's depth copy (ParticleDepthHistory prev) and its camera
    };
    struct ParticleSimPlan
    {
        bool history = false; // request the depth history and copy this frame's depth into it
        bool async   = false; // ParticleSim steps the emitters and Particles only draws them
    };
    constexpr ParticleSimPlan planParticleSim(const ParticleSimInputs& in)
    {
        ParticleSimPlan plan;
        plan.history = in.asyncCompute && in.ready && in.simulate;
        plan.async   = plan.history && in.historyValid;
        return plan;
    }

    struct ParticleBuffer
    {
        ID3D12Resource* resource = nullptr;
        uint64_t        bytes    = 0;
    };
    // One pool's buffers as the async sim touches them this frame. The child buffers, events, counter
    // and child head exist only for a pool that spawns secondaries.
    struct ParticlePoolBuffers
    {
        ParticleBuffer write, read;           // the particles: this frame's slot, the other slot
        ParticleBuffer childWrite, childRead; // the secondaries, likewise
        ParticleBuffer events, counter;       // this frame's slot
        ParticleBuffer childHead;
    };
    struct ParticlePoolHandles
    {
        Rg::BufferHandle write, read, childWrite, childRead, events, counter, childHead;
    };
    struct ParticleSimFrame
    {
        ParticleSimPlan                  plan;
        std::vector<ParticlePoolHandles> pools;
    };

    // Imports every pool's buffers into `out`. A missing optional buffer stays invalid; false (and `out`
    // cleared) when a pool's particle slots do not import, so the frame keeps the sim in Particles.
    inline bool importParticlePools(Rg::RenderGraph& g, const ParticlePoolBuffers* pools, uint32_t count, std::vector<ParticlePoolHandles>& out)
    {
        out.clear();
        const auto import = [&g](const ParticleBuffer& in, const char* name, uint32_t stride)
        { return in.resource && in.bytes > 0 ? g.importBuffer(name, Rg::BufferDesc{ in.bytes, stride }, in.resource) : Rg::BufferHandle{}; };
        for (uint32_t i = 0; i < count; ++i)
        {
            const ParticlePoolBuffers& in = pools[i];
            ParticlePoolHandles        h;
            h.write      = import(in.write, "DE.ParticleSim.Particles", 64);
            h.read       = import(in.read, "DE.ParticleSim.ParticlesPrev", 64);
            h.childWrite = import(in.childWrite, "DE.ParticleSim.Child", 64);
            h.childRead  = import(in.childRead, "DE.ParticleSim.ChildPrev", 64);
            h.events     = import(in.events, "DE.ParticleSim.Events", 32);
            h.counter    = import(in.counter, "DE.ParticleSim.Counter", sizeof(uint32_t));
            h.childHead  = import(in.childHead, "DE.ParticleSim.ChildHead", sizeof(uint32_t));
            if (!h.write.valid() || !h.read.valid())
            {
                out.clear();
                return false;
            }
            out.push_back(h);
        }
        return !out.empty();
    }

    struct ParticleSimTargets
    {
        Rg::TextureHandle depth; // last frame's depth copy
    };

    // ParticleSim on the async compute queue, with its own GPU scope: reads last frame's depth copy
    // and steps every pool (its write slots, events, counter and child head are Uav; the other slots
    // are read). A side effect: the pools carry the emitters into the next frame. Updates `f` to the
    // versions it wrote. No pass (false) unless the plan is async with the copy and the pools.
    // `exec(PassContext&, const ParticleSimTargets&)`.
    template <class Exec> bool addParticleSimPass(FeatureBuilder& b, ParticleSimFrame& f, Exec&& exec)
    {
        const Rg::TextureHandle depth = b.prev(RenderResource::ParticleDepthHistory);
        if (!f.plan.async || !depth.valid() || f.pools.empty())
            return false;
        b.addPass<ParticleSimTargets>(
            "ParticleSim",
            [&](Rg::PassBuilder& pb, ParticleSimTargets& d)
            {
                pb.queue(Rg::Queue::AsyncCompute);
                pb.flags(Rg::PassFlags::SideEffect);
                pb.scope("GPU Particle Sim", ProfileColor::Particles);
                d.depth = pb.read(depth, Rg::Use::ComputeSrv);
                for (ParticlePoolHandles& h : f.pools)
                {
                    h.write = pb.readWrite(h.write, Rg::Use::Uav);
                    h.read  = pb.read(h.read, Rg::Use::ComputeSrv);
                    if (h.childWrite.valid())
                        h.childWrite = pb.readWrite(h.childWrite, Rg::Use::Uav);
                    if (h.childRead.valid())
                        h.childRead = pb.read(h.childRead, Rg::Use::ComputeSrv);
                    for (Rg::BufferHandle* uav : { &h.events, &h.counter, &h.childHead })
                        if (uav->valid())
                            *uav = pb.readWrite(*uav, Rg::Use::Uav);
                }
            },
            std::forward<Exec>(exec));
        return true;
    }

    // The Particles pass's reads of what ParticleSim wrote: each pool's write slots, which its vertex
    // shader reads.
    inline void declareParticleDrawReads(Rg::PassBuilder& pb, const ParticleSimFrame& f)
    {
        for (const ParticlePoolHandles& h : f.pools)
        {
            pb.read(h.write, Rg::Use::AnySrv);
            if (h.childWrite.valid())
                pb.read(h.childWrite, Rg::Use::AnySrv);
        }
    }

    struct ParticleDepthCopyTargets
    {
        Rg::TextureHandle depth, history;
    };

    // The Particles entry's copy of this frame's depth into the ParticleDepthHistory pair (graphics),
    // ahead of the draw. No pass (false) unless the plan asked for the history and it exists.
    // `exec(PassContext&, const ParticleDepthCopyTargets&)`.
    template <class Exec> bool addParticleDepthCopyPass(FeatureBuilder& b, const ParticleSimPlan& plan, Exec&& exec)
    {
        const Rg::TextureHandle depth   = b.handle(RenderResource::Depth);
        const Rg::TextureHandle history = b.handle(RenderResource::ParticleDepthHistory);
        if (!plan.history || !depth.valid() || !history.valid())
            return false;
        ParticleDepthCopyTargets out;
        b.addPass<ParticleDepthCopyTargets>(
            "ParticleDepth.Copy",
            [&](Rg::PassBuilder& pb, ParticleDepthCopyTargets& d)
            {
                d.depth   = pb.read(depth, Rg::Use::CopySrc);
                d.history = pb.write(history, Rg::Use::CopyDst);
                out       = d;
            },
            std::forward<Exec>(exec));
        b.set(RenderResource::ParticleDepthHistory, out.history);
        return true;
    }

} // namespace Dark
