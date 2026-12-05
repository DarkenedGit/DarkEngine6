#include <gtest/gtest.h>

#include "Physics/FoliageCollision.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

using namespace Dark::Physics;
using namespace Dark::Terrain;

namespace
{
    FoliageRecord makeRec(FoliageKind kind, float x, float z)
    {
        FoliageRecord rec{};
        rec.kind = static_cast<uint8_t>(kind);
        rec.x    = x;
        rec.z    = z;
        rec.scale = 1.0f;
        return rec;
    }
}

TEST(FoliageCollision, SelectsTreesAndRocksInsideRadius)
{
    const FoliageRecord recs[] = {
        makeRec(FoliageKind::Flower, 1.0f, 0.0f),
        makeRec(FoliageKind::Tree, 4.0f, 0.0f),
        makeRec(FoliageKind::Rock, 0.0f, 10.0f),
        makeRec(FoliageKind::Tree, 70.0f, 0.0f),
    };

    uint32_t indices[4]{};
    uint32_t qualified = 0;
    const uint32_t kept = selectFoliageBodies(recs, 4, 0.0f, 0.0f, indices, 4, &qualified);

    EXPECT_EQ(qualified, 2u);
    ASSERT_EQ(kept, 2u);
    EXPECT_EQ(indices[0], 1u);
    EXPECT_EQ(indices[1], 2u);
}

TEST(FoliageCollision, KeepsNearestWhenOverCap)
{
    constexpr uint32_t kExtra = 16u;
    constexpr uint32_t kCandidates = 2048u + kExtra;
    std::vector<FoliageRecord> recs(kCandidates);
    for (uint32_t i = 0; i < kCandidates; ++i)
    {
        recs[i] = makeRec(FoliageKind::Tree, 0.01f * static_cast<float>(kCandidates - i), 0.0f);
    }
    recs[kCandidates - 1].kind = static_cast<uint8_t>(FoliageKind::Rock);
    recs.push_back(makeRec(FoliageKind::Flower, 0.0f, 0.0f));
    recs.push_back(makeRec(FoliageKind::Tree, 80.0f, 0.0f));

    std::vector<uint32_t> indices(3000u);
    uint32_t qualified = 99u;
    const uint32_t kept = selectFoliageBodies(
        recs.data(),
        static_cast<uint32_t>(recs.size()),
        0.0f,
        0.0f,
        indices.data(),
        static_cast<uint32_t>(indices.size()),
        &qualified);

    EXPECT_EQ(qualified, kCandidates);
    ASSERT_EQ(kept, 2048u);

    uint32_t mismatch = kept;
    for (uint32_t i = 0; i < kept; ++i)
    {
        if (indices[i] != (kCandidates - 1u - i))
        {
            mismatch = i;
            break;
        }
    }
    EXPECT_EQ(mismatch, kept);
}

TEST(FoliageCollision, RecordKeyIsStableAndDiffers)
{
    FoliageRecord a = makeRec(FoliageKind::Tree, 4.0f, 1.0f);
    FoliageRecord b = a;
    EXPECT_EQ(foliageRecordKey(a), foliageRecordKey(b));
    b.x = 5.0f;
    EXPECT_NE(foliageRecordKey(a), foliageRecordKey(b));
    b = a;
    b.kind = static_cast<uint8_t>(FoliageKind::Rock);
    EXPECT_NE(foliageRecordKey(a), foliageRecordKey(b));
}

TEST(FoliageCollision, DiffAddsAndRemovesOnlyTheDifference)
{
    const uint64_t live[]    = { 1, 2, 3, 4 };
    const uint64_t desired[] = { 3, 4, 5, 6 };
    std::vector<uint64_t> remove;
    std::vector<uint64_t> add;
    diffFoliageBodyKeys(live, 4, desired, 4, remove, add);
    ASSERT_EQ(remove.size(), 2u);
    EXPECT_TRUE((remove[0] == 1 && remove[1] == 2) || (remove[0] == 2 && remove[1] == 1));
    ASSERT_EQ(add.size(), 2u);
    EXPECT_EQ(add[0], 5u);
    EXPECT_EQ(add[1], 6u);
}

TEST(FoliageCollision, DiffOfEqualSetsIsEmpty)
{
    const uint64_t keys[] = { 10, 20, 30 };
    std::vector<uint64_t> remove;
    std::vector<uint64_t> add;
    diffFoliageBodyKeys(keys, 3, keys, 3, remove, add);
    EXPECT_TRUE(remove.empty());
    EXPECT_TRUE(add.empty());
}

