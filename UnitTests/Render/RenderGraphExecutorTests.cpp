#include "RenderGraphTestUtil.h"

#include <cstdint>
#include <string>
#include <vector>

// Phase 4 executor contract: PassContext::cmd() and real imports, OwnBarriers (opaque) passes get no
// barrier records, and SplitExecutor splits a queue's command list at every cross-queue wait/signal.

using namespace Dark::Rg;
using namespace Dark::Rg::Test;

namespace
{
    // Stands in for a command list / resource pointer; only identity is compared.
    template <class T> T* fakePtr(uintptr_t tag)
    {
        return reinterpret_cast<T*>(tag);
    }

    class ListExecutor : public Executor
    {
    public:
        ID3D12GraphicsCommandList* commandList(Queue q) const override
        {
            return fakePtr<ID3D12GraphicsCommandList>(q == Queue::Graphics ? 0x1000 : 0x2000);
        }
    };

    // Records the queue operations a SplitExecutor asks for, in order.
    class SplitLog : public SplitExecutor
    {
    public:
        std::vector<std::string> ops;
        uint32_t                 list[kQueueCount] = { 0, 0 };          // index of the open list per queue
        std::vector<std::string> passList;                              // "<pass>@<queue><list>"
        bool                     dirty[kQueueCount] = { false, false }; // recorded work not yet submitted
        std::vector<std::string> violations;                            // signal/wait issued over unsubmitted work

    protected:
        void passBegin(const PassContext& ctx) override
        {
            const uint32_t q = static_cast<uint32_t>(ctx.queue());
            ops.push_back(std::string("pass ") + ctx.passName());
            dirty[q] = true;
            passList.push_back(std::string(ctx.passName()) + "@" + queueName(ctx.queue()) + std::to_string(list[q]));
        }
        void recordBarriers(const BarrierBatch& batch, const BarrierRec*) override
        {
            ops.push_back(std::string("barriers ") + queueName(batch.queue));
            dirty[static_cast<uint32_t>(batch.queue)] = true;
        }
        bool submitList(Queue q) override
        {
            ops.push_back(std::string("submit ") + queueName(q));
            ++list[static_cast<uint32_t>(q)];
            dirty[static_cast<uint32_t>(q)] = false;
            return true;
        }
        void queueSignal(Queue q, uint32_t value) override
        {
            ops.push_back(std::string("signal ") + queueName(q) + " " + std::to_string(value));
            if (dirty[static_cast<uint32_t>(q)])
                violations.push_back(ops.back());
        }
        void queueWait(Queue q, Queue signalQueue, uint32_t value) override
        {
            ops.push_back(std::string("wait ") + queueName(q) + " on " + queueName(signalQueue) + " " + std::to_string(value));
            if (dirty[static_cast<uint32_t>(q)])
                violations.push_back(ops.back());
        }
    };

    // Depth (graphics) -> SSAO (compute) -> Light (graphics) -> back buffer.
    void buildSsao(RenderGraph& g, bool asyncOn = true)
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
                 b.queue(Queue::AsyncCompute);
                 b.read(d, Use::ComputeSrv);
                 ao = b.write(b.create("AO", tex(kR8, 0.5f)), Use::Uav);
             });
        pass(g, "Light",
             [&](PassBuilder& b)
             {
                 b.read(ao, Use::PixelSrv);
                 b.write(bb);
             });
    }

    // Reports an unsafe problem (a missing list, barrier or wait) at a chosen step, as RgExecutor does.
    class UnsafeRecorder : public Recorder
    {
    public:
        using Recorder::Recorder;

        uint32_t unsafeCount() const override
        {
            return m_unsafe;
        }
        void beginPass(const PassContext& ctx) override
        {
            Recorder::beginPass(ctx);
            if (failOnBegin == ctx.passName())
                ++m_unsafe;
        }
        void wait(Queue waitQueue, Queue signalQueue, uint32_t value) override
        {
            Recorder::wait(waitQueue, signalQueue, value);
            if (failWaits)
                ++m_unsafe;
        }
        void barriers(const BarrierBatch& batch, const BarrierRec* records) override
        {
            Recorder::barriers(batch, records);
            if (failComputeBarriers && batch.queue == Queue::AsyncCompute)
                ++m_unsafe;
        }

        std::string failOnBegin;
        bool        failWaits           = false;
        bool        failComputeBarriers = false;

    private:
        uint32_t m_unsafe = 0;
    };

    size_t indexOf(const std::vector<std::string>& v, const std::string& s)
    {
        for (size_t i = 0; i < v.size(); ++i)
            if (v[i] == s)
                return i;
        return v.size();
    }
} // namespace

