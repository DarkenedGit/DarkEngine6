#include "RenderGraphTestUtil.h"

#include "Render/AutoExposure.h"

#include <cmath>
#include <cstdint>
#include <vector>

// The auto-exposure compute meter (render-graph plan Phase 10 part 3): clear, histogram and finalize
// move to the async compute queue only with async compute on and the compute PSOs built; otherwise
// the pixel reduce and pyramid run as before. The frame below is the post order (the HDR's last
// writer, the meter, Bloom, TAA, the readback, Tonemap) with stand-ins for everything but the meter's
// own declarations, so the meter overlaps Bloom's mip chain and graphics waits for it only at Bloom's
// composite (the next HDR write) and the readback copy.

using namespace Dark::Rg;
using namespace Dark::Rg::Test;
using Dark::AeReadbackData;
using Dark::AutoExposureMeterPlan;
using Dark::autoExposureMeterPlan;
using Dark::AutoExposurePipeline;
using Dark::kAeHistogramBins;

namespace
{
    constexpr uint32_t kRg32F = 16;
    constexpr uint32_t kR32U  = 42;

    struct MeterFrame
    {
        RenderGraph g;
        uint32_t    lighting = kNoPass, clear = kNoPass, histogram = kNoPass, finalize = kNoPass, extract = kNoPass, composite = kNoPass, readback = kNoPass, tonemap = kNoPass;
        uint16_t    hist = kInvalidIndex, partials = kInvalidIndex, result = kInvalidIndex;

        void build(bool async, const AutoExposureMeterPlan& plan, uint32_t w = 2560, uint32_t h = 1440)
        {
            CompileOptions o;
            o.asyncCompute = async;
            g.setOptions(o);
            g.beginFrame(w, h);
            TextureHandle hdr   = g.importTexture("Hdr", absTex(w, h), nullptr, Layout::Undefined, Layout::Undefined);
            TextureHandle depth = g.importTexture("Depth", absTex(w, h, kD32), nullptr, Layout::Undefined, Layout::Undefined);
            TextureHandle swap  = g.importTexture("Swap", absTex(w, h, kBgra8), nullptr, Layout::Undefined, Layout::Undefined);
            pass(g, "GBuffer", [&](PassBuilder& b) { depth = b.write(depth, Use::DepthWrite); });
            pass(g, "Lighting",
                 [&](PassBuilder& b)
                 {
                     b.read(depth, Use::PixelSrv);
                     hdr = b.write(hdr, Use::RenderTarget);
                 });
            AeReadbackData out;
            TextureHandle  h0, parts;
            pass(g, "Post.AutoExposure.Clear", [&](PassBuilder& b) { h0 = AutoExposurePipeline::declareClear(b, plan).histogram; });
            pass(g, "Post.AutoExposure.Histogram",
                 [&](PassBuilder& b)
                 {
                     const Dark::AeAccumulateData d = AutoExposurePipeline::declareAccumulate(b, plan, hdr, depth, h0, w, h);
                     parts                          = d.partials;
                     out.histogram                  = d.histogram;
                 });
            pass(g, "Post.AutoExposure.Finalize", [&](PassBuilder& b) { out.result = AutoExposurePipeline::declareFinalize(b, plan, parts).result; });
            TextureHandle mip;
            pass(g, "Post.Bloom.Extract",
                 [&](PassBuilder& b)
                 {
                     b.read(hdr, Use::PixelSrv);
                     mip = b.write(b.create("BloomMip", tex(kR11G11B10, 0.5f)), Use::RenderTarget);
                 });
            pass(g, "Post.Bloom.Up", [&](PassBuilder& b) { mip = b.readWrite(mip, Use::RenderTarget); });
            pass(g, "Post.Bloom.Composite",
                 [&](PassBuilder& b)
                 {
                     b.read(mip, Use::PixelSrv);
                     hdr = b.readWrite(hdr, Use::RenderTarget);
                 });
            pass(g, "Post.AutoExposure.Readback",
                 [&](PassBuilder& b)
                 {
                     b.flags(PassFlags::SideEffect);
                     b.read(out.result, Use::CopySrc);
                     b.read(out.histogram, Use::CopySrc);
                 });
            pass(g, "Post.Tonemap",
                 [&](PassBuilder& b)
                 {
                     b.read(hdr, Use::PixelSrv);
                     b.read(depth, Use::PixelSrv);
                     swap = b.write(swap, Use::RenderTarget);
                 });
            lighting  = g.findPass("Lighting");
            clear     = g.findPass("Post.AutoExposure.Clear");
            histogram = g.findPass("Post.AutoExposure.Histogram");
            finalize  = g.findPass("Post.AutoExposure.Finalize");
            extract   = g.findPass("Post.Bloom.Extract");
            composite = g.findPass("Post.Bloom.Composite");
            readback  = g.findPass("Post.AutoExposure.Readback");
            tonemap   = g.findPass("Post.Tonemap");
            hist      = g.findResource(AutoExposurePipeline::histogramName());
            partials  = g.findResource(AutoExposurePipeline::partialsName());
            result    = g.findResource(AutoExposurePipeline::resultName());
        }
    };

