#include <gtest/gtest.h>

#include "Particles/FenceSlotRetire.h"

#include <algorithm>
#include <vector>

using Dark::FenceSlotRetire;

namespace
{
    std::vector<int> collectAt(FenceSlotRetire& q, uint64_t completed)
    {
        std::vector<int> freed;
        q.collect(completed, [&freed](int slot) { freed.push_back(slot); });
        return freed;
    }
} // namespace

// A slot is held until the fence reaches the value it was retired with, however many collects run first.
TEST(FenceSlotRetire, HoldsASlotUntilTheFenceReachesItsValue)
{
    FenceSlotRetire q;
    q.retire(3, 10);
    EXPECT_TRUE(collectAt(q, 0).empty());
    EXPECT_TRUE(collectAt(q, 9).empty());
    for (int i = 0; i < 100; ++i)
        EXPECT_TRUE(collectAt(q, 9).empty()); // repeated collects with no progress free nothing
    EXPECT_EQ(q.size(), 1u);
    const std::vector<int> freed = collectAt(q, 10);
    ASSERT_EQ(freed.size(), 1u);
    EXPECT_EQ(freed[0], 3);
    EXPECT_EQ(q.size(), 0u);
}

TEST(FenceSlotRetire, FreesOnlyTheSlotsThatTheFenceHasPassed)
{
    FenceSlotRetire q;
    q.retire(1, 5);
    q.retire(2, 7);
    q.retire(4, 6);
    std::vector<int> freed = collectAt(q, 6);
    std::sort(freed.begin(), freed.end());
    EXPECT_EQ(freed, (std::vector<int>{ 1, 4 }));
    EXPECT_EQ(q.size(), 1u);
    EXPECT_EQ(collectAt(q, 7), (std::vector<int>{ 2 }));
}

TEST(FenceSlotRetire, ASlotIsReleasedOnce)
{
    FenceSlotRetire q;
    q.retire(8, 1);
    EXPECT_EQ(collectAt(q, UINT64_MAX).size(), 1u);
    EXPECT_TRUE(collectAt(q, UINT64_MAX).empty());
}

TEST(FenceSlotRetire, NoDeviceFenceFreesEverything)
{
    FenceSlotRetire q;
    q.retire(0, 0);
    q.retire(1, 12345);
    EXPECT_EQ(collectAt(q, UINT64_MAX).size(), 2u);
}

TEST(FenceSlotRetire, ClearForgetsSlotsWithoutReleasingThem)
{
    FenceSlotRetire q;
    q.retire(5, 1);
    q.retire(6, 2);
    q.clear();
    EXPECT_EQ(q.size(), 0u);
    EXPECT_TRUE(collectAt(q, UINT64_MAX).empty());
}

TEST(FenceSlotRetire, ReleaseMayRetireAgainWhileCollecting)
{
    FenceSlotRetire q;
    q.retire(1, 1);
    std::vector<int> freed;
    q.collect(1, [&](int slot) {
        freed.push_back(slot);
        q.retire(slot + 10, 5);
    });
    EXPECT_EQ(freed, (std::vector<int>{ 1 }));
    EXPECT_EQ(q.size(), 1u);
    EXPECT_EQ(collectAt(q, 5), (std::vector<int>{ 11 }));
}
