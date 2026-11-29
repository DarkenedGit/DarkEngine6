#include "RenderGraphTestUtil.h"

#include "Render/FrameQueues.h"
#include "Render/Profile.h"
#include "Render/RgExecutor.h"

#include <string>
#include <vector>

// Async compute plumbing (render-graph plan Phase 10 part 1): RgExecutor on mock frame queues.
// Without a compute pass there is no part, signal or wait; with one, each signal follows its queue's
// part submit and each wait uses the fence value its signal returned. The shadow list goes in front
// of the first graphics part only, and the marker scopes open on the main list are ended before a
// part closes and begun again on the list that continues.

using namespace Dark;
using namespace Dark::Rg;
using namespace Dark::Rg::Test;

namespace
{
    // Lists stay null (no D3D12 device): the executor records nothing into them.
    class MockQueues final : public FrameQueues
    {
    public:
        ID3D12GraphicsCommandList* graphicsList() override
        {
            return graphics;
        }
        ID3D12GraphicsCommandList* computeList() override
        {
            return nullptr;
        }
        bool submitGraphicsPart() override
        {
            events.push_back("submit Graphics");
            if (nextGraphics)
                graphics = nextGraphics;
            return true;
        }
        bool submitComputePart() override
        {
            events.push_back("submit AsyncCompute");
            return true;
        }
        uint64_t signalQueue(Queue queue) override
        {
            const uint64_t value = queue == Queue::Graphics ? ++graphicsFence : ++computeFence;
            events.push_back(std::string("signal ") + name(queue) + " " + std::to_string(value));
            return value;
        }
        bool waitQueue(Queue waitQueue, Queue signalQueue, uint64_t value) override
        {
            events.push_back(std::string("wait ") + name(waitQueue) + "<-" + name(signalQueue) + " " + std::to_string(value));
            return true;
        }
        DescriptorRingHeap* frameDescriptorRing() override
        {
            return nullptr;
        }

        static const char* name(Queue q)
        {
            return q == Queue::Graphics ? "Graphics" : "AsyncCompute";
        }

        std::vector<std::string>   events;
        ID3D12GraphicsCommandList* graphics      = nullptr;
        ID3D12GraphicsCommandList* nextGraphics  = nullptr;
        uint64_t                   graphicsFence = 10; // fence values differ from the graph's 1-based signal values
        uint64_t                   computeFence  = 100;
    };

    // Depth (graphics) -> SSAO (compute or graphics) -> Light (graphics) -> back buffer.
    void buildSsao(RenderGraph& g, bool asyncOn, bool ssaoOnCompute)
    {
        CompileOptions o;
        o.asyncCompute = asyncOn;
        g.setOptions(o);
        g.beginFrame(640, 360);
        const TextureHandle bb = g.importBackBuffer(nullptr, 640, 360, kBgra8);
        TextureHandle       d, ao;
        pass(g, "Depth", [&](PassBuilder& b) { d = b.write(b.create("D", tex(kD32)), Use::DepthWrite); });
        pass(g, "SSAO",
             [&](PassBuilder& b)
             {
                 if (ssaoOnCompute)
                     b.queue(Queue::AsyncCompute);
                 b.read(d, ssaoOnCompute ? Use::ComputeSrv : Use::PixelSrv);
                 ao = ssaoOnCompute ? b.write(b.create("AO", tex(kR8, 0.5f)), Use::Uav) : b.write(b.create("AO", tex(kR8, 0.5f)));
             });
        pass(g, "Light",
             [&](PassBuilder& b)
             {
                 b.read(ao, Use::PixelSrv);
                 b.write(bb);
             });
    }

    // Marker ops over a test stack, logging each end / begin with the list it went to.
    GpuMarkerStack           g_markers;
    std::vector<std::string> g_markerEvents;

    std::string listName(ID3D12GraphicsCommandList* cmd)
    {
        return std::to_string(reinterpret_cast<uintptr_t>(cmd));
    }
    void testSuspend(ID3D12GraphicsCommandList* cmd)
    {
        g_markers.suspend(cmd, [](const GpuMarkerStack::Marker& m) { g_markerEvents.push_back(std::string("end ") + m.name + " @" + listName(m.cmd)); });
    }
    void testResume(ID3D12GraphicsCommandList* from, ID3D12GraphicsCommandList* to)
    {
        g_markers.resume(from, to, [](const GpuMarkerStack::Marker& m) { g_markerEvents.push_back(std::string("begin ") + m.name + " @" + listName(m.cmd)); });
    }
    RgExecutor::MarkerOps testMarkerOps()
    {
        return RgExecutor::MarkerOps{ &testSuspend, &testResume };
    }
} // namespace

