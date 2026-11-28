#include "RenderGraphTestUtil.h"

#include "Render/BloomPipeline.h"

#include <algorithm>
#include <cstdint>

// The bloom chain as graph transients (plan §3.8): the mip descs reproduce the old halving chain, and
// the pass shape SceneRenderer::addPostPasses declares (extract, down, additive up, additive composite)
// makes every mip a transient whose first draw is a discard.

using namespace Dark::Rg;
using namespace Dark::Rg::Test;
using Dark::BloomPipeline;

namespace
{
    constexpr uint32_t kMips = BloomPipeline::kMipCount;

    // The chain exactly as addPostPasses declares it; each mip is created by the first step that draws it.
    void bloomChain(RenderGraph& g, uint32_t w, uint32_t h)
    {
        g.beginFrame(w, h);
        TextureHandle hdr = g.importTexture("Hdr", absTex(w, h), nullptr, Layout::RenderTarget, Layout::Undefined);
        TextureHandle mip[kMips]{};
        const auto    step = [&](const char* name, TextureHandle src, TextureHandle& dst, int create, bool additive)
        {
            pass(g, name,
                 [&](PassBuilder& b)
                 {
                     if (create >= 0)
                         dst = b.create(BloomPipeline::mipName(static_cast<unsigned>(create)), BloomPipeline::mipDesc(static_cast<unsigned>(create)));
                     b.read(src, Use::PixelSrv);
                     dst = additive ? b.readWrite(dst, Use::RenderTarget) : b.write(dst, Use::RenderTarget);
                 });
        };
        step("Extract", hdr, mip[0], 0, false);
        for (unsigned i = 0; i < BloomPipeline::kDownCount; ++i)
            step("Down", mip[i], mip[i + 1], static_cast<int>(i + 1), false);
        for (unsigned i = kMips - 1; i > 0; --i)
            step("Up", mip[i], mip[i - 1], -1, true);
        step("Composite", mip[0], hdr, -1, true);
    }
} // namespace

TEST(BloomTransient, MipDescsReproduceTheHalvingChainAtAnyOutputSize)
{
    const uint32_t sizes[][2] = { { 1280, 720 }, { 1367, 769 }, { 1920, 1080 }, { 3, 2 }, { 1, 1 }, { 63, 31 } };
    for (const auto& s : sizes)
    {
        RenderGraph g;
        bloomChain(g, s[0], s[1]);
        ASSERT_TRUE(compiles(g)) << s[0] << "x" << s[1];
        for (unsigned k = 0; k < kMips; ++k)
        {
            const ResourceInfo info = g.resourceInfo(g.findResource(BloomPipeline::mipName(k)));
            // Mip k is max(floor(w / 2^(k+1)), 1): what the registered OutputFloor targets were.
            EXPECT_EQ(info.width, std::max(s[0] >> (k + 1), 1u)) << "mip " << k << " at " << s[0] << "x" << s[1];
            EXPECT_EQ(info.height, std::max(s[1] >> (k + 1), 1u)) << "mip " << k << " at " << s[0] << "x" << s[1];
        }
    }
}

TEST(BloomTransient, EveryMipIsADeclaredTransientWhoseFirstDrawDiscards)
{
    RenderGraph g;
    bloomChain(g, 1280, 720);
    ASSERT_TRUE(compiles(g));
    EXPECT_EQ(g.passCount(), 1u + BloomPipeline::kDownCount + BloomPipeline::kDownCount + 1u);
    for (unsigned k = 0; k < kMips; ++k)
    {
        const char*        name = BloomPipeline::mipName(k);
        const ResourceInfo info = g.resourceInfo(g.findResource(name));
        EXPECT_EQ(info.lifetime, Lifetime::Transient) << name;
        EXPECT_FALSE(info.opaqueUse) << name;
        EXPECT_TRUE(info.used) << name;
        const std::vector<BarrierRec> recs = barriersFor(g, name);
        ASSERT_FALSE(recs.empty()) << name;
        // First use: UNDEFINED + DISCARD straight into the render target the step draws.
        EXPECT_EQ(recs[0].before.layout, Layout::Undefined) << name;
        EXPECT_EQ(recs[0].after.layout, Layout::RenderTarget) << name;
        EXPECT_TRUE(recs[0].discard) << name;
    }
}

TEST(BloomTransient, ChainMipsOverlapSoNoTwoShareMemory)
{
    // Every mip is written on the way down and read on the way up, so all six are live at once.
    RenderGraph g;
    bloomChain(g, 1280, 720);
    ASSERT_TRUE(compiles(g));
    for (unsigned a = 0; a < kMips; ++a)
        for (unsigned b = a + 1; b < kMips; ++b)
            EXPECT_NE(g.resourceInfo(g.findResource(BloomPipeline::mipName(a))).aliasSlot, g.resourceInfo(g.findResource(BloomPipeline::mipName(b))).aliasSlot) << a << " vs " << b;
}