    // The pyramid on the CPU, as AutoExposure.hlsl draws it: level 0 holds (y*w, w) per grid texel, each
    // next level (floor half, at least 1) averages the clamped 2x2 taps under its texel centre.
    struct Level
    {
        uint32_t           w = 0, h = 0;
        std::vector<float> y, wt;
    };

    Level downsample(const Level& src)
    {
        Level d;
        d.w = src.w / 2 > 1 ? src.w / 2 : 1;
        d.h = src.h / 2 > 1 ? src.h / 2 : 1;
        d.y.assign(static_cast<size_t>(d.w) * d.h, 0.0f);
        d.wt.assign(d.y.size(), 0.0f);
        for (uint32_t j = 0; j < d.h; ++j)
            for (uint32_t i = 0; i < d.w; ++i)
            {
                const float px = (static_cast<float>(i) + 0.5f) / static_cast<float>(d.w) * static_cast<float>(src.w) - 0.5f;
                const float py = (static_cast<float>(j) + 0.5f) / static_cast<float>(d.h) * static_cast<float>(src.h) - 0.5f;
                const int   bx = static_cast<int>(std::floor(px));
                const int   by = static_cast<int>(std::floor(py));
                float       y = 0.0f, wt = 0.0f;
                for (int t = 0; t < 4; ++t)
                {
                    const int x  = std::min(std::max(bx + (t & 1), 0), static_cast<int>(src.w) - 1);
                    const int yy = std::min(std::max(by + (t >> 1), 0), static_cast<int>(src.h) - 1);
                    y += src.y[static_cast<size_t>(yy) * src.w + x];
                    wt += src.wt[static_cast<size_t>(yy) * src.w + x];
                }
                d.y[static_cast<size_t>(j) * d.w + i]  = y * 0.25f;
                d.wt[static_cast<size_t>(j) * d.w + i] = wt * 0.25f;
            }
        return d;
    }

    // A deterministic grid of (log2 luma, weight) with sky holes; returns level 0.
    Level grid(uint32_t w, uint32_t h)
    {
        Level l;
        l.w           = w;
        l.h           = h;
        uint32_t seed = 12345u;
        for (uint32_t k = 0; k < w * h; ++k)
        {
            seed           = seed * 1664525u + 1013904223u;
            const float ev = -6.0f + static_cast<float>(seed >> 8) / static_cast<float>(1u << 24) * 10.0f;
            seed           = seed * 1664525u + 1013904223u;
            const float wt = (seed >> 28) == 0 ? 0.0f : 0.15f + static_cast<float>(seed >> 8) / static_cast<float>(1u << 24) * 0.85f;
            l.y.push_back(ev * wt);
            l.wt.push_back(wt);
        }
        return l;
    }

    // The compute meter's sums: per 8x8 group, then over the groups (finalize).
    void computeSums(const Level& l0, float& y, float& wt)
    {
        const uint32_t gx = AutoExposurePipeline::groupCount(l0.w), gy = AutoExposurePipeline::groupCount(l0.h);
        y = wt = 0.0f;
        for (uint32_t g = 0; g < gx * gy; ++g)
        {
            float py = 0.0f, pw = 0.0f;
            for (uint32_t t = 0; t < 64; ++t)
            {
                const uint32_t x = (g % gx) * 8 + t % 8, yy = (g / gx) * 8 + t / 8;
                if (x < l0.w && yy < l0.h)
                {
                    py += l0.y[static_cast<size_t>(yy) * l0.w + x];
                    pw += l0.wt[static_cast<size_t>(yy) * l0.w + x];
                }
            }
            y += py;
            wt += pw;
        }
    }
} // namespace

TEST(AutoExposureCompute, ThePlanIsThePixelMeterUnlessAsyncComputeAndTheComputePsosAreReady)
{
    for (const bool async : { false, true })
        for (const bool ready : { false, true })
        {
            const AutoExposureMeterPlan plan = autoExposureMeterPlan(async, ready);
            EXPECT_EQ(plan.compute, async && ready) << async << ready;
            EXPECT_EQ(plan.queue, async && ready ? Queue::AsyncCompute : Queue::Graphics) << async << ready;
        }
}

