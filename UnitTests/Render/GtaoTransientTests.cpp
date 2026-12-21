#include "RenderGraphTestUtil.h"

#include "Render/GraphTargets.h"
#include "Render/GtaoPipeline.h"
#include "Render/RenderTargetPool.h"

#include <cstdint>
#include <vector>

// Output-relative sizes can round up (SizeRounding::Ceil) for reduced-resolution targets that must
// cover an odd output's last row/column; Floor stays the default. GTAO's half-res produce target is a
// per-frame transient that keeps the registered target's ceil-half size, and its compose output a
// per-frame transient at the output size, like its full-resolution AO.

using namespace Dark::Rg;
using namespace Dark::Rg::Test;
using Dark::GtaoPipeline;
using Dark::GtaoTarget;

namespace
{
    TextureDesc relTex(float scale, SizeRounding rounding)
    {
        TextureDesc desc;
        desc.sizeMode = SizeMode::RelativeToOutput;
        desc.scale    = scale;
        desc.rounding = rounding;
        desc.format   = kRgba16F;
        return desc;
    }

    // One transient written by a SideEffect pass, so it survives culling.
    ResourceInfo resolved(RenderGraph& g, uint32_t w, uint32_t h, const TextureDesc& desc)
    {
        g.beginFrame(w, h);
        pass(g, "Write",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect);
                 b.write(b.create("T", desc), Use::RenderTarget);
             });
        EXPECT_TRUE(compiles(g));
        return g.resourceInfo(g.findResource("T"));
    }
} // namespace

TEST(GraphSizeRounding, FloorIsTheDefault)
{
    EXPECT_EQ(TextureDesc{}.rounding, SizeRounding::Floor);
    RenderGraph        g;
    const ResourceInfo info = resolved(g, 1281, 721, relTex(0.5f, TextureDesc{}.rounding));
    EXPECT_EQ(info.width, 640u);
    EXPECT_EQ(info.height, 360u);
}

TEST(GraphSizeRounding, CeilRoundsUpAtOddSizesAndKeepsEvenSizes)
{
    struct Case
    {
        uint32_t w, h;
        float    scale;
        uint32_t floorW, floorH, ceilW, ceilH;
    };
    const Case cases[] = {
        { 1281, 721, 0.5f, 640, 360, 641, 361 },   { 1280, 720, 0.5f, 640, 360, 640, 360 },  { 3, 1, 0.5f, 1, 1, 2, 1 }, { 1, 1, 0.5f, 1, 1, 1, 1 }, { 1283, 7, 0.25f, 320, 1, 321, 2 },
        { 1279, 719, 1.0f, 1279, 719, 1279, 719 }, { 1921, 1081, 0.5f, 960, 540, 961, 541 },
    };
    for (const Case& c : cases)
    {
        RenderGraph        gf, gc;
        const ResourceInfo f  = resolved(gf, c.w, c.h, relTex(c.scale, SizeRounding::Floor));
        const ResourceInfo cl = resolved(gc, c.w, c.h, relTex(c.scale, SizeRounding::Ceil));
        EXPECT_EQ(f.width, c.floorW) << c.w << "x" << c.h << " @" << c.scale;
        EXPECT_EQ(f.height, c.floorH) << c.w << "x" << c.h << " @" << c.scale;
        EXPECT_EQ(cl.width, c.ceilW) << c.w << "x" << c.h << " @" << c.scale;
        EXPECT_EQ(cl.height, c.ceilH) << c.w << "x" << c.h << " @" << c.scale;
    }
}

TEST(GraphSizeRounding, RoundingIsPartOfThePlanKey)
{
    // Even output: both roundings resolve to the same extent, but the descs differ, so the plan does too.
    RenderGraph g;
    resolved(g, 800, 600, relTex(0.5f, SizeRounding::Floor));
    const uint64_t key = g.planKey();
    ASSERT_TRUE(g.execute());
    resolved(g, 800, 600, relTex(0.5f, SizeRounding::Ceil));
    EXPECT_FALSE(g.compiledFromCache());
    EXPECT_NE(g.planKey(), key);
}

