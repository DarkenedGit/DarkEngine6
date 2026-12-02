#include <gtest/gtest.h>

#include "Audio/MasterVolumePref.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#if defined(_WIN32)
#include <stdlib.h>
#endif

using Dark::loadMasterVolume;
using Dark::saveMasterVolume;

namespace
{
    void setLocalAppData(const std::filesystem::path& dir)
    {
        const std::string text = dir.string();
#if defined(_WIN32)
        _putenv_s("LOCALAPPDATA", text.c_str());
#else
        setenv("LOCALAPPDATA", text.c_str(), 1);
#endif
    }
} // namespace

TEST(MasterVolumePref, SaveMergesAndLoadRoundTrips)
{
    std::error_code ec;
    const auto      dir = std::filesystem::temp_directory_path(ec) / "darkengine6_master_volume";
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    setLocalAppData(dir);
    {
        std::ofstream out(dir / "DarkEngine6" / "settings.json"); // may not exist yet
    }
    std::filesystem::create_directories(dir / "DarkEngine6", ec);
    {
        std::ofstream out(dir / "DarkEngine6" / "settings.json", std::ios::binary | std::ios::trunc);
        out << "{\n  \"other\": 3,\n  \"masterVolume\": 0.2\n}\n";
    }
    ASSERT_TRUE(saveMasterVolume(0.75f));
    EXPECT_NEAR(loadMasterVolume(0.0f), 0.75f, 1.0e-5f);
    std::ifstream in(dir / "DarkEngine6" / "settings.json", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(text.find("\"other\""), std::string::npos);
    EXPECT_NE(text.find("0.75"), std::string::npos);
    std::filesystem::remove_all(dir, ec);
}

TEST(MasterVolumePref, OversizeVolumeUsesFallback)
{
    std::error_code ec;
    const auto      dir = std::filesystem::temp_directory_path(ec) / "darkengine6_master_volume_big";
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir / "DarkEngine6", ec);
    setLocalAppData(dir);
    {
        std::ofstream out(dir / "DarkEngine6" / "settings.json", std::ios::binary | std::ios::trunc);
        out << "{ \"masterVolume\": 1e300 }\n";
    }
    EXPECT_NEAR(loadMasterVolume(0.4f), 0.4f, 1.0e-5f);
    std::filesystem::remove_all(dir, ec);
}
