#include <gtest/gtest.h>
#include "Core/ConfinedPath.h"

#include "Core/PathText.h"

#include <filesystem>
#include <string>

using namespace Dark;

TEST(PathText, AsciiReadsTheSameEitherWay)
{
    const std::filesystem::path p = pathFromText("content/levels/a.json");
    EXPECT_EQ(pathUtf8(p), "content/levels/a.json");
    EXPECT_EQ(pathLegacyText(p), "content/levels/a.json");
}

TEST(PathText, Utf8TextRoundTrips)
{
    const std::string text = "levels/Caf\xC3\xA9/\xE6\x97\xA5\xE6\x9C\xAC.json";
    const std::filesystem::path p = pathFromText(text);
    EXPECT_EQ(pathUtf8(p), text);
    EXPECT_EQ(pathUtf8(p.filename()), "\xE6\x97\xA5\xE6\x9C\xAC.json");
    EXPECT_EQ(pathUtf8(p.parent_path().filename()), "Caf\xC3\xA9");
}

TEST(PathText, InvalidUtf8IsReadAsLegacyText)
{
    // 0xE9 alone is not UTF-8; an older build on code page 1252 wrote e-acute that way.
    const std::filesystem::path p = pathFromText("levels/Caf\xE9.json");
    EXPECT_FALSE(p.empty());
    EXPECT_EQ(pathUtf8(p.parent_path()), "levels");
#ifndef _WIN32
    EXPECT_EQ(p.filename().string(), "Caf\xE9.json");
#endif
}

TEST(PathText, EmptyText)
{
    EXPECT_TRUE(pathFromText("").empty());
    EXPECT_EQ(pathUtf8(std::filesystem::path{}), "");
    EXPECT_EQ(pathLegacyText(std::filesystem::path{}), "");
}

TEST(PathText, LegacyTextUsesGenericSeparatorsByDefault)
{
    const std::filesystem::path p = std::filesystem::path("a") / "b" / "c.txt";
    EXPECT_EQ(pathLegacyText(p), "a/b/c.txt");
}

#ifdef _WIN32
TEST(PathText, LegacyTextIsEmptyOutsideTheAnsiCodePage)
{
    // No ANSI code page holds both Cyrillic and CJK, and string() fails for such a name.
    const std::filesystem::path p(L"\u0416\u65E5.json");
    EXPECT_EQ(pathLegacyText(p), "");
    EXPECT_EQ(pathUtf8(p), "\xD0\x96\xE6\x97\xA5.json");
}
#endif

#ifdef _WIN32
TEST(PathText, UnpairedSurrogateInNameBecomesReplacementCharacter)
{
    // NTFS allows a lone surrogate in a file name; path::u8string() throws for it on MSVC.
    const std::filesystem::path p(std::wstring(L"bad\xD800name.txt"));
    EXPECT_EQ(pathUtf8(p), "bad\xEF\xBF\xBDname.txt");
    const std::filesystem::path low(std::wstring(L"x\xDC00"));
    EXPECT_EQ(pathUtf8(low), "x\xEF\xBF\xBD");
}
#endif

TEST(PathText, GenericUtf8TextMatchesPathUtf8)
{
    const std::filesystem::path p = pathFromText("levels/Caf\xC3\xA9/\xE6\x97\xA5\xE6\x9C\xAC/\xF0\x9F\x8E\xAE.json");
    EXPECT_EQ(genericUtf8Text(p), pathUtf8(p));
    EXPECT_EQ(genericUtf8Text(std::filesystem::path{}), "");
}

#ifdef _WIN32
TEST(PathText, GenericUtf8TextReplacesUnpairedSurrogates)
{
    const std::filesystem::path high(std::wstring(L"bad\xD800name.txt"));
    EXPECT_EQ(genericUtf8Text(high), "bad\xEF\xBF\xBDname.txt");
    const std::filesystem::path low(std::wstring(L"x\xDC00"));
    EXPECT_EQ(genericUtf8Text(low), "x\xEF\xBF\xBD");
    // A valid pair still encodes as one 4-byte sequence.
    const std::filesystem::path pair(std::wstring(L"\xD83C\xDFAE"));
    EXPECT_EQ(genericUtf8Text(pair), "\xF0\x9F\x8E\xAE");
    // A high surrogate as the last code unit: U+FFFD, no read past the end.
    const std::filesystem::path trailingHigh(std::wstring(L"bad\xD800"));
    EXPECT_EQ(genericUtf8Text(trailingHigh), "bad\xEF\xBF\xBD");
    // A pair followed by another unit: the unit after the pair is kept.
    const std::filesystem::path pairThenUnit(std::wstring(L"\xD83C\xDFAEx"));
    EXPECT_EQ(genericUtf8Text(pairThenUnit), "\xF0\x9F\x8E\xAEx");
}
#endif
