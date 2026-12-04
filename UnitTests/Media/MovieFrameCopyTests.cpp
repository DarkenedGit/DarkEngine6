#include <gtest/gtest.h>

#include "Media/MovieFrameCopy.h"

#include <cstdint>
#include <cstring>
#include <vector>

using namespace Dark;

TEST(MovieFrameCopy, PositiveStrideForcesAlpha)
{
    const uint8_t src[] = {
        1, 2, 3, 0, 4, 5, 6, 9, 0xAB, 0xCD, 0xEF, 0x11,
        7, 8, 9, 4, 10, 11, 12, 128, 0x22, 0x33, 0x44, 0x55,
    };
    uint8_t dst[16];
    std::memset(dst, 0x7F, sizeof(dst));

    ASSERT_TRUE(copyMovieFrameBgra(src, sizeof(src), 12, 2, 2, dst, sizeof(dst)));

    const uint8_t expect[] = {
        1, 2, 3, 255, 4, 5, 6, 255,
        7, 8, 9, 255, 10, 11, 12, 255,
    };
    EXPECT_EQ(0, std::memcmp(dst, expect, sizeof(expect)));
}

TEST(MovieFrameCopy, NegativeStrideFlipsToTopDown)
{
    // Buffer base is the bottom row.
    const uint8_t src[] = {
        9, 10, 11, 12, 13, 14, 15, 16,
        1, 2, 3, 4, 5, 6, 7, 8,
    };
    uint8_t dst[16]{};
    ASSERT_TRUE(copyMovieFrameBgra(src, sizeof(src), -8, 2, 2, dst, sizeof(dst)));

    const uint8_t expect[] = {
        1, 2, 3, 255, 5, 6, 7, 255,
        9, 10, 11, 255, 13, 14, 15, 255,
    };
    EXPECT_EQ(0, std::memcmp(dst, expect, sizeof(expect)));
}

TEST(MovieFrameCopy, RejectsStrideThatOverflowsTheDestination)
{
    uint8_t src[16]{};
    uint8_t dst[16];
    std::memset(dst, 0x5A, sizeof(dst));

    EXPECT_FALSE(copyMovieFrameBgra(src, sizeof(src), 8, 2, 2, dst, 15));
    EXPECT_EQ(dst[0], 0x5A);

    EXPECT_FALSE(copyMovieFrameBgra(src, 8, 8, 2, 2, dst, sizeof(dst)));
    EXPECT_FALSE(copyMovieFrameBgra(src, sizeof(src), 4, 2, 2, dst, sizeof(dst)));
    EXPECT_FALSE(copyMovieFrameBgra(src, sizeof(src), INT32_MIN, 2, 2, dst, sizeof(dst)));
    EXPECT_FALSE(copyMovieFrameBgra(src, 16, 32, 2, 2, dst, sizeof(dst)));
    EXPECT_EQ(dst[0], 0x5A);
}

TEST(MovieFrameCopy, SoftwarePackStopsAt1920x1080)
{
    uint8_t byte = 0;
    EXPECT_FALSE(copyMovieFrameBgra(&byte, 64, 16, 3840, 2160, &byte, 64));
    EXPECT_FALSE(copyMovieFrameBgra(&byte, 64, 16, 1921, 1080, &byte, 64));
    EXPECT_FALSE(copyMovieFrameBgra(&byte, 64, 16, 1920, 1081, &byte, 64));
    EXPECT_EQ(byte, 0);

    const uint32_t       w = 1920;
    const uint32_t       h = 1080;
    const size_t         n = static_cast<size_t>(w) * h * 4u;
    std::vector<uint8_t> src(n, uint8_t{1});
    std::vector<uint8_t> dst(n, 0);
    ASSERT_TRUE(copyMovieFrameBgra(src.data(), src.size(), static_cast<int32_t>(w * 4u), w, h, dst.data(), dst.size()));
    EXPECT_EQ(dst[0], 1);
    EXPECT_EQ(dst[3], 255);
    EXPECT_EQ(dst[n - 1], 255);
}

namespace
{
    // Pixel (x, y) of a top-down image, as stored in a buffer with the given stride and orientation.
    struct CropFixture
    {
        uint32_t             codedW = 4;
        uint32_t             codedH = 3;
        int32_t              stride = 20;
        std::vector<uint8_t> src;

