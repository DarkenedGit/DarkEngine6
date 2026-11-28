#include "RenderGraphTestUtil.h"

#include "Render/AutoExposure.h"

#include <algorithm>
#include <cstdint>

// The auto-exposure pyramid as graph transients (plan §3.8): the level descs reproduce the old
// registered chain, the pass shape SceneRenderer::addPostPasses declares (reduce, down, readback copy)
// makes every level a transient whose first draw is a discard, and the pipeline learns of a resize
// from the output size alone.

using namespace Dark::Rg;
using namespace Dark::Rg::Test;
using Dark::AutoExposurePipeline;

namespace
{
    // The old registered chain: level k = max(floor(w / (4 * 2^k)), 1), ending at the first 1x1.
    uint32_t refDim(uint32_t v, uint32_t k)
    {
        return std::max(v / (4u << k), 1u);
    }

    uint32_t refLevels(uint32_t w, uint32_t h)
    {
        for (uint32_t k = 0; k < AutoExposurePipeline::kMaxLevels; ++k)
            if (refDim(w, k) == 1u && refDim(h, k) == 1u)
                return k + 1u;
        return 0;
    }

    // The metering chain as addPostPasses declares it: each level is created by the pass that first
    // draws it, and the SideEffect readback pass keeps the chain alive.
    void meterChain(RenderGraph& g, uint32_t w, uint32_t h, uint32_t levels)
    {
        g.beginFrame(w, h);
        const TextureHandle hdr   = g.importTexture("Hdr", absTex(w, h), nullptr, Layout::RenderTarget, Layout::Undefined);
        const TextureHandle depth = g.importTexture("Depth", absTex(w, h, kD32), nullptr, Layout::DepthStencilWrite, Layout::Undefined);
        TextureHandle       level[AutoExposurePipeline::kMaxLevels]{};
        pass(g, "Reduce",
             [&](PassBuilder& b)
             {
                 b.read(hdr, Use::PixelSrv);
                 b.read(depth, Use::PixelSrv);
                 level[0] = b.write(b.create(AutoExposurePipeline::levelName(0), AutoExposurePipeline::levelDesc(0)), Use::RenderTarget);
             });
        for (uint32_t i = 1; i < levels; ++i)
            pass(g, "Down",
                 [&](PassBuilder& b)
                 {
                     b.read(level[i - 1], Use::PixelSrv);
                     level[i] = b.write(b.create(AutoExposurePipeline::levelName(i), AutoExposurePipeline::levelDesc(i)), Use::RenderTarget);
                 });
        pass(g, "Readback",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect);
                 b.read(level[levels - 1], Use::CopySrc);
             });
    }
} // namespace

TEST(AutoExposureTransient, LevelCountAndDescsReproduceTheRegisteredPyramid)
{
    const uint32_t sizes[][2] = { { 1280, 720 }, { 1367, 769 }, { 1920, 1080 }, { 3840, 2160 }, { 7, 5 }, { 1, 1 }, { 63, 31 } };
    for (const auto& s : sizes)
    {
        const uint32_t levels = AutoExposurePipeline::levelCount(s[0], s[1]);
        ASSERT_EQ(levels, refLevels(s[0], s[1])) << s[0] << "x" << s[1];
        ASSERT_GT(levels, 0u);
        RenderGraph g;
        meterChain(g, s[0], s[1], levels);
        ASSERT_TRUE(compiles(g)) << s[0] << "x" << s[1];
        for (uint32_t k = 0; k < levels; ++k)
        {
            const ResourceInfo info = g.resourceInfo(g.findResource(AutoExposurePipeline::levelName(k)));
            EXPECT_EQ(info.width, refDim(s[0], k)) << "level " << k << " at " << s[0] << "x" << s[1];
            EXPECT_EQ(info.height, refDim(s[1], k)) << "level " << k << " at " << s[0] << "x" << s[1];
        }
        // The last level is the 1x1 the readback copies.
        const ResourceInfo last = g.resourceInfo(g.findResource(AutoExposurePipeline::levelName(levels - 1)));
        EXPECT_EQ(last.width, 1u);
        EXPECT_EQ(last.height, 1u);
    }
}

TEST(AutoExposureTransient, EveryLevelIsADeclaredTransientWhoseFirstDrawDiscards)
{
    RenderGraph    g;
    const uint32_t levels = AutoExposurePipeline::levelCount(1280, 720);
    meterChain(g, 1280, 720, levels);
    ASSERT_TRUE(compiles(g));
    EXPECT_EQ(g.passCount(), levels + 1u); // reduce, one down per further level, the readback copy
    for (uint32_t k = 0; k < levels; ++k)
    {
        const char*        name = AutoExposurePipeline::levelName(k);
        const ResourceInfo info = g.resourceInfo(g.findResource(name));
        EXPECT_EQ(info.lifetime, Lifetime::Transient) << name;
        EXPECT_FALSE(info.opaqueUse) << name;
        EXPECT_TRUE(info.used) << name;
        const std::vector<BarrierRec> recs = barriersFor(g, name);
        ASSERT_FALSE(recs.empty()) << name;
        // First use: UNDEFINED + DISCARD into the render target the pass draws; every pixel is written.
        EXPECT_EQ(recs[0].before.layout, Layout::Undefined) << name;
        EXPECT_EQ(recs[0].after.layout, Layout::RenderTarget) << name;
        EXPECT_TRUE(recs[0].discard) << name;
    }
    // The 1x1 is read by the readback copy straight after its draw.
    const std::vector<BarrierRec> last = barriersFor(g, AutoExposurePipeline::levelName(levels - 1));
    ASSERT_GE(last.size(), 2u);
    EXPECT_EQ(last[1].before.layout, Layout::RenderTarget);
    EXPECT_EQ(last[1].after.layout, Layout::CopySource);
}

TEST(AutoExposureTransient, ResizeIsNoticedFromTheOutputSizeAlone)
{
    AutoExposurePipeline pipeline;                    // no device: the size bookkeeping must not need one
    EXPECT_FALSE(pipeline.noteOutputSize(1280, 720)); // first call only records
    EXPECT_FALSE(pipeline.noteOutputSize(1280, 720));
    EXPECT_TRUE(pipeline.noteOutputSize(1281, 720));
    EXPECT_FALSE(pipeline.noteOutputSize(1281, 720));
    EXPECT_TRUE(pipeline.noteOutputSize(1281, 721));
}

TEST(AutoExposureTransient, MeteringNeedsAValidPipelineAndATransientHeap)
{
    AutoExposurePipeline pipeline; // never created: not valid
    EXPECT_FALSE(pipeline.isValid());
    EXPECT_FALSE(pipeline.canMeter(nullptr));
}
