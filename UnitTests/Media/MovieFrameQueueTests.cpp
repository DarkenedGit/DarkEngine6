#include <gtest/gtest.h>

#include "Media/MovieFrameQueue.h"

#include <cstdint>
#include <vector>

using namespace Dark;

namespace
{

    using Slot  = MovieFrameQueue::SlotState;
    using State = MovieFrameQueue::State;

    Slot slotState(const MovieFrameQueue& queue, uint32_t index)
    {
        return queue.with([&](const State& q) { return q.slot[index].state; });
    }

    bool fill(MovieFrameQueue& queue, uint32_t surface, uint64_t epoch, double pts)
    {
        return queue.fillVideo(surface, epoch, pts, 0, false, std::vector<uint8_t>(4, 0));
    }

} // namespace

TEST(MovieFrameQueue, FillForAnOlderEpochIsRefused)
{
    MovieFrameQueue queue;
    queue.beginEpoch(2);
    EXPECT_FALSE(fill(queue, 0, 1, 0.0));
    EXPECT_EQ(slotState(queue, 0), Slot::Free);
    EXPECT_TRUE(fill(queue, 0, 2, 0.0));
    EXPECT_EQ(slotState(queue, 0), Slot::Queued);
    EXPECT_EQ(queue.with([](const State& q) { return q.framesDecoded; }), 1u);
}

TEST(MovieFrameQueue, FillNeedsAFreeSlot)
{
    MovieFrameQueue queue;
    queue.beginEpoch(1);
    ASSERT_TRUE(fill(queue, 0, 1, 0.0));
    EXPECT_FALSE(fill(queue, 0, 1, 0.1));
    EXPECT_FALSE(fill(queue, MovieFrameQueue::kVideoSlots, 1, 0.1));
    EXPECT_DOUBLE_EQ(queue.with([](const State& q) { return q.slot[0].pts; }), 0.0);
}

TEST(MovieFrameQueue, NewEpochKeepsTheHeldSlotAndClearsTheRest)
{
    MovieFrameQueue queue;
    queue.beginEpoch(1);
    ASSERT_TRUE(fill(queue, 0, 1, 1.5));
    ASSERT_TRUE(fill(queue, 1, 1, 9.0));
    queue.with([](State& q) {
        q.videoEos      = true;
        q.audioEos      = true;
        q.eosSubmitted  = true;
        q.streamDropped = true;
        q.stream        = 7;
        MovieFrameQueue::AudioPacket packet;
        packet.epoch = 1;
        q.audio.push_back(packet);
    });
    const MovieFrameQueue::Taken taken = queue.take(2.0, 0.25, true);
    ASSERT_EQ(taken.index, 0);
    ASSERT_EQ(slotState(queue, 0), Slot::HeldByMain);

    queue.beginEpoch(2);
    EXPECT_EQ(queue.epoch(), 2u);
    EXPECT_EQ(slotState(queue, 0), Slot::HeldByMain);
    EXPECT_EQ(slotState(queue, 1), Slot::Free);
    queue.with([](const State& q) {
        EXPECT_TRUE(q.audio.empty());
        EXPECT_FALSE(q.videoEos);
        EXPECT_FALSE(q.audioEos);
        EXPECT_FALSE(q.eosSubmitted);
        EXPECT_FALSE(q.streamDropped);
        EXPECT_EQ(q.stream, 0u);
    });
    // The held slot is not free for decode until the present side lets go of it.
    EXPECT_FALSE(fill(queue, 0, 2, 0.0));
}

TEST(MovieFrameQueue, TakeHoldsThePickAndFreesTheSkippedFrames)
{
    MovieFrameQueue queue;
    queue.beginEpoch(4);
    ASSERT_TRUE(queue.fillVideo(0, 4, 1.0, 11, true, {}));
    ASSERT_TRUE(queue.fillVideo(1, 4, 1.5, 12, true, {}));
    // A stale frame the epoch check must hide from take().
    queue.with([](State& q) {
        q.slot[2].state = Slot::Queued;
        q.slot[2].epoch = 3;
        q.slot[2].pts   = 1.9;
    });

    const MovieFrameQueue::Taken taken = queue.take(2.0, 0.25, true);
    EXPECT_EQ(taken.index, 1);
    EXPECT_EQ(taken.dropped, 1u);
    EXPECT_TRUE(taken.hardware);
    EXPECT_EQ(taken.decodeFence, 12u);
    EXPECT_EQ(taken.surface, 1u);
    EXPECT_DOUBLE_EQ(taken.pts, 1.5);
    EXPECT_EQ(taken.epoch, 4u);
    EXPECT_FALSE(taken.ahead);
    EXPECT_EQ(slotState(queue, 0), Slot::Free);
    EXPECT_EQ(slotState(queue, 1), Slot::HeldByMain);
    EXPECT_EQ(slotState(queue, 2), Slot::Queued);
    EXPECT_EQ(queue.with([](const State& q) { return q.videoDepth(); }), 0u);
}