TEST(GtaoTransient, HalfDescReproducesTheRegisteredCeilHalfTarget)
{
    const TextureDesc half = GtaoPipeline::halfDesc();
    EXPECT_EQ(half.sizeMode, SizeMode::RelativeToOutput);
    EXPECT_EQ(half.rounding, SizeRounding::Ceil);
    EXPECT_EQ(half.format, static_cast<uint32_t>(DXGI_FORMAT_R8_UNORM));
    EXPECT_FLOAT_EQ(half.clear[0], 1.0f); // identity AO

    const float      identity[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
    const TargetDesc registered  = Dark::colorTargetDesc(DXGI_FORMAT_R8_UNORM, TargetSize::OutputCeil, 2, D3D12_RESOURCE_STATE_RENDER_TARGET, identity);
    const uint32_t   sizes[][2]  = { { 1280, 720 }, { 1281, 721 }, { 1367, 769 }, { 1920, 1080 }, { 3, 3 }, { 1, 1 }, { 2, 1 } };
    for (const auto& s : sizes)
    {
        TargetExtent old{};
        ASSERT_TRUE(resolveTargetExtent(registered, s[0], s[1], old));
        RenderGraph g;
        g.beginFrame(s[0], s[1]);
        // The shape addGtaoPasses declares: Produce creates and draws Half, Upsample reads it.
        TextureHandle halfTarget{};
        pass(g, "Gtao.Produce", [&](PassBuilder& b) { halfTarget = b.write(b.create(GtaoPipeline::name(GtaoTarget::Half), GtaoPipeline::halfDesc()), Use::RenderTarget); });
        pass(g, "Gtao.Upsample",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect);
                 b.read(halfTarget, Use::PixelSrv);
             });
        ASSERT_TRUE(compiles(g)) << s[0] << "x" << s[1];
        const ResourceInfo info = g.resourceInfo(g.findResource(GtaoPipeline::name(GtaoTarget::Half)));
        EXPECT_EQ(info.width, old.width) << s[0] << "x" << s[1];
        EXPECT_EQ(info.height, old.height) << s[0] << "x" << s[1];
        EXPECT_EQ(info.lifetime, Lifetime::Transient);
        const std::vector<BarrierRec> recs = barriersFor(g, GtaoPipeline::name(GtaoTarget::Half));
        ASSERT_GE(recs.size(), 2u);
        EXPECT_EQ(recs[0].before.layout, Layout::Undefined); // the produce pass writes every texel
        EXPECT_TRUE(recs[0].discard);
        EXPECT_EQ(recs[1].after.layout, Layout::ShaderResource);
    }
}

TEST(GtaoTransient, NothingIsRegistered)
{
    // Half, Full and Compose are all graph transients: the pipeline has no target API left, only names.
    EXPECT_STREQ(GtaoPipeline::name(GtaoTarget::Full), "DE.Gtao.AoFull");
    GtaoPipeline gtao;
    EXPECT_FALSE(gtao.isValid());
}

TEST(GtaoTransient, ComposeDescReproducesTheRegisteredOutputSizeTarget)
{
    const TextureDesc compose = GtaoPipeline::composeDesc();
    EXPECT_EQ(compose.sizeMode, SizeMode::RelativeToOutput);
    EXPECT_FLOAT_EQ(compose.scale, 1.0f);
    EXPECT_EQ(compose.rounding, SizeRounding::Floor);
    EXPECT_EQ(compose.format, static_cast<uint32_t>(DXGI_FORMAT_R8_UNORM));
    EXPECT_FLOAT_EQ(compose.clear[0], 1.0f); // identity AO

    const float      identity[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
    const TargetDesc registered  = Dark::colorTargetDesc(DXGI_FORMAT_R8_UNORM, TargetSize::OutputFloor, 1, D3D12_RESOURCE_STATE_RENDER_TARGET, identity);
    const uint32_t   sizes[][2]  = { { 1280, 720 }, { 1281, 721 }, { 1367, 769 }, { 1920, 1080 }, { 3, 3 }, { 1, 1 }, { 2, 1 } };
    for (const auto& s : sizes)
    {
        TargetExtent old{};
        ASSERT_TRUE(resolveTargetExtent(registered, s[0], s[1], old));
        RenderGraph g;
        g.beginFrame(s[0], s[1]);
        // The shape addGtaoPasses declares: Compose creates and draws it; Lighting and LocalVolumes
        // read it in the same frame.
        TextureHandle composeTarget{};
        pass(g, "Gtao.Compose", [&](PassBuilder& b) { composeTarget = b.write(b.create(GtaoPipeline::name(GtaoTarget::Compose), GtaoPipeline::composeDesc()), Use::RenderTarget); });
        pass(g, "Lighting",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect); // stands in for its HDR write
                 b.read(composeTarget, Use::PixelSrv);
             });
        pass(g, "LocalVolumes",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect);
                 b.read(composeTarget, Use::PixelSrv);
             });
        ASSERT_TRUE(compiles(g)) << s[0] << "x" << s[1];
        const ResourceInfo info = g.resourceInfo(g.findResource(GtaoPipeline::name(GtaoTarget::Compose)));
        EXPECT_EQ(info.width, old.width) << s[0] << "x" << s[1];
        EXPECT_EQ(info.height, old.height) << s[0] << "x" << s[1];
        EXPECT_EQ(info.lifetime, Lifetime::Transient);
        const std::vector<BarrierRec> recs = barriersFor(g, GtaoPipeline::name(GtaoTarget::Compose));
        ASSERT_EQ(recs.size(), 2u);
        EXPECT_EQ(recs[0].pass, g.findPass("Gtao.Compose"));
        EXPECT_EQ(recs[0].before.layout, Layout::Undefined); // the compose pass writes every texel
        EXPECT_TRUE(recs[0].discard);
        EXPECT_EQ(recs[0].after.layout, Layout::RenderTarget);
        EXPECT_EQ(recs[1].pass, g.findPass("Lighting"));
        EXPECT_EQ(recs[1].after.layout, Layout::ShaderResource);
        EXPECT_EQ(recs[1].after.access, Access::ShaderResource);
    }
}

