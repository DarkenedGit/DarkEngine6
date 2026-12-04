#include <gtest/gtest.h>

#include "Game/EchoPipeline.h"
#include "Render/RenderGraphTestUtil.h"

#include <string>

// The echo passes' declared uses (EchoPipeline::declareSnapshot / declareComposite) in a graph with
// the async compute readers of the same frame. No device: the graph plan only.

using namespace Dark;
using namespace Dark::Rg;
using namespace Dark::Rg::Test;

namespace
{
    struct EchoFrame
    {
        RenderGraph   g;
        TextureHandle hdr, depth, attrib, snapshot, target, sceneHdr;
        uint32_t      snapPass = kNoPass, compositePass = kNoPass, gtao = kNoPass, meter = kNoPass;

        // `opaqueEcho`: the old Post.Echo shape (one OwnBarriers pass on Hdr and Depth) in place of
        // the declared passes.
        explicit EchoFrame(bool asyncCompute, bool opaqueEcho = false)
        {
            CompileOptions o = g.options();
            o.asyncCompute   = asyncCompute;
            g.setOptions(o);
            g.beginFrame(1280, 720);
            hdr      = g.importTexture("Hdr", absTex(1280, 720), nullptr, Layout::RenderTarget, Layout::RenderTarget);
            depth    = g.importTexture("Depth", absTex(1280, 720, kD32), nullptr, Layout::ShaderResource, Layout::ShaderResource);
            attrib   = g.importTexture("Attrib", absTex(1280, 720, kRgba8), nullptr, Layout::ShaderResource, Layout::ShaderResource);
            snapshot = g.importTexture(EchoPipeline::kSnapshotName, absTex(160, 90, 34), nullptr, Layout::ShaderResource, Layout::Undefined);
            target   = g.importTexture(EchoPipeline::kHdrName, absTex(1280, 720), nullptr, Layout::RenderTarget, Layout::Undefined);
            sceneHdr = hdr;

            // GTAO (Depth) and the auto-exposure meter (Hdr and Depth, after the echo) on the compute queue.
            gtao = pass(g, "Gtao",
                        [&](PassBuilder& b)
                        {
                            b.flags(PassFlags::SideEffect);
                            b.queue(Queue::AsyncCompute);
                            b.read(depth, Use::ComputeSrv);
                        });
            if (opaqueEcho)
                pass(g, "Post.Echo",
                     [&](PassBuilder& b)
                     {
                         b.flags(PassFlags::OwnBarriers | PassFlags::SideEffect);
                         b.read(depth);
                         hdr = b.readWrite(hdr);
                     });
            else
                declareEcho();
            meter = pass(g, "AutoExposure.Meter",
                         [&](PassBuilder& b)
                         {
                             b.flags(PassFlags::SideEffect);
                             b.queue(Queue::AsyncCompute);
                             b.read(hdr, Use::ComputeSrv);
                             b.read(depth, Use::ComputeSrv);
                         });
            pass(g, "Post",
                 [&](PassBuilder& b)
                 {
                     b.flags(PassFlags::SideEffect);
                     b.read(hdr, Use::PixelSrv);
                 });
        }

        void declareEcho()
        {
            TextureHandle snap = snapshot;
            g.addPass<EchoSnapshotPass>(
                "Post.Echo.Snapshot",
                [&](PassBuilder& pb, EchoSnapshotPass& d)
                {
                    d    = EchoPipeline::declareSnapshot(pb, attrib, depth, snapshot);
                    snap = d.snapshot;
                },
                [](PassContext&, const EchoSnapshotPass&) {});
            snapPass = g.passCount() - 1;
            g.addPass<EchoCompositePass>(
                "Post.Echo",
                [&](PassBuilder& pb, EchoCompositePass& d)
                {
                    d   = EchoPipeline::declareComposite(pb, snap, depth, hdr, target);
                    hdr = d.hdr;
                },
                [](PassContext&, const EchoCompositePass&) {});
            compositePass = g.passCount() - 1;
        }

        // The planned layout `resource` reaches before `p` on the graphics queue, or Undefined.
        Layout layoutBefore(uint32_t p, const char* resource) const
        {
            const uint16_t r = g.findResource(resource);
            for (const BarrierRec& br : g.barriers())
                if (br.resource == r && br.pass == p && br.placement == BarrierPlacement::BeforePass)
                    return br.after.layout;
            return Layout::Undefined;
        }
    };
} // namespace

TEST(EchoDeclared, EchoPassesDeclareEveryResourceTheyTouch)
{
    EchoFrame f(false);
    ASSERT_TRUE(compiles(f.g));
    // Nothing opaque: the graph plans every transition the old pass recorded itself.
    for (const BarrierRec& br : f.g.barriers())
        EXPECT_FALSE(br.tracked) << f.g.passName(br.pass);
    EXPECT_EQ(f.layoutBefore(f.snapPass, EchoPipeline::kSnapshotName), Layout::RenderTarget);
    EXPECT_EQ(f.layoutBefore(f.compositePass, EchoPipeline::kSnapshotName), Layout::ShaderResource);
    // Ping-pong: the composite samples HDR and renders into the second target; nothing is copied.
    EXPECT_EQ(f.layoutBefore(f.compositePass, "Hdr"), Layout::ShaderResource);
    EXPECT_EQ(f.layoutBefore(f.compositePass, EchoPipeline::kHdrName), Layout::Undefined); // already a render target
    for (const BarrierRec& br : f.g.barriers())
    {
        EXPECT_NE(br.after.layout, Layout::CopySource) << f.g.passName(br.pass);
        EXPECT_NE(br.after.layout, Layout::CopyDest) << f.g.passName(br.pass);
    }
    // Depth and Attrib arrive as shader resources and stay there: a read with no barrier of its own.
    EXPECT_EQ(f.layoutBefore(f.snapPass, "Depth"), Layout::Undefined);
    EXPECT_EQ(f.layoutBefore(f.snapPass, "Attrib"), Layout::Undefined);
}

