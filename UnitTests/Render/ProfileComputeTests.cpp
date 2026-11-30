#include <gtest/gtest.h>

#include "Render/Profile.h"

#include <cstring>
#include <vector>

// Compute-queue timestamps in the profiler (Render/Profile.h): which heap a scope stamps, how the
// compute list's parts resolve, and which clock fills a compute range. The D3D12 query calls go
// through ProfileGpuTestOps, so no device is needed.

using namespace Dark;

namespace
{

struct Resolve
{
    ProfileQueue queue;
    uint32_t     slot;
    uint32_t     first;
    uint32_t     count;
};

struct FakeGpu
{
    std::vector<uint32_t> graphicsQueries;
    std::vector<uint32_t> computeQueries;
    std::vector<Resolve>  resolves;
    std::vector<uint64_t> graphicsStamps;
    std::vector<uint64_t> computeStamps;
    uint32_t              computeReadCount = 0;

    static void stamp(void* user, ProfileQueue queue, uint32_t, uint32_t query)
    {
        FakeGpu& self = *static_cast<FakeGpu*>(user);
        (queue == ProfileQueue::Compute ? self.computeQueries : self.graphicsQueries).push_back(query);
    }
    static void resolve(void* user, ProfileQueue queue, uint32_t slot, uint32_t first, uint32_t count)
    {
        static_cast<FakeGpu*>(user)->resolves.push_back(Resolve{ queue, slot, first, count });
    }
    static const uint64_t* read(void* user, ProfileQueue queue, uint32_t, uint32_t count)
    {
        FakeGpu& self = *static_cast<FakeGpu*>(user);
        if (queue == ProfileQueue::Compute)
        {
            self.computeReadCount = count;
            return count <= self.computeStamps.size() ? self.computeStamps.data() : nullptr;
        }
        return count <= self.graphicsStamps.size() ? self.graphicsStamps.data() : nullptr;
    }
    ProfileGpuTestOps ops()
    {
        ProfileGpuTestOps o;
        o.user    = this;
        o.stamp   = &FakeGpu::stamp;
        o.resolve = &FakeGpu::resolve;
        o.read    = &FakeGpu::read;
        return o;
    }
};

struct Shutdown
{
    ~Shutdown()
    {
        profileTimersShutdown();
    }
};

// Never dereferenced: the test ops replace every command-list call.
ID3D12GraphicsCommandList* fakeList(int& storage)
{
    return reinterpret_cast<ID3D12GraphicsCommandList*>(&storage);
}

const ProfileRange* findRange(const ProfileSnapshot& snap, const char* name)
{
    for (uint32_t i = 0; i < snap.rangeCount; ++i)
        if (std::strcmp(snap.ranges[i].name, name) == 0)
            return &snap.ranges[i];
    return nullptr;
}

void computePass(ID3D12GraphicsCommandList* compute, const char* name)
{
    profileCpuBegin(name, ProfileColor::Gtao);
    profileGpuBegin(compute, name, ProfileColor::Gtao);
    profileGpuEnd(compute);
    profileCpuEnd();
}

constexpr uint64_t kGraphicsHz = 1000000; // 1 tick = 1 us
constexpr uint64_t kComputeHz  = 2000000; // 1 tick = 0.5 us

} // namespace

