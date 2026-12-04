#include <gtest/gtest.h>

#include "Media/MovieDecodeControl.h"
#include "Media/MovieFrameQueue.h"

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using namespace Dark;

struct Dark::MovieDecodeControlTestAccess
{
    static bool dropReaderFlag(const MovieDecodeControl& control)
    {
        return control.m_dropReader.load(std::memory_order_acquire);
    }
};

namespace
{

    using Command = MovieDecodeControl::Command;
    using Kind    = MovieDecodeControl::CommandKind;
    using Event   = MovieDecodeControl::EventKind;

    struct Rig
    {
        MovieFrameQueue    queue;
        MovieDecodeControl control{ queue };
    };

    Command openCmd(uint64_t generation)
    {
        Command cmd;
        cmd.kind       = Kind::Open;
        cmd.generation = generation;
        cmd.epoch      = generation;
        return cmd;
    }

    Command seekCmd(uint64_t generation, uint64_t serial, double seconds)
    {
        Command cmd;
        cmd.kind       = Kind::Seek;
        cmd.generation = generation;
        cmd.seekSerial = serial;
        cmd.seconds    = seconds;
        return cmd;
    }

    std::vector<Command> drain(MovieDecodeControl& control)
    {
        std::vector<Command> out;
        while (control.commandsPending())
        {
            Command cmd;
            if (!control.next(cmd))
                break;
            out.push_back(cmd);
        }
        return out;
    }

    constexpr auto kShort = std::chrono::milliseconds(20);
    constexpr auto kLong  = std::chrono::seconds(5);

} // namespace

TEST(MovieDecodeControl, OpenDropsQueuedSeeks)
{
    Rig rig;
    rig.control.startOpen(openCmd(1));
    rig.control.startSeek(seekCmd(1, 1, 2.0));
    rig.control.startOpen(openCmd(2));
    const std::vector<Command> cmds = drain(rig.control);
    ASSERT_EQ(cmds.size(), 2u);
    EXPECT_EQ(cmds[0].kind, Kind::Open);
    EXPECT_EQ(cmds[0].generation, 1u);
    EXPECT_EQ(cmds[1].kind, Kind::Open);
    EXPECT_EQ(cmds[1].generation, 2u);
    EXPECT_TRUE(rig.control.live(2));
    EXPECT_FALSE(rig.control.live(1));
}

TEST(MovieDecodeControl, ASeekReplacesTheQueuedSeek)
{
    Rig rig;
    rig.control.startOpen(openCmd(1));
    rig.control.startSeek(seekCmd(1, 1, 2.0));
    rig.control.startSeek(seekCmd(1, 2, 4.0));
    const std::vector<Command> cmds = drain(rig.control);
    ASSERT_EQ(cmds.size(), 2u);
    EXPECT_EQ(cmds[1].kind, Kind::Seek);
    EXPECT_EQ(cmds[1].seekSerial, 2u);
    EXPECT_DOUBLE_EQ(cmds[1].seconds, 4.0);
    EXPECT_EQ(rig.control.seekSerial(), 2u);
}

TEST(MovieDecodeControl, AFullQueueRefusesASeekButNotShutdown)
{
    Rig rig;
    for (uint64_t g = 1; g <= MovieDecodeControl::kCommandCap; ++g)
        rig.control.startOpen(openCmd(g));
    rig.control.startSeek(seekCmd(8, 1, 1.0));
    rig.control.requestShutdown();
    std::vector<Command> cmds;
    for (;;)
    {
        Command cmd;
        const bool more = rig.control.next(cmd);
        cmds.push_back(cmd);
        if (!more)
            break;
    }
    ASSERT_EQ(cmds.size(), MovieDecodeControl::kCommandCap + 1);
    for (size_t i = 0; i < MovieDecodeControl::kCommandCap; ++i)
        EXPECT_EQ(cmds[i].kind, Kind::Open) << i;
    EXPECT_EQ(cmds.back().kind, Kind::Shutdown);
}

TEST(MovieDecodeControl, SeekResultsForAnOlderSerialOrGenerationAreDropped)
{
    Rig rig;
    rig.control.startOpen(openCmd(1));
    rig.control.startSeek(seekCmd(1, 1, 1.0));
    rig.control.startSeek(seekCmd(1, 2, 2.0));
    rig.control.postSeekResult(1, 1, 1.0, false);
    rig.control.postSeekResult(0, 2, 2.0, false);
    EXPECT_TRUE(rig.control.takeEvents().empty());

    rig.control.postSeekResult(1, 2, 2.5, true);
    const auto events = rig.control.takeEvents();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].kind, Event::SeekFailed);
    EXPECT_EQ(events[0].serial, 2u);
    EXPECT_DOUBLE_EQ(events[0].pts, 2.5);

    rig.control.startOpen(openCmd(2));
    rig.control.postSeekResult(1, 2, 2.5, false);
    EXPECT_TRUE(rig.control.takeEvents().empty());
}

TEST(MovieDecodeControl, PlayFailedIsNotFiltered)
{
    Rig rig;
    rig.control.postPlayFailed();
    const auto events = rig.control.takeEvents();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].kind, Event::PlayFailed);
}

