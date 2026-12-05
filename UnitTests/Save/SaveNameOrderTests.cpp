#include <gtest/gtest.h>

#include "Save/SavePaths.h"

#include <filesystem>
#include <format>
#include <string>

using namespace Dark;

TEST(SaveNameOrder, SuffixesRiseWithinOneSecond)
{
    unsigned prev = Save::nextSaveNameSuffix(1000, 0x7000u);
    for (int i = 0; i < 100; ++i)
    {
        const unsigned next = Save::nextSaveNameSuffix(1000, 0x0001u);
        EXPECT_EQ(next, prev + 1);
        prev = next;
    }
    EXPECT_LE(prev, 0xFFFFu);
    std::string a = std::format("quick_2026-12-05_10-00-00_{:04x}.json", Save::nextSaveNameSuffix(2000, 0x7FFEu));
    std::string b = std::format("quick_2026-12-05_10-00-00_{:04x}.json", Save::nextSaveNameSuffix(2000, 0u));
    EXPECT_TRUE(Save::validSaveFileName(a));
    EXPECT_LT(a, b);
}

TEST(SaveNameOrder, SuffixStaysFourHexDigitsAtTheTop)
{
    Save::nextSaveNameSuffix(3000, 0x7FFFu);
    unsigned last = 0;
    for (int i = 0; i < 0x9000; ++i)
        last = Save::nextSaveNameSuffix(3000, 0u);
    EXPECT_LE(last, 0xFFFFu);
}

TEST(SaveNameOrder, FileNameUtf8KeepsNonAsciiNames)
{
    const std::filesystem::path p = std::filesystem::path(u8"dir") / std::filesystem::path(u8"s\u00e4ve_\u65e5\u672c.json");
    const std::string name = Save::fileNameUtf8(p);
    EXPECT_EQ(name, "s\xC3\xA4ve_\xE6\x97\xA5\xE6\x9C\xAC.json");
    EXPECT_FALSE(Save::validSaveFileName(name));
}
