#pragma once

#include "Render/CullResourceSet.h"
#include "Render/FrameFeatures.h"
#include "Render/Profile.h"
#include "Render/RenderGraphBarriers.h"

#include <cstdint>
#include <initializer_list>
#include <utility>

struct ID3D12Resource;

// The shadow-map writers as declared passes. CPU only, so the native graph tests drive the same
// declarations SceneRenderer uses.
//
// The shadow worker records the directional cascades on the shadow list, which Renderer::endFrame
// submits ahead of the main list in the same ExecuteCommandLists, so those still run before the
// G-buffer. Without the worker the Shadows pass records them on the main list, after the G-buffer.
// No barrier the graph records on the main list can come before that work, so the map starts every
// frame in its write state: it is created in DEPTH_WRITE, and FrameComposer imports it with that
// final layout, so the plan moves it back after the last reader. The Shadows pass then needs no
// barrier of its own, and the barrier into the first reader waits for its depth writes whichever
// list recorded them (the emitter takes that wait from the plan: the tracker never saw the write).
// The local shadow array is recorded on the main list, so its barriers are planned like any other.
// Both arrays are tracked whole: a frame uses one half of each, and the other half moves with it.

namespace Dark
{

    // The shadow maps a frame imports, with their shader-resource views (null when the map is
    // missing: the import is skipped and its handle stays invalid).
    struct FrameShadows
    {
        ID3D12Resource* map         = nullptr;
        uint64_t        mapSrv      = 0;
        ID3D12Resource* localMap    = nullptr;
        uint64_t        localMapSrv = 0;
    };

    struct ShadowTargets
    {
        Rg::TextureHandle map;
    };

    // The state the directional shadow map is created in; its layout is the import's final layout.
    inline Rg::UseState shadowFrameStartState()
    {
        return Rg::useState(Rg::Use::DepthWrite, Rg::ResourceKind::Texture, Rg::Queue::Graphics);
    }

    // The FrameCull entry: one pass with no uses, ahead of the GBuffer pass that draws from its cull.
    // It records the frame's GPU cull or kicks the shadow worker.
    // `exec(PassContext&, const Rg::NoData&)`.
    template <class Exec> void addFrameCullPass(FeatureBuilder& b, Exec&& exec)
    {
        b.addPass<Rg::NoData>("FrameCull", [](Rg::PassBuilder& pb, Rg::NoData&) { pb.flags(Rg::PassFlags::SideEffect); }, std::forward<Exec>(exec));
    }

    // The shadow-view cull on the async compute queue: the static and skinned depth views (cascades
    // and local faces) culled into each list's depth set while the G-buffer draws. FrameCull keeps the
    // camera view on the main list. The depth sets are imported buffers: ShadowCull zeros each view's
    // counters, compacts and writes the arguments (all Uav), and Shadows / LocalShadows read them
    // (IndirectArgs, AnySrv), so the graph puts the cross-queue wait in front of the first shadow
    // pass and none in front of the G-buffer. Off (no async compute, a list not ready, no depth
    // views, or a frame the shadow worker records): no pass and FrameCull culls every view as before.
    // The worker culls its cascades into the same depth sets on the shadow list, which the graphics
    // queue runs alongside the compute queue's work, so a frame it records must not also write them
    // from the compute queue.

    // The planned parts of one frame's cull.
    struct ShadowCullInputs
    {
        bool     asyncCompute = false; // the frame graph's CompileOptions::asyncCompute
        bool     staticReady  = false; // DrawList::asyncShadowCullReady
        uint32_t staticViews  = 0;     // its GPU depth views
        bool     skinnedReady = false; // SkinnedInstanceBuffer::asyncShadowCullReady
        uint32_t skinnedViews = 0;     // its depth views with batches
        bool     shadowWorker = false; // the shadow worker records this frame's cascades
    };
    struct ShadowCullPlan
    {
        bool statics = false;
        bool skinned = false;
        bool active() const
        {
            return statics || skinned;
        }
    };
    constexpr ShadowCullPlan planShadowCull(const ShadowCullInputs& in)
    {
        if (!in.asyncCompute || in.shadowWorker)
            return {};
        return { in.staticReady && in.staticViews > 0, in.skinnedReady && in.skinnedViews > 0 };
    }

    // The natives the frame imports (CullDepthBuffers: this frame slot's depth set of each list).
    struct ShadowCullBuffers
    {
        CullDepthBuffers statics;
        CullDepthBuffers skinned;
    };
    struct ShadowCullPart
    {
        Rg::BufferHandle args, indices, counters;
        bool             valid() const
        {
            return args.valid() && indices.valid() && counters.valid();
        }
    };
    struct ShadowCullHandles
    {
        ShadowCullPart statics;
        ShadowCullPart skinned;
        bool           any() const
        {
            return statics.valid() || skinned.valid();
        }
    };