        CropFixture(int32_t strideBytes) : stride(strideBytes)
        {
            const uint32_t absStride = static_cast<uint32_t>(stride < 0 ? -stride : stride);
            src.assign(static_cast<size_t>(absStride) * codedH, 0xEE);
            for (uint32_t y = 0; y < codedH; ++y)
            {
                const uint32_t row = stride < 0 ? (codedH - 1u - y) : y;
                for (uint32_t x = 0; x < codedW; ++x)
                {
                    uint8_t* p = src.data() + static_cast<size_t>(row) * absStride + x * 4u;
                    p[0]       = static_cast<uint8_t>(y * 16u + x);
                    p[1]       = static_cast<uint8_t>(y * 16u + x + 100u);
                    p[2]       = static_cast<uint8_t>(y * 16u + x + 50u);
                    p[3]       = 0;
                }
            }
        }
    };

    void expectWindow(const std::vector<uint8_t>& dst, uint32_t left, uint32_t top, uint32_t w, uint32_t h)
    {
        ASSERT_EQ(dst.size(), static_cast<size_t>(w) * h * 4u);
        for (uint32_t y = 0; y < h; ++y)
        {
            for (uint32_t x = 0; x < w; ++x)
            {
                const uint8_t* p  = dst.data() + (static_cast<size_t>(y) * w + x) * 4u;
                const uint32_t sx = left + x;
                const uint32_t sy = top + y;
                EXPECT_EQ(p[0], static_cast<uint8_t>(sy * 16u + sx));
                EXPECT_EQ(p[1], static_cast<uint8_t>(sy * 16u + sx + 100u));
                EXPECT_EQ(p[2], static_cast<uint8_t>(sy * 16u + sx + 50u));
                EXPECT_EQ(p[3], 255);
            }
        }
    }
} // namespace

TEST(MovieFrameCopy, CropTopDownReadsTheWindow)
{
    CropFixture          f(20);
    std::vector<uint8_t> dst(2 * 2 * 4);
    ASSERT_TRUE(copyMovieFrameBgraCrop(f.src.data(), f.src.size(), f.stride, f.codedW, f.codedH, 1, 1, 2, 2, dst.data(), dst.size()));
    expectWindow(dst, 1, 1, 2, 2);
}

TEST(MovieFrameCopy, CropBottomUpReadsTheWindowTopDown)
{
    CropFixture          f(-20);
    std::vector<uint8_t> dst(3 * 2 * 4);
    ASSERT_TRUE(copyMovieFrameBgraCrop(f.src.data(), f.src.size(), f.stride, f.codedW, f.codedH, 1, 0, 3, 2, dst.data(), dst.size()));
    expectWindow(dst, 1, 0, 3, 2);

    std::vector<uint8_t> bottom(4 * 1 * 4);
    ASSERT_TRUE(copyMovieFrameBgraCrop(f.src.data(), f.src.size(), f.stride, f.codedW, f.codedH, 0, 2, 4, 1, bottom.data(), bottom.size()));
    expectWindow(bottom, 0, 2, 4, 1);
}

TEST(MovieFrameCopy, CropRejectsWindowOutsideTheFrame)
{
    CropFixture          f(20);
    std::vector<uint8_t> dst(64, 0x5A);
    EXPECT_FALSE(copyMovieFrameBgraCrop(f.src.data(), f.src.size(), f.stride, f.codedW, f.codedH, 3, 0, 2, 1, dst.data(), dst.size()));
    EXPECT_FALSE(copyMovieFrameBgraCrop(f.src.data(), f.src.size(), f.stride, f.codedW, f.codedH, 0, 2, 1, 2, dst.data(), dst.size()));
    EXPECT_FALSE(copyMovieFrameBgraCrop(f.src.data(), f.src.size(), f.stride, f.codedW, f.codedH, 5, 0, 1, 1, dst.data(), dst.size()));
    EXPECT_FALSE(copyMovieFrameBgraCrop(f.src.data(), f.src.size() - 1, f.stride, f.codedW, f.codedH, 0, 0, 1, 1, dst.data(), dst.size()));
    EXPECT_FALSE(copyMovieFrameBgraCrop(f.src.data(), f.src.size(), 12, f.codedW, f.codedH, 0, 0, 1, 1, dst.data(), dst.size()));
    EXPECT_EQ(dst[0], 0x5A);
}
