#include "RenderGraphTestUtil.h"

#include "Render/GtaoPipeline.h"
#include "Render/RenderTargetPool.h"

#include <cstdint>

// GTAO on the async compute queue (render-graph plan Phase 10 part 2b): Produce and Upsample move to
// the compute queue only with async compute on and the CS PSOs built; otherwise they are the pixel-
// shader passes declared exactly as before. Compose stays on graphics. The frame below is the async
// feature order (GBuffer, Decals, Shadows, GTAO, Lighting) with stand-ins for everything but GTAO's
// own declarations, so GTAO's compute work waits only for Decals and overlaps Shadows.

using namespace Dark::Rg;
using namespace Dark::Rg::Test;
using Dark::GtaoPassPlan;
using Dark::gtaoPassPlan;
using Dark::GtaoPipeline;
using Dark::GtaoTarget;

namespace
{
    struct GtaoFrame
    {
        RenderGraph g;
        uint32_t    decals = kNoPass, shadows = kNoPass, produce = kNoPass, upsample = kNoPass, compose = kNoPass;
        uint16_t    half = kInvalidIndex, full = kInvalidIndex;

        // `async` is the graph's option; `plan` is what GTAO declares.
        void build(bool async, const GtaoPassPlan& plan)
        {
            CompileOptions o;
            o.asyncCompute = async;
            g.setOptions(o);
            g.beginFrame(1280, 720);
            TextureHandle depth    = g.importTexture("Depth", absTex(1280, 720, kD32), nullptr, Layout::Undefined, Layout::Undefined);
            TextureHandle attrib   = g.importTexture("Attrib", absTex(1280, 720, kRgba8), nullptr, Layout::Undefined, Layout::Undefined);
            TextureHandle velocity = g.importTexture("Velocity", absTex(1280, 720, kRgba16F), nullptr, Layout::Undefined, Layout::Undefined);
            TextureHandle shadow   = g.importTexture("Shadow", absTex(1024, 1024, kD32), nullptr, Layout::Undefined, Layout::Undefined);
            TextureHandle history  = g.importTexture("GtaoHistory", absTex(1280, 720, 54 /* R16_FLOAT */), nullptr, Layout::Undefined, Layout::Undefined);
            pass(g, "GBuffer",
                 [&](PassBuilder& b)
                 {
                     depth    = b.write(depth, Use::DepthWrite);
                     attrib   = b.write(attrib, Use::RenderTarget);
                     velocity = b.write(velocity, Use::RenderTarget);
                 });
            pass(g, "Decals",
                 [&](PassBuilder& b)
                 {
                     b.read(depth, Use::DepthRead);
                     attrib = b.write(attrib, Use::RenderTarget);
                 });
            pass(g, "Shadows", [&](PassBuilder& b) { shadow = b.write(shadow, Use::DepthWrite); });
            TextureHandle halfH, fullH;
            pass(g, "Gtao.Produce", [&](PassBuilder& b) { halfH = GtaoPipeline::declareProduce(b, plan, depth, attrib).half; });
            pass(g, "Gtao.Upsample", [&](PassBuilder& b) { fullH = GtaoPipeline::declareUpsample(b, plan, halfH, depth, attrib, {}, velocity, history).full; });
            TextureHandle composed;
            pass(g, "Gtao.Compose",
                 [&](PassBuilder& b)
                 {
                     b.read(fullH, Use::PixelSrv);
                     composed = b.write(b.create(GtaoPipeline::name(GtaoTarget::Compose), GtaoPipeline::composeDesc()), Use::RenderTarget);
                 });
            pass(g, "Lighting",
                 [&](PassBuilder& b)
                 {
                     b.flags(PassFlags::SideEffect);
                     b.read(composed, Use::PixelSrv);
                     b.read(shadow, Use::PixelSrv);
                 });
            decals   = g.findPass("Decals");
            shadows  = g.findPass("Shadows");
            produce  = g.findPass("Gtao.Produce");
            upsample = g.findPass("Gtao.Upsample");
            compose  = g.findPass("Gtao.Compose");
            half     = g.findResource(GtaoPipeline::name(GtaoTarget::Half));
            full     = g.findResource(GtaoPipeline::name(GtaoTarget::Full));
        }
    };
} // namespace

TEST(GtaoCompute, ThePlanIsThePixelShaderPathUnlessAsyncComputeAndTheComputePsosAreReady)
{
    for (const bool async : { false, true })
        for (const bool ready : { false, true })
        {
            const GtaoPassPlan plan = gtaoPassPlan(async, ready);
            const bool         cs   = async && ready;
            EXPECT_EQ(plan.compute, cs) << async << ready;
            EXPECT_EQ(plan.queue, cs ? Queue::AsyncCompute : Queue::Graphics) << async << ready;
            EXPECT_EQ(plan.read, cs ? Use::ComputeSrv : Use::PixelSrv) << async << ready;
            EXPECT_EQ(plan.write, cs ? Use::Uav : Use::RenderTarget) << async << ready;
        }
}