    // Imports the planned parts' buffers (a part with a missing native stays invalid).
    inline ShadowCullHandles importShadowCull(Rg::RenderGraph& g, const ShadowCullBuffers& buffers, const ShadowCullPlan& plan)
    {
        const auto part = [&g](const CullDepthBuffers& in, const char* args, const char* indices, const char* counters)
        {
            ShadowCullPart out;
            if (!in.complete())
                return out;
            out.args     = g.importBuffer(args, Rg::BufferDesc{ in.args.bytes, 0 }, in.args.resource);
            out.indices  = g.importBuffer(indices, Rg::BufferDesc{ in.indices.bytes, sizeof(uint32_t) }, in.indices.resource);
            out.counters = g.importBuffer(counters, Rg::BufferDesc{ in.counters.bytes, sizeof(uint32_t) }, in.counters.resource);
            if (!out.valid())
                return ShadowCullPart{};
            return out;
        };
        ShadowCullHandles h;
        if (plan.statics)
            h.statics = part(buffers.statics, "DE.ShadowCull.Args", "DE.ShadowCull.Indices", "DE.ShadowCull.Counters");
        if (plan.skinned)
            h.skinned = part(buffers.skinned, "DE.ShadowCull.SkinnedArgs", "DE.ShadowCull.SkinnedIndices", "DE.ShadowCull.SkinnedCounters");
        return h;
    }

    // ShadowCull on the async compute queue (Graphics when the frame compiles without async
    // compute), with its own GPU scope. Updates `h` to the versions it wrote. No pass when `h` has no
    // part. `exec(PassContext&, const Rg::NoData&)`.
    template <class Exec> bool addShadowCullPass(FeatureBuilder& b, ShadowCullHandles& h, Exec&& exec)
    {
        if (!h.any())
            return false;
        b.addPass<Rg::NoData>(
            "ShadowCull",
            [&](Rg::PassBuilder& pb, Rg::NoData&)
            {
                pb.queue(Rg::Queue::AsyncCompute);
                pb.scope("Shadow Cull", ProfileColor::Shadows);
                for (ShadowCullPart* part : { &h.statics, &h.skinned })
                {
                    if (!part->valid())
                        continue;
                    part->counters = pb.readWrite(part->counters, Rg::Use::Uav);
                    part->indices  = pb.write(part->indices, Rg::Use::Uav);
                    part->args     = pb.write(part->args, Rg::Use::Uav);
                }
            },
            std::forward<Exec>(exec));
        return true;
    }

    // A shadow pass's reads of the culled depth sets: the arguments its ExecuteIndirect draws read and
    // the indices its vertex shader reads.
    inline void declareShadowCullReads(Rg::PassBuilder& pb, const ShadowCullHandles& h)
    {
        for (const ShadowCullPart* part : { &h.statics, &h.skinned })
        {
            if (!part->valid())
                continue;
            pb.read(part->args, Rg::Use::IndirectArgs);
            pb.read(part->indices, Rg::Use::AnySrv);
        }
    }

    // The Shadows entry: one pass after the G-buffer that records the main-list cascades, writing the
    // whole map (no barrier: it starts the frame writable). It always runs when shadows are on
    // (without a FrameCull entry it records the frame's cull too), so it is a side effect even
    // without a map. When EnginePass::DirectionalShadows is off, the entry adds no pass and publishes
    // a disabled output.
    // `exec(PassContext&, const ShadowTargets&)`.
    template <class Exec> void addShadowPass(FeatureBuilder& b, Exec&& exec, const ShadowCullHandles* cull = nullptr)
    {
        const Rg::TextureHandle in = b.handle(RenderResource::Shadow);
        ShadowTargets           out;
        b.addPass<ShadowTargets>(
            "Shadows",
            [&](Rg::PassBuilder& pb, ShadowTargets& d)
            {
                pb.flags(Rg::PassFlags::SideEffect);
                d.map = in.valid() ? pb.write(in, Rg::Use::DepthWrite) : Rg::TextureHandle{};
                out   = d;
                if (cull)
                    declareShadowCullReads(pb, *cull);
            },
            std::forward<Exec>(exec));
        if (out.map.valid())
            b.set(RenderResource::Shadow, out.map);
    }

    // The LocalShadows entry: one pass that clears this frame's half of the array and draws each face
    // into it. Returns false (and adds nothing) without the array. When EnginePass::LocalShadows is
    // off, the entry adds no pass and publishes a disabled output.
    template <class Exec> bool addLocalShadowPass(FeatureBuilder& b, Exec&& exec, const ShadowCullHandles* cull = nullptr)
    {
        const Rg::TextureHandle in = b.handle(RenderResource::LocalShadow);
        if (!in.valid())
            return false;
        ShadowTargets out;
        b.addPass<ShadowTargets>(
            "LocalShadows",
            [&](Rg::PassBuilder& pb, ShadowTargets& d)
            {
                d.map = pb.write(in, Rg::Use::DepthWrite);
                out   = d;
                if (cull)
                    declareShadowCullReads(pb, *cull);
            },
            std::forward<Exec>(exec));
        b.set(RenderResource::LocalShadow, out.map);
        return true;
    }

} // namespace Dark
