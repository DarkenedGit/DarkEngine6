#include <gtest/gtest.h>

#include "Render/BrdfLutCache.h"

#include <filesystem>
#include <string>
#include <vector>

using Dark::AtomicWriteResult;
using Dark::BrdfLutSaveState;
using Dark::loadBrdfLutCache;
using Dark::saveBrdfLutCache;

namespace
{
    std::filesystem::path cacheTestDir()
    {
        std::error_code ec;
        auto            dir = std::filesystem::temp_directory_path(ec) / "darkengine6_brdf_lut_cache";
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        return dir;
    }
} // namespace

TEST(BrdfLutCache, SaveThenLoadRoundTrips)
{
    const auto                dir = cacheTestDir();
    const std::filesystem::path path = dir / "brdf_lut_2_4.bin";
    const uint32_t            size    = 2;
    const uint32_t            samples = 4;
    std::vector<float>        src(static_cast<size_t>(size) * size * 2u);
    for (size_t i = 0; i < src.size(); ++i)
        src[i] = 0.1f * static_cast<float>(i + 1);
    std::string error;
    ASSERT_EQ(saveBrdfLutCache(path, src.data(), size, samples, &error), AtomicWriteResult::Ok) << error;
    std::vector<float> dst(src.size(), 0.0f);
    ASSERT_TRUE(loadBrdfLutCache(path, dst.data(), size, samples));
    for (size_t i = 0; i < src.size(); ++i)
        EXPECT_FLOAT_EQ(dst[i], src[i]) << i;
    EXPECT_FALSE(loadBrdfLutCache(path, dst.data(), size, samples + 1));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST(BrdfLutCache, RememberFailedSaveUntilSizeChanges)
{
    BrdfLutSaveState state;
    EXPECT_TRUE(state.shouldAttempt(16, 32));
    state.record(16, 32, false);
    EXPECT_FALSE(state.shouldAttempt(16, 32));
    EXPECT_TRUE(state.shouldAttempt(16, 64));
    EXPECT_TRUE(state.shouldAttempt(32, 32));
    state.record(16, 64, true);
    EXPECT_TRUE(state.shouldAttempt(16, 32));
}