TEST(RenderGraphExecutor, CmdIsTheExecutorsListForThePassQueue)
{
    RenderGraph g;
    g.beginFrame(64, 64);
    const TextureHandle        bb   = g.importBackBuffer(fakePtr<ID3D12Resource>(0xB0), 64, 64, kBgra8);
    ID3D12GraphicsCommandList* seen = nullptr;
    ID3D12GraphicsCommandList* none = fakePtr<ID3D12GraphicsCommandList>(1);
    ID3D12Resource*            res  = nullptr;
    struct Data
    {
        TextureHandle out;
    };
    g.addPass<Data>(
        "Draw", [&](PassBuilder& b, Data& d) { d.out = b.write(bb); },
        [&](PassContext& ctx, const Data& d)
        {
            seen = ctx.cmd();
            res  = ctx.resource(d.out);
        });
    ASSERT_TRUE(compiles(g));
    ListExecutor exec;
    ASSERT_TRUE(g.execute(&exec));
    EXPECT_EQ(seen, fakePtr<ID3D12GraphicsCommandList>(0x1000));
    EXPECT_EQ(res, fakePtr<ID3D12Resource>(0xB0)); // the import's own resource, every version

    // Without an executor there is no list.
    g.beginFrame(64, 64);
    const TextureHandle bb2 = g.importBackBuffer(nullptr, 64, 64, kBgra8);
    g.addPass<Data>("Draw", [&](PassBuilder& b, Data& d) { d.out = b.write(bb2); }, [&](PassContext& ctx, const Data&) { none = ctx.cmd(); });
    ASSERT_TRUE(compiles(g));
    ASSERT_TRUE(g.execute());
    EXPECT_EQ(none, nullptr);
}

TEST(RenderGraphExecutor, OpaquePassesGetNoBarrierRecords)
{
    RenderGraph g;
    g.beginFrame(256, 256);
    const TextureHandle bb     = g.importBackBuffer(nullptr, 256, 256, kBgra8);
    TextureHandle       hdr    = g.importTexture("Hdr", absTex(256, 256), fakePtr<ID3D12Resource>(0x10), Layout::Undefined, Layout::Undefined);
    TextureHandle       depth  = g.importTexture("Depth", absTex(256, 256, kD32), fakePtr<ID3D12Resource>(0x20), Layout::Undefined, Layout::Undefined);
    const PassFlags     opaque = PassFlags::OwnBarriers | PassFlags::SideEffect;
    pass(g, "GBuffer",
         [&](PassBuilder& b)
         {
             b.flags(opaque);
             depth = b.write(depth, Use::DepthWrite);
         });
    pass(g, "Lighting",
         [&](PassBuilder& b)
         {
             b.flags(opaque);
             b.read(depth, Use::DepthRead);
             hdr = b.write(hdr);
         });
    pass(g, "Post",
         [&](PassBuilder& b)
         {
             b.flags(opaque);
             b.read(hdr);
             b.write(bb);
         });
    ASSERT_TRUE(compiles(g));
    EXPECT_TRUE(g.barriers().empty());
    EXPECT_TRUE(g.barrierBatches().empty());
    ASSERT_EQ(g.order().size(), 3u);
    EXPECT_EQ(g.passName(g.order()[0]), std::string("GBuffer"));
    EXPECT_EQ(g.passName(g.order()[2]), std::string("Post"));
}

TEST(RenderGraphExecutor, OpaqueAndAsyncComputeUseOfOneResourceIsAnError)
{
    RenderGraph g;
    g.beginFrame(64, 64);
    TextureHandle hdr = g.importTexture("Hdr", absTex(64, 64), nullptr, Layout::RenderTarget, Layout::RenderTarget);
    pass(g, "Opaque",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::OwnBarriers | PassFlags::SideEffect);
             hdr = b.write(hdr);
         });
    pass(g, "Declared",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::SideEffect);
             b.queue(Queue::AsyncCompute);
             b.read(hdr, Use::ComputeSrv);
         });
    EXPECT_FALSE(g.compile());
    EXPECT_TRUE(g.hasError(ErrorCode::MixedOpaqueUse)) << errorText(g);
    EXPECT_STREQ(errorCodeName(ErrorCode::MixedOpaqueUse), "MixedOpaqueUse");
}

