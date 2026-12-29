#include <gtest/gtest.h>

#include "Assets/GltfLoadBudget.h"

#include <cstdint>
#include <limits>

TEST(GltfLoadBudget, AllowsExactLimitAndRejectsExcess)
{
    Dark::GltfLoadBudget budget;
    EXPECT_TRUE(budget.charge(4, 8, Dark::GltfBudgetKind::Animation, 32));
    EXPECT_EQ(budget.animBytes, 32u);
    EXPECT_FALSE(budget.failed);
    EXPECT_FALSE(budget.charge(1, 1, Dark::GltfBudgetKind::Animation, 32));
    EXPECT_TRUE(budget.failed);
    EXPECT_EQ(budget.animBytes, 32u);
}

TEST(GltfLoadBudget, RejectsMultiplicationOverflow)
{
    Dark::GltfLoadBudget budget;
    EXPECT_FALSE(budget.charge(std::numeric_limits<uint64_t>::max(), 2, Dark::GltfBudgetKind::MeshData, std::numeric_limits<uint64_t>::max()));
    EXPECT_TRUE(budget.failed);
    EXPECT_EQ(budget.meshBytes, 0u);
    EXPECT_EQ(budget.morphBytes, 0u);
    EXPECT_EQ(budget.animBytes, 0u);
}

TEST(GltfLoadBudget, CategoriesAreIndependent)
{
    Dark::GltfLoadBudget budget;
    EXPECT_TRUE(budget.charge(100, 1, Dark::GltfBudgetKind::MorphDelta, 100));
    EXPECT_TRUE(budget.charge(50, 2, Dark::GltfBudgetKind::MeshData, 100));
    EXPECT_TRUE(budget.charge(7, 1, Dark::GltfBudgetKind::Animation, 128));
    EXPECT_EQ(budget.morphBytes, 100u);
    EXPECT_EQ(budget.meshBytes, 100u);
    EXPECT_EQ(budget.animBytes, 7u);

    EXPECT_FALSE(budget.charge(1, 1, Dark::GltfBudgetKind::MorphDelta, 100));
    EXPECT_TRUE(budget.failed);
    EXPECT_EQ(budget.morphBytes, 100u);
    EXPECT_EQ(budget.meshBytes, 100u);
    EXPECT_EQ(budget.animBytes, 7u);
}
