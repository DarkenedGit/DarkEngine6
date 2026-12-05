#include <gtest/gtest.h>

#include "Render/GpuRetireQueue.h"

using Dark::GpuRetireQueue;
using Dark::UploadListPool;

namespace
{
    // Counts references so a test can see when the queue lets go.
    struct CountedUnknown : IUnknown
    {
        ULONG refs = 1;
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override
        {
            if (out)
                *out = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override
        {
            return ++refs;
        }
        ULONG STDMETHODCALLTYPE Release() override
        {
            return --refs;
        }
    };
} // namespace

TEST(GpuRetireQueue, HoldsUntilTheFenceValueCompletes)
{
    CountedUnknown obj;
    GpuRetireQueue q;
    q.retire(&obj, 5);
    EXPECT_EQ(obj.refs, 2u);
    // Frames advancing without the fence passing must not release.
    q.collect(4);
    q.collect(4);
    q.collect(4);
    q.collect(4);
    EXPECT_EQ(obj.refs, 2u);
    EXPECT_EQ(q.size(), 1u);
    q.collect(5);
    EXPECT_EQ(obj.refs, 1u);
    EXPECT_EQ(q.size(), 0u);
}

TEST(GpuRetireQueue, ReleasesOnTheFirstCollectPastTheValue)
{
    // No frame count: one collect after the fence passed is enough.
    CountedUnknown obj;
    GpuRetireQueue q;
    q.retire(&obj, 3);
    q.collect(100);
    EXPECT_EQ(obj.refs, 1u);
}

TEST(GpuRetireQueue, KeepsLaterValuesWhenEarlierOnesComplete)
{
    CountedUnknown early;
    CountedUnknown late;
    GpuRetireQueue q;
    q.retire(&late, 9);
    q.retire(&early, 2);
    q.collect(2);
    EXPECT_EQ(early.refs, 1u);
    EXPECT_EQ(late.refs, 2u);
    q.clear();
    EXPECT_EQ(late.refs, 1u);
}

TEST(GpuRetireQueue, IgnoresNull)
{
    GpuRetireQueue q;
    q.retire(nullptr, 1);
    EXPECT_EQ(q.size(), 0u);
}

namespace
{
    size_t acquireReady(UploadListPool& pool, uint64_t completed)
    {
        const size_t i = pool.acquire(completed);
        if (i != UploadListPool::kNone)
            pool.slot(i).ready = true; // the caller made the pair
        return i;
    }
} // namespace

TEST(UploadListPool, ReusesASlotOnlyAfterItsFenceValue)
{
    UploadListPool pool;
    const size_t a = acquireReady(pool, 0);
    ASSERT_EQ(a, 0u);
    pool.submitted(a, 7);

    // Fence at 6: slot 0 is still in flight, so a second slot is made.
    const size_t b = pool.acquire(6);
    EXPECT_EQ(b, 1u);
    EXPECT_FALSE(pool.slot(b).ready);
    pool.slot(b).ready = true;
    pool.submitted(b, 8);

    // Fence at 7: slot 0 is free again; no new pair.
    EXPECT_EQ(pool.acquire(7), 0u);
    EXPECT_EQ(pool.size(), 2u);
}

TEST(UploadListPool, BusySlotIsNotHandedOutTwice)
{
    UploadListPool pool;
    const size_t a = acquireReady(pool, 0);
    pool.submitted(a, 1);
    const size_t again = pool.acquire(10);
    EXPECT_EQ(again, a);
    // Still recording: a second acquire must not get the same pair.
    EXPECT_NE(pool.acquire(10), a);
}

TEST(UploadListPool, FullPoolReturnsNone)
{
    UploadListPool pool;
    for (size_t i = 0; i < UploadListPool::kMaxSlots; ++i)
    {
        const size_t s = acquireReady(pool, 0);
        ASSERT_EQ(s, i);
        pool.submitted(s, 100);
    }
    EXPECT_EQ(pool.acquire(99), UploadListPool::kNone);
    EXPECT_EQ(pool.size(), UploadListPool::kMaxSlots);
    EXPECT_NE(pool.acquire(100), UploadListPool::kNone);
}

TEST(UploadListPool, LostSlotIsNeverReused)
{
    UploadListPool pool;
    const size_t a = acquireReady(pool, 0);
    pool.lost(a);
    EXPECT_NE(pool.acquire(UINT64_MAX), a);
}

TEST(UploadListPool, AbandonKeepsTheOldFenceValue)
{
    UploadListPool pool;
    const size_t a = acquireReady(pool, 0);
    pool.submitted(a, 5);
    ASSERT_EQ(pool.acquire(5), a);
    pool.abandon(a);
    EXPECT_FALSE(pool.slot(a).busy);
    EXPECT_EQ(pool.slot(a).fenceValue, 5u);
    EXPECT_EQ(pool.acquire(5), a);
}

TEST(UploadListPool, AbandonDropsASlotThatNeverGotAPair)
{
    UploadListPool pool;
    const size_t a = pool.acquire(0);
    ASSERT_NE(a, UploadListPool::kNone);
    pool.abandon(a);
    EXPECT_EQ(pool.size(), 0u);
}

TEST(UploadListPool, DiscardDropsTheSlotSoItDoesNotCountTowardTheCap)
{
    // Reset or Close failed before ExecuteCommandLists: the GPU never saw the pair.
    // lost() would pin the slot until teardown and fill the pool with eight failures.
    UploadListPool pool;
    for (size_t i = 0; i < UploadListPool::kMaxSlots; ++i)
        ASSERT_NE(acquireReady(pool, 0), UploadListPool::kNone);
    EXPECT_EQ(pool.acquire(0), UploadListPool::kNone);
    pool.discard(0);
    EXPECT_EQ(pool.size(), UploadListPool::kMaxSlots - 1);
    EXPECT_NE(pool.acquire(0), UploadListPool::kNone);
    EXPECT_EQ(pool.size(), UploadListPool::kMaxSlots);
}

TEST(UploadListPool, DiscardOfABadIndexIsANoOp)
{
    UploadListPool pool;
    pool.discard(UploadListPool::kNone);
    pool.discard(0);
    EXPECT_EQ(pool.size(), 0u);
}