TEST(FoliageCollision, DiffDedupsDesiredAddKeys)
{
    const uint64_t live[]    = { 1 };
    const uint64_t desired[] = { 2, 2, 3, 2, 3 };
    std::vector<uint64_t> remove;
    std::vector<uint64_t> add;
    diffFoliageBodyKeys(live, 1, desired, 5, remove, add);
    ASSERT_EQ(remove.size(), 1u);
    EXPECT_EQ(remove[0], 1u);
    ASSERT_EQ(add.size(), 2u);
    EXPECT_EQ(add[0], 2u);
    EXPECT_EQ(add[1], 3u);
}

TEST(FoliageCollision, AddDecisionDoesNotPinFailedKeys)
{
    EXPECT_EQ(foliageAddDecision(false, false, false), FoliageAddDecision::FillFailed);
    EXPECT_FALSE(foliageAddConsumesOp(FoliageAddDecision::FillFailed));

    EXPECT_EQ(foliageAddDecision(true, false, false), FoliageAddDecision::CreateFailed);
    EXPECT_TRUE(foliageAddConsumesOp(FoliageAddDecision::CreateFailed));

    EXPECT_EQ(foliageAddDecision(true, true, true), FoliageAddDecision::Stored);
    EXPECT_TRUE(foliageAddConsumesOp(FoliageAddDecision::Stored));

    EXPECT_EQ(foliageAddDecision(true, true, false), FoliageAddDecision::Duplicate);
    EXPECT_TRUE(foliageAddConsumesOp(FoliageAddDecision::Duplicate));
}

TEST(FoliageCollision, RebuildPendingOnlyWhenBudgetStopsWork)
{
    EXPECT_FALSE(foliageBudgetPending(false, false));
    EXPECT_TRUE(foliageBudgetPending(true, false));
    EXPECT_TRUE(foliageBudgetPending(false, true));
    EXPECT_TRUE(foliageBudgetPending(true, true));
}

// A failed fill or a null create leaves the key untracked, but that must not keep
// rebuildPending set the way "key still absent from live" used to.
TEST(FoliageCollision, FailedAddsDoNotLeaveOutstandingWork)
{
    const uint32_t budget = 8;
    uint32_t ops = 0;
    bool addBudgetHit = false;
    struct Attempt { bool fillOk; bool createdOk; bool alreadyLive; };
    const Attempt attempts[] = {
        { false, false, false }, // scale/fill reject: finished, no op
        { true, false, false },  // null create: finished, consumes a budget slot
    };
    for (const Attempt& a : attempts)
    {
        if (ops >= budget)
        {
            addBudgetHit = true;
            break;
        }
        const bool emplaced = a.createdOk && a.fillOk && !a.alreadyLive;
        const FoliageAddDecision d = foliageAddDecision(a.fillOk, a.createdOk, emplaced);
        if (foliageAddConsumesOp(d))
            ++ops;
    }
    EXPECT_EQ(ops, 1u);
    EXPECT_FALSE(addBudgetHit);
    EXPECT_FALSE(foliageBudgetPending(false, addBudgetHit));
}

TEST(FoliageCollision, NullCreateConsumesBudgetForLaterKeys)
{
    const uint32_t budget = 1;
    uint32_t ops = 0;
    bool addBudgetHit = false;
    struct Attempt { bool fillOk; bool createdOk; };
    const Attempt attempts[] = {
        { true, false }, // null create consumes the only slot
        { true, true },  // not attempted this frame
    };
    for (const Attempt& a : attempts)
    {
        if (ops >= budget)
        {
            addBudgetHit = true;
            break;
        }
        const FoliageAddDecision d = foliageAddDecision(a.fillOk, a.createdOk, a.createdOk);
        if (foliageAddConsumesOp(d))
            ++ops;
    }
    EXPECT_EQ(ops, 1u);
    EXPECT_TRUE(addBudgetHit);
    EXPECT_TRUE(foliageBudgetPending(false, addBudgetHit));
}

TEST(FoliageCollision, DuplicateCreateIsDestroyedNotStored)
{
    std::unordered_map<uint64_t, uint64_t> live;
    std::vector<uint64_t> destroyed;
    live.emplace(7, 100);

    uint64_t createdId = 200;
    bool emplaced = live.emplace(7, createdId).second;
    const FoliageAddDecision d = foliageAddDecision(true, createdId != 0, emplaced);
    ASSERT_EQ(d, FoliageAddDecision::Duplicate);
    if (d == FoliageAddDecision::Duplicate)
        destroyed.push_back(createdId);

    ASSERT_EQ(live.size(), 1u);
    EXPECT_EQ(live[7], 100u);
    ASSERT_EQ(destroyed.size(), 1u);
    EXPECT_EQ(destroyed[0], 200u);
    EXPECT_TRUE(foliageAddConsumesOp(d));
}