TEST(RgExecutorQueues, AsyncComputeOnWithOnlyGraphicsPassesSubmitsNoPartAndSignalsNothing)
{
    RenderGraph g;
    buildSsao(g, true, false);
    ASSERT_TRUE(compiles(g));
    ASSERT_TRUE(g.syncPoints().empty());
    MockQueues queues;
    RgExecutor exec(testMarkerOps());
    exec.beginFrame(queues, g);
    ASSERT_TRUE(g.execute(&exec));
    EXPECT_TRUE(exec.finishQueue(Queue::AsyncCompute));
    EXPECT_TRUE(queues.events.empty()) << queues.events.front();
    EXPECT_EQ(exec.listsSubmitted(Queue::Graphics), 0u);
    EXPECT_EQ(exec.listsSubmitted(Queue::AsyncCompute), 0u);
    // The main list stays open for the host; Renderer::endFrame submits it. (ok() is false here only
    // because the mock lists are null and the barrier batches have nowhere to go.)
}

TEST(RgExecutorQueues, EachSignalFollowsItsPartAndEachWaitUsesTheSignalledFenceValue)
{
    RenderGraph g;
    buildSsao(g, true, true);
    ASSERT_TRUE(compiles(g));
    MockQueues queues;
    RgExecutor exec(testMarkerOps());
    exec.beginFrame(queues, g);
    ASSERT_TRUE(g.execute(&exec));
    EXPECT_TRUE(exec.finishQueue(Queue::AsyncCompute));
    const std::vector<std::string> expected = {
        "submit Graphics",                 // Depth, before graphics signals the compute queue
        "signal Graphics 11",              //
        "wait AsyncCompute<-Graphics 11",  // before SSAO, with the value the signal returned
        "submit AsyncCompute",             // SSAO, before compute signals graphics
        "signal AsyncCompute 101",         //
        "wait Graphics<-AsyncCompute 101", // before Light; nothing new on graphics to submit
    };
    EXPECT_EQ(queues.events, expected);
    EXPECT_EQ(exec.listsSubmitted(Queue::Graphics), 1u);
    EXPECT_EQ(exec.listsSubmitted(Queue::AsyncCompute), 1u);
}

TEST(RgExecutorQueues, TheLastComputePartIsSubmittedByFinishQueue)
{
    RenderGraph    g;
    CompileOptions o;
    o.asyncCompute = true;
    g.setOptions(o);
    g.beginFrame(128, 128);
    const TextureHandle vol = g.importTexture("Volume", absTex(64, 64), nullptr, Layout::ShaderResource, Layout::ShaderResource);
    pass(g, "Inject",
         [&](PassBuilder& b)
         {
             b.queue(Queue::AsyncCompute);
             b.write(vol, Use::Uav);
         });
    ASSERT_TRUE(compiles(g));
    MockQueues queues;
    RgExecutor exec(testMarkerOps());
    exec.beginFrame(queues, g);
    ASSERT_TRUE(g.execute(&exec));
    // Compute -> epilogue: the graphics wait flushes the compute part before it.
    const std::vector<std::string> expected = { "submit AsyncCompute", "signal AsyncCompute 101", "wait Graphics<-AsyncCompute 101" };
    EXPECT_EQ(queues.events, expected);
    EXPECT_TRUE(exec.finishQueue(Queue::AsyncCompute));
    EXPECT_EQ(queues.events.size(), expected.size()); // nothing left to submit
}

TEST(RgExecutorQueues, MarkerScopesOpenOnTheMainListAreClosedAndReopenedAcrossAPart)
{
    g_markerEvents.clear();
    g_markers = GpuMarkerStack{};
    alignas(8) static char     listA[8], listB[8];
    ID3D12GraphicsCommandList* a = reinterpret_cast<ID3D12GraphicsCommandList*>(listA);
    ID3D12GraphicsCommandList* b = reinterpret_cast<ID3D12GraphicsCommandList*>(listB);
    g_markers.push(a, "Frame", 1);
    g_markers.push(a, "Host", 2);

    RenderGraph g; // empty: only the executor's split is exercised
    MockQueues  queues;
    queues.graphics     = a;
    queues.nextGraphics = b;
    RgExecutor exec(testMarkerOps());
    exec.beginFrame(queues, g);
    exec.resetSplits(false); // the fake list must not be touched
    const BarrierBatch batch{};
    exec.barriers(batch, nullptr); // marks graphics recorded; an empty batch records nothing
    exec.signal(Queue::Graphics, 1);
    const std::vector<std::string> expected = {
        "end Host @" + listName(a),
        "end Frame @" + listName(a),
        "begin Frame @" + listName(b),
        "begin Host @" + listName(b),
    };
    EXPECT_EQ(g_markerEvents, expected);
    const std::vector<std::string> queueEvents = { "submit Graphics", "signal Graphics 11" };
    EXPECT_EQ(queues.events, queueEvents);
    // The scopes now live on the continuing list: their profileGpuEnd pops them there.
    g_markers.pop(b);
    g_markers.pop(b);
    EXPECT_EQ(g_markers.depth(), 0u);
    EXPECT_TRUE(exec.ok());
}

