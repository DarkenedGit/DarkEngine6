#include <gtest/gtest.h>

#include "Network/NetTypes.h"

using namespace Dark;

TEST(ContentReloadGate, HostWithNoPeersReloads)
{
    EXPECT_FALSE(contentReloadHeldBySession(NetRole::Host, 0));
    EXPECT_TRUE(contentReloadHeldBySession(NetRole::Host, 1));
    EXPECT_TRUE(contentReloadHeldBySession(NetRole::Host, 4));
}

TEST(ContentReloadGate, JoiningAndClientAreHeldBack)
{
    EXPECT_TRUE(contentReloadHeldBySession(NetRole::Joining, 0));
    EXPECT_TRUE(contentReloadHeldBySession(NetRole::Client, 0));
    EXPECT_FALSE(contentReloadHeldBySession(NetRole::Idle, 0));
}
