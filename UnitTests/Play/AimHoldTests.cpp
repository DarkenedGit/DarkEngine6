#include <gtest/gtest.h>

#include "Play/AimHold.h"

#include <cmath>
#include <limits>

using namespace Dark;

TEST(AimHold, HoldDrainsOnDt)
{
    HoldState state;
    const HoldTuning tuning;
    bool sawHold = false;
    bool sawExhale = false;
    const float dt = 1.0f / 60.0f;
    for (int i = 0; i < 240; ++i)
    {
        const float before = state.meter;
        const HoldStep step = stepAimHold(state, tuning, true, dt);
        if (before > 0.0f && state.meter > 0.0f)
        {
            EXPECT_FLOAT_EQ(step.swayScale, tuning.swayScale);
            EXPECT_TRUE(state.holding);
            sawHold = true;
        }
        if (before > 0.0f && state.meter == 0.0f)
        {
            EXPECT_FLOAT_EQ(step.swayScale, tuning.exhaleScale);
            EXPECT_GT(state.exhale, 0.0f);
            EXPECT_FALSE(state.holding);
            sawExhale = true;
        }
    }
    EXPECT_TRUE(sawHold);
    EXPECT_TRUE(sawExhale);
    EXPECT_FLOAT_EQ(state.meter, 0.0f);

    HoldState mid;
    mid.meter = 0.5f;
    mid.holding = true;
    const HoldStep released = stepAimHold(mid, tuning, false, 0.1f);
    EXPECT_FALSE(mid.holding);
    EXPECT_FLOAT_EQ(mid.exhale, 0.0f);
    EXPECT_GT(mid.meter, 0.5f);
    EXPECT_FLOAT_EQ(released.swayScale, 1.0f);
}

TEST(AimHold, ExhaleThenRegen)
{
    HoldState state;
    state.meter = 0.0f;
    state.exhale = 1.2f;
    const HoldTuning tuning;
    float exhaled = 0.0f;
    while (state.exhale > 0.0f && exhaled < 3.0f)
    {
        const HoldStep step = stepAimHold(state, tuning, true, 1.0f / 60.0f);
        EXPECT_FLOAT_EQ(step.swayScale, tuning.exhaleScale);
        EXPECT_FALSE(state.holding);
        EXPECT_FLOAT_EQ(state.meter, 0.0f);
        exhaled += 1.0f / 60.0f;
    }
    EXPECT_NEAR(exhaled, tuning.exhaleSeconds, 0.02f);
    EXPECT_FLOAT_EQ(state.exhale, 0.0f);

    float filled = 0.0f;
    while (state.meter < 1.0f && filled < 4.0f)
    {
        const HoldStep step = stepAimHold(state, tuning, false, 0.01f);
        EXPECT_FALSE(state.holding);
        EXPECT_FLOAT_EQ(step.swayScale, 1.0f);
        filled += 0.01f;
    }
    EXPECT_FLOAT_EQ(state.meter, 1.0f);
    EXPECT_NEAR(filled, 1.0f / tuning.regenPerSecond, 0.02f);
}

TEST(AimHold, MinToStart)
{
    const HoldTuning tuning;
    HoldState low;
    low.meter = 0.2f;
    const HoldStep blocked = stepAimHold(low, tuning, true, 0.01f);
    EXPECT_FALSE(low.holding);
    EXPECT_FLOAT_EQ(blocked.swayScale, 1.0f);
    EXPECT_GT(low.meter, 0.2f);

    HoldState ready;
    ready.meter = 0.25f;
    const HoldStep started = stepAimHold(ready, tuning, true, 0.01f);
    EXPECT_TRUE(ready.holding);
    EXPECT_FLOAT_EQ(started.swayScale, tuning.swayScale);
    EXPECT_LT(ready.meter, 0.25f);
}

TEST(AimHold, ZeroDtIsIdle)
{
    const HoldTuning tuning;
    HoldState state;
    state.meter = 0.4f;
    state.exhale = 0.2f;
    state.holding = true;
    const HoldStep zero = stepAimHold(state, tuning, true, 0.0f);
    EXPECT_FLOAT_EQ(state.meter, 0.4f);
    EXPECT_FLOAT_EQ(state.exhale, 0.2f);
    EXPECT_TRUE(state.holding);
    EXPECT_FLOAT_EQ(zero.swayScale, tuning.exhaleScale);

    state.exhale = 0.0f;
    const HoldStep nan = stepAimHold(state, tuning, true, std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(state.meter, 0.4f);
    EXPECT_FLOAT_EQ(state.exhale, 0.0f);
    EXPECT_TRUE(state.holding);
    EXPECT_FLOAT_EQ(nan.swayScale, tuning.swayScale);
}

TEST(AimHold, ShowMeter)
{
    const HoldTuning tuning;
    HoldState full;
    const HoldStep idle = stepAimHold(full, tuning, false, 0.016f);
    EXPECT_FALSE(idle.showMeter);
    EXPECT_FLOAT_EQ(full.meter, 1.0f);

    HoldState partial;
    partial.meter = 0.5f;
    const HoldStep shown = stepAimHold(partial, tuning, false, 0.016f);
    EXPECT_TRUE(shown.showMeter);

    HoldState holding;
    const HoldStep held = stepAimHold(holding, tuning, true, 0.016f);
    EXPECT_TRUE(held.showMeter);
    EXPECT_TRUE(holding.holding);

    HoldState exhaling;
    exhaling.meter = 0.0f;
    exhaling.exhale = 0.3f;
    const HoldStep breath = stepAimHold(exhaling, tuning, false, 0.016f);
    EXPECT_TRUE(breath.showMeter);
}
