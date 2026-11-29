#include "RenderGraphTestUtil.h"

#include "Render/GraphTargets.h"
#include "Render/RenderTargetPool.h"
#include "Render/SsrPipeline.h"

#include <cstdint>
#include <vector>

// SSR's half-res trace target is a per-frame graph transient at the ceil-half size the registered target
// had. The capture ping-pong is read by the next frame's trace and by water, so it stays registered.

using namespace Dark::Rg;
using namespace Dark::Rg::Test;
using Dark::SsrPipeline;
using Dark::SsrTarget;

TEST(SsrTransient, HalfDescReproducesTheRegisteredCeilHalfTarget)
{
    const TextureDesc half = SsrPipeline::halfDesc();
    EXPECT_EQ(half.sizeMode, SizeMode::RelativeToOutput);
    EXPECT_EQ(half.rounding, SizeRounding::Ceil);
    EXPECT_EQ(half.format, static_cast<uint32_t>(DXGI_FORMAT_R16G16B16A16_FLOAT));

    const float      zero4[4]   = { 0.0f, 0.0f, 0.0f, 0.0f };
    const TargetDesc registered = Dark::colorTargetDesc(DXGI_FORMAT_R16G16B16A16_FLOAT, TargetSize::OutputCeil, 2, D3D12_RESOURCE_STATE_RENDER_TARGET, zero4);
    const uint32_t   sizes[][2] = { { 1280, 720 }, { 1281, 721 }, { 1367, 769 }, { 1920, 1080 }, { 3, 3 }, { 1, 1 }, { 2, 1 } };
    for (const auto& s : sizes)
    {
        TargetExtent old{};
        ASSERT_TRUE(resolveTargetExtent(registered, s[0], s[1], old));
        RenderGraph g;
        g.beginFrame(s[0], s[1]);
        // The shape addSsrPasses declares: Trace creates and draws Half, Upsample reads it.
        TextureHandle halfH{};
        pass(g, "Ssr.Trace", [&](PassBuilder& b) { halfH = b.write(b.create(SsrPipeline::name(SsrTarget::Half), SsrPipeline::halfDesc()), Use::RenderTarget); });
        pass(g, "Ssr.Upsample",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect);
                 b.read(halfH, Use::PixelSrv);
             });
        ASSERT_TRUE(compiles(g)) << s[0] << "x" << s[1];
        const ResourceInfo info = g.resourceInfo(g.findResource(SsrPipeline::name(SsrTarget::Half)));
        EXPECT_EQ(info.width, old.width) << s[0] << "x" << s[1];
        EXPECT_EQ(info.height, old.height) << s[0] << "x" << s[1];
        EXPECT_EQ(info.lifetime, Lifetime::Transient);
        const std::vector<BarrierRec> recs = barriersFor(g, SsrPipeline::name(SsrTarget::Half));
        ASSERT_GE(recs.size(), 2u);
        EXPECT_EQ(recs[0].before.layout, Layout::Undefined); // the trace pass writes every texel
        EXPECT_TRUE(recs[0].discard);
        EXPECT_EQ(recs[1].after.layout, Layout::ShaderResource);
    }
}

TEST(SsrTransient, HalfIsNotARegisteredTargetAndTheCapturesAre)
{
    // Only Half has no registry storage; the pipeline cannot be valid without a device either way.
    SsrPipeline ssr;
    EXPECT_EQ(ssr.resource(SsrTarget::Half), nullptr);
    EXPECT_EQ(ssr.resource(SsrTarget::SceneColor0), nullptr);
    EXPECT_FALSE(ssr.isValid());
    EXPECT_STRNE(SsrPipeline::name(SsrTarget::Half), SsrPipeline::name(SsrTarget::SceneColor0));
}