TEST(RenderGraphExecutor, OpaqueThenDeclaredUseGetsOneTrackedBoundaryBarrier)
{
    RenderGraph g;
    g.beginFrame(64, 64);
    const TextureHandle bb  = g.importBackBuffer(nullptr, 64, 64, kBgra8);
    TextureHandle       hdr = g.importTexture("Hdr", absTex(64, 64), nullptr, Layout::RenderTarget, Layout::Undefined);
    pass(g, "Opaque",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::OwnBarriers | PassFlags::SideEffect);
             hdr = b.write(hdr);
         });
    pass(g, "Declared",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::SideEffect);
             b.read(hdr);
         });
    ASSERT_TRUE(compiles(g)) << errorText(g);
    (void)bb;
    uint32_t tracked = 0, onHdr = 0;
    for (const BarrierRec& r : g.barriers())
    {
        if (r.resource != hdr.index)
            continue;
        ++onHdr;
        if (!r.tracked)
            continue;
        ++tracked;
        EXPECT_EQ(r.queue, Queue::Graphics);
        EXPECT_EQ(r.placement, BarrierPlacement::BeforePass);
        EXPECT_EQ(g.passName(r.pass), std::string("Declared"));
        EXPECT_EQ(r.after.layout, Layout::ShaderResource);
        EXPECT_FALSE(r.discard);
    }
    EXPECT_EQ(tracked, 1u);
    EXPECT_EQ(onHdr, 1u); // no final layout: the opaque owner keeps the resource afterwards
}

TEST(RenderGraphExecutor, DeclaredRunBetweenOpaquePassesPlansNormallyInside)
{
    RenderGraph g;
    g.beginFrame(64, 64);
    TextureHandle hdr = g.importTexture("Hdr", absTex(64, 64), nullptr, Layout::RenderTarget, Layout::RenderTarget);
    pass(g, "OpaqueA",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::OwnBarriers | PassFlags::SideEffect);
             hdr = b.write(hdr);
         });
    pass(g, "Read",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::SideEffect);
             b.read(hdr);
         });
    pass(g, "Write",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::SideEffect);
             hdr = b.write(hdr, Use::Uav);
         });
    pass(g, "OpaqueB",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::OwnBarriers | PassFlags::SideEffect);
             hdr = b.write(hdr);
         });
    ASSERT_TRUE(compiles(g)) << errorText(g);
    std::vector<BarrierRec> onHdr;
    for (const BarrierRec& r : g.barriers())
        if (r.resource == hdr.index)
            onHdr.push_back(r);
    // Tracked barrier before Read, a planned SR -> UA before Write, nothing for OpaqueB, and no final
    // transition (the frame ends on an opaque pass).
    ASSERT_EQ(onHdr.size(), 2u);
    EXPECT_TRUE(onHdr[0].tracked);
    EXPECT_EQ(g.passName(onHdr[0].pass), std::string("Read"));
    EXPECT_FALSE(onHdr[1].tracked);
    EXPECT_EQ(g.passName(onHdr[1].pass), std::string("Write"));
    EXPECT_EQ(onHdr[1].before.layout, Layout::ShaderResource);
    EXPECT_EQ(onHdr[1].after.layout, Layout::UnorderedAccess);
}

TEST(RenderGraphExecutor, DeclaredRunEndingTheFrameGetsTheFinalLayout)
{
    RenderGraph g;
    g.beginFrame(64, 64);
    TextureHandle hdr = g.importTexture("Hdr", absTex(64, 64), nullptr, Layout::RenderTarget, Layout::RenderTarget);
    pass(g, "Opaque",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::OwnBarriers | PassFlags::SideEffect);
             hdr = b.write(hdr);
         });
    pass(g, "Read",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::SideEffect);
             b.read(hdr);
         });
    ASSERT_TRUE(compiles(g)) << errorText(g);
    std::vector<BarrierRec> onHdr;
    for (const BarrierRec& r : g.barriers())
        if (r.resource == hdr.index)
            onHdr.push_back(r);
    ASSERT_EQ(onHdr.size(), 2u);
    EXPECT_TRUE(onHdr[0].tracked);
    EXPECT_FALSE(onHdr[1].tracked);
    EXPECT_EQ(onHdr[1].before.layout, Layout::ShaderResource);
    EXPECT_EQ(onHdr[1].after.layout, Layout::RenderTarget);
}