TEST(GtaoTransient, FullDescReproducesTheRegisteredOutputSizeTarget)
{
    const TextureDesc full = GtaoPipeline::fullDesc();
    EXPECT_EQ(full.sizeMode, SizeMode::RelativeToOutput);
    EXPECT_FLOAT_EQ(full.scale, 1.0f);
    EXPECT_EQ(full.rounding, SizeRounding::Floor);
    EXPECT_EQ(full.format, static_cast<uint32_t>(DXGI_FORMAT_R8_UNORM));
    EXPECT_FLOAT_EQ(full.clear[0], 1.0f); // identity AO

    const float      identity[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
    const TargetDesc registered  = Dark::colorTargetDesc(DXGI_FORMAT_R8_UNORM, TargetSize::OutputFloor, 1, D3D12_RESOURCE_STATE_RENDER_TARGET, identity);
    const uint32_t   sizes[][2]  = { { 1280, 720 }, { 1281, 721 }, { 1367, 769 }, { 1920, 1080 }, { 3, 3 }, { 1, 1 }, { 2, 1 } };
    for (const auto& s : sizes)
    {
        TargetExtent old{};
        ASSERT_TRUE(resolveTargetExtent(registered, s[0], s[1], old));
        RenderGraph g;
        g.beginFrame(s[0], s[1]);
        // The shape addGtaoPasses declares when GTAO runs: Upsample creates Full (and writes the
        // history, a sink), Compose reads it, and the SSAO tile reads it.
        TextureHandle f{};
        pass(g, "Gtao.Upsample",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect); // stands in for its history write
                 f = b.write(b.create(GtaoPipeline::name(GtaoTarget::Full), GtaoPipeline::fullDesc()), Use::RenderTarget);
             });
        pass(g, "Gtao.Compose",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect); // stands in for its compose write
                 b.read(f, Use::PixelSrv);
             });
        ASSERT_TRUE(compiles(g)) << s[0] << "x" << s[1];
        const ResourceInfo info = g.resourceInfo(g.findResource(GtaoPipeline::name(GtaoTarget::Full)));
        EXPECT_EQ(info.width, old.width) << s[0] << "x" << s[1];
        EXPECT_EQ(info.height, old.height) << s[0] << "x" << s[1];
        EXPECT_EQ(info.lifetime, Lifetime::Transient);
        const std::vector<BarrierRec> recs = barriersFor(g, GtaoPipeline::name(GtaoTarget::Full));
        ASSERT_EQ(recs.size(), 2u);
        EXPECT_EQ(recs[0].before.layout, Layout::Undefined); // Upsample writes every texel
        EXPECT_TRUE(recs[0].discard);
        EXPECT_EQ(recs[1].pass, g.findPass("Gtao.Compose"));
        EXPECT_EQ(recs[1].after.layout, Layout::ShaderResource);
    }
}

TEST(GtaoTransient, TheDisabledPathClearsFullAsATransientAndKeepsTheEntry)
{
    // GTAO off with a heap: the Gtao entry clears Full to identity for the SSAO tile. With no tile
    // reading it the pass is still compiled (a side effect), as when Full was an imported sink.
    RenderGraph g;
    g.beginFrame(1280, 720);
    pass(g, "Gtao",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::SideEffect);
             b.write(b.create(GtaoPipeline::name(GtaoTarget::Full), GtaoPipeline::fullDesc()), Use::RenderTarget);
         });
    ASSERT_TRUE(compiles(g));
    const uint32_t gtao = g.findPass("Gtao");
    ASSERT_NE(gtao, kNoPass);
    EXPECT_FALSE(g.passCulled(gtao)); // findPass also finds a culled pass
    const ResourceInfo info = g.resourceInfo(g.findResource(GtaoPipeline::name(GtaoTarget::Full)));
    EXPECT_TRUE(info.used); // create() fills size and lifetime even when the writer is culled
    EXPECT_EQ(info.lifetime, Lifetime::Transient);
    EXPECT_EQ(info.width, 1280u);
    EXPECT_EQ(info.height, 720u);
}
