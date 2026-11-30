#include <gtest/gtest.h>

#include "Render/FrameFeatures.h"
#include "Render/FrameView.h"
#include "Render/RenderFeature.h"
#include "Render/RenderGraph.h"
#include "Render/ShadowFeature.h"
#include "Render/ShadowInputs.h"

#include <algorithm>
#include <string>
#include <vector>

// The shadow-view cull on the async compute queue (Render/ShadowInputs.h): when it is planned, what
// the frame graph makes of its pass on the async Sandbox list (its queue, its place after FrameCull,
// the cross-queue wait in front of the first shadow pass and none in front of the G-buffer, no
// graphics barrier on the depth sets), and that a frame without the lists adds none of it.

using namespace Dark;

namespace
{
    ID3D12Resource* fakeResource(uint32_t n)
    {
        return reinterpret_cast<ID3D12Resource*>(static_cast<uintptr_t>(0x4000 + n * 0x10));
    }

    Rg::TextureDesc absDesc(uint32_t format)
    {
        Rg::TextureDesc d;
        d.sizeMode = Rg::SizeMode::Absolute;
        d.width    = 320;
        d.height   = 180;
        d.format   = format;
        return d;
    }

    CullDepthBuffers depthBuffers(uint32_t base)
    {
        CullDepthBuffers b;
        b.args     = { fakeResource(base), 4096 };
        b.indices  = { fakeResource(base + 1), 8192 };
        b.counters = { fakeResource(base + 2), 1024 };
        return b;
    }

    // The async Sandbox list with FrameCull (plus the cull), a declared G-buffer stand-in, Shadows and
    // LocalShadows reading the cull, and every other entry a stub.
    struct CullFrame
    {
        Rg::RenderGraph   graph;
        FeatureFrame      features;
        ShadowCullHandles handles;
        bool              async      = true;
        bool              skinned    = true;
        bool              shadowRead = true; // Shadows and LocalShadows declare the cull's reads
        bool              compiled   = false;

        bool run()
        {
            uint32_t           count = 0;
            const FeaturePass* list  = sandboxFeatures(count, async);
            Rg::CompileOptions o;
            o.asyncCompute = async;
            graph.setOptions(o);
            graph.beginFrame(320, 180);
            features.begin(list, count);
            features.importResource(graph, RenderResource::Depth, fakeResource(90), absDesc(40));
            features.importResource(graph, RenderResource::Shadow, fakeResource(91), absDesc(40), Rg::Layout::DepthStencilWrite);
            features.importResource(graph, RenderResource::LocalShadow, fakeResource(92), absDesc(40));
            features.declare(PassId::FrameCull,
                             [this](FeatureBuilder& b)
                             {
                                 addFrameCullPass(b, [](Rg::PassContext&, const Rg::NoData&) {});
                                 ShadowCullBuffers buffers;
                                 buffers.statics = depthBuffers(0);
                                 if (skinned)
                                     buffers.skinned = depthBuffers(8);
                                 const ShadowCullPlan plan{ true, skinned };
                                 handles = importShadowCull(b.graph(), buffers, plan);
                                 addShadowCullPass(b, handles, [](Rg::PassContext&, const Rg::NoData&) {});
                             });
            features.declare(PassId::GBuffer,
                             [](FeatureBuilder& b)
                             {
                                 const Rg::TextureHandle in = b.handle(RenderResource::Depth);
                                 Rg::TextureHandle       out;
                                 b.addPass<Rg::NoData>("GBuffer", [&](Rg::PassBuilder& pb, Rg::NoData&) { out = pb.write(in, Rg::Use::DepthWrite); }, [](Rg::PassContext&, const Rg::NoData&) {});
                                 b.set(RenderResource::Depth, out);
                             });
            features.declare(PassId::Shadows, [this](FeatureBuilder& b) { addShadowPass(b, [](Rg::PassContext&, const ShadowTargets&) {}, shadowRead ? &handles : nullptr); });
            features.declare(PassId::LocalShadows, [this](FeatureBuilder& b) { addLocalShadowPass(b, [](Rg::PassContext&, const ShadowTargets&) {}, shadowRead ? &handles : nullptr); });
            for (uint32_t i = 0; i < count; ++i)
            {
                const PassId id = list[i].id;
                if (!features.isSet(id))
                    features.set(id, [](Rg::PassContext&) {});
            }
            compiled = features.compileFrame(graph, "shadow-cull");
            return compiled;
        }

