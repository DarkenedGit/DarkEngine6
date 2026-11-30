#include <gtest/gtest.h>

#include "Render/FrameFeatures.h"
#include "Render/HdrDrawInputs.h"
#include "Render/RenderGraph.h"

#include <vector>

// A persistent HDR copy taken by a declared pass for an OwnBarriers pass that samples it right after
// (an opaque beforePost hook's copy, named as the Echo copy was): the copy pass is the copy's only declared use, and the
// import has no final layout: a final layout would be a no-access barrier ending the copy's access in
// the frame's command list, before the opaque pass samples it.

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
                                     withCopy ? b.graph().importTexture(kCopy, absDesc(10), nullptr, Rg::Layout::ShaderResource, Rg::Layout::Undefined) : Rg::TextureHandle{};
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

TEST(HdrCopyOpaqueReader, TheCopyIsLeftACopyDestinationForTheOpaqueReader)
{
    PostFrame f;
    ASSERT_TRUE(f.compile(true));
    const uint32_t                    copyPass = f.graph.findPass("Post.Echo.Copy");
    const std::vector<Rg::BarrierRec> recs     = barriersFor(f.graph, kCopy);
    // Only into the copy destination before the copy. Nothing after it: a final-layout barrier
    // (no access) would forbid the opaque reader's own transition and sample in the same list.
    ASSERT_EQ(recs.size(), 1u);
    EXPECT_EQ(recs[0].placement, Rg::BarrierPlacement::BeforePass);
    EXPECT_EQ(recs[0].pass, copyPass);
    EXPECT_EQ(recs[0].after.layout, Rg::Layout::CopyDest);
    EXPECT_EQ(recs[0].after.access, Rg::Access::CopyDest);
    EXPECT_EQ(recs[0].after.sync, Rg::Sync::Copy);
    for (const Rg::BarrierRec& r : recs)
        EXPECT_NE(r.after.access, Rg::Access::NoAccess);
}

TEST(HdrCopyOpaqueReader, MissingCopyAddsNothing)
{
    PostFrame f;
    ASSERT_TRUE(f.compile(false));
    EXPECT_FALSE(f.copyAdded);
    EXPECT_EQ(f.graph.findPass("Post.Echo.Copy"), Rg::kNoPass);
    EXPECT_NE(f.graph.findPass("Post.Echo"), Rg::kNoPass);
}
