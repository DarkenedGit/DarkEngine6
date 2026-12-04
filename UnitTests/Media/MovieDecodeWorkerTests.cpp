#include <gtest/gtest.h>

#include "Media/MovieDecodeControl.h"
#include "Media/MovieDecodeWorker.h"
#include "Media/MovieFrameQueue.h"

#include <chrono>

using namespace Dark;

namespace
{

    struct Rig
    {
        MovieFrameQueue    queue;
        MovieDecodeControl control{ queue };
        MovieDecodeWorker  worker{ queue, control };

        ~Rig()
        {
            if (worker.running())
            {
                control.requestShutdown();
                worker.join();
            }
        }
    };

} // namespace

TEST(MovieDecodeWorker, FailedOpenIsPostedAndShutdownJoins)
{
    Rig rig;
    rig.worker.start();
    ASSERT_TRUE(rig.worker.running());
    EXPECT_TRUE(rig.worker.submitsPcm());

    MovieDecodeControl::Command open;
    open.generation = 1;
    open.epoch      = 1;
    rig.queue.beginEpoch(1);
    rig.control.startOpen(open); // Empty path: the source refuses it.
    MovieDecodeControl::OpenResult result;
    ASSERT_EQ(rig.control.waitOpen(1, std::chrono::seconds(5), result), MovieDecodeControl::OpenWait::Posted);
    EXPECT_NE(result.status, MovieStatus::Ok);
    EXPECT_EQ(result.videos, 0u);
    EXPECT_EQ(rig.queue.with([](const MovieFrameQueue::State& q) { return q.queuedVideo(); }), false);

    rig.control.requestShutdown();
    rig.worker.join();
    EXPECT_FALSE(rig.worker.running());
    EXPECT_FALSE(rig.worker.submitsPcm());
    rig.control.resetAfterJoin();

    // The player restarts the same worker for the next open.
    rig.worker.start();
    EXPECT_TRUE(rig.worker.running());
}

TEST(MovieDecodeWorker, ShutdownWithNothingQueuedJoins)
{
    Rig rig;
    rig.worker.start();
    rig.control.requestShutdown();
    const auto started = std::chrono::steady_clock::now();
    rig.worker.join();
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(5));
    EXPECT_FALSE(rig.worker.running());
}