TEST(ProfileCompute, ComputeScopeStampsTheComputeHeapAndUsesTheComputeClock)
{
    FakeGpu                 gpu;
    const ProfileGpuTestOps ops = gpu.ops();
    profileTimersInitForTest(&ops, kGraphicsHz, kComputeHz);
    const Shutdown shutdown;
    int            g = 0, c = 0;
    ID3D12GraphicsCommandList* graphics = fakeList(g);
    ID3D12GraphicsCommandList* compute  = fakeList(c);

    profileFrameBegin();
    profileTimersBeginFrame(1, graphics, compute);
    profileCpuBegin("Frame", ProfileColor::Frame);
    profileGpuBegin(graphics, "Frame", ProfileColor::Frame);
    computePass(compute, "GTAO.Produce");
    profileTimersResolveCompute(compute);
    profileGpuEnd(graphics);
    profileCpuEnd();
    profileTimersResolve(graphics);
    profileFrameEnd(0.016f);

    EXPECT_EQ(gpu.graphicsQueries, (std::vector<uint32_t>{ 0, 1 }));
    EXPECT_EQ(gpu.computeQueries, (std::vector<uint32_t>{ 0, 1 }));
    ASSERT_EQ(gpu.resolves.size(), 2u);
    EXPECT_EQ(gpu.resolves[0].queue, ProfileQueue::Compute);
    EXPECT_EQ(gpu.resolves[0].slot, 1u);
    EXPECT_EQ(gpu.resolves[0].first, 0u);
    EXPECT_EQ(gpu.resolves[0].count, 2u);
    EXPECT_EQ(gpu.resolves[1].queue, ProfileQueue::Graphics);

    gpu.graphicsStamps = { 1000, 11000 }; // 10 ms
    gpu.computeStamps  = { 500, 4500 };   // 4000 ticks: 2 ms on the compute clock, 4 on the graphics one
    profileTimersBeginFrame(1, nullptr);
    const ProfileSnapshot& snap  = profileSnapshot();
    const ProfileRange*    frame = findRange(snap, "Frame");
    const ProfileRange*    gtao  = findRange(snap, "GTAO.Produce");
    ASSERT_NE(frame, nullptr);
    ASSERT_NE(gtao, nullptr);
    EXPECT_EQ(gpu.computeReadCount, 2u);
    EXPECT_FALSE(frame->compute);
    EXPECT_TRUE(gtao->compute);
    EXPECT_NEAR(frame->gpuMs, 10.0f, 1.0e-4f);
    EXPECT_NEAR(gtao->gpuMs, 2.0f, 1.0e-4f);
    // The frame total stays graphics wall time.
    EXPECT_TRUE(snap.gpuValid);
    EXPECT_NEAR(snap.gpuMs, 10.0f, 1.0e-4f);
    EXPECT_TRUE(snap.computeValid);
    EXPECT_NEAR(snap.computeMs, 2.0f, 1.0e-4f);
}

TEST(ProfileCompute, EachComputePartResolvesOnlyItsOwnQueries)
{
    FakeGpu                 gpu;
    const ProfileGpuTestOps ops = gpu.ops();
    profileTimersInitForTest(&ops, kGraphicsHz, kComputeHz);
    const Shutdown shutdown;
    int            g = 0, c = 0;
    ID3D12GraphicsCommandList* graphics = fakeList(g);
    ID3D12GraphicsCommandList* compute  = fakeList(c);

    profileFrameBegin();
    profileTimersBeginFrame(0, graphics, compute);
    profileCpuBegin("Frame", ProfileColor::Frame);
    profileGpuBegin(graphics, "Frame", ProfileColor::Frame);
    computePass(compute, "Shadow Cull");
    profileTimersResolveCompute(compute); // part 1 closes at a signal
    profileTimersResolveCompute(compute); // nothing new: no second resolve
    computePass(compute, "GTAO.Produce");
    profileTimersResolveCompute(compute); // part 2
    profileGpuEnd(graphics);
    profileCpuEnd();
    profileTimersResolve(graphics);
    profileFrameEnd(0.016f);

    ASSERT_EQ(gpu.resolves.size(), 3u);
    EXPECT_EQ(gpu.resolves[0].first, 0u);
    EXPECT_EQ(gpu.resolves[0].count, 2u);
    EXPECT_EQ(gpu.resolves[1].queue, ProfileQueue::Compute);
    EXPECT_EQ(gpu.resolves[1].first, 2u);
    EXPECT_EQ(gpu.resolves[1].count, 2u);

    gpu.graphicsStamps = { 0, 8000 };
    gpu.computeStamps  = { 0, 2000, 3000, 9000 }; // 1 ms, then 3 ms
    profileTimersBeginFrame(0, nullptr);
    const ProfileSnapshot& snap = profileSnapshot();
    const ProfileRange*    cull = findRange(snap, "Shadow Cull");
    const ProfileRange*    gtao = findRange(snap, "GTAO.Produce");
    ASSERT_NE(cull, nullptr);
    ASSERT_NE(gtao, nullptr);
    EXPECT_NEAR(cull->gpuMs, 1.0f, 1.0e-4f);
    EXPECT_NEAR(gtao->gpuMs, 3.0f, 1.0e-4f);
    EXPECT_NEAR(snap.computeMs, 4.0f, 1.0e-4f);
    EXPECT_NEAR(snap.gpuMs, 8.0f, 1.0e-4f);
}

