#include <gtest/gtest.h>

#include "Scene/SceneFile.h"
#include "Scene/SceneTypes.h"

#include <filesystem>
#include <fstream>
#include <string>

using namespace Dark;

namespace
{
    std::filesystem::path writeScene(const char* name, const std::string& text)
    {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / name;
        std::ofstream               out(path, std::ios::binary | std::ios::trunc);
        out << text;
        return path;
    }

    std::string sceneWithVersion(int version)
    {
        return "{\"version\": " + std::to_string(version) + ", \"name\": \"limits\", \"mode\": \"3d\", \"objects\": []}";
    }

    bool load(const std::filesystem::path& path, std::string& error)
    {
        SceneFileData scene;
        error.clear();
        const bool ok = loadSceneFromJson(path, scene, &error);
        std::error_code ec;
        std::filesystem::remove(path, ec);
        return ok;
    }
} // namespace

TEST(SceneFileLimits, CurrentAndOlderVersionsLoad)
{
    std::string error;
    EXPECT_TRUE(load(writeScene("de6_limits_current.json", sceneWithVersion(kSceneVersion)), error)) << error;
    EXPECT_TRUE(load(writeScene("de6_limits_older.json", sceneWithVersion(1)), error)) << error;
}

TEST(SceneFileLimits, NewerVersionIsRefused)
{
    std::string error;
    EXPECT_FALSE(load(writeScene("de6_limits_newer.json", sceneWithVersion(kSceneVersion + 1)), error));
    EXPECT_NE(error.find("newer"), std::string::npos) << error;
}

TEST(SceneFileLimits, NewWritersUseTheCurrentVersion)
{
    EXPECT_EQ(SceneFileData{}.version, kSceneVersion);
}

TEST(SceneFileLimits, DeepNestingIsRefused)
{
    const std::string deep = std::string(kSceneMaxJsonDepth + 8, '[') + std::string(kSceneMaxJsonDepth + 8, ']');
    std::string       error;
    EXPECT_FALSE(load(writeScene("de6_limits_deep.json", "{\"version\": 2, \"extra\": " + deep + ", \"objects\": []}"), error));
    EXPECT_NE(error.find("deeper"), std::string::npos) << error;

    // Real scenes nest about 6 levels; a document well under the cap still loads.
    const std::string ok = std::string(8, '[') + std::string(8, ']');
    EXPECT_TRUE(load(writeScene("de6_limits_shallow.json", "{\"version\": 2, \"extra\": " + ok + ", \"objects\": []}"), error)) << error;
}

TEST(SceneFileLimits, TooManyObjectsIsRefused)
{
    std::string objects = "[";
    for (size_t i = 0; i <= kSceneMaxObjects; ++i)
        objects += i ? ",1" : "1";
    objects += "]";
    std::string error;
    EXPECT_FALSE(load(writeScene("de6_limits_objects.json", "{\"version\": 2, \"objects\": " + objects + "}"), error));
    EXPECT_NE(error.find("limit"), std::string::npos) << error;
}

TEST(SceneFileLimits, OversizeFileIsRefusedBeforeReading)
{
    const std::filesystem::path path = writeScene("de6_limits_big.json", sceneWithVersion(2));
    std::error_code             ec;
    std::filesystem::resize_file(path, kSceneMaxFileBytes + 1, ec); // sparse on NTFS and ext4
    ASSERT_FALSE(ec) << ec.message();
    std::string error;
    EXPECT_FALSE(load(path, error));
    EXPECT_NE(error.find("too large"), std::string::npos) << error;
}
