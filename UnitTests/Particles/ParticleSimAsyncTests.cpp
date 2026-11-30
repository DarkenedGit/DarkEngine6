#include <gtest/gtest.h>

#include "Particles/ParticleInputs.h"
#include "Render/FrameFeatures.h"
#include "Render/RenderGraph.h"

#include <string>
#include <vector>

// The GPU particle sim on the async compute queue (Particles/ParticleInputs.h): when it is planned,
// what the frame graph makes of ParticleSim and the depth copy on the async Sandbox list (the queue
// and scope, the wait for the graphics prologue, the compute-to-graphics wait in front of Particles
// and none in front of the G-buffer, the copy after the Game slot), and that a frame with async
// compute off or without last frame's copy adds none of it.

using namespace Dark;

namespace
{
    ID3D12Resource* fakeResource(uint32_t n)
    {
        return reinterpret_cast<ID3D12Resource*>(static_cast<uintptr_t>(0x6000 + n * 0x10));
    }

    Rg::TextureDesc absDesc(uint32_t format)
    {
        Rg::TextureDesc d;
        d.sizeMode = Rg::SizeMode::Absolute;
        d.width    = 320;
        d.height   = 180;
        d.format   = format;
        return d;
    }

    constexpr uint32_t kR32Typeless = 39; // DXGI_FORMAT_R32_TYPELESS
    constexpr uint32_t kR32Float    = 41; // DXGI_FORMAT_R32_FLOAT
    constexpr uint32_t kRgba16F     = 10; // DXGI_FORMAT_R16G16B16A16_FLOAT
    constexpr uint32_t kRgba8       = 28; // DXGI_FORMAT_R8G8B8A8_UNORM

    ParticlePoolBuffers poolBuffers(uint32_t base, bool children)
    {
        ParticlePoolBuffers b;
        b.write = { fakeResource(base), 64 * 256 };
        b.read  = { fakeResource(base + 1), 64 * 256 };
        if (children)
        {
            b.childWrite = { fakeResource(base + 2), 64 * 128 };
            b.childRead  = { fakeResource(base + 3), 64 * 128 };
            b.events     = { fakeResource(base + 4), 32 * 64 };
            b.counter    = { fakeResource(base + 5), 256 };
            b.childHead  = { fakeResource(base + 6), 256 };
        }
        return b;
    }

    // Frames on one graph (so the depth history carries over) with the Sandbox list: a G-buffer and a
    // Game stand-in writing depth, the hosts' ParticleSim and Particles entries, every other entry a
    // stub.
    struct SimFrames
    {
        Rg::RenderGraph  graph;
        FeatureFrame     features;
        ParticleSimFrame sim;
        bool             async     = true; // CompileOptions::asyncCompute and the async list
        bool             simulate  = true; // GPU emitters to step
        bool             camera    = true; // the copy's camera is known (cleared on a cut)
        bool             compiled  = false;
        bool             prevValid = false;
        std::string      scope;
        bool             simRan     = false;
        bool             drawRan    = false;
        bool             drawAttrib = false; // the draw got an attrib version: it declared the compute reads

