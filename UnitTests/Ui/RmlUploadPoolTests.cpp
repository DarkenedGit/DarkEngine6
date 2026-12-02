#include <gtest/gtest.h>

#include "Ui/RmlUploadPool.h"

#include <cstdint>
#include <random>
#include <vector>

using namespace Dark::Ui;

namespace
{
    UploadSpan take(UploadPool& pool, uint64_t size, uint64_t align, bool* fresh = nullptr)
    {
        UploadSpan span;
        bool       isNew = false;
        EXPECT_TRUE(pool.allocate(size, align, span, isNew));
        if (fresh)
            *fresh = isNew;
        return span;
    }

    void frames(UploadPool& pool, int count, std::vector<uint32_t>* freed = nullptr)
    {
        std::vector<uint32_t> scratch;
        for (int i = 0; i < count; ++i)
        {
            pool.beginFrame(scratch);
            if (freed)
                freed->insert(freed->end(), scratch.begin(), scratch.end());
        }
    }
} // namespace

TEST(RmlUploadPool, ManySmallUploadsShareOnePage)
{
    UploadPool pool(4096);
    bool       fresh = false;
    const UploadSpan first = take(pool, 100, 16, &fresh);
    EXPECT_TRUE(fresh);
    for (int i = 0; i < 30; ++i)
    {
        const UploadSpan next = take(pool, 100, 16, &fresh);
        EXPECT_FALSE(fresh);
        EXPECT_EQ(next.page, first.page);
        EXPECT_EQ(next.offset % 16, 0u);
    }
    EXPECT_EQ(pool.livePages(), 1u);
    EXPECT_EQ(pool.bytesInUse(), 31u * 100u);
}

TEST(RmlUploadPool, SpansNeverOverlapAndHonorAlignment)
{
    UploadPool              pool(4096);
    std::vector<UploadSpan> spans;
    const uint64_t          sizes[]  = { 1, 255, 256, 17, 192, 1000, 3 };
    const uint64_t          aligns[] = { 4, 16, 256, 16, 256, 4, 256 };
    for (int i = 0; i < 7; ++i)
        spans.push_back(take(pool, sizes[i], aligns[i]));
    for (size_t i = 0; i < spans.size(); ++i)
    {
        EXPECT_EQ(spans[i].offset % aligns[i], 0u);
        EXPECT_LE(spans[i].offset + spans[i].size, pool.pageBytes(spans[i].page));
        for (size_t j = 0; j < i; ++j)
        {
            if (spans[i].page != spans[j].page)
                continue;
            const bool apart = spans[i].offset + spans[i].size <= spans[j].offset || spans[j].offset + spans[j].size <= spans[i].offset;
            EXPECT_TRUE(apart) << i << " overlaps " << j;
        }
    }
}

TEST(RmlUploadPool, RetiredSpanIsReusedOnlyAfterTheRetireFrames)
{
    UploadPool       pool(512, 3, 2);
    const UploadSpan a = take(pool, 512, 16);
    pool.retire(a);
    frames(pool, 2);
    bool             fresh = false;
    const UploadSpan b     = take(pool, 512, 16, &fresh);
    EXPECT_TRUE(fresh) << "two frames later the GPU may still read the old span";
    EXPECT_NE(b.page, a.page);
    frames(pool, 1);
    const UploadSpan c = take(pool, 512, 16, &fresh);
    EXPECT_FALSE(fresh);
    EXPECT_EQ(c.page, a.page);
    EXPECT_EQ(c.offset, a.offset);
}

TEST(RmlUploadPool, FreedNeighboursCoalesce)
{
    UploadPool       pool(1024);
    const UploadSpan a = take(pool, 256, 16);
    const UploadSpan b = take(pool, 256, 16);
    const UploadSpan c = take(pool, 256, 16);
    pool.retire(a);
    pool.retire(c);
    pool.retire(b);
    frames(pool, 3);
    bool             fresh = false;
    const UploadSpan whole = take(pool, 1024, 16, &fresh);
    EXPECT_FALSE(fresh) << "three freed neighbours and the tail make one 1024-byte range";
    EXPECT_EQ(whole.page, a.page);
    EXPECT_EQ(whole.offset, 0u);
}

TEST(RmlUploadPool, OversizedRequestGetsADedicatedPageFreedWhenRetired)
{
    UploadPool       pool(1024);
    bool             fresh = false;
    const UploadSpan big   = take(pool, 5000, 16, &fresh);
    EXPECT_TRUE(fresh);
    EXPECT_EQ(pool.pageBytes(big.page), 5000u);
    const UploadSpan small = take(pool, 64, 16, &fresh);
    EXPECT_TRUE(fresh) << "a dedicated page is not shared";
    EXPECT_NE(small.page, big.page);

    pool.retire(big);
    std::vector<uint32_t> freed;
    frames(pool, 3, &freed);
    ASSERT_EQ(freed.size(), 1u);
    EXPECT_EQ(freed[0], big.page);
    EXPECT_EQ(pool.pageBytes(big.page), 0u);
}

