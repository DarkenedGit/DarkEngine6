#include "Gameplay/Inventory.h"

#include <gtest/gtest.h>

using namespace Dark;

TEST(Inventory, CountItemSumsBagAndEquipped)
{
    ItemDef file;
    file.id = "research_file";
    ItemDef other;
    other.id = "medkit";

    InventoryComponent inv;
    inv.bag[0]                                        = { &file, 2 };
    inv.bag[1]                                        = { &other, 4 };
    inv.equipped[static_cast<int>(EquipSlot::Chest)] = { &file, 1 };

    EXPECT_EQ(countItem(inv, "research_file"), 3);
    EXPECT_EQ(countItem(inv, "medkit"), 4);
    EXPECT_EQ(countItem(inv, "missing"), 0);
}

TEST(Inventory, UnequipIntoNearlyFullBagKeepsTheRest)
{
    ItemDef ammo;
    ammo.id       = "arrows";
    ammo.maxStack = 5;
    ItemDef filler;
    filler.id       = "rock";
    filler.maxStack = 1;

    InventoryComponent inv;
    for (int i = 0; i < InventoryComponent::kBagSize; ++i)
        inv.bag[i] = { &filler, 1 };
    inv.bag[0] = { &ammo, 3 }; // room for 2 more
    ItemStack& worn = inv.equipped[static_cast<int>(EquipSlot::Light)];
    worn            = { &ammo, 4 };

    EXPECT_TRUE(unequipItem(inv, EquipSlot::Light));
    EXPECT_EQ(inv.bag[0].count, 5);
    EXPECT_EQ(worn.def, &ammo);
    EXPECT_EQ(worn.count, 2);
    EXPECT_EQ(countItem(inv, "arrows"), 7);
}