TEST(GtaoCompute, OnlyTheComputeHistoryAsksForAUavAndSwitchingRedescribesIt)
{
    const TargetDesc ps = GtaoPipeline::historyDesc();
    const TargetDesc cs = GtaoPipeline::historyDesc(true);
    EXPECT_FALSE(ps.uav);
    EXPECT_EQ(hashTargetDesc(ps), hashTargetDesc(GtaoPipeline::historyDesc(false)));
    EXPECT_EQ(targetResourceFlags(ps) & kTargetFlagAllowUav, 0u);
    EXPECT_TRUE(cs.uav);
    EXPECT_EQ(cs.uavFormat, 0u); // R16_FLOAT is typed: the view uses the resource format
    EXPECT_NE(targetResourceFlags(cs) & kTargetFlagAllowUav, 0u);
    // A different hash re-describes the history: its prev is invalid once after a switch.
    EXPECT_NE(hashTargetDesc(ps), hashTargetDesc(cs));
    TargetDesc same = cs;
    same.uav        = false;
    EXPECT_EQ(hashTargetDesc(same), hashTargetDesc(ps)); // the UAV is the only difference
}

TEST(GtaoCompute, WithAsyncComputeProduceAndUpsampleRunOnComputeAndOverlapShadows)
{
    GtaoFrame f;
    f.build(true, gtaoPassPlan(true, true));
    ASSERT_TRUE(compiles(f.g));
    EXPECT_EQ(f.g.passQueue(f.produce), Queue::AsyncCompute);
    EXPECT_EQ(f.g.passQueue(f.upsample), Queue::AsyncCompute);
    EXPECT_EQ(f.g.passQueue(f.compose), Queue::Graphics);
    EXPECT_EQ(f.g.passQueue(f.shadows), Queue::Graphics);
    EXPECT_NE(f.g.resourceInfo(f.half).usage & kUsageUnordered, 0u);
    EXPECT_NE(f.g.resourceInfo(f.full).usage & kUsageUnordered, 0u);
    EXPECT_EQ(f.g.resourceInfo(f.half).usage & kUsageRenderTarget, 0u);
    // Compute waits for Decals (not Shadows), and graphics waits for compute only at Compose.
    bool toCompute = false, toGraphics = false;
    for (const SyncPoint& s : f.g.syncPoints())
    {
        if (s.signalQueue == Queue::Graphics && s.waitQueue == Queue::AsyncCompute)
        {
            toCompute = true;
            EXPECT_EQ(s.afterPass, f.decals);
            EXPECT_EQ(s.beforePass, f.produce);
        }
        if (s.signalQueue == Queue::AsyncCompute && s.waitQueue == Queue::Graphics)
        {
            toGraphics = true;
            EXPECT_EQ(s.afterPass, f.upsample);
            EXPECT_EQ(s.beforePass, f.compose);
        }
    }
    EXPECT_TRUE(toCompute);
    EXPECT_TRUE(toGraphics);
}

TEST(GtaoCompute, WithoutAsyncComputeOrComputePsosEveryPassIsTheGraphicsPixelShaderPass)
{
    struct Mode
    {
        bool async, ready;
    };
    for (const Mode m : { Mode{ false, false }, Mode{ false, true }, Mode{ true, false } })
    {
        GtaoFrame f;
        f.build(m.async, gtaoPassPlan(m.async, m.ready));
        ASSERT_TRUE(compiles(f.g)) << m.async << m.ready;
        for (const uint32_t p : { f.produce, f.upsample, f.compose, f.shadows })
            EXPECT_EQ(f.g.passQueue(p), Queue::Graphics) << f.g.passName(p) << " " << m.async << m.ready;
        EXPECT_TRUE(f.g.syncPoints().empty()) << m.async << m.ready;
        // The pixel-shader declarations: render targets, no UAV on the transients.
        EXPECT_NE(f.g.resourceInfo(f.half).usage & kUsageRenderTarget, 0u);
        EXPECT_EQ(f.g.resourceInfo(f.half).usage & kUsageUnordered, 0u);
        EXPECT_EQ(f.g.resourceInfo(f.full).usage & kUsageUnordered, 0u);
    }
}

TEST(GtaoCompute, GroupCountsCoverEveryTexel)
{
    EXPECT_EQ(GtaoPipeline::groupCount(1), 1u);
    EXPECT_EQ(GtaoPipeline::groupCount(8), 1u);
    EXPECT_EQ(GtaoPipeline::groupCount(9), 2u);
    EXPECT_EQ(GtaoPipeline::groupCount(1280), 160u);
    EXPECT_EQ(GtaoPipeline::groupCount(1281), 161u);
}