TEST(RenderGraphExecutor, SplitExecutorSplitsListsAtEveryCrossQueueWaitAndSignal)
{
    RenderGraph g;
    buildSsao(g);
    ASSERT_TRUE(compiles(g));
    ASSERT_FALSE(g.syncPoints().empty());
    SplitLog exec;
    exec.resetSplits();
    ASSERT_TRUE(g.execute(&exec));
    ASSERT_TRUE(exec.finish());

    // Every signal and wait comes after its queue's recorded work was submitted.
    EXPECT_TRUE(exec.violations.empty()) << exec.violations.front();
    // Depth and Light are on different graphics lists; SSAO is alone on the first compute list.
    EXPECT_NE(indexOf(exec.passList, "Depth@Graphics0"), exec.passList.size());
    EXPECT_NE(indexOf(exec.passList, "Light@Graphics1"), exec.passList.size());
    EXPECT_NE(indexOf(exec.passList, "SSAO@AsyncCompute0"), exec.passList.size());
    EXPECT_EQ(exec.listsSubmitted(Queue::Graphics), 2u);
    EXPECT_EQ(exec.listsSubmitted(Queue::AsyncCompute), 1u);
    EXPECT_EQ(exec.ops.back(), "submit Graphics"); // finish() submits the last open list
}

TEST(RenderGraphExecutor, SplitExecutorKeepsOneListWithoutSyncPoints)
{
    RenderGraph g;
    buildSsao(g, false); // forced onto graphics: no sync points
    ASSERT_TRUE(compiles(g));
    ASSERT_TRUE(g.syncPoints().empty());
    SplitLog exec;
    exec.resetSplits();
    ASSERT_TRUE(g.execute(&exec));
    ASSERT_TRUE(exec.finish());
    EXPECT_EQ(exec.listsSubmitted(Queue::Graphics), 1u);
    EXPECT_EQ(exec.listsSubmitted(Queue::AsyncCompute), 0u);
    for (const std::string& p : exec.passList)
        EXPECT_EQ(p.substr(p.find('@')), "@Graphics0") << p;
}

// ---------------------------------------------------------------- output-merger unbind
// A barrier must not move a resource out of its render-target / depth layout while it is bound, and
// the next pass binds its own targets only after its BeforePass barriers. So SplitExecutor clears
// the graphics list's output merger before a barrier batch whenever the pass before it may have
// bound something: an opaque pass, or a declared pass with a RenderTarget / DepthWrite / DepthRead use.

namespace
{
    std::string joined(const std::vector<std::string>& v)
    {
        std::string s;
        for (const std::string& e : v)
            s += e + "\n";
        return s;
    }
    // The first event at or after `from` that starts with `prefix`, or -1.
    int findPrefix(const std::vector<std::string>& v, const std::string& prefix, int from = 0)
    {
        for (size_t i = static_cast<size_t>(from < 0 ? 0 : from); i < v.size(); ++i)
            if (v[i].rfind(prefix, 0) == 0)
                return static_cast<int>(i);
        return -1;
    }
} // namespace

TEST(RenderGraphExecutor, DeclaredTargetWriterIsUnboundBeforeTheNextBarrierBatch)
{
    RenderGraph g;
    g.beginFrame(256, 256);
    const TextureHandle bb  = g.importBackBuffer(nullptr, 256, 256, kBgra8);
    TextureHandle       hdr = g.importTexture("Hdr", absTex(256, 256), fakePtr<ID3D12Resource>(0x10), Layout::RenderTarget, Layout::Undefined);
    pass(g, "Light", [&](PassBuilder& b) { hdr = b.write(hdr); });
    pass(g, "Tone",
         [&](PassBuilder& b)
         {
             b.read(hdr, Use::PixelSrv);
             b.write(bb);
         });
    ASSERT_TRUE(compiles(g));
    Dark::Rg::Test::SplitRecorder rec(g);
    ASSERT_TRUE(g.execute(&rec));
    const int end     = rec.find("E Light");
    const int barrier = findPrefix(rec.events, "B before Tone Graphics", end);
    ASSERT_GE(end, 0) << joined(rec.events);
    ASSERT_GT(barrier, end) << joined(rec.events);
    EXPECT_EQ(rec.events[static_cast<size_t>(barrier) - 1], "U Graphics") << joined(rec.events);
    // Tone bound the back buffer: its move to Present (the AfterPass batch) is unbound first too.
    const int present = findPrefix(rec.events, "B after Tone Graphics", barrier);
    ASSERT_GT(present, barrier) << joined(rec.events);
    EXPECT_EQ(rec.events[static_cast<size_t>(present) - 1], "U Graphics") << joined(rec.events);
    EXPECT_EQ(rec.count("U Graphics", static_cast<size_t>(end)), 2) << joined(rec.events);
    EXPECT_EQ(rec.count("U AsyncCompute"), 0);
}