TEST(AutoExposureCompute, WithoutComputePsosTheMeterFallsBackToThePixelReduce)
{
    // No device: create() never ran, so there are no compute PSOs and no histogram to read.
    const AutoExposurePipeline ae;
    EXPECT_FALSE(ae.computeValid());
    EXPECT_FALSE(autoExposureMeterPlan(true, ae.computeValid()).compute);
    uint32_t bins[kAeHistogramBins]{};
    EXPECT_FALSE(ae.readHistogram(0, bins));
    EXPECT_FALSE(ae.readHistogram(1, bins));
    EXPECT_EQ(ae.readbackSource(0), Dark::AeMeterSource::None); // no copy yet: neither meter
    EXPECT_EQ(ae.readbackSource(1), Dark::AeMeterSource::None);
}

TEST(AutoExposureCompute, ReadoutKeepsTheComputeSourceWhenTheHistogramIsEmpty)
{
    using Dark::AeHistogramReadout;
    using Dark::AeMeterSource;
    uint32_t bins[kAeHistogramBins]{};
    // An all-sky compute frame: the histogram is empty, so there is no median, but it is still compute.
    const AeHistogramReadout sky = Dark::aeHistogramReadout(AeMeterSource::Compute, bins);
    EXPECT_EQ(sky.source, AeMeterSource::Compute);
    EXPECT_FALSE(sky.hasMedian);
    bins[40]                        = 2048;
    const AeHistogramReadout ground = Dark::aeHistogramReadout(AeMeterSource::Compute, bins);
    EXPECT_EQ(ground.source, AeMeterSource::Compute);
    EXPECT_TRUE(ground.hasMedian);
    EXPECT_FLOAT_EQ(ground.medianEv, Dark::aeHistogramBinEv(40));
    // The pixel meter and a missing sample never report a median, whatever the bins hold.
    for (const AeMeterSource src : { AeMeterSource::Pixel, AeMeterSource::None })
    {
        const AeHistogramReadout r = Dark::aeHistogramReadout(src, bins);
        EXPECT_EQ(r.source, src);
        EXPECT_FALSE(r.hasMedian);
    }
    EXPECT_FALSE(Dark::aeHistogramReadout(AeMeterSource::Pixel, nullptr).hasMedian);
}

TEST(AutoExposureCompute, HistogramBinsCover64BinsFromMinus12ToPlus8Ev)
{
    using Dark::aeHistogramBin;
    using Dark::aeHistogramBinEv;
    EXPECT_EQ(kAeHistogramBins, 64u);
    EXPECT_FLOAT_EQ(Dark::kAeHistogramMinEv, -12.0f);
    EXPECT_FLOAT_EQ(Dark::kAeHistogramMaxEv, 8.0f);
    const float width = 20.0f / 64.0f;
    EXPECT_EQ(aeHistogramBin(-12.0f), 0u);
    EXPECT_EQ(aeHistogramBin(-12.0f + width * 0.99f), 0u);
    EXPECT_EQ(aeHistogramBin(-12.0f + width * 1.01f), 1u);
    EXPECT_EQ(aeHistogramBin(0.0f), 38u); // floor(12 / 0.3125)
    EXPECT_EQ(aeHistogramBin(8.0f - width * 0.5f), 63u);
    // Out of range lands in the end bins; the meter's 1e-4 luminance floor is below -12 EV.
    EXPECT_EQ(aeHistogramBin(std::log2(1.0e-4f)), 0u);
    EXPECT_EQ(aeHistogramBin(-40.0f), 0u);
    EXPECT_EQ(aeHistogramBin(8.0f), 63u);
    EXPECT_EQ(aeHistogramBin(40.0f), 63u);
    for (uint32_t b = 0; b < kAeHistogramBins; ++b)
        EXPECT_EQ(aeHistogramBin(aeHistogramBinEv(b)), b) << b;
    EXPECT_FLOAT_EQ(aeHistogramBinEv(0), -12.0f + width * 0.5f);
    EXPECT_FLOAT_EQ(aeHistogramBinEv(63), 8.0f - width * 0.5f);
}