TEST(MovieDecodeControl, OpenTimeoutRetiresTheGeneration)
{
    Rig rig;
    rig.control.startOpen(openCmd(1));
    MovieDecodeControl::OpenResult result;
    EXPECT_EQ(rig.control.waitOpen(1, kShort, result), MovieDecodeControl::OpenWait::TimedOut);
    EXPECT_FALSE(rig.control.live(1));
    EXPECT_TRUE(rig.control.stopped(1));
    // A late result for the retired open is refused, so the worker closes its reader.
    EXPECT_FALSE(rig.control.publishOpen(1, MovieDecodeControl::OpenResult{}));
}

TEST(MovieDecodeControl, OpenResultForAnOlderGenerationIsRefused)
{
    Rig rig;
    rig.control.startOpen(openCmd(1));
    rig.control.startOpen(openCmd(2));
    EXPECT_FALSE(rig.control.publishOpen(1, MovieDecodeControl::OpenResult{}));
    MovieDecodeControl::OpenResult result;
    EXPECT_EQ(rig.control.waitOpen(2, kShort, result), MovieDecodeControl::OpenWait::TimedOut);
}

TEST(MovieDecodeControl, OpenHandshakeReleasesTheWorker)
{
    Rig rig;
    rig.control.startOpen(openCmd(3));
    std::atomic<bool> entered{ false };
    std::atomic<bool> acked{ false };
    std::thread       worker([&] {
        MovieDecodeControl::OpenResult posted;
        posted.status     = MovieStatus::Ok;
        posted.videos     = 3;
        posted.audioSec   = 0.08;
        posted.info.width = 64;
        ASSERT_TRUE(rig.control.publishOpen(3, posted));
        entered = true;
        rig.control.waitOpenAck(3);
        acked = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + kLong;
    while (!entered && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_TRUE(entered);
    // Still inside waitOpenAck until this thread takes the result.
    EXPECT_FALSE(acked);
    MovieDecodeControl::OpenResult result;
    EXPECT_EQ(rig.control.waitOpen(3, kLong, result), MovieDecodeControl::OpenWait::Posted);
    worker.join();
    EXPECT_TRUE(acked);
    EXPECT_EQ(result.status, MovieStatus::Ok);
    EXPECT_EQ(result.videos, 3u);
    EXPECT_EQ(result.info.width, 64u);
    EXPECT_TRUE(rig.control.live(3));
    EXPECT_FALSE(rig.control.takeAbandon(3));
}

TEST(MovieDecodeControl, DropReaderStopsTheGenerationOnce)
{
    Rig rig;
    rig.control.startOpen(openCmd(1));
    rig.control.dropReader();
    EXPECT_TRUE(rig.control.stopped(1));
    EXPECT_FALSE(rig.control.live(1));
    EXPECT_TRUE(MovieDecodeControlTestAccess::dropReaderFlag(rig.control));
    EXPECT_TRUE(rig.control.takeAbandon(1));
    // Cleared by takeAbandon, before the next open.
    EXPECT_FALSE(MovieDecodeControlTestAccess::dropReaderFlag(rig.control));
    rig.control.startOpen(openCmd(2));
    EXPECT_FALSE(rig.control.stopped(2));
    EXPECT_FALSE(rig.control.takeAbandon(2));
}

TEST(MovieDecodeControl, ShutdownWakesAWorkerWaitingForACommand)
{
    Rig               rig;
    std::atomic<int>  result{ -1 };
    std::thread       worker([&] {
        Command cmd;
        result = rig.control.next(cmd) ? 1 : 0;
    });
    std::this_thread::sleep_for(kShort);
    rig.control.requestShutdown();
    worker.join();
    EXPECT_EQ(result, 0);
    EXPECT_TRUE(rig.control.shuttingDown());
    rig.control.resetAfterJoin();
    EXPECT_FALSE(rig.control.shuttingDown());
    EXPECT_FALSE(rig.control.commandsPending());
}

TEST(MovieDecodeControl, ControlChangesWakeAWorkerWaitingOnTheQueue)
{
    Rig rig;
    rig.control.startOpen(openCmd(1));
    drain(rig.control);

    // Same predicate shape as the decode pump: queue state plus control flags read without its lock.
    std::atomic<bool> woke{ false };
    std::thread       pump([&] {
        rig.queue.wait([&](const MovieFrameQueue::State&) { return rig.control.stopped(1) || rig.control.commandsPending(); });
        woke = true;
    });
    std::this_thread::sleep_for(kShort);
    EXPECT_FALSE(woke);
    rig.control.startSeek(seekCmd(1, 1, 0.0));
    pump.join();
    EXPECT_TRUE(woke);
    drain(rig.control);

    woke = false;
    std::thread stop([&] {
        rig.queue.wait([&](const MovieFrameQueue::State&) { return rig.control.stopped(1); });
        woke = true;
    });
    std::this_thread::sleep_for(kShort);
    EXPECT_FALSE(woke);
    rig.control.dropReader();
    stop.join();
    EXPECT_TRUE(woke);
}
