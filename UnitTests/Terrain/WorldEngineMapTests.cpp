#include <gtest/gtest.h>

#include "Math/Color.h"
#include "Terrain/WorldEngineMap.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <vector>

using namespace Dark;
using namespace Dark::Terrain;

namespace
{

    void putU32(uint8_t* dst, uint32_t value)
    {
        dst[0] = static_cast<uint8_t>(value & 0xffu);
        dst[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
        dst[2] = static_cast<uint8_t>((value >> 16) & 0xffu);
        dst[3] = static_cast<uint8_t>((value >> 24) & 0xffu);
    }

    // 24-bit bottom-up BMP. WIC reads it as gray (height) or RGBA8 (splat) without a PNG decoder.
    bool writeBmp24(const std::filesystem::path& path, uint32_t width, uint32_t height, const uint8_t* bgr)
    {
        if (width == 0 || height == 0 || width > 64u || height > 64u || !bgr)
            return false;
        const uint32_t stride = (width * 3u + 3u) & ~3u;
        const uint32_t bytes  = 54u + stride * height;
        std::vector<uint8_t> file(bytes, 0);
        file[0] = 'B';
        file[1] = 'M';
        putU32(file.data() + 2, bytes);
        putU32(file.data() + 10, 54u);
        putU32(file.data() + 14, 40u);
        putU32(file.data() + 18, width);
        putU32(file.data() + 22, height);
        file[26] = 1;
        file[28] = 24;
        putU32(file.data() + 34, stride * height);
        for (uint32_t y = 0; y < height; ++y)
        {
            uint8_t* row = file.data() + 54u + static_cast<size_t>(y) * stride;
            const uint8_t* src = bgr + static_cast<size_t>(y) * width * 3u;
            for (uint32_t x = 0; x < width; ++x)
            {
                row[x * 3u + 0u] = src[x * 3u + 0u];
                row[x * 3u + 1u] = src[x * 3u + 1u];
                row[x * 3u + 2u] = src[x * 3u + 2u];
            }
        }
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
        return static_cast<bool>(out);
    }

} // namespace

TEST(WorldEngine, MissingDirectoryFails)
{
    EXPECT_TRUE(resolveWorldEngineDirectory("terrain/does-not-exist-worldengine").empty());
    WorldEngineMaps maps;
    EXPECT_FALSE(loadWorldEngineDirectory("terrain/does-not-exist-worldengine", {}, maps));
    EXPECT_FALSE(maps.height.valid());
}

TEST(WorldEngine, SyntheticMapLoadsHeightScaleAndGrass)
{
    std::error_code ec;
    const std::filesystem::path temp = std::filesystem::temp_directory_path(ec);
    ASSERT_FALSE(ec) << ec.message();
    const std::filesystem::path dir = temp / "de6_worldengine_unit";
    std::filesystem::create_directories(dir, ec);
    ASSERT_FALSE(ec) << ec.message();

    // One black texel and three white ones, so the normalized height spans 0..1.
    const uint8_t heightBgr[12] = {
        0, 0, 0, 255, 255, 255,
        255, 255, 255, 255, 255, 255
    };
    const uint8_t greenBgr[12] = {
        0, 255, 0, 0, 255, 0,
        0, 255, 0, 0, 255, 0
    };
    ASSERT_TRUE(writeBmp24(dir / "height.bmp", 2, 2, heightBgr));
    ASSERT_TRUE(writeBmp24(dir / "splat.bmp", 2, 2, greenBgr));
    ASSERT_TRUE(writeBmp24(dir / "diffuse.bmp", 2, 2, greenBgr));

    WorldEngineLoadDesc desc;
    desc.worldSizeMeters   = 2.0f;
    desc.heightRangeMeters = 10.0f;
    desc.baseHeightMeters  = 0.0f;

    WorldEngineMaps maps;
    ASSERT_TRUE(loadWorldEngineDirectory(dir, desc, maps));
    ASSERT_TRUE(maps.height.valid());
    EXPECT_EQ(maps.height.width(), 2u);
    EXPECT_EQ(maps.height.height(), 2u);
    EXPECT_FLOAT_EQ(maps.height.cellSize(), 2.0f);
    EXPECT_FLOAT_EQ(maps.height.heightScale(), 10.0f);
    EXPECT_FLOAT_EQ(maps.height.origin().x, -1.0f);
    EXPECT_FLOAT_EQ(maps.height.origin().y, 0.0f);
    EXPECT_FLOAT_EQ(maps.height.origin().z, -1.0f);

    const float* samples = maps.height.samples();
    const size_t count   = static_cast<size_t>(maps.height.width()) * maps.height.height();
    float        lo      = samples[0];
    float        hi      = samples[0];
    for (size_t i = 0; i < count; ++i)
    {
        if (samples[i] < lo)
            lo = samples[i];
        if (samples[i] > hi)
            hi = samples[i];
    }
    EXPECT_FLOAT_EQ(lo, 0.0f);
    EXPECT_FLOAT_EQ(hi, 1.0f);

    ASSERT_TRUE(maps.splat.valid());
    EXPECT_EQ(maps.splat.width(), maps.height.width());
    EXPECT_EQ(maps.splat.height(), maps.height.height());
    const uint8_t* rgba  = maps.splat.rgba();
    size_t         grass = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const uint8_t r = rgba[i * 4u + 0u];
        const uint8_t g = rgba[i * 4u + 1u];
        const uint8_t b = rgba[i * 4u + 2u];
        const uint8_t a = rgba[i * 4u + 3u];
        if (g >= r && g >= b && g >= a && g > 0)
            ++grass;
    }
    EXPECT_GT(static_cast<double>(grass) / static_cast<double>(count), 0.6);

    EXPECT_NE(maps.sourceKey.find("de6_worldengine_unit"), std::string::npos);
    EXPECT_FALSE(maps.diffuse.empty());

    Image orm;
    ASSERT_TRUE(buildWorldEngineOrmImage({}, {}, orm));
    EXPECT_EQ(orm.colorSpace(), Color::ColorSpace::Linear);
    ASSERT_NE(orm.pixels(), nullptr);
    EXPECT_EQ(orm.width(), 4u);
    EXPECT_EQ(orm.pixels()[0], 255); // AO
    EXPECT_GT(orm.pixels()[1], 0);   // default roughness
    EXPECT_EQ(orm.pixels()[2], 0);   // metal stays 0 without a mask
}