TEST(AutoExposureCompute, PercentileEvIsTheWeightedBinCentre)
{
    uint32_t bins[kAeHistogramBins]{};
    float    ev = 123.0f;
    EXPECT_FALSE(Dark::aeHistogramPercentileEv(bins, 0.5f, ev));
    EXPECT_FLOAT_EQ(ev, 123.0f);
    bins[10] = 1024;
    bins[40] = 3 * 1024;
    ASSERT_TRUE(Dark::aeHistogramPercentileEv(bins, 0.5f, ev));
    EXPECT_FLOAT_EQ(ev, Dark::aeHistogramBinEv(40));
    ASSERT_TRUE(Dark::aeHistogramPercentileEv(bins, 0.2f, ev));
    EXPECT_FLOAT_EQ(ev, Dark::aeHistogramBinEv(10));
    ASSERT_TRUE(Dark::aeHistogramPercentileEv(bins, 0.0f, ev));
    EXPECT_FLOAT_EQ(ev, Dark::aeHistogramBinEv(10)); // the first non-empty bin, not bin 0
    ASSERT_TRUE(Dark::aeHistogramPercentileEv(bins, 1.0f, ev));
    EXPECT_FLOAT_EQ(ev, Dark::aeHistogramBinEv(40));
}

TEST(AutoExposureCompute, TheGridIsLevelZeroAndTheGroupsCoverIt)
{
    for (const uint32_t v : { 1u, 3u, 4u, 7u, 1280u, 1281u, 1440u, 2560u, 3840u })
        EXPECT_EQ(AutoExposurePipeline::gridSize(v), std::max(v / 4u, 1u)) << v;
    EXPECT_EQ(AutoExposurePipeline::groupCount(1), 1u);
    EXPECT_EQ(AutoExposurePipeline::groupCount(8), 1u);
    EXPECT_EQ(AutoExposurePipeline::groupCount(9), 2u);
    // The graph sizes level 0 the way gridSize does, and the partials hold one texel per group.
    struct Size
    {
        uint32_t w, h;
    };
    for (const Size s : { Size{ 2560, 1440 }, Size{ 1921, 1081 }, Size{ 3, 2 }, Size{ 1280, 720 } })
    {
        RenderGraph g;
        g.beginFrame(s.w, s.h);
        TextureHandle l0, parts;
        pass(g, "L0", [&](PassBuilder& b) { l0 = b.write(b.create(AutoExposurePipeline::levelName(0), AutoExposurePipeline::levelDesc(0)), Use::RenderTarget); });
        pass(g, "Parts", [&](PassBuilder& b) { parts = b.write(b.create(AutoExposurePipeline::partialsName(), AutoExposurePipeline::partialsDesc(s.w, s.h)), Use::Uav); });
        pass(g, "Keep",
             [&](PassBuilder& b)
             {
                 b.flags(PassFlags::SideEffect);
                 b.read(l0, Use::CopySrc);
                 b.read(parts, Use::CopySrc);
             });
        ASSERT_TRUE(compiles(g)) << s.w << "x" << s.h;
        const ResourceInfo& level = g.resourceInfo(g.findResource(AutoExposurePipeline::levelName(0)));
        const ResourceInfo& p     = g.resourceInfo(g.findResource(AutoExposurePipeline::partialsName()));
        EXPECT_EQ(level.width, AutoExposurePipeline::gridSize(s.w)) << s.w;
        EXPECT_EQ(level.height, AutoExposurePipeline::gridSize(s.h)) << s.h;
        EXPECT_EQ(p.width, AutoExposurePipeline::groupCount(level.width)) << s.w;
        EXPECT_EQ(p.height, AutoExposurePipeline::groupCount(level.height)) << s.h;
        EXPECT_GE(p.width * 8u, level.width);
        EXPECT_LT((p.width - 1u) * 8u, level.width);
    }
}

TEST(AutoExposureCompute, TheResultHasTheLastLevelsLayoutAndTheHistogramIsR32Uint)
{
    const TextureDesc r = AutoExposurePipeline::resultDesc();
    EXPECT_EQ(r.sizeMode, SizeMode::Absolute);
    EXPECT_EQ(r.width, 1u);
    EXPECT_EQ(r.height, 1u);
    EXPECT_EQ(r.format, AutoExposurePipeline::levelDesc(0).format); // the readback copies either alike
    EXPECT_EQ(r.format, kRg32F);
    const TextureDesc hd = AutoExposurePipeline::histogramDesc();
    EXPECT_EQ(hd.sizeMode, SizeMode::Absolute);
    EXPECT_EQ(hd.width, kAeHistogramBins);
    EXPECT_EQ(hd.height, 1u);
    EXPECT_EQ(hd.format, kR32U);
    EXPECT_EQ(AutoExposurePipeline::partialsDesc(2560, 1440).format, kRg32F);
}

