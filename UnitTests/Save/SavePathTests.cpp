#include <gtest/gtest.h>

#include "Save/SavePaths.h"
#include "Save/SaveTypes.h"
#include <filesystem>
#include <fstream>

using namespace Dark;

namespace
{
    // Every save test writes under a scratch folder, never the player's profile saves.
    struct ScratchSavesEnvironment : ::testing::Environment
    {
        std::filesystem::path dir;
        void SetUp() override
        {
            std::error_code ec;
            dir = std::filesystem::temp_directory_path(ec) / "de6_unit_saves";
            std::filesystem::remove_all(dir, ec);
            Save::setSavesDirectoryOverride(dir);
        }
        void TearDown() override
        {
            Save::setSavesDirectoryOverride({});
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    };
    [[maybe_unused]] ::testing::Environment* const g_scratchSaves = ::testing::AddGlobalTestEnvironment(new ScratchSavesEnvironment);

    std::filesystem::path freshDir(const char* name)
    {
        std::error_code ec;
        const auto dir = std::filesystem::temp_directory_path(ec) / name;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        return dir;
    }

    void touch(const std::filesystem::path& path, const char* text = "x")
    {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path);
        out << text;
    }
} // namespace

TEST(SavePath, AcceptsKindNames)
{
    EXPECT_TRUE(Save::validSaveFileName("save_2026-10-03_18-04-40_ab12.json"));
    EXPECT_TRUE(Save::validSaveFileName("quick_2026-10-03_18-04-40_9f03.json"));
    EXPECT_TRUE(Save::validSaveFileName("auto_2026-10-03_18-04-40_51c7.json"));
}

TEST(SavePath, RejectsUnsafeNames)
{
    EXPECT_FALSE(Save::validSaveFileName(""));
    EXPECT_FALSE(Save::validSaveFileName("."));
    EXPECT_FALSE(Save::validSaveFileName(".."));
    EXPECT_FALSE(Save::validSaveFileName("manual_2026-10-03_18-04-40_ab12.json"));
    EXPECT_FALSE(Save::validSaveFileName("Quick_2026-10-03_18-04-40_9f03.json"));
    EXPECT_FALSE(Save::validSaveFileName("quick_2026-10-03_18-04-40_9F03.json"));
    EXPECT_FALSE(Save::validSaveFileName("saves/quick_2026-10-03_18-04-40_9f03.json"));
    EXPECT_FALSE(Save::validSaveFileName("CON"));
    EXPECT_FALSE(Save::validSaveFileName("quick_2026-10-03_18-04-40_9f03.txt"));
}

TEST(SavePath, MakeNameMatchesThePattern)
{
    std::string name;
    EXPECT_EQ(Save::makeSaveName(Save::SaveKind::Quick, name), Save::SaveResult::Ok);
    EXPECT_TRUE(Save::validSaveFileName(name));
    EXPECT_TRUE(name.starts_with("quick_"));
}

TEST(SavePath, TrimCorruptSavesKeepsACap)
{
    const auto dir = std::filesystem::temp_directory_path() / "de6_corrupt_cap";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    for (const char* name : {
             "quick_2026-01-01_00-00-00_0001.json.corrupt",
             "quick_2026-01-02_00-00-00_0002.json.corrupt",
             "quick_2026-01-03_00-00-00_0003.json.corrupt",
         })
    {
        std::ofstream out(dir / name);
        out << "x";
    }
    std::vector<Save::SaveFileInfo> listed;
    ASSERT_EQ(Save::listCorruptSaveFiles(dir, listed), Save::SaveResult::Ok);
    EXPECT_EQ(listed.size(), 3u);
    Save::trimCorruptSaves(dir, 2);
    listed.clear();
    ASSERT_EQ(Save::listCorruptSaveFiles(dir, listed), Save::SaveResult::Ok);
    ASSERT_EQ(listed.size(), 2u);
    EXPECT_EQ(listed[0].name, "quick_2026-01-02_00-00-00_0002.json.corrupt");
    EXPECT_EQ(listed[1].name, "quick_2026-01-03_00-00-00_0003.json.corrupt");
    std::filesystem::remove_all(dir, ec);
}

TEST(SavePath, TrimCorruptSavesKeepsNewestStampsAcrossPrefixes)
{
    const auto dir = std::filesystem::temp_directory_path() / "de6_corrupt_cap_mix";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    for (const char* name : {
             "auto_2026-01-03_00-00-00_0003.json.corrupt",
             "quick_2026-01-01_00-00-00_0001.json.corrupt",
             "save_2026-01-02_00-00-00_0002.json.corrupt",
         })
    {
        std::ofstream out(dir / name);
        out << "x";
    }
    Save::trimCorruptSaves(dir, 2);
    std::vector<Save::SaveFileInfo> listed;
    ASSERT_EQ(Save::listCorruptSaveFiles(dir, listed), Save::SaveResult::Ok);
    ASSERT_EQ(listed.size(), 2u);
    EXPECT_EQ(listed[0].name, "save_2026-01-02_00-00-00_0002.json.corrupt");
    EXPECT_EQ(listed[1].name, "auto_2026-01-03_00-00-00_0003.json.corrupt");
    std::filesystem::remove_all(dir, ec);
}

TEST(SavePath, DefaultsToTheProfileFolder)
{
    const auto root    = freshDir("de6_pick_profile");
    const auto profile = root / "profile" / "Saves";
    EXPECT_EQ(Save::pickSavesDirectory(root / "exe", profile), profile);
    EXPECT_TRUE(std::filesystem::is_directory(profile));
    EXPECT_FALSE(std::filesystem::exists(root / "exe" / "Saves"));
}

TEST(SavePath, PortableMarkerKeepsSavesNextToTheExe)
{
    const auto root = freshDir("de6_pick_portable");
    touch(root / "exe" / "portable.txt");
    EXPECT_EQ(Save::pickSavesDirectory(root / "exe", root / "profile" / "Saves"), root / "exe" / "Saves");
}

TEST(SavePath, ExistingExeSavesStayVisible)
{
    const auto root = freshDir("de6_pick_legacy");
    touch(root / "exe" / "Saves" / "quick_2026-10-03_18-04-40_9f03.json", "{}");
    EXPECT_EQ(Save::pickSavesDirectory(root / "exe", root / "profile" / "Saves"), root / "exe" / "Saves");
    // A folder with no save files does not count.
    const auto other = freshDir("de6_pick_legacy_empty");
    touch(other / "exe" / "Saves" / "notes.txt");
    EXPECT_EQ(Save::pickSavesDirectory(other / "exe", other / "profile" / "Saves"), other / "profile" / "Saves");
}

TEST(SavePath, NoProfileFallsBackToTheExe)
{
    const auto root = freshDir("de6_pick_noprofile");
    EXPECT_EQ(Save::pickSavesDirectory(root / "exe", {}), root / "exe" / "Saves");
}
