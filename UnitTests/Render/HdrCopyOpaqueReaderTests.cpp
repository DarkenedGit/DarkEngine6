#include <gtest/gtest.h>

#include "Render/FrameFeatures.h"
#include "Render/HdrDrawInputs.h"
#include "Render/RenderGraph.h"

#include <vector>

// A persistent HDR copy taken by a declared pass for an OwnBarriers pass that samples it right after
// (the Echo beauty copy ahead of Post.Echo): the copy pass is the copy's only declared use, and the
// import's ShaderResource final layout leaves it readable before the opaque pass runs.

using namespace Dark;

namespace
{
    constexpr const char* kCopy = "DE.Echo.BeautyCopy";

    Rg::TextureDesc absDesc(uint32_t format)
    {
        Rg::TextureDesc d;
        d.sizeMode = Rg::SizeMode::Absolute;
        d.width    = 320;
        d.height   = 180;
        d.format   = format;
        return d;
    }

    struct PostFrame
    {
        Rg::RenderGraph graph;
        FeatureFrame    features;
        bool            copyAdded = false;

        bool compile(bool withCopy)
        {
            uint32_t           count = 0;
            const FeaturePass* list  = sandboxFeatures(count);
            graph.beginFrame(320, 180);
            features.begin(list, count);
            features.importResource(graph, RenderResource::Depth, nullptr, absDesc(40));
            features.importResource(graph, RenderResource::Hdr, nullptr, absDesc(10));
            features.declare(PassId::Post,
                             [&](FeatureBuilder& b)
                             {
                                 const Rg::TextureHandle copy =
                                     withCopy ? b.graph().importTexture(kCopy, absDesc(10), nullptr, Rg::Layout::ShaderResource, Rg::Layout::ShaderResource) : Rg::TextureHandle{};
                                 copyAdded = addHdrCopyForOpaqueReader(b, "Post.Echo.Copy", copy, [](Rg::PassContext&, const HdrCopyTargets&) {});
                                 b.opaque("Post.Echo", { RenderResource::Hdr, RenderResource::Depth }, { RenderResource::Hdr }, [](Rg::PassContext&) {});
                             });
            return features.compileFrame(graph, "post");
        }
    };

    std::vector<Rg::BarrierRec> barriersFor(const Rg::RenderGraph& g, const char* name)
    {
        std::vector<Rg::BarrierRec> out;
        const uint16_t              r = g.findResource(name);
        for (const Rg::BarrierRec& b : g.barriers())
            if (b.resource == r)
                out.push_back(b);
        return out;
    }
} // namespace

TEST(HdrCopyOpaqueReader, TheCopyIsADeclaredPassRightBeforeTheOpaqueReader)
{
    PostFrame f;
    ASSERT_TRUE(f.compile(true));
    ASSERT_TRUE(f.copyAdded);
    const uint32_t copyPass = f.graph.findPass("Post.Echo.Copy");
    const uint32_t hook     = f.graph.findPass("Post.Echo");
    ASSERT_NE(copyPass, Rg::kNoPass);
    ASSERT_NE(hook, Rg::kNoPass);
    EXPECT_EQ(copyPass + 1u, hook);
}

TEST(HdrCopyOpaqueReader, TheCopyIsLeftAShaderResourceBeforeTheOpaqueReader)
{
    PostFrame f;
    ASSERT_TRUE(f.compile(true));
    const uint32_t                    copyPass = f.graph.findPass("Post.Echo.Copy");
    const std::vector<Rg::BarrierRec> recs     = barriersFor(f.graph, kCopy);
    ASSERT_EQ(recs.size(), 2u);
    // Into the copy destination before the copy, back to a shader resource straight after it (not at
    // the end of the frame), so the opaque reader records no barrier for it.
    EXPECT_EQ(recs[0].placement, Rg::BarrierPlacement::BeforePass);
    EXPECT_EQ(recs[0].pass, copyPass);
    EXPECT_EQ(recs[0].after.layout, Rg::Layout::CopyDest);
    EXPECT_EQ(recs[1].placement, Rg::BarrierPlacement::AfterPass);
    EXPECT_EQ(recs[1].pass, copyPass);
    EXPECT_EQ(recs[1].before.layout, Rg::Layout::CopyDest);
    EXPECT_EQ(recs[1].after.layout, Rg::Layout::ShaderResource);
    EXPECT_FALSE(recs[1].tracked);
}

TEST(HdrCopyOpaqueReader, MissingCopyAddsNothing)
{
    PostFrame f;
    ASSERT_TRUE(f.compile(false));
    EXPECT_FALSE(f.copyAdded);
    EXPECT_EQ(f.graph.findPass("Post.Echo.Copy"), Rg::kNoPass);
    EXPECT_NE(f.graph.findPass("Post.Echo"), Rg::kNoPass);
}