TEST(GpuMarkerStack, SuspendEndsInnermostFirstAndResumeBeginsOutermostFirstOnlyForThatList)
{
    alignas(8) static char l1[8], l2[8], l3[8];
    auto*                  a     = reinterpret_cast<ID3D12GraphicsCommandList*>(l1);
    auto*                  other = reinterpret_cast<ID3D12GraphicsCommandList*>(l2);
    auto*                  next  = reinterpret_cast<ID3D12GraphicsCommandList*>(l3);
    GpuMarkerStack         s;
    s.push(a, "Outer", 1);
    s.push(other, "Elsewhere", 2);
    s.push(a, "Inner", 3);
    std::vector<std::string> log;
    EXPECT_EQ(s.suspend(a, [&](const GpuMarkerStack::Marker& m) { log.push_back(std::string("end ") + m.name); }), 2u);
    EXPECT_EQ(s.resume(a, next, [&](const GpuMarkerStack::Marker& m) { log.push_back(std::string("begin ") + m.name); }), 2u);
    const std::vector<std::string> expected = { "end Inner", "end Outer", "begin Outer", "begin Inner" };
    EXPECT_EQ(log, expected);
    EXPECT_EQ(s.suspend(a, [](const GpuMarkerStack::Marker&) {}), 0u);
    s.pop(next); // Inner
    s.pop(other);
    s.pop(next); // Outer
    EXPECT_EQ(s.depth(), 0u);
}

TEST(FrameSubmitOrder, TheShadowListGoesInFrontOfTheFirstPartOnly)
{
    alignas(8) static char sh[8], mn[8];
    auto*                  shadow = reinterpret_cast<ID3D12CommandList*>(sh);
    auto*                  main   = reinterpret_cast<ID3D12CommandList*>(mn);
    FrameSubmitOrder       order;
    order.beginFrame();
    ID3D12CommandList* lists[2]{};
    ASSERT_EQ(order.lists(shadow, main, lists), 2u);
    EXPECT_EQ(lists[0], shadow);
    EXPECT_EQ(lists[1], main);
    // A later part (or endFrame) never submits the shadow list again.
    ASSERT_EQ(order.lists(shadow, main, lists), 1u);
    EXPECT_EQ(lists[0], main);
    EXPECT_EQ(order.partsSubmitted(), 2u);
    // Next frame: one part, [shadow, main], as before Phase 10.
    order.beginFrame();
    ASSERT_EQ(order.lists(shadow, main, lists), 2u);
    EXPECT_EQ(lists[0], shadow);
    // No shadow list recorded: the main list alone.
    order.beginFrame();
    ASSERT_EQ(order.lists(nullptr, main, lists), 1u);
    EXPECT_EQ(lists[0], main);
}

TEST(ComputeFrameState, AFailedCloseKeepsTheListOpenAndFailsTheFrameUntilItClosesAgain)
{
    ComputeFrameState s;
    s.beginFrame();
    s.listOpened();
    s.partSubmitted(false); // Close failed: nothing was submitted
    EXPECT_TRUE(s.listOpen());
    EXPECT_FALSE(s.listUsable()); // no more recording or retry on a failed list this frame
    EXPECT_TRUE(s.frameFailed());
    EXPECT_FALSE(s.needsSignal());
    // Next use of the slot: still open, so the allocator must not reset until it closes.
    s.beginFrame();
    EXPECT_TRUE(s.listOpen());
    EXPECT_FALSE(s.frameFailed());
    s.staleListClosed(false);
    EXPECT_TRUE(s.listOpen());
    s.staleListClosed(true);
    EXPECT_FALSE(s.listOpen());
}

TEST(ComputeFrameState, ASubmittedPartIsSignalledAndWaitedForEvenWhenALaterStepFails)
{
    ComputeFrameState s;
    s.beginFrame();
    s.listOpened();
    s.partSubmitted(true);
    EXPECT_FALSE(s.listOpen());
    EXPECT_TRUE(s.needsSignal());
    s.signalled(true, 7);
    EXPECT_FALSE(s.needsSignal());
    EXPECT_EQ(s.graphicsWaitNeeded(), 7u);
    s.listOpened();
    s.partSubmitted(true);
    s.signalled(false, 0); // the second part has no signal: the frame fence cannot cover it
    EXPECT_TRUE(s.frameFailed());
    EXPECT_EQ(s.graphicsWaitNeeded(), 7u); // the first part is still waited for
    s.graphicsWaited(7);
    EXPECT_EQ(s.graphicsWaitNeeded(), 0u);
}

TEST(ComputeFrameState, DisablingKeepsItOffAcrossFrames)
{
    ComputeFrameState s;
    s.disable();
    s.beginFrame();
    EXPECT_TRUE(s.disabled());
    s.listOpened();
    EXPECT_FALSE(s.listUsable());
}