TEST(RenderGraphExecutor, ReadOnlyDepthUseCountsAsABinding)
{
    RenderGraph g;
    g.beginFrame(256, 256);
    TextureHandle depth = g.importTexture("Depth", absTex(256, 256, kD32), fakePtr<ID3D12Resource>(0x20), Layout::DepthStencilWrite, Layout::Undefined);
    TextureHandle hdr   = g.importTexture("Hdr", absTex(256, 256), fakePtr<ID3D12Resource>(0x10), Layout::UnorderedAccess, Layout::Undefined);
    pass(g, "Decals",
         [&](PassBuilder& b)
         {
             b.read(depth, Use::DepthRead);
             hdr = b.readWrite(hdr, Use::Uav);
         });
    pass(g, "Gtao",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::SideEffect);
             b.read(depth, Use::PixelSrv);
             b.read(hdr, Use::PixelSrv);
         });
    ASSERT_TRUE(compiles(g));
    Dark::Rg::Test::SplitRecorder rec(g);
    ASSERT_TRUE(g.execute(&rec));
    const int end     = rec.find("E Decals");
    const int barrier = findPrefix(rec.events, "B before Gtao Graphics", end);
    ASSERT_GT(barrier, end) << joined(rec.events);
    EXPECT_EQ(rec.events[static_cast<size_t>(barrier) - 1], "U Graphics") << joined(rec.events);
}

TEST(RenderGraphExecutor, PassesThatBindNothingOrHaveNoBarrierAfterThemCostNothing)
{
    RenderGraph g;
    g.beginFrame(256, 256);
    // A starts as a shader resource, so the batch before Uav takes the frame-start unbind
    // (Renderer::beginFrame leaves the back buffer and depth bound).
    TextureHandle a = g.importTexture("A", absTex(256, 256), fakePtr<ID3D12Resource>(0x10), Layout::ShaderResource, Layout::Undefined);
    TextureHandle t = g.importTexture("T", absTex(256, 256), fakePtr<ID3D12Resource>(0x30), Layout::RenderTarget, Layout::Undefined);
    TextureHandle u = g.importTexture("U", absTex(256, 256), fakePtr<ID3D12Resource>(0x40), Layout::RenderTarget, Layout::Undefined);
    // A UAV writer: binds no targets, so the barrier into the reader needs no unbind.
    pass(g, "Uav", [&](PassBuilder& b) { a = b.write(a, Use::Uav); });
    pass(g, "Read",
         [&](PassBuilder& b)
         {
             b.read(a, Use::PixelSrv);
             t = b.write(t);
         });
    // Read binds T, but the next pass needs no barrier (U is already a render target): no unbind.
    pass(g, "Next",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::SideEffect);
             u = b.write(u);
         });
    ASSERT_TRUE(compiles(g));
    Dark::Rg::Test::SplitRecorder rec(g);
    ASSERT_TRUE(g.execute(&rec));
    const int uavEnd = rec.find("E Uav");
    ASSERT_GE(uavEnd, 0) << joined(rec.events);
    ASSERT_GE(rec.find("B before Uav Graphics [A]"), 0) << joined(rec.events);
    EXPECT_EQ(rec.events[static_cast<size_t>(rec.find("B before Uav Graphics [A]")) - 1], "U Graphics") << joined(rec.events);
    ASSERT_GT(findPrefix(rec.events, "B before Read Graphics", uavEnd), uavEnd) << joined(rec.events);
    EXPECT_EQ(rec.count("U Graphics", static_cast<size_t>(uavEnd)), 0) << joined(rec.events);
}

