#include <gtest/gtest.h>

#include "Core/Utf16.h"

#include <string>
#include <vector>

using Dark::Utf16Assembler;

namespace
{
    // Feeds units the way WM_CHAR does (one per message) and collects the UTF-8 text.
    std::string feed(Utf16Assembler& a, const std::vector<uint16_t>& units)
    {
        std::string out;
        char32_t    cps[2];
        for (const uint16_t u : units)
        {
            const int n = a.push(u, cps);
            for (int i = 0; i < n; ++i)
                Dark::appendUtf8(cps[i], out);
        }
        return out;
    }
} // namespace

TEST(Utf16, AssemblerPassesBmpCharactersThrough)
{
    Utf16Assembler a;
    EXPECT_EQ(feed(a, { u'a', 0x00E9, 0x4E2D, 0x0416 }), "a\xC3\xA9\xE4\xB8\xAD\xD0\x96"); // a é 中 Ж
    EXPECT_FALSE(a.pending());
}

TEST(Utf16, AssemblerJoinsASurrogatePairSentInTwoMessages)
{
    Utf16Assembler a;
    char32_t       cps[2];
    EXPECT_EQ(a.push(0xD83D, cps), 0); // high surrogate of U+1F600
    EXPECT_TRUE(a.pending());
    ASSERT_EQ(a.push(0xDE00, cps), 1);
    EXPECT_EQ(cps[0], U'\U0001F600');
    EXPECT_FALSE(a.pending());

    std::string utf8;
    Dark::appendUtf8(cps[0], utf8);
    EXPECT_EQ(utf8, "\xF0\x9F\x98\x80");
}

TEST(Utf16, AssemblerReplacesUnpairedSurrogates)
{
    Utf16Assembler a;
    // High then a normal character: U+FFFD, then the character.
    EXPECT_EQ(feed(a, { 0xD83D, u'x' }), "\xEF\xBF\xBDx");
    // A lone low surrogate.
    EXPECT_EQ(feed(a, { 0xDE00 }), "\xEF\xBF\xBD");
    // High then high: the first is replaced, the second waits.
    EXPECT_EQ(feed(a, { 0xD83D, 0xD83D }), "\xEF\xBF\xBD");
    EXPECT_TRUE(a.pending());
    EXPECT_EQ(feed(a, { 0xDE00 }), "\xF0\x9F\x98\x80");
}

TEST(Utf16, ResetDropsAWaitingHighSurrogate)
{
    Utf16Assembler a;
    char32_t       cps[2];
    EXPECT_EQ(a.push(0xD83D, cps), 0);
    a.reset();
    EXPECT_FALSE(a.pending());
    ASSERT_EQ(a.push(u'k', cps), 1);
    EXPECT_EQ(cps[0], U'k');
}

TEST(Utf16, TextCharactersExcludeControls)
{
    EXPECT_FALSE(Dark::isTextCharacter(0x08)); // backspace
    EXPECT_FALSE(Dark::isTextCharacter(0x09)); // tab
    EXPECT_FALSE(Dark::isTextCharacter(0x0D)); // enter
    EXPECT_FALSE(Dark::isTextCharacter(0x1B)); // escape
    EXPECT_FALSE(Dark::isTextCharacter(0x7F));
    EXPECT_FALSE(Dark::isTextCharacter(0x85));
    EXPECT_TRUE(Dark::isTextCharacter(U' '));
    EXPECT_TRUE(Dark::isTextCharacter(0x00E9));
    EXPECT_TRUE(Dark::isTextCharacter(U'\U0001F600'));
}

TEST(Utf16, Utf16ToUtf8RoundTripsMixedText)
{
    const std::u16string text = u"Caf\u00E9 \u65E5\u672C \U0001F600!";
    const std::string    utf8 = Dark::utf16ToUtf8(text);
    EXPECT_EQ(utf8, "Caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x98\x80!");
    EXPECT_EQ(Dark::utf8ToUtf16(utf8), text);
}

TEST(Utf16, Utf16ToUtf8ReplacesATrailingHighSurrogate)
{
    EXPECT_EQ(Dark::utf16ToUtf8(std::u16string(u"a") + char16_t(0xD83D)), "a\xEF\xBF\xBD");
}

TEST(Utf16, Utf8ToUtf16ReplacesInvalidBytes)
{
    EXPECT_EQ(Dark::utf8ToUtf16("a\xFF" "b"), u"a\uFFFDb");      // never valid
    EXPECT_EQ(Dark::utf8ToUtf16("\xC3"), u"\uFFFD");             // truncated
    EXPECT_EQ(Dark::utf8ToUtf16("\xC0\xAF"), u"\uFFFD\uFFFD");   // overlong lead, stray continuation
    EXPECT_EQ(Dark::utf8ToUtf16("\xED\xA0\x80"), u"\uFFFD");     // encoded surrogate
    EXPECT_EQ(Dark::utf8ToUtf16(""), u"");
}

TEST(Utf16, AppendUtf8ReplacesValuesOutsideUnicode)
{
    std::string out;
    Dark::appendUtf8(0x110000, out);
    Dark::appendUtf8(0xD800, out);
    EXPECT_EQ(out, "\xEF\xBF\xBD\xEF\xBF\xBD");
}

TEST(Utf16, AppendUtf16EncodesBmpAndSupplementaryPlanes)
{
    char16_t units[2];

    ASSERT_EQ(Dark::appendUtf16(U'A', units), 1);
    EXPECT_EQ(units[0], u'A');

    ASSERT_EQ(Dark::appendUtf16(0x00E9, units), 1); // é
    EXPECT_EQ(units[0], 0x00E9);

    ASSERT_EQ(Dark::appendUtf16(0x4E2D, units), 1); // 中
    EXPECT_EQ(units[0], 0x4E2D);

    ASSERT_EQ(Dark::appendUtf16(U'\U0001F600', units), 2); // 😀
    EXPECT_EQ(units[0], 0xD83D);
    EXPECT_EQ(units[1], 0xDE00);
}

TEST(Utf16, AppendUtf16ReplacesValuesOutsideUnicode)
{
    char16_t units[2];
    ASSERT_EQ(Dark::appendUtf16(0x110000, units), 1);
    EXPECT_EQ(units[0], Dark::kReplacementChar);
    ASSERT_EQ(Dark::appendUtf16(0xD800, units), 1);
    EXPECT_EQ(units[0], Dark::kReplacementChar);
    ASSERT_EQ(Dark::appendUtf16(0xDFFF, units), 1);
    EXPECT_EQ(units[0], Dark::kReplacementChar);
}

TEST(Utf16, WmUnicharQueryYieldsNoUnitsAndCharactersEncode)
{
    char16_t units[2] = { 0x1111, 0x2222 };
    EXPECT_EQ(Dark::utf16FromWmUnichar(Dark::kUnicodeNochar, units), 0);
    EXPECT_EQ(units[0], 0x1111); // untouched
    EXPECT_EQ(units[1], 0x2222);

    ASSERT_EQ(Dark::utf16FromWmUnichar(0x00E9, units), 1); // é
    EXPECT_EQ(units[0], 0x00E9);

    ASSERT_EQ(Dark::utf16FromWmUnichar(0x1F600, units), 2);
    EXPECT_EQ(units[0], 0xD83D);
    EXPECT_EQ(units[1], 0xDE00);

    ASSERT_EQ(Dark::utf16FromWmUnichar(0x110000, units), 1);
    EXPECT_EQ(units[0], Dark::kReplacementChar);
}