TEST(AutoExposureCompute, ExactSumsMatchThePyramidWhenEveryLevelHalvesEvenly)
{
    // 2048 x 1024 output: level 0 is 512 x 256 and every level halves evenly down to 1 x 1.
    struct Size
    {
        uint32_t w, h;
    };
    for (const Size s : { Size{ 512, 256 }, Size{ 64, 64 }, Size{ 256, 16 } })
    {
        Level l = grid(s.w, s.h);
        float y = 0.0f, wt = 0.0f;
        computeSums(l, y, wt);
        while (l.w > 1 || l.h > 1)
            l = downsample(l);
        // The pyramid's 1x1 is the mean; scaling by the count makes it the sum, and the ratio the same.
        const float pyramid = Dark::measuredLumaFromSums(l.y[0], l.wt[0]);
        const float compute = Dark::measuredLumaFromSums(y, wt);
        ASSERT_GT(pyramid, 0.0f);
        EXPECT_NEAR(compute / pyramid, 1.0f, 1.0e-4f) << s.w << "x" << s.h;
    }
    // Odd sizes: the pyramid's floor drops edge texels, the exact sum keeps them (documented, not equal).
    Level odd = grid(37, 23);
    float y = 0.0f, wt = 0.0f;
    computeSums(odd, y, wt);
    float ry = 0.0f, rw = 0.0f;
    for (size_t k = 0; k < odd.y.size(); ++k)
    {
        ry += odd.y[k];
        rw += odd.wt[k];
    }
    EXPECT_NEAR(y, ry, 1.0e-2f);
    EXPECT_NEAR(wt, rw, 1.0e-2f);
}

TEST(AutoExposureCompute, WithAsyncComputeTheMeterRunsOnComputeAndOverlapsBloom)
{
    MeterFrame f;
    f.build(true, autoExposureMeterPlan(true, true));
    ASSERT_TRUE(compiles(f.g));
    for (const uint32_t p : { f.clear, f.histogram, f.finalize })
        EXPECT_EQ(f.g.passQueue(p), Queue::AsyncCompute) << f.g.passName(p);
    for (const uint32_t p : { f.lighting, f.extract, f.composite, f.readback, f.tonemap })
        EXPECT_EQ(f.g.passQueue(p), Queue::Graphics) << f.g.passName(p);
    for (const uint16_t r : { f.hist, f.partials, f.result })
    {
        EXPECT_NE(f.g.resourceInfo(r).usage & kUsageUnordered, 0u) << f.g.resourceInfo(r).name;
        EXPECT_EQ(f.g.resourceInfo(r).usage & kUsageRenderTarget, 0u) << f.g.resourceInfo(r).name;
    }
    // Compute waits for the last HDR write (Lighting here); graphics waits for the histogram pass only
    // at Bloom's composite (it writes the HDR the meter reads) and for finalize at the readback.
    bool toCompute = false, atComposite = false, atReadback = false;
    for (const SyncPoint& s : f.g.syncPoints())
    {
        if (s.signalQueue == Queue::Graphics && s.waitQueue == Queue::AsyncCompute)
        {
            toCompute = true;
            EXPECT_EQ(s.afterPass, f.lighting);
            EXPECT_TRUE(s.beforePass == f.clear || s.beforePass == f.histogram) << f.g.passName(s.beforePass);
        }
        if (s.signalQueue == Queue::AsyncCompute && s.waitQueue == Queue::Graphics)
        {
            EXPECT_NE(s.beforePass, f.extract);
            if (s.beforePass == f.composite)
            {
                atComposite = true;
                EXPECT_EQ(s.afterPass, f.histogram);
            }
            if (s.beforePass == f.readback)
            {
                atReadback = true;
                EXPECT_EQ(s.afterPass, f.finalize);
            }
        }
    }
    EXPECT_TRUE(toCompute);
    EXPECT_TRUE(atComposite);
    EXPECT_TRUE(atReadback);
}

TEST(AutoExposureCompute, WithAsyncComputeOffTheGraphForcesEverythingOntoGraphics)
{
    // The plan never asks for compute with async off; if a caller declared it anyway the graph would
    // still run it on graphics with no cross-queue syncs.
    MeterFrame f;
    f.build(false, AutoExposureMeterPlan{ true, Queue::AsyncCompute });
    ASSERT_TRUE(compiles(f.g));
    for (const uint32_t p : { f.clear, f.histogram, f.finalize, f.extract, f.composite, f.readback })
        EXPECT_EQ(f.g.passQueue(p), Queue::Graphics) << f.g.passName(p);
    EXPECT_TRUE(f.g.syncPoints().empty());
}