TEST(RenderGraphExecutor, OpaquePassBeforeADeclaredReaderIsUnboundFirst)
{
    RenderGraph g;
    g.beginFrame(256, 256);
    TextureHandle hdr = g.importTexture("Hdr", absTex(256, 256), fakePtr<ID3D12Resource>(0x10), Layout::RenderTarget, Layout::Undefined);
    TextureHandle cap = g.importTexture("Capture", absTex(256, 256), fakePtr<ID3D12Resource>(0x50), Layout::RenderTarget, Layout::Undefined);
    pass(g, "Sky",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::OwnBarriers | PassFlags::SideEffect);
             hdr = b.write(hdr);
         });
    pass(g, "SsrCapture",
         [&](PassBuilder& b)
         {
             b.flags(PassFlags::SideEffect);
             b.read(hdr, Use::PixelSrv);
             cap = b.write(cap);
         });
    ASSERT_TRUE(compiles(g));
    Dark::Rg::Test::SplitRecorder rec(g, false); // only Sky can have bound anything
    ASSERT_TRUE(g.execute(&rec));
    const int end     = rec.find("E Sky");
    const int barrier = findPrefix(rec.events, "B before SsrCapture Graphics", end);
    ASSERT_GT(barrier, end) << joined(rec.events);
    EXPECT_EQ(rec.events[static_cast<size_t>(barrier) - 1], "U Graphics") << joined(rec.events);
}

TEST(RenderGraphExecutor, AsyncComputeListsAreNeverUnbound)
{
    RenderGraph g;
    buildSsao(g, true);
    ASSERT_TRUE(compiles(g));
    Dark::Rg::Test::SplitRecorder rec(g);
    ASSERT_TRUE(g.execute(&rec));
    ASSERT_TRUE(rec.finish());
    EXPECT_EQ(rec.count("U AsyncCompute"), 0) << joined(rec.events);
    EXPECT_GE(findPrefix(rec.events, "B ", 0), 0) << joined(rec.events);
    // Every graphics batch after Depth (it wrote depth as a DSV) is preceded by an unbind or by a
    // split, which starts a new list with nothing bound.
    const int end = rec.find("E Depth");
    ASSERT_GE(end, 0) << joined(rec.events);
    const int next = findPrefix(rec.events, "B ", end);
    ASSERT_GT(next, end) << joined(rec.events);
    ASSERT_NE(rec.events[static_cast<size_t>(next)].find(" Graphics ["), std::string::npos) << joined(rec.events);
    bool cleared = false;
    for (int i = end + 1; i < next; ++i)
        cleared = cleared || rec.events[static_cast<size_t>(i)] == "U Graphics" || rec.events[static_cast<size_t>(i)] == "submit Graphics";
    EXPECT_TRUE(cleared) << joined(rec.events);
}

TEST(RenderGraphExecutor, APassThatCouldNotBeSetUpSkipsItsBodyButNotTheOthers)
{
    RenderGraph g;
    g.beginFrame(64, 64);
    const TextureHandle bb = g.importBackBuffer(nullptr, 64, 64, kBgra8);
    std::vector<std::string> ran;
    TextureHandle            a, b2;
    g.addPass<NoData>("A", [&](PassBuilder& b, NoData&) { a = b.write(b.create("A", tex())); }, [&](PassContext&, const NoData&) { ran.push_back("A"); });
    g.addPass<NoData>("Bad", [&](PassBuilder& b, NoData&) { b.read(a); b2 = b.write(b.create("B", tex())); }, [&](PassContext&, const NoData&) { ran.push_back("Bad"); });
    g.addPass<NoData>("C", [&](PassBuilder& b, NoData&) { b.read(b2); b.write(bb); }, [&](PassContext&, const NoData&) { ran.push_back("C"); });
    ASSERT_TRUE(compiles(g));

    UnsafeRecorder exec(g);
    exec.failOnBegin = "Bad";
    ASSERT_TRUE(g.execute(&exec));
    EXPECT_EQ(ran, (std::vector<std::string>{ "A", "C" })); // only the failed pass is skipped
    EXPECT_GE(exec.find("E Bad"), 0);                       // its end hook and barriers still run
}