        uint32_t find(const char* name) const
        {
            return graph.findPass(name);
        }

        bool waitsBefore(uint32_t pass, Rg::Queue signal) const
        {
            for (const Rg::SyncPoint& s : graph.syncPoints())
                if (s.beforePass == pass && s.signalQueue == signal)
                    return true;
            return false;
        }
    };
} // namespace

TEST(ShadowCull, PlanNeedsAsyncComputeAReadyListAndDepthViews)
{
    EXPECT_FALSE(planShadowCull({ false, true, 4, true, 4 }).active());
    EXPECT_FALSE(planShadowCull({ true, false, 4, false, 4 }).active());
    EXPECT_FALSE(planShadowCull({ true, true, 0, true, 0 }).active());

    const ShadowCullPlan staticOnly = planShadowCull({ true, true, 3, true, 0 });
    EXPECT_TRUE(staticOnly.statics);
    EXPECT_FALSE(staticOnly.skinned);
    EXPECT_TRUE(staticOnly.active());

    const ShadowCullPlan both = planShadowCull({ true, true, 3, true, 2 });
    EXPECT_TRUE(both.statics);
    EXPECT_TRUE(both.skinned);
}

TEST(ShadowCull, AFrameTheShadowWorkerRecordsPlansNoCull)
{
    // The worker culls its cascades into the same depth sets on the shadow list, which the graphics
    // queue runs alongside the compute queue: one frame must not write them from both queues.
    ShadowCullInputs in{ true, true, 3, true, 2 };
    in.shadowWorker = true;
    EXPECT_FALSE(planShadowCull(in).active());
    in.shadowWorker = false;
    EXPECT_TRUE(planShadowCull(in).active());
}

TEST(ShadowCull, ImportSkipsAPartWithAMissingBuffer)
{
    Rg::RenderGraph g;
    g.beginFrame(320, 180);
    ShadowCullBuffers buffers;
    buffers.statics           = depthBuffers(0);
    buffers.skinned           = depthBuffers(8);
    buffers.skinned.counters  = {};
    const ShadowCullHandles h = importShadowCull(g, buffers, ShadowCullPlan{ true, true });
    EXPECT_TRUE(h.statics.valid());
    EXPECT_FALSE(h.skinned.valid());
    EXPECT_EQ(g.nativeResource(h.statics.args.index), fakeResource(0));
    EXPECT_EQ(g.nativeResource(h.statics.counters.index), fakeResource(2));

    // A part the plan leaves out is not imported.
    const ShadowCullHandles none = importShadowCull(g, buffers, ShadowCullPlan{ false, false });
    EXPECT_FALSE(none.any());
}

TEST(ShadowCull, RunsOnTheComputeQueueWhileTheGBufferDraws)
{
    CullFrame f;
    ASSERT_TRUE(f.run());
    EXPECT_TRUE(f.features.orderOk());
    const uint32_t frame   = f.find("FrameCull");
    const uint32_t cull    = f.find("ShadowCull");
    const uint32_t gbuffer = f.find("GBuffer");
    const uint32_t shadows = f.find("Shadows");
    const uint32_t local   = f.find("LocalShadows");
    ASSERT_NE(cull, Rg::kNoPass);
    ASSERT_NE(shadows, Rg::kNoPass);
    ASSERT_NE(local, Rg::kNoPass);
    EXPECT_FALSE(f.graph.passCulled(cull));
    EXPECT_EQ(f.graph.passQueue(cull), Rg::Queue::AsyncCompute);
    EXPECT_EQ(f.graph.passQueue(gbuffer), Rg::Queue::Graphics);
    EXPECT_EQ(f.graph.passQueue(shadows), Rg::Queue::Graphics);
    // ShadowFeature::recordShadowCull reads what FrameCull's body decided (the worker's cascades).
    EXPECT_LT(f.graph.passOrder(frame), f.graph.passOrder(cull));

    // The first shadow pass waits for the compute queue; the G-buffer does not.
    EXPECT_TRUE(f.waitsBefore(shadows, Rg::Queue::AsyncCompute));
    EXPECT_FALSE(f.waitsBefore(gbuffer, Rg::Queue::AsyncCompute));
    bool cullSignals = false;
    for (const Rg::SyncPoint& s : f.graph.syncPoints())
        cullSignals = cullSignals || (s.signalQueue == Rg::Queue::AsyncCompute && s.afterPass == cull && s.waitQueue == Rg::Queue::Graphics);
    EXPECT_TRUE(cullSignals);
}