TEST(EchoDeclared, CompositeWritesTheSecondHdrThatPostReads)
{
    EchoFrame f(false);
    ASSERT_TRUE(compiles(f.g));
    EXPECT_EQ(f.g.findPass("Post.Echo.Copy"), kNoPass);
    // After the composite, HDR is the second target: Post (and the meter) read it, not the scene HDR.
    EXPECT_EQ(f.hdr.index, f.target.index);
    EXPECT_NE(f.hdr.index, f.sceneHdr.index);
    // The composite's render target is moved to a read layout for its readers.
    const uint16_t r       = f.g.findResource(EchoPipeline::kHdrName);
    bool           toRead  = false;
    for (const BarrierRec& br : f.g.barriers())
        if (br.resource == r && br.before.layout == Layout::RenderTarget && br.after.layout != Layout::RenderTarget)
            toRead = f.g.passOrder(br.pass) > f.g.passOrder(f.compositePass);
    EXPECT_TRUE(toRead);
}

TEST(EchoDeclared, CompositeRunsAfterTheSnapshotAndBeforePost)
{
    EchoFrame f(false);
    ASSERT_TRUE(compiles(f.g));
    const uint32_t post = f.g.findPass("Post");
    EXPECT_LT(f.g.passOrder(f.snapPass), f.g.passOrder(f.compositePass));
    EXPECT_LT(f.g.passOrder(f.compositePass), f.g.passOrder(post));
    EXPECT_FALSE(f.g.passCulled(f.snapPass));
    EXPECT_FALSE(f.g.passCulled(f.compositePass));
}

TEST(EchoDeclared, AsyncComputeReadersCompileWithTheEchoPasses)
{
    EchoFrame f(true);
    ASSERT_TRUE(compiles(f.g));
    EXPECT_FALSE(f.g.hasError(ErrorCode::MixedOpaqueUse));
    EXPECT_EQ(f.g.passQueue(f.gtao), Queue::AsyncCompute);
    EXPECT_EQ(f.g.passQueue(f.meter), Queue::AsyncCompute);
    EXPECT_EQ(f.g.passQueue(f.snapPass), Queue::Graphics);
    EXPECT_EQ(f.g.passQueue(f.compositePass), Queue::Graphics);
    // The meter reads the composited HDR: the compute queue waits for the composite.
    bool metered = false;
    for (const SyncPoint& s : f.g.syncPoints())
        if (s.signalQueue == Queue::Graphics && s.waitQueue == Queue::AsyncCompute && s.beforePass == f.meter)
            metered = f.g.passOrder(s.afterPass) >= f.g.passOrder(f.compositePass);
    EXPECT_TRUE(metered);
}

TEST(EchoDeclared, AnOpaqueEchoPassCannotShareResourcesWithAsyncCompute)
{
    // Why the host turned async compute off on echo frames before the passes were declared.
    EchoFrame f(true, true);
    EXPECT_FALSE(f.g.compile());
    EXPECT_TRUE(f.g.hasError(ErrorCode::MixedOpaqueUse)) << errorText(f.g);
}

TEST(EchoDeclared, EachEchoPassDeclaresItsDepthRead)
{
    // Depth arrives as a depth target, so each pass's own read is the one that needs the transition.
    for (const bool composite : { false, true })
    {
        RenderGraph g;
        g.beginFrame(1280, 720);
        const TextureHandle depth    = g.importTexture("Depth", absTex(1280, 720, kD32), nullptr, Layout::DepthStencilWrite, Layout::DepthStencilWrite);
        const TextureHandle attrib   = g.importTexture("Attrib", absTex(1280, 720, kRgba8), nullptr, Layout::ShaderResource, Layout::ShaderResource);
        const TextureHandle snapshot = g.importTexture(EchoPipeline::kSnapshotName, absTex(160, 90, 34), nullptr, Layout::ShaderResource, Layout::Undefined);
        const TextureHandle target   = g.importTexture(EchoPipeline::kHdrName, absTex(1280, 720), nullptr, Layout::RenderTarget, Layout::Undefined);
        const TextureHandle hdr      = g.importTexture("Hdr", absTex(1280, 720), nullptr, Layout::RenderTarget, Layout::RenderTarget);
        uint32_t            echo     = kNoPass;
        if (composite)
            g.addPass<EchoCompositePass>(
                "Post.Echo", [&](PassBuilder& pb, EchoCompositePass& d) { d = EchoPipeline::declareComposite(pb, snapshot, depth, hdr, target); }, [](PassContext&, const EchoCompositePass&) {});
        else
            g.addPass<EchoSnapshotPass>(
                "Post.Echo.Snapshot", [&](PassBuilder& pb, EchoSnapshotPass& d) { d = EchoPipeline::declareSnapshot(pb, attrib, depth, snapshot); }, [](PassContext&, const EchoSnapshotPass&) {});
        echo = g.passCount() - 1;
        ASSERT_TRUE(compiles(g));
        const uint16_t r       = g.findResource("Depth");
        bool           planned = false;
        for (const BarrierRec& br : g.barriers())
            if (br.resource == r && br.pass == echo && br.placement == BarrierPlacement::BeforePass)
                planned = br.before.layout == Layout::DepthStencilWrite && br.after.layout != Layout::DepthStencilWrite;
        EXPECT_TRUE(planned) << (composite ? "composite" : "snapshot");
    }
}
