#include "VisualDebugger/DebugJoinArgs.h"

#include <gtest/gtest.h>

#include <cstring>

using namespace Dark;

TEST(DebugJoinArgs, EmptyLineIsOkWithNoAddressOrToken)
{
    const DebugJoinArgs a = parseDebugJoinArgs(nullptr);
    const DebugJoinArgs b = parseDebugJoinArgs("");
    EXPECT_TRUE(a.ok);
    EXPECT_EQ(a.address.ipv4, 0u);
    EXPECT_STREQ(a.token, "");
    EXPECT_TRUE(b.ok);
    EXPECT_EQ(b.address.ipv4, 0u);
}

TEST(DebugJoinArgs, JoinSpaceAndColonForms)
{
    const DebugJoinArgs space = parseDebugJoinArgs("-join 10.0.0.5:27000");
    ASSERT_TRUE(space.ok);
    EXPECT_EQ(space.address.port, 27000);
    EXPECT_EQ((space.address.ipv4 >> 24) & 255u, 10u);
    EXPECT_EQ(space.address.ipv4 & 255u, 5u);

    const DebugJoinArgs colon = parseDebugJoinArgs("-join:127.0.0.1");
    ASSERT_TRUE(colon.ok);
    EXPECT_EQ(colon.address.port, kDebugDefaultPort);
    EXPECT_EQ((colon.address.ipv4 >> 24) & 255u, 127u);
}

TEST(DebugJoinArgs, TokenSpaceAndColonFormsFillTheHelloToken)
{
    const DebugJoinArgs space = parseDebugJoinArgs("-token ABCDEFGH23456789");
    ASSERT_TRUE(space.ok);
    EXPECT_STREQ(space.token, "ABCDEFGH23456789");
    EXPECT_EQ(space.address.ipv4, 0u);

    const DebugJoinArgs colon = parseDebugJoinArgs("-token:ABCDEFGH23456789");
    ASSERT_TRUE(colon.ok);
    EXPECT_STREQ(colon.token, "ABCDEFGH23456789");
}

TEST(DebugJoinArgs, JoinAndTokenInEitherOrder)
{
    const DebugJoinArgs a = parseDebugJoinArgs("-join 192.168.1.9 -token ABCDEFGH23456789");
    ASSERT_TRUE(a.ok);
    EXPECT_STREQ(a.token, "ABCDEFGH23456789");
    EXPECT_EQ((a.address.ipv4 >> 24) & 255u, 192u);
    EXPECT_EQ(a.address.port, kDebugDefaultPort);

    const DebugJoinArgs b = parseDebugJoinArgs("-token:TOK123456789ABCD -join:10.1.2.3:26162");
    ASSERT_TRUE(b.ok);
    EXPECT_STREQ(b.token, "TOK123456789ABCD");
    EXPECT_EQ((b.address.ipv4 >> 24) & 255u, 10u);
    EXPECT_EQ(b.address.port, 26162);
}

TEST(DebugJoinArgs, MissingOrInvalidValuesAreRejected)
{
    EXPECT_FALSE(parseDebugJoinArgs("-join").ok);
    EXPECT_FALSE(parseDebugJoinArgs("-join:").ok);
    EXPECT_FALSE(parseDebugJoinArgs("-join not-an-ip").ok);
    EXPECT_FALSE(parseDebugJoinArgs("-token").ok);
    EXPECT_FALSE(parseDebugJoinArgs("-token:").ok);
    // 24 characters is already past kDebugTokenBytes-1 (23)
    EXPECT_FALSE(parseDebugJoinArgs("-token 0123456789ABCDEFGHIJ0123").ok);
}

TEST(DebugJoinArgs, OtherFlagsAreIgnored)
{
    const DebugJoinArgs a = parseDebugJoinArgs("-fullscreen -join 127.0.0.1:26162 -token ABCDEFGH23456789");
    ASSERT_TRUE(a.ok);
    EXPECT_STREQ(a.token, "ABCDEFGH23456789");
    EXPECT_EQ(a.address.port, 26162);
}

TEST(DebugJoinArgs, BadTokenAfterJoinDoesNotKeepTheAddress)
{
    const DebugJoinArgs a = parseDebugJoinArgs("-join 10.0.0.1 -token");
    EXPECT_FALSE(a.ok);
    EXPECT_EQ(a.address.ipv4, 0u);
    EXPECT_STREQ(a.token, "");

    const DebugJoinArgs b = parseDebugJoinArgs("-join 10.0.0.1 -token:0123456789ABCDEFGHIJ0123");
    EXPECT_FALSE(b.ok);
    EXPECT_EQ(b.address.ipv4, 0u);
    EXPECT_STREQ(b.token, "");
}
