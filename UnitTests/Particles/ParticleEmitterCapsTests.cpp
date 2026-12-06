#include <gtest/gtest.h>

#include "Particles/ParticleEmitter.h"
#include "Particles/ParticleTypes.h"

#include <chrono>
#include <cmath>
#include <limits>

using namespace Dark;

TEST(ParticleEmitterCaps, HugeLifetimeWithPrewarmReturns)
{
    ParticleEmitterDesc desc;
    desc.prewarm      = true;
    desc.lifetime     = { 2000000.0f, 2000000.0f };
    desc.maxParticles = 64;
    ParticleEmitter emitter;
    emitter.setDesc(desc);
    EXPECT_LE(emitter.desc().lifetime.max, kMaxParticleLifetime);
    const auto t0 = std::chrono::steady_clock::now();
    emitter.restart();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(ms, 2000.0);
    EXPECT_GT(emitter.aliveCount(), 0u);
}

TEST(ParticleEmitterCaps, PrewarmIsBoundedEvenWhenDescIsWrittenDirectly)
{
    ParticleEmitter emitter;
    emitter.setDesc(ParticleEmitterDesc{});
    emitter.desc().prewarm        = true;
    emitter.desc().lifetime       = { 1.0e7f, 1.0e7f };
    emitter.desc().maxParticles   = 64;
    const auto t0                 = std::chrono::steady_clock::now();
    emitter.restart();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(ms, 2000.0);
}

TEST(ParticleEmitterCaps, HugeEmissionRateSpawnsAtMostThePool)
{
    ParticleEmitterDesc desc;
    desc.emissionRate = 1.0e9f;
    desc.maxParticles = 256;
    desc.lifetime     = { 5.0f, 5.0f };
    ParticleEmitter emitter;
    emitter.setDesc(desc);
    EXPECT_LE(emitter.desc().emissionRate, kMaxEmissionRate);
    emitter.desc().emissionRate = 1.0e9f;
    emitter.play();
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 10; ++i)
        emitter.update(1.0f / 60.0f);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(ms, 500.0);
    EXPECT_LE(emitter.aliveCount(), 256u);
}

TEST(ParticleEmitterCaps, NonFiniteTimingFallsBackToDefaults)
{
    const float     nan = std::numeric_limits<float>::quiet_NaN();
    ParticleEmitterDesc desc;
    desc.lifetime        = { nan, std::numeric_limits<float>::infinity() };
    desc.emissionRate    = nan;
    desc.simulationSpeed = std::numeric_limits<float>::infinity();
    desc.duration        = -5.0f;
    ParticleEmitter emitter;
    emitter.setDesc(desc);
    const ParticleEmitterDesc defaults{};
    EXPECT_FLOAT_EQ(emitter.desc().lifetime.min, defaults.lifetime.min);
    EXPECT_FLOAT_EQ(emitter.desc().lifetime.max, defaults.lifetime.max);
    EXPECT_FLOAT_EQ(emitter.desc().emissionRate, defaults.emissionRate);
    EXPECT_FLOAT_EQ(emitter.desc().simulationSpeed, defaults.simulationSpeed);
    EXPECT_FLOAT_EQ(emitter.desc().duration, 0.0f);
}