TEST(RmlUploadPool, EmptySharedPagesBeyondTheIdleCapAreFreed)
{
    UploadPool              pool(256, 3, 1);
    std::vector<UploadSpan> spans;
    for (int i = 0; i < 3; ++i)
        spans.push_back(take(pool, 256, 16));
    EXPECT_EQ(pool.livePages(), 3u);
    for (const UploadSpan& span : spans)
        pool.retire(span);
    std::vector<uint32_t> freed;
    frames(pool, 3, &freed);
    EXPECT_EQ(freed.size(), 2u);
    EXPECT_EQ(pool.livePages(), 1u);
    EXPECT_EQ(pool.bytesInUse(), 0u);
}

TEST(RmlUploadPool, RejectsBadRequestsAndDroppedPages)
{
    UploadPool pool(1024);
    UploadSpan span;
    bool       fresh = false;
    EXPECT_FALSE(pool.allocate(0, 16, span, fresh));
    EXPECT_FALSE(pool.allocate(64, 0, span, fresh));
    EXPECT_FALSE(pool.allocate(64, 24, span, fresh));
    EXPECT_FALSE(pool.allocate(64, 512, span, fresh));
    EXPECT_FALSE(pool.allocate(UINT64_MAX, 16, span, fresh)) << "no page can hold it";
    EXPECT_FALSE(span.valid());

    const UploadSpan a = take(pool, 64, 16, &fresh);
    ASSERT_TRUE(fresh);
    pool.dropPage(a.page);
    EXPECT_EQ(pool.livePages(), 0u);
    EXPECT_EQ(pool.bytesInUse(), 0u);
    pool.retire(a);
    frames(pool, 3);
    EXPECT_EQ(pool.bytesInUse(), 0u);
}

TEST(RmlUploadPool, RandomChurnNeverHandsOutBytesTheGpuMayStillRead)
{
    UploadPool pool(2048, 3, 1);
    struct Held
    {
        UploadSpan span;
        int64_t    retiredAt = -1; // frame the span was retired, or -1 while live
    };
    std::vector<Held> held;
    std::mt19937      rng(1234);
    int64_t           frame = 0;
    for (int step = 0; step < 4000; ++step)
    {
        const unsigned roll = rng() % 10;
        if (roll < 5)
        {
            const uint64_t size  = 1 + rng() % 900 + (rng() % 50 == 0 ? 3000 : 0);
            const uint64_t align = uint64_t(1) << (rng() % 9);
            UploadSpan     span;
            bool           fresh = false;
            ASSERT_TRUE(pool.allocate(size, align, span, fresh));
            ASSERT_EQ(span.offset % align, 0u);
            ASSERT_LE(span.offset + span.size, pool.pageBytes(span.page));
            for (const Held& other : held)
            {
                // Bytes stay reserved while live and for the retire window after.
                if (other.retiredAt >= 0 && frame - other.retiredAt >= 3)
                    continue;
                if (other.span.page != span.page)
                    continue;
                const bool apart = span.offset + span.size <= other.span.offset || other.span.offset + other.span.size <= span.offset;
                ASSERT_TRUE(apart) << "step " << step;
            }
            held.push_back(Held{ span, -1 });
        }
        else if (roll < 8)
        {
            std::vector<size_t> live;
            for (size_t i = 0; i < held.size(); ++i)
                if (held[i].retiredAt < 0)
                    live.push_back(i);
            if (!live.empty())
            {
                Held& h     = held[live[rng() % live.size()]];
                h.retiredAt = frame;
                pool.retire(h.span);
            }
        }
        else
        {
            std::vector<uint32_t> freed;
            pool.beginFrame(freed);
            ++frame;
            for (uint32_t page : freed)
            {
                for (const Held& h : held)
                {
                    if (h.span.page == page)
                    {
                        ASSERT_TRUE(h.retiredAt >= 0 && frame - h.retiredAt >= 3) << "freed a page that still holds a reserved span";
                    }
                }
            }
            std::vector<Held> keep;
            for (const Held& h : held)
                if (h.retiredAt < 0 || frame - h.retiredAt < 3)
                    keep.push_back(h);
            held.swap(keep);
        }
    }
    uint64_t live = 0;
    for (const Held& h : held)
        if (h.retiredAt < 0)
            live += h.span.size;
    std::vector<uint32_t> freed;
    for (int i = 0; i < 3; ++i)
        pool.beginFrame(freed);
    EXPECT_EQ(pool.bytesInUse(), live);
}
