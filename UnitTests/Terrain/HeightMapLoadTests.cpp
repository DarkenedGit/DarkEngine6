#include <gtest/gtest.h>

#include "Terrain/HeightMap.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using Dark::Terrain::HeightMap;

namespace
{
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();

    struct RawHeader
    {
        float cellSize    = 1.0f;
        float heightScale = 1.0f;
        float origin[3]   = {0.0f, 0.0f, 0.0f};
    };

    // Writes the 'DEHF' v1 layout directly, so the loader sees values saveBinary would refuse.
    std::filesystem::path writeRaw(const std::string& name, const RawHeader& h, const std::vector<float>& samples, uint32_t w, uint32_t d)
    {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / ("de6_hm_" + name + ".bin");
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        const uint32_t magic   = 0x46484544u;
        const uint32_t version = 1;
        out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        out.write(reinterpret_cast<const char*>(&version), sizeof(version));
        out.write(reinterpret_cast<const char*>(&w), sizeof(w));
        out.write(reinterpret_cast<const char*>(&d), sizeof(d));
        out.write(reinterpret_cast<const char*>(&h.cellSize), sizeof(float));
        out.write(reinterpret_cast<const char*>(&h.heightScale), sizeof(float));
        out.write(reinterpret_cast<const char*>(h.origin), sizeof(h.origin));
        out.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(samples.size() * sizeof(float)));
        return path;
    }

    std::vector<float> ramp(uint32_t w, uint32_t d)
    {
        std::vector<float> s(static_cast<size_t>(w) * d);
        for (size_t i = 0; i < s.size(); ++i)
            s[i] = 1.0f + 0.1f * static_cast<float>(i);
        return s;
    }
} // namespace

TEST(HeightMapLoad, ValidFileLoads)
{
    HeightMap hm;
    EXPECT_TRUE(hm.loadBinary(writeRaw("valid", RawHeader{}, ramp(4, 4), 4, 4)));
    EXPECT_FLOAT_EQ(hm.height(1, 0), 1.1f);
}

TEST(HeightMapLoad, NonFiniteHeaderRejected)
{
    for (int field = 0; field < 4; ++field)
    {
        RawHeader h;
        if (field == 0)
            h.cellSize = kNan;
        else if (field == 1)
            h.cellSize = kInf;
        else if (field == 2)
            h.heightScale = kNan;
        else
            h.origin[1] = kNan;
        HeightMap hm;
        EXPECT_FALSE(hm.loadBinary(writeRaw("header" + std::to_string(field), h, ramp(4, 4), 4, 4))) << field;
    }
}

TEST(HeightMapLoad, NonFiniteSamplesTakeLowestFinite)
{
    std::vector<float> s = ramp(4, 4);
    s[0]                 = kNan;
    s[7]                 = kInf;
    s[9]                 = -kInf;
    HeightMap hm;
    ASSERT_TRUE(hm.loadBinary(writeRaw("samples", RawHeader{}, s, 4, 4)));
    EXPECT_FLOAT_EQ(hm.height(0, 0), 1.1f);
    EXPECT_FLOAT_EQ(hm.height(3, 1), 1.1f);
    EXPECT_FLOAT_EQ(hm.height(1, 2), 1.1f);
    EXPECT_FLOAT_EQ(hm.height(2, 0), 1.2f);
    EXPECT_TRUE(std::isfinite(hm.heightAtWorld(0.5f, 0.5f)));
}

TEST(HeightMapLoad, AllNonFiniteSamplesRejected)
{
    HeightMap hm;
    EXPECT_FALSE(hm.loadBinary(writeRaw("allnan", RawHeader{}, std::vector<float>(16, kNan), 4, 4)));
}

TEST(HeightMapLoad, CreateRejectsNonFiniteScale)
{
    HeightMap hm;
    EXPECT_FALSE(hm.create(4, 4, kNan, 1.0f));
    EXPECT_FALSE(hm.create(4, 4, 1.0f, kInf));
}
