#include <gtest/gtest.h>

#include "Render/MipGenPlan.h"
#include "Render/TextureMips.h"

#include <cstdint>
#include <vector>

using Dark::MipFilter;
using Dark::MipGenKernel;
using Dark::MipGenStep;
using Dark::MipLevel;
using Dark::MipSourcePath;

namespace
{

    // One RGBA8 image whose channel 0 holds values; the other channels are 0.
    std::vector<uint8_t> redImage(const std::vector<uint8_t>& values)
    {
        std::vector<uint8_t> rgba(values.size() * 4u, 0);
        for (size_t i = 0; i < values.size(); ++i)
            rgba[i * 4u] = values[i];
        return rgba;
    }

} // namespace

TEST(MipGenPlan, TexelRangesSplitEverySourceRowWithTheOddTexelOnTheLastOne)
{
    for (uint32_t src = 1; src <= 70; ++src)
    {
        const uint32_t dstCount = src > 1 ? (src >> 1u) : 1u;
        uint32_t       next     = 0;
        for (uint32_t dst = 0; dst < dstCount; ++dst)
        {
            uint32_t begin = 0;
            uint32_t end   = 0;
            Dark::mipTexelRange(dst, dstCount, src, begin, end);
            EXPECT_EQ(begin, next) << "src " << src << " dst " << dst;
            const uint32_t span     = end - begin;
            const uint32_t expected = (src == 1) ? 1u : ((dst + 1u == dstCount && (src & 1u)) ? 3u : 2u);
            EXPECT_EQ(span, expected) << "src " << src << " dst " << dst;
            next = end;
        }
        EXPECT_EQ(next, src) << "src " << src;
    }
}

TEST(MipGenPlan, StepsFollowTheCpuChainForNonPowerOfTwoSizes)
{
    const uint32_t sizes[][2] = { { 5, 3 }, { 37, 5 }, { 1, 9 }, { 1024, 1 }, { 640, 360 }, { 2, 2 } };
    for (const auto& size : sizes)
    {
        const uint32_t                w     = size[0];
        const uint32_t                h     = size[1];
        const std::vector<MipGenStep> steps = Dark::planMipGen(w, h, MipFilter::LinearUnorm);
        std::vector<uint8_t>          rgba(static_cast<size_t>(w) * h * 4u, 7);
        std::vector<MipLevel>         chain;
        ASSERT_TRUE(Dark::buildMipChain(rgba.data(), w, h, w * 4u, MipFilter::LinearUnorm, chain));
        ASSERT_EQ(steps.size() + 1u, chain.size()) << w << "x" << h;
        for (size_t i = 0; i < steps.size(); ++i)
        {
            const MipGenStep& s = steps[i];
            EXPECT_EQ(s.srcMip, i);
            EXPECT_EQ(s.srcWidth, chain[i].width);
            EXPECT_EQ(s.srcHeight, chain[i].height);
            EXPECT_EQ(s.dstWidth, chain[i + 1].width);
            EXPECT_EQ(s.dstHeight, chain[i + 1].height);
            EXPECT_EQ(s.groupsX, (s.dstWidth + 7u) / 8u);
            EXPECT_EQ(s.groupsY, (s.dstHeight + 7u) / 8u);
        }
        EXPECT_EQ(steps.back().dstWidth, 1u);
        EXPECT_EQ(steps.back().dstHeight, 1u);
    }
}

TEST(MipGenPlan, NoStepsForOneLevelOrNoFilter)
{
    EXPECT_TRUE(Dark::planMipGen(1, 1, MipFilter::LinearUnorm).empty());
    EXPECT_TRUE(Dark::planMipGen(256, 256, MipFilter::None).empty());
    EXPECT_TRUE(Dark::planMipGen(0, 16, MipFilter::SrgbColor).empty());
}

TEST(MipGenPlan, EachFilterHasTheMatchingKernel)
{
    EXPECT_EQ(Dark::mipGenKernel(MipFilter::None), MipGenKernel::None);
    EXPECT_EQ(Dark::mipGenKernel(MipFilter::LinearUnorm), MipGenKernel::Unorm);
    EXPECT_EQ(Dark::mipGenKernel(MipFilter::SrgbColor), MipGenKernel::Srgb);
    EXPECT_EQ(Dark::mipGenKernel(MipFilter::NormalTangent), MipGenKernel::Normal);
    EXPECT_EQ(Dark::mipGenKernel(MipFilter::LinearFloat), MipGenKernel::Float);
}

TEST(MipGenPlan, GpuMipsNeedThePipelinesAndATypedUavStore)
{
    EXPECT_EQ(Dark::chooseMipPath(MipFilter::SrgbColor, 512, 256, true, true), MipSourcePath::Gpu);
    EXPECT_EQ(Dark::chooseMipPath(MipFilter::LinearFloat, 3, 5, true, true), MipSourcePath::Gpu);
    EXPECT_EQ(Dark::chooseMipPath(MipFilter::SrgbColor, 512, 256, false, true), MipSourcePath::Cpu);
    EXPECT_EQ(Dark::chooseMipPath(MipFilter::LinearFloat, 512, 256, true, false), MipSourcePath::Cpu);
    EXPECT_EQ(Dark::chooseMipPath(MipFilter::None, 512, 256, true, true), MipSourcePath::Single);
    EXPECT_EQ(Dark::chooseMipPath(MipFilter::NormalTangent, 1, 1, true, true), MipSourcePath::Single);
}

TEST(MipGenPlan, IntegerByteAverageMatchesTheCpuChainForEveryPair)
{
    std::vector<MipLevel> chain;
    for (uint32_t a = 0; a < 256; ++a)
    {
        for (uint32_t b = 0; b < 256; ++b)
        {
            const std::vector<uint8_t> rgba = redImage({ static_cast<uint8_t>(a), static_cast<uint8_t>(b) });
            ASSERT_TRUE(Dark::buildMipChain(rgba.data(), 2, 1, 8, MipFilter::LinearUnorm, chain));
            ASSERT_EQ(chain[1].pixels[0], Dark::mipAverageByte(a + b, 2)) << a << " " << b;
        }
    }
}

TEST(MipGenPlan, IntegerByteAverageMatchesTheCpuChainOnOddFootprints)
{
    // 3x3 (count 9) and 3x2 (count 6) both land in one destination texel.
    std::vector<MipLevel> chain;
    for (uint32_t seed = 0; seed < 4000; ++seed)
    {
        std::vector<uint8_t> v(9);
        uint32_t             x = seed * 2654435761u + 12345u;
        for (uint8_t& value : v)
        {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            value = static_cast<uint8_t>(x);
        }
        uint32_t sum9 = 0;
        for (uint8_t value : v)
            sum9 += value;
        std::vector<uint8_t> rgba = redImage(v);
        ASSERT_TRUE(Dark::buildMipChain(rgba.data(), 3, 3, 12, MipFilter::LinearUnorm, chain));
        ASSERT_EQ(chain[1].pixels[0], Dark::mipAverageByte(sum9, 9)) << seed;

        const uint32_t sum6 = sum9 - v[6] - v[7] - v[8];
        rgba.resize(6u * 4u);
        ASSERT_TRUE(Dark::buildMipChain(rgba.data(), 3, 2, 12, MipFilter::LinearUnorm, chain));
        ASSERT_EQ(chain[1].pixels[0], Dark::mipAverageByte(sum6, 6)) << seed;
    }
}
