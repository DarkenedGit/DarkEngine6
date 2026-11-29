#include <gtest/gtest.h>

#include "RenderGraphTestUtil.h"

#include "Render/GraphTargets.h"
#include "Render/RenderTargetPool.h"
#include "Render/SceneBuffers.h"

#include <cstdint>
#include <vector>

// Post (TAA / motion blur output, read by Tonemap) is a per-frame graph transient when the transient
// heap exists, and the registered DE.HdrPost target only without one.

using namespace Dark::Rg;
using namespace Dark::Rg::Test;
using Dark::SceneBuffers;

TEST(PostTransient, PostIsRegisteredOnlyWithoutTheTransientHeap)
{
    EXPECT_TRUE(SceneBuffers::registersPost(false));
    EXPECT_FALSE(SceneBuffers::registersPost(true));
}

TEST(PostTransient, PostDescReproducesTheRegisteredOutputSizeTarget)
{
    const TextureDesc post = SceneBuffers::postDesc();
    EXPECT_EQ(post.sizeMode, SizeMode::RelativeToOutput);
    EXPECT_FLOAT_EQ(post.scale, 1.0f);
    EXPECT_EQ(post.rounding, SizeRounding::Floor);
    EXPECT_EQ(post.format, static_cast<uint32_t>(DXGI_FORMAT_R16G16B16A16_FLOAT));
    for (int i = 0; i < 4; ++i)
        EXPECT_FLOAT_EQ(post.clear[i], SceneBuffers::kPostClear[i]);

    const TargetDesc registered = Dark::colorTargetDesc(DXGI_FORMAT_R16G16B16A16_FLOAT, TargetSize::OutputFloor, 1, D3D12_RESOURCE_STATE_RENDER_TARGET, SceneBuffers::kPostClear);
    const uint32_t   sizes[][2] = { { 1280, 720 }, { 1281, 721 }, { 1367, 769 }, { 1920, 1080 }, { 3, 3 }, { 1, 1 }, { 2, 1 } };
    for (const auto& s : sizes)
    {
        TargetExtent old{};
        ASSERT_TRUE(resolveTargetExtent(registered, s[0], s[1], old));
        RenderGraph g;
        g.beginFrame(s[0], s[1]);
        // TAA creates Post (and writes its history, a sink); Tonemap reads it.
        TextureHandle p{};
        pass(g, "Post.Taa",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect); // stands in for the history write
                 p = b.write(b.create(SceneBuffers::kPostName, SceneBuffers::postDesc()), Use::RenderTarget);
             });
        pass(g, "Post.Tonemap",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect); // stands in for the back-buffer write
                 b.read(p, Use::PixelSrv);
             });
        ASSERT_TRUE(compiles(g)) << s[0] << "x" << s[1];
        const ResourceInfo info = g.resourceInfo(g.findResource(SceneBuffers::kPostName));
        EXPECT_EQ(info.width, old.width) << s[0] << "x" << s[1];
        EXPECT_EQ(info.height, old.height) << s[0] << "x" << s[1];
        EXPECT_EQ(info.lifetime, Lifetime::Transient);
        const std::vector<BarrierRec> recs = barriersFor(g, SceneBuffers::kPostName);
        ASSERT_EQ(recs.size(), 2u);
        EXPECT_EQ(recs[0].before.layout, Layout::Undefined); // TAA writes every texel
        EXPECT_TRUE(recs[0].discard);
        EXPECT_EQ(recs[1].pass, g.findPass("Post.Tonemap"));
        EXPECT_EQ(recs[1].after.layout, Layout::ShaderResource);
    }
}