TEST(ShadowCull, TheShadowPassesReadTheDepthSetsAfterOneWait)
{
    CullFrame f;
    ASSERT_TRUE(f.run());
    const uint32_t cull = f.find("ShadowCull");
    for (const ShadowCullPart* part : { &f.handles.statics, &f.handles.skinned })
    {
        ASSERT_TRUE(part->valid());
        // The arguments and indices reach the shadow passes through the compute queue's fence: no
        // graphics-queue barrier reads them before that wait.
        for (const Rg::BarrierRec& r : f.graph.barriers())
            if (r.resource == part->args.index || r.resource == part->indices.index)
                EXPECT_EQ(r.queue, Rg::Queue::AsyncCompute) << "a graphics barrier on " << f.graph.resourceInfo(r.resource).name;
    }
    // One wait on the graphics queue for the cull, in front of the first shadow pass.
    uint32_t waits = 0;
    for (const Rg::SyncPoint& s : f.graph.syncPoints())
        if (s.signalQueue == Rg::Queue::AsyncCompute && s.waitQueue == Rg::Queue::Graphics)
        {
            ++waits;
            EXPECT_EQ(s.afterPass, cull);
            EXPECT_EQ(s.beforePass, f.find("Shadows"));
        }
    EXPECT_EQ(waits, 1u);
}

TEST(ShadowCull, WithoutTheShadowReadsNoShadowPassWaits)
{
    // The depth sets are imports, so the cull still runs; nothing on graphics waits for it.
    CullFrame f;
    f.shadowRead = false;
    ASSERT_TRUE(f.run());
    EXPECT_FALSE(f.waitsBefore(f.find("Shadows"), Rg::Queue::AsyncCompute));
    EXPECT_FALSE(f.waitsBefore(f.find("LocalShadows"), Rg::Queue::AsyncCompute));
}

TEST(ShadowCull, WithoutAsyncComputeEveryPassRunsOnGraphics)
{
    CullFrame f;
    f.async   = false;
    f.skinned = false;
    ASSERT_TRUE(f.run());
    EXPECT_EQ(f.graph.passQueue(f.find("ShadowCull")), Rg::Queue::Graphics);
    EXPECT_TRUE(f.graph.syncPoints().empty());
}

TEST(ShadowCull, AFeatureFrameWithoutTheListsAddsNoCull)
{
    // Async compute on but no draw list (the default frame's lists are absent here): the plan stays
    // inactive, FrameCull adds only its own pass and the shadow passes read nothing extra.
    ShadowFeature         feature;
    RenderFeatureRegistry registry;
    registerShadowFeature(registry, feature);
    ASSERT_TRUE(registry.createAll({}));
    feature.setFrame(ShadowFrame{});

    Rg::RenderGraph    g;
    FeatureFrame       features;
    uint32_t           count = 0;
    const FeaturePass* list  = sandboxFeatures(count, true);
    Rg::CompileOptions o;
    o.asyncCompute = true;
    g.setOptions(o);
    g.beginFrame(320, 180);
    features.begin(list, count);
    features.importResource(g, RenderResource::Shadow, nullptr, absDesc(40), Rg::Layout::DepthStencilWrite);
    features.importResource(g, RenderResource::LocalShadow, nullptr, absDesc(40));
    registry.declare(features, FrameView{});
    ASSERT_TRUE(features.compileFrame(g, "shadow-cull-feature"));
    EXPECT_FALSE(feature.shadowCullPlan().active());
    EXPECT_EQ(g.findPass("ShadowCull"), Rg::kNoPass);
    EXPECT_NE(g.findPass("FrameCull"), Rg::kNoPass);
    for (uint32_t p = 0; p < g.passCount(); ++p)
        EXPECT_EQ(g.passQueue(p), Rg::Queue::Graphics) << g.passName(p);
}
