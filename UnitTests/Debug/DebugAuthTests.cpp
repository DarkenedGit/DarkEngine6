#include <gtest/gtest.h>

#include <cstring>

#include "Debug/DebugAuth.h"

using namespace Dark;

TEST(DebugAuth, GeneratedTokenIsSixteenAlphabetCharacters)
{
    char a[kDebugTokenBytes];
    char b[kDebugTokenBytes];
    ASSERT_TRUE(generateDebugToken(a));
    ASSERT_TRUE(generateDebugToken(b));
    ASSERT_EQ(std::strlen(a), 16u);
    for (size_t i = 0; i < 16; ++i)
        EXPECT_NE(std::strchr("ABCDEFGHJKMNPQRSTUVWXYZ23456789", a[i]), nullptr);
    EXPECT_STRNE(a, b);
}

TEST(DebugAuth, TokenEqualsRejectsEmptyAndMismatch)
{
    EXPECT_TRUE(debugTokenEquals("ABC", "ABC"));
    EXPECT_FALSE(debugTokenEquals("", ""));
    EXPECT_FALSE(debugTokenEquals("ABC", ""));
    EXPECT_FALSE(debugTokenEquals("ABC", "ABD"));
    EXPECT_FALSE(debugTokenEquals("ABC", "ABCD"));
    EXPECT_FALSE(debugTokenEquals("ABCD", "ABC"));
    EXPECT_FALSE(debugTokenEquals(nullptr, "ABC"));
}

TEST(DebugAuth, SanitizeReplacesControlCharacters)
{
    char out[16];
    sanitizeDebugText(out, sizeof(out), "ab\r\n[FAKE]\x1b\x7f");
    EXPECT_STREQ(out, "ab??[FAKE]??");
}

TEST(DebugAuth, SanitizeTruncatesAndTerminates)
{
    char out[4];
    sanitizeDebugText(out, sizeof(out), "abcdefgh");
    EXPECT_STREQ(out, "abc");
    sanitizeDebugText(out, sizeof(out), nullptr);
    EXPECT_STREQ(out, "");
}
