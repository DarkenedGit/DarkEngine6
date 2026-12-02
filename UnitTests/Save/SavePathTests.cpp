#include <gtest/gtest.h>

#include "Save/SavePaths.h"
#include "Save/SaveTypes.h"
#include <filesystem>
#include <fstream>

using namespace Dark;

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
