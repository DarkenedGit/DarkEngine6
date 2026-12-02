#include <gtest/gtest.h>

#include "Core/AssetPinTable.h"

using Dark::AssetPinTable;
using Dark::NULL_ASSET;

TEST(AssetPinTable, UnpinUnknownDoesNotAssert)
{
    AssetPinTable table;
    table.unpin(42);
    table.unpin(NULL_ASSET);
    EXPECT_FALSE(static_cast<bool>(table.get(42)));
}
