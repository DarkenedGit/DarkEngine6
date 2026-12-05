#include <gtest/gtest.h>

#include "Render/Renderer.h"

using namespace Dark;

TEST(RendererFence, ResizeMustNotLeaveAStaleSlot)
{
    // After waitForGpu on slot 0 the next signal is 4, but slot 1 still holds 2
    // (last signaled on the fence was 3). GetCurrentBackBufferIndex() may land
    // on slot 1; signaling 2 is illegal and can hang the INFINITE fence wait.
    uint64_t values[2] = { 4, 2 };
    Renderer::broadcastFenceValueAfterWait(values, 2, 0);
    EXPECT_EQ(values[0], 4u);
    EXPECT_EQ(values[1], 4u);
}

TEST(RendererFence, BroadcastIgnoresOutOfRangeIndex)
{
    uint64_t values[2] = { 4, 2 };
    Renderer::broadcastFenceValueAfterWait(values, 2, 9);
    EXPECT_EQ(values[0], 4u);
    EXPECT_EQ(values[1], 2u);
}

TEST(RendererFence, DepthClearValueIsZero)
{
    EXPECT_FLOAT_EQ(kDepthClear, 0.0f);
}

TEST(RendererFence, AllocatorResetUsesTheWaitedValue)
{
    // completed=3, waited=3, stored=4: the wait has happened and this frame's signal is waited+1.
    EXPECT_TRUE(allocatorResetAllowed(3, 3, 4));
    // completed >= stored is false here, so that comparison would reject a legal reset.
    EXPECT_FALSE(3ull >= 4ull);
    EXPECT_FALSE(allocatorResetAllowed(2, 3, 4));
}

TEST(RendererFence, FenceWakeIsNotSuccessUntilTheValueCompletes)
{
    // WAIT_OBJECT_0 (wake 0) on the shared auto-reset event is not enough.
    EXPECT_EQ(fenceWaitStep(4, 5, 0, true), FenceWaitStatus::KeepWaiting);
    EXPECT_EQ(fenceWaitStep(5, 5, 0, true), FenceWaitStatus::Complete);
    EXPECT_EQ(fenceWaitStep(6, 5, 0, true), FenceWaitStatus::Complete);
    EXPECT_EQ(fenceWaitStep(4, 5, 0, false), FenceWaitStatus::TimedOut);
    EXPECT_EQ(fenceWaitStep(4, 5, 1, true), FenceWaitStatus::TimedOut);
    EXPECT_EQ(fenceWaitStep(5, 5, 1, false), FenceWaitStatus::Complete);
    EXPECT_EQ(fenceWaitStep(4, 5, 2, true), FenceWaitStatus::Failed);
}

TEST(RendererFence, FenceEventIsNotArmedAgainUntilThePriorValueCompletes)
{
    const void* fenceA = reinterpret_cast<const void*>(0x100);
    EXPECT_TRUE(fenceEventMayArm(nullptr, 0, 0));
    EXPECT_FALSE(fenceEventMayArm(fenceA, 7, 6));
    EXPECT_TRUE(fenceEventMayArm(fenceA, 7, 7));
    EXPECT_TRUE(fenceEventMayArm(fenceA, 7, 8));
}

TEST(RendererFence, DrainSignalsOnePastTheLastSubmittedValue)
{
    // moveToNextFrame has signaled 5 and advanced the index onto a slot still holding 2.
    EXPECT_EQ(graphicsDrainSignalValue(5), 6u);
    EXPECT_EQ(graphicsDrainSignalValue(0), 1u);
    EXPECT_NE(graphicsDrainSignalValue(5), 2u);
}

TEST(RendererFence, FenceAtUint64MaxIsDeviceRemoval)
{
    // ID3D12Fence::GetCompletedValue is UINT64_MAX after device removal, for every fence.
    EXPECT_TRUE(fenceIndicatesDeviceRemoved(UINT64_MAX));
    EXPECT_TRUE(fenceIndicatesDeviceRemoved(0, true));
    EXPECT_TRUE(fenceIndicatesDeviceRemoved(5, true));
    EXPECT_FALSE(fenceIndicatesDeviceRemoved(0));
    EXPECT_FALSE(fenceIndicatesDeviceRemoved(5));
}

TEST(RendererFence, ARemovedFenceDoesNotCountAsReached)
{
    // completed >= wanted is true for UINT64_MAX, but that must not look like a finished drain.
    EXPECT_FALSE(fenceValueReached(UINT64_MAX, 0));
    EXPECT_FALSE(fenceValueReached(UINT64_MAX, 1));
    EXPECT_FALSE(fenceValueReached(UINT64_MAX, UINT64_MAX));
    EXPECT_TRUE(fenceValueReached(5, 5));
    EXPECT_TRUE(fenceValueReached(6, 5));
    EXPECT_FALSE(fenceValueReached(4, 5));
}

TEST(RendererFence, FenceWaitStepFailsWhenTheFenceIsUint64Max)
{
    EXPECT_EQ(fenceWaitStep(UINT64_MAX, 5, 0, true), FenceWaitStatus::Failed);
    EXPECT_EQ(fenceWaitStep(UINT64_MAX, UINT64_MAX, 0, true), FenceWaitStatus::Failed);
    EXPECT_EQ(fenceWaitStep(UINT64_MAX, 5, 1, false), FenceWaitStatus::Failed);
}

namespace
{
    struct CountedUnknown : IUnknown
    {
        ULONG refs = 1;
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override
        {
            if (out)
                *out = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
        ULONG STDMETHODCALLTYPE Release() override { return --refs; }
    };
} // namespace

TEST(RendererFence, DeferredReleaseFollowsTheFenceNotAFrameCount)
{
    // No device means no fence and nothing in flight: the first pump releases.
    Renderer r{ RendererTestDevice{} };
    EXPECT_EQ(r.completedGraphicsFence(), UINT64_MAX);
    CountedUnknown obj;
    r.deferRelease(&obj);
    EXPECT_EQ(obj.refs, 2u);
    r.pumpDeferredReleases();
    EXPECT_EQ(obj.refs, 1u);
}