        bool run()
        {
            uint32_t           count = 0;
            const FeaturePass* list  = sandboxFeatures(count, async);
            Rg::CompileOptions o;
            o.asyncCompute = async;
            graph.setOptions(o);
            graph.beginFrame(320, 180);
            features.begin(list, count);
            features.importResource(graph, RenderResource::Depth, fakeResource(1), absDesc(kR32Typeless));
            features.importResource(graph, RenderResource::Hdr, fakeResource(2), absDesc(kRgba16F));
            features.importResource(graph, RenderResource::Attrib, fakeResource(3), absDesc(kRgba8));

            // planFrame, as the hosts run it after requestHistories.
            sim = {};
            ParticleSimInputs in{ async, true, simulate, false };
            ParticleSimPlan   plan = planParticleSim(in);
            prevValid              = false;
            if (plan.history)
            {
                const Rg::HistoryPair pair = graph.history("ParticleDepth", absDesc(kR32Float));
                features.setHistory(RenderResource::ParticleDepthHistory, pair);
                prevValid       = pair.prev.valid();
                in.historyValid = prevValid && camera;
                plan            = planParticleSim(in);
            }
            const bool asyncPlanned = plan.async;
            simRan                  = false;
            drawRan                 = false;
            drawAttrib              = false;
            sim.plan.history        = plan.history;

            features.declare(PassId::ParticleSim,
                             [this, asyncPlanned](FeatureBuilder& b)
                             {
                                 if (!asyncPlanned)
                                     return;
                                 const ParticlePoolBuffers pools[] = { poolBuffers(10, false), poolBuffers(20, true) };
                                 if (!importParticlePools(b.graph(), pools, 2, sim.pools))
                                     return;
                                 sim.plan.async = true;
                                 if (!addParticleSimPass(b, sim,
                                                         [this](Rg::PassContext& c, const ParticleSimTargets&)
                                                         {
                                                             simRan = true;
                                                             scope  = c.scopeName() ? c.scopeName() : "";
                                                         }))
                                     sim.plan.async = false;
                             });
            const auto writeDepth = [](const char* name)
            {
                return [name](FeatureBuilder& b)
                {
                    const Rg::TextureHandle in = b.handle(RenderResource::Depth);
                    Rg::TextureHandle       out;
                    b.addPass<Rg::NoData>(name, [&](Rg::PassBuilder& pb, Rg::NoData&) { out = pb.write(in, Rg::Use::DepthWrite); }, [](Rg::PassContext&, const Rg::NoData&) {});
                    b.set(RenderResource::Depth, out);
                };
            };
            features.declare(PassId::GBuffer, writeDepth("GBuffer"));
            // The camouflage body draws into depth in the Game slot; the copy must see it.
            features.declare(PassId::Game, writeDepth("Game"));
            features.declare(PassId::Particles,
                             [this](FeatureBuilder& b)
                             {
                                 addParticleDepthCopyPass(b, sim.plan, [](Rg::PassContext&, const ParticleDepthCopyTargets&) {});
                                 // addParticlesPasses' declaration (its draw needs a Renderer).
                                 const bool async = sim.plan.async;
                                 addHdrDrawPass(
                                     b, "Particles", particlesUses(async),
                                     [this](Rg::PassContext&, const HdrDrawTargets& d)
                                     {
                                         drawRan    = true;
                                         drawAttrib = d.attrib.valid();
                                     },
                                     [this, async](Rg::PassBuilder& pb)
                                     {
                                         if (async)
                                             declareParticleDrawReads(pb, sim);
                                     });
                             });
            for (uint32_t i = 0; i < count; ++i)
            {
                const PassId id = list[i].id;
                if (!features.isSet(id))
                    features.set(id, [](Rg::PassContext&) {});
            }
            compiled = features.compileFrame(graph, "particle-sim");
            return compiled;
        }

        uint32_t find(const char* name) const
        {
            return graph.findPass(name);
        }

        bool waitsBefore(uint32_t pass, Rg::Queue signal) const
        {
            for (const Rg::SyncPoint& s : graph.syncPoints())
                if (s.beforePass == pass && s.signalQueue == signal)
                    return true;
            return false;
        }
    };
} // namespace

TEST(ParticleSimAsync, PlanNeedsAsyncComputeAReadyPipelineEmittersAndLastFramesCopy)
{
    EXPECT_FALSE(planParticleSim({ false, true, true, true }).history);
    EXPECT_FALSE(planParticleSim({ false, true, true, true }).async);
    EXPECT_FALSE(planParticleSim({ true, false, true, true }).history);
    EXPECT_FALSE(planParticleSim({ true, true, false, true }).history);

    // No copy yet (first frame, resize, camera cut): copy this frame, step inline.
    const ParticleSimPlan first = planParticleSim({ true, true, true, false });
    EXPECT_TRUE(first.history);
    EXPECT_FALSE(first.async);

    const ParticleSimPlan steady = planParticleSim({ true, true, true, true });
    EXPECT_TRUE(steady.history);
    EXPECT_TRUE(steady.async);
}

TEST(ParticleSimAsync, ImportFailsWithoutAPoolsParticleSlots)
{
    Rg::RenderGraph g;
    g.beginFrame(64, 64);
    std::vector<ParticlePoolHandles> out;
    ParticlePoolBuffers              pools[] = { poolBuffers(10, true), poolBuffers(20, false) };
    ASSERT_TRUE(importParticlePools(g, pools, 2, out));
    ASSERT_EQ(out.size(), 2u);
    EXPECT_TRUE(out[0].childHead.valid());
    EXPECT_FALSE(out[1].childWrite.valid());
    EXPECT_FALSE(out[1].events.valid());

    pools[1].read = {};
    EXPECT_FALSE(importParticlePools(g, pools, 2, out));
    EXPECT_TRUE(out.empty());
    EXPECT_FALSE(importParticlePools(g, pools, 0, out));
}

TEST(ParticleSimAsync, TheFirstFrameCopiesDepthAndStepsInline)
{
    SimFrames f;
    ASSERT_TRUE(f.run());
    EXPECT_FALSE(f.prevValid);
    EXPECT_FALSE(f.sim.plan.async);
    EXPECT_EQ(f.find("ParticleSim"), Rg::kNoPass);
    const uint32_t copy      = f.find("ParticleDepth.Copy");
    const uint32_t particles = f.find("Particles");
    ASSERT_NE(copy, Rg::kNoPass);
    ASSERT_NE(particles, Rg::kNoPass);
    // After the Game slot (a body drawn there is in the copy), ahead of the draw.
    EXPECT_LT(f.graph.passOrder(f.find("Game")), f.graph.passOrder(copy));
    EXPECT_LT(f.graph.passOrder(copy), f.graph.passOrder(particles));
    EXPECT_TRUE(f.graph.queueOrder(Rg::Queue::AsyncCompute).empty());
    // The inline sim reads depth and attrib from compute in Particles.
    ASSERT_TRUE(f.graph.execute());
    EXPECT_TRUE(f.drawRan);
    EXPECT_TRUE(f.drawAttrib);
}