TEST(RenderGraphExecutor, APassWhoseWaitFailedSkipsItsBody)
{
    RenderGraph g;
    CompileOptions o;
    o.asyncCompute = true;
    g.setOptions(o);
    g.beginFrame(640, 360);
    const TextureHandle bb = g.importBackBuffer(nullptr, 640, 360, kBgra8);
    std::vector<std::string> ran;
    TextureHandle            d, ao;
    g.addPass<NoData>("Depth", [&](PassBuilder& b, NoData&) { d = b.write(b.create("D", tex(kD32)), Use::DepthWrite); }, [&](PassContext&, const NoData&) { ran.push_back("Depth"); });
    g.addPass<NoData>(
        "SSAO",
        [&](PassBuilder& b, NoData&)
        {
            b.queue(Queue::AsyncCompute);
            b.read(d, Use::ComputeSrv);
            ao = b.write(b.create("AO", tex(kR8, 0.5f)), Use::Uav);
        },
        [&](PassContext&, const NoData&) { ran.push_back("SSAO"); });
    g.addPass<NoData>("Light", [&](PassBuilder& b, NoData&) { b.read(ao, Use::PixelSrv); b.write(bb); }, [&](PassContext&, const NoData&) { ran.push_back("Light"); });
    ASSERT_TRUE(compiles(g));

    UnsafeRecorder exec(g);
    exec.failWaits = true; // every cross-queue wait fails: SSAO waits on Depth, Light waits on SSAO
    ASSERT_TRUE(g.execute(&exec));
    EXPECT_EQ(ran, (std::vector<std::string>{ "Depth" }));
    EXPECT_GE(exec.find("S Graphics 1"), 0); // the signals still go out
}

TEST(RenderGraphExecutor, AFailedComputeBarrierBatchSkipsThatBodyButNotTheNextGraphicsPass)
{
    // SSAO has a BeforePass batch on compute (the transient) and, because Field is imported with a
    // compute-legal final layout and has no later reader, an AfterPass batch on compute too.
    RenderGraph g;
    CompileOptions o;
    o.asyncCompute = true;
    g.setOptions(o);
    g.beginFrame(640, 360);
    const TextureHandle bb    = g.importBackBuffer(nullptr, 640, 360, kBgra8);
    const TextureHandle field = g.importTexture("Field", absTex(640, 360, kR8), fakePtr<ID3D12Resource>(0x60), Layout::UnorderedAccess, Layout::ShaderResource);
    std::vector<std::string> ran;
    TextureHandle            d, ao;
    g.addPass<NoData>("Depth", [&](PassBuilder& b, NoData&) { d = b.write(b.create("D", tex(kD32)), Use::DepthWrite); },
                      [&](PassContext&, const NoData&) { ran.push_back("Depth"); });
    g.addPass<NoData>(
        "SSAO",
        [&](PassBuilder& b, NoData&)
        {
            b.queue(Queue::AsyncCompute);
            b.read(d, Use::ComputeSrv);
            ao = b.write(b.create("AO", tex(kR8, 0.5f)), Use::Uav);
            b.write(field, Use::Uav);
        },
        [&](PassContext&, const NoData&) { ran.push_back("SSAO"); });
    g.addPass<NoData>("Light", [&](PassBuilder& b, NoData&) { b.read(ao, Use::PixelSrv); b.write(bb); },
                      [&](PassContext&, const NoData&) { ran.push_back("Light"); });
    ASSERT_TRUE(compiles(g));

    UnsafeRecorder exec(g);
    exec.failComputeBarriers = true;
    ASSERT_TRUE(g.execute(&exec));
    EXPECT_GE(findPrefix(exec.events, "B before SSAO AsyncCompute", 0), 0) << joined(exec.events);
    EXPECT_GE(findPrefix(exec.events, "B after SSAO AsyncCompute", 0), 0) << joined(exec.events);
    EXPECT_EQ(ran, (std::vector<std::string>{ "Depth", "Light" }));
    EXPECT_GE(exec.find("E SSAO"), 0);
    EXPECT_GE(exec.find("S AsyncCompute 1"), 0);
}

TEST(RenderGraphExecutor, WithoutAnyProblemEveryPassBodyRuns)
{
    RenderGraph g;
    g.beginFrame(64, 64);
    const TextureHandle bb = g.importBackBuffer(nullptr, 64, 64, kBgra8);
    int                 ran = 0;
    g.addPass<NoData>("A", [&](PassBuilder& b, NoData&) { b.write(bb); }, [&](PassContext&, const NoData&) { ++ran; });
    ASSERT_TRUE(compiles(g));
    UnsafeRecorder exec(g);
    ASSERT_TRUE(g.execute(&exec));
    EXPECT_EQ(ran, 1);
}
