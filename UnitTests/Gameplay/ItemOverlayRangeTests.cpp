#include "Combat/StatusDef.h"
#include "Gameplay/Item.h"

#include <gtest/gtest.h>

using namespace Dark;

TEST(ItemCatalogJson, OutOfRangeFieldsKeepDefaults)
{
    reloadItemCatalog();
    const char* text = R"({"items":[
        {"id":"test_range_a","maxStack":0,"heal":-5,"armor":1e30},
        {"id":"test_range_b","maxStack":1e12,"heal":"lots"},
        {"id":"test_range_c","maxStack":12,"heal":25,"armor":3}
    ]})";
    ASSERT_TRUE(loadItemCatalogJson(text, "test"));
    const ItemDef* a = tryFindItemDef("test_range_a");
    const ItemDef* b = tryFindItemDef("test_range_b");
    const ItemDef* c = tryFindItemDef("test_range_c");
    ASSERT_TRUE(a && b && c);
    EXPECT_EQ(a->maxStack, 1);
    EXPECT_EQ(a->heal, 0.0f);
    EXPECT_EQ(a->armor, 0.0f);
    EXPECT_EQ(b->maxStack, 1);
    EXPECT_EQ(b->heal, 0.0f);
    EXPECT_EQ(c->maxStack, 12);
    EXPECT_EQ(c->heal, 25.0f);
    EXPECT_EQ(c->armor, 3.0f);
    EXPECT_FALSE(loadItemCatalogJson(R"({"items":5})", "test"));
}

TEST(StatusCatalogJson, OutOfRangeFieldsKeepCompiledValues)
{
    Combat::reloadStatusCatalog();
    const Combat::StatusDef* before = Combat::statusDef(Combat::StatusId::Poison);
    ASSERT_NE(before, nullptr);
    const uint8_t stacks   = before->maxStacks;
    const float   interval = before->tickInterval;

    // maxStacks must fit uint8 (1000 would wrap to 232); a 0 interval would tick every frame.
    ASSERT_TRUE(Combat::overlayStatusCatalogJson(R"({"statuses":[{"id":"poison","maxStacks":1000,"tickInterval":0,"duration":-1}]})"));
    const Combat::StatusDef* bad = Combat::statusDef(Combat::StatusId::Poison);
    EXPECT_EQ(bad->maxStacks, stacks);
    EXPECT_EQ(bad->tickInterval, interval);
    EXPECT_GE(bad->defaultDuration, 0.0f);

    ASSERT_TRUE(Combat::overlayStatusCatalogJson(R"({"statuses":[{"id":"poison","maxStacks":7,"tickInterval":0.5}]})"));
    EXPECT_EQ(Combat::statusDef(Combat::StatusId::Poison)->maxStacks, 7);
    EXPECT_EQ(Combat::statusDef(Combat::StatusId::Poison)->tickInterval, 0.5f);
    EXPECT_FALSE(Combat::overlayStatusCatalogJson("not json"));
    Combat::reloadStatusCatalog();
}

TEST(StartingLoadoutJson, BadCountGrantsOneInsteadOfDroppingTheItem)
{
    std::vector<LoadoutGrant> grants;
    ASSERT_TRUE(parseStartingLoadoutJson(R"({"items":[
        {"id":"sword"},
        {"id":"medkit","count":10000},
        {"id":"chest","count":"many"},
        {"id":"research","count":0},
        {"id":"boots","count":3},
        {"id":""}
    ]})", "test", grants));
    ASSERT_EQ(grants.size(), 5u);
    EXPECT_EQ(grants[0].count, 1);
    EXPECT_EQ(grants[1].id, "medkit");
    EXPECT_EQ(grants[1].count, 1);
    EXPECT_EQ(grants[2].id, "chest");
    EXPECT_EQ(grants[2].count, 1);
    EXPECT_EQ(grants[3].count, 1);
    EXPECT_EQ(grants[4].count, 3);
    EXPECT_FALSE(parseStartingLoadoutJson("not json", "test", grants));
    EXPECT_TRUE(grants.empty());
}