TEST(ParticleSimAsync, WithLastFramesCopyTheSimOverlapsTheGBuffer)
{
    SimFrames f;
    ASSERT_TRUE(f.run());
    ASSERT_TRUE(f.graph.execute());
    ASSERT_TRUE(f.run());
    EXPECT_TRUE(f.features.orderOk());
    ASSERT_TRUE(f.prevValid);
    ASSERT_TRUE(f.sim.plan.async);
    const uint32_t simPass   = f.find("ParticleSim");
    const uint32_t gbuffer   = f.find("GBuffer");
    const uint32_t particles = f.find("Particles");
    ASSERT_NE(simPass, Rg::kNoPass);
    EXPECT_FALSE(f.graph.passCulled(simPass));
    EXPECT_EQ(f.graph.passQueue(simPass), Rg::Queue::AsyncCompute);
    EXPECT_EQ(f.graph.passQueue(particles), Rg::Queue::Graphics);

    // Last frame's graphics work on the copy and the pools is behind this frame's prologue.
    bool prologueWait = false;
    for (const Rg::SyncPoint& s : f.graph.syncPoints())
        prologueWait = prologueWait || (s.signalQueue == Rg::Queue::Graphics && s.afterPass == Rg::kPrologue && s.beforePass == simPass);
    EXPECT_TRUE(prologueWait);
    // Particles waits for the sim; the G-buffer does not.
    EXPECT_TRUE(f.waitsBefore(particles, Rg::Queue::AsyncCompute));
    EXPECT_FALSE(f.waitsBefore(gbuffer, Rg::Queue::AsyncCompute));
    EXPECT_TRUE(f.graph.happensBefore(simPass, particles));
    EXPECT_FALSE(f.graph.happensBefore(gbuffer, simPass));
    // The pools' buffers get no graphics barrier before the wait in front of Particles.
    for (const Rg::BarrierRec& r : f.graph.barriers())
    {
        const std::string name = f.graph.resourceInfo(r.resource).name;
        if (name.rfind("DE.ParticleSim.", 0) != 0 || r.queue != Rg::Queue::Graphics)
            continue;
        EXPECT_NE(r.placement, Rg::BarrierPlacement::Prologue) << name;
        if (r.pass < f.graph.passCount())
        {
            EXPECT_GE(f.graph.passOrder(r.pass), f.graph.passOrder(particles)) << name;
        }
    }
    // This frame's copy still runs for the next frame.
    EXPECT_NE(f.find("ParticleDepth.Copy"), Rg::kNoPass);

    ASSERT_TRUE(f.graph.execute());
    EXPECT_TRUE(f.simRan);
    EXPECT_EQ(f.scope, "GPU Particle Sim");
    // Particles only draws: no compute reads.
    EXPECT_TRUE(f.drawRan);
    EXPECT_FALSE(f.drawAttrib);
}

TEST(ParticleSimAsync, ACameraCutStepsInlineThatFrame)
{
    SimFrames f;
    ASSERT_TRUE(f.run());
    ASSERT_TRUE(f.graph.execute());
    f.camera = false;
    ASSERT_TRUE(f.run());
    EXPECT_TRUE(f.prevValid);
    EXPECT_FALSE(f.sim.plan.async);
    EXPECT_EQ(f.find("ParticleSim"), Rg::kNoPass);
    EXPECT_NE(f.find("ParticleDepth.Copy"), Rg::kNoPass);
}

TEST(ParticleSimAsync, AsyncComputeOffRequestsNoHistoryAndAddsNothing)
{
    SimFrames f;
    f.async = false;
    for (int frame = 0; frame < 2; ++frame)
    {
        ASSERT_TRUE(f.run());
        EXPECT_FALSE(f.sim.plan.history);
        EXPECT_EQ(f.find("ParticleSim"), Rg::kNoPass);
        EXPECT_EQ(f.find("ParticleDepth.Copy"), Rg::kNoPass);
        EXPECT_EQ(f.graph.historyCount(), 0u);
        EXPECT_TRUE(f.graph.syncPoints().empty());
        ASSERT_TRUE(f.graph.execute());
        EXPECT_FALSE(f.simRan);
        EXPECT_TRUE(f.drawAttrib);
    }
}

TEST(ParticleSimAsync, TheDrawDeclaresTheDefaultUsesWithoutTheAsyncSim)
{
    const HdrDrawUses inlineUses = particlesUses();
    EXPECT_TRUE(inlineUses.computeDepth);
    EXPECT_TRUE(inlineUses.computeAttrib);
    const HdrDrawUses drawOnly = particlesUses(true);
    EXPECT_FALSE(drawOnly.computeDepth);
    EXPECT_FALSE(drawOnly.computeAttrib);
}