TEST(ProfileCompute, UnsupportedComputeTimestampsKeepNoGpuTimeAndGraphicsUnchanged)
{
    FakeGpu                 gpu;
    const ProfileGpuTestOps ops = gpu.ops();
    profileTimersInitForTest(&ops, kGraphicsHz, 0);
    const Shutdown shutdown;
    int            g = 0, c = 0;
    ID3D12GraphicsCommandList* graphics = fakeList(g);
    ID3D12GraphicsCommandList* compute  = fakeList(c);

    profileFrameBegin();
    profileTimersBeginFrame(0, graphics, compute);
    profileCpuBegin("Frame", ProfileColor::Frame);
    profileGpuBegin(graphics, "Frame", ProfileColor::Frame);
    computePass(compute, "GPU Particle Sim");
    profileTimersResolveCompute(compute);
    profileGpuEnd(graphics);
    profileCpuEnd();
    profileTimersResolve(graphics);
    profileFrameEnd(0.016f);

    EXPECT_TRUE(gpu.computeQueries.empty());
    EXPECT_EQ(gpu.graphicsQueries, (std::vector<uint32_t>{ 0, 1 }));
    ASSERT_EQ(gpu.resolves.size(), 1u);
    EXPECT_EQ(gpu.resolves[0].queue, ProfileQueue::Graphics);

    gpu.graphicsStamps = { 0, 5000 };
    profileTimersBeginFrame(0, nullptr);
    const ProfileSnapshot& snap = profileSnapshot();
    const ProfileRange*    sim  = findRange(snap, "GPU Particle Sim");
    ASSERT_NE(sim, nullptr);
    EXPECT_TRUE(sim->compute);
    EXPECT_LT(sim->gpuMs, 0.0f);
    EXPECT_FALSE(snap.computeValid);
    EXPECT_NEAR(snap.gpuMs, 5.0f, 1.0e-4f);
}

TEST(ProfileCompute, BusyTimeCountsOnlyOutermostTimedComputeRanges)
{
    ProfileRange ranges[5]{};
    ranges[0].depth = 0; // Frame (graphics)
    ranges[0].gpuMs = 10.0f;
    ranges[1].depth   = 1;
    ranges[1].compute = true;
    ranges[1].gpuMs   = 2.0f;
    ranges[2].depth   = 2; // nested in the first compute range
    ranges[2].compute = true;
    ranges[2].gpuMs   = 1.5f;
    ranges[3].depth   = 1;
    ranges[3].compute = true;
    ranges[3].gpuMs   = -1.0f; // untimed
    ranges[4].depth   = 1;
    ranges[4].compute = true;
    ranges[4].gpuMs   = 0.5f;
    bool valid = false;
    EXPECT_NEAR(profileComputeBusyMs(ranges, 5, valid), 2.5f, 1.0e-5f);
    EXPECT_TRUE(valid);
    EXPECT_NEAR(profileComputeBusyMs(ranges, 1, valid), 0.0f, 1.0e-6f);
    EXPECT_FALSE(valid);
}
