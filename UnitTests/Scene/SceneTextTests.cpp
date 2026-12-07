#include <gtest/gtest.h>

#include "Core/PathText.h"
#include "Scene/SceneText.h"

#include <filesystem>
#include <fstream>
#include <string>

using namespace Dark;

namespace
{
    // U+FFFD, which an older build's JSON writer stored for each non-UTF-8 byte of the name.
    const std::string kDamaged = "Caf\xEF\xBF\xBD";
    const std::string kName    = "Caf\xC3\xA9";

    struct TempDir
    {
        std::filesystem::path root;
        TempDir()
        {
            root = std::filesystem::temp_directory_path() / ("de6_scene_text_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
            std::filesystem::remove_all(root);
            std::filesystem::create_directories(root);
        }
        ~TempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
        void touch(const std::string& utf8Name) const
        {
            std::ofstream(root / pathFromText(utf8Name)) << "x";
        }
    };
} // namespace

TEST(SceneText, NameKeepsGoodText)
{
    EXPECT_EQ(sceneNameFor(kName, pathFromText("levels/other.json")), kName);
    EXPECT_EQ(sceneNameFor("forest", pathFromText("levels/x.json")), "forest");
}

TEST(SceneText, DamagedNameComesFromTheSceneFile)
{
    EXPECT_EQ(sceneNameFor(kDamaged, pathFromText("levels/" + kName + ".json")), kName);
    EXPECT_EQ(sceneNameFor("", pathFromText("levels/" + kName + ".json")), kName);
}

TEST(SceneText, SidecarRelativeToScene)
{
    const std::filesystem::path p = sceneSidecarPath(pathFromText("levels/a.json"), "a.height.bin", "a");
    EXPECT_EQ(pathUtf8(p), "levels/a.height.bin");
    EXPECT_TRUE(sceneSidecarPath(pathFromText("levels/a.json"), "", "a").empty());
}

TEST(SceneText, DamagedSidecarNameFindsTheFileTheOldBuildWrote)
{
    TempDir dir;
    dir.touch(kName + ".height.bin");
    const std::filesystem::path scene = dir.root / pathFromText(kName + ".json");
    const std::filesystem::path p = sceneSidecarPath(scene, kDamaged + ".height.bin", kDamaged);
    EXPECT_EQ(p, dir.root / pathFromText(kName + ".height.bin"));
    EXPECT_TRUE(std::filesystem::exists(p));
}

TEST(SceneText, StoredSidecarWinsWhenItExists)
{
    TempDir dir;
    dir.touch(kDamaged + ".height.bin");
    dir.touch(kName + ".height.bin");
    const std::filesystem::path scene = dir.root / pathFromText(kName + ".json");
    EXPECT_EQ(sceneSidecarPath(scene, kDamaged + ".height.bin", kDamaged), dir.root / pathFromText(kDamaged + ".height.bin"));
}

TEST(SceneText, NoRepairWithoutDamageOrMatch)
{
    TempDir dir;
    dir.touch(kName + ".height.bin");
    const std::filesystem::path scene = dir.root / pathFromText(kName + ".json");
    // The stored name is fine, so the stored file name is used even though it is missing.
    EXPECT_EQ(sceneSidecarPath(scene, "other.height.bin", kName), dir.root / "other.height.bin");
    // The file does not start with the damaged name.
    EXPECT_EQ(sceneSidecarPath(scene, "other.height.bin", kDamaged), dir.root / "other.height.bin");
    // Nothing to fall back to.
    EXPECT_EQ(sceneSidecarPath(scene, kDamaged + ".splat.bin", kDamaged), dir.root / pathFromText(kDamaged + ".splat.bin"));
}

TEST(SceneText, DamagedTileDirectoryResolves)
{
    TempDir dir;
    std::filesystem::create_directories(dir.root / pathFromText(kName + ".tiles"));
    const std::filesystem::path scene = dir.root / pathFromText(kName + ".json");
    EXPECT_EQ(sceneSidecarPath(scene, kDamaged + ".tiles", kDamaged), dir.root / pathFromText(kName + ".tiles"));
}

TEST(SceneText, RepairedSidecarNameIsWhatTheNextSaveWrites)
{
    TempDir dir;
    dir.touch(kName + ".height.bin");
    std::filesystem::create_directories(dir.root / pathFromText(kName + ".tiles"));
    const std::filesystem::path scene = dir.root / pathFromText(kName + ".json");
    const std::filesystem::path height = sceneSidecarPath(scene, kDamaged + ".height.bin", kDamaged);
    const std::filesystem::path tiles  = sceneSidecarPath(scene, kDamaged + ".tiles", kDamaged);
    EXPECT_EQ(sceneSidecarStoredName(scene, height), kName + ".height.bin");
    EXPECT_EQ(sceneSidecarStoredName(scene, tiles), kName + ".tiles");
}

TEST(SceneText, StoredSidecarNameKeepsAGoodRelativeName)
{
    const std::filesystem::path scene = pathFromText("levels/a.json");
    const std::filesystem::path p     = sceneSidecarPath(scene, "a.height.bin", "a");
    EXPECT_EQ(sceneSidecarStoredName(scene, p), "a.height.bin");
}

TEST(SceneText, AbsoluteSidecarKeepsTheUtf8Path)
{
    TempDir dir;
    const std::filesystem::path abs = dir.root / pathFromText(kName + ".height.bin");
    dir.touch(kName + ".height.bin");
    const std::filesystem::path scene = pathFromText("levels/other.json");
    EXPECT_EQ(sceneSidecarStoredName(scene, abs), pathUtf8(abs));
}