TEST(MovieFrameQueue, TakeReportsAFrameAheadWhenNothingIsDue)
{
    MovieFrameQueue queue;
    queue.beginEpoch(1);
    ASSERT_TRUE(fill(queue, 0, 1, 5.0));
    const MovieFrameQueue::Taken taken = queue.take(1.0, 0.25, true);
    EXPECT_LT(taken.index, 0);
    EXPECT_TRUE(taken.ahead);
    EXPECT_EQ(slotState(queue, 0), Slot::Queued);
}

TEST(MovieFrameQueue, RequeueAndConvertOnlyForTheHeldEpoch)
{
    MovieFrameQueue queue;
    queue.beginEpoch(1);
    ASSERT_TRUE(fill(queue, 0, 1, 1.0));
    EXPECT_FALSE(queue.requeue(0, 1)); // Queued, not held.
    const MovieFrameQueue::Taken taken = queue.take(1.0, 0.25, false);
    ASSERT_EQ(taken.index, 0);

    EXPECT_FALSE(queue.requeue(0, 2));
    EXPECT_FALSE(queue.markConverting(0, 2, 5));
    EXPECT_TRUE(queue.requeue(0, 1));
    EXPECT_EQ(slotState(queue, 0), Slot::Queued);

    const MovieFrameQueue::Taken again = queue.take(1.0, 0.25, false);
    ASSERT_EQ(again.index, 0);
    EXPECT_TRUE(queue.markConverting(0, 1, 5));
    EXPECT_FALSE(queue.reclaim(4));
    EXPECT_EQ(slotState(queue, 0), Slot::HeldByMain);
    EXPECT_TRUE(queue.reclaim(5));
    EXPECT_EQ(slotState(queue, 0), Slot::Free);
}

TEST(MovieFrameQueue, ReclaimLeavesAHeldSlotThatIsNotConverting)
{
    MovieFrameQueue queue;
    queue.beginEpoch(1);
    ASSERT_TRUE(fill(queue, 0, 1, 1.0));
    ASSERT_EQ(queue.take(1.0, 0.25, false).index, 0);
    EXPECT_FALSE(queue.reclaim(UINT64_MAX - 1));
    EXPECT_EQ(slotState(queue, 0), Slot::HeldByMain);
}

TEST(MovieFrameQueue, ReleaseIgnoresAnotherEpoch)
{
    MovieFrameQueue queue;
    queue.beginEpoch(1);
    ASSERT_TRUE(fill(queue, 0, 1, 1.0));
    ASSERT_EQ(queue.take(1.0, 0.25, false).index, 0);
    queue.release(0, 9);
    EXPECT_EQ(slotState(queue, 0), Slot::HeldByMain);
    queue.release(0, 1);
    EXPECT_EQ(slotState(queue, 0), Slot::Free);
}

TEST(MovieFrameQueue, StaleAudioIsDroppedFromTheFront)
{
    MovieFrameQueue queue;
    queue.beginEpoch(3);
    queue.with([](State& q) {
        for (uint64_t epoch : { 2u, 2u, 3u, 2u })
        {
            MovieFrameQueue::AudioPacket packet;
            packet.epoch = epoch;
            packet.pcm.assign(4, 0);
            q.audio.push_back(packet);
        }
    });
    queue.with([](State& q) {
        EXPECT_EQ(q.audioDepth(), 1u);
        EXPECT_TRUE(q.dropStaleAudio());
        EXPECT_EQ(q.audio.size(), 2u);
        EXPECT_EQ(q.audio.front().epoch, 3u);
        EXPECT_FALSE(q.dropStaleAudio());
    });
}

TEST(MovieFrameQueue, ResetKeepsTheSink)
{
    MovieFrameQueue queue;
    auto* sink = reinterpret_cast<Audio::AudioSystem*>(uintptr_t{ 0x1000 });
    queue.setSink(sink);
    queue.beginEpoch(5);
    ASSERT_TRUE(fill(queue, 0, 5, 0.0));
    queue.setStream(3, false);
    queue.reset();
    queue.with([&](const State& q) {
        EXPECT_EQ(q.sink, sink);
        EXPECT_EQ(q.epoch, 0u);
        EXPECT_EQ(q.stream, 0u);
        EXPECT_EQ(q.framesDecoded, 0u);
        EXPECT_EQ(q.slot[0].state, Slot::Free);
    });
}
