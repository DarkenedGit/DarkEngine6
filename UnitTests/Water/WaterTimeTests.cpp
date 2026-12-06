#include <gtest/gtest.h>

#include "Water/Water.h"

#include <cmath>
#include <limits>

using Dark::WaterWorld;

TEST(WaterTime, KeepsAdvancingAfterDaysOfTicks)
{
    WaterWorld water;
    // Six days in: a float clock that never wraps no longer moves for a 1/60 s step.
    water.setTime(6.0f * 86400.0f);
    const float before = water.time();
    water.tick(1.0f / 60.0f);
    EXPECT_GT(water.time(), before);
    EXPECT_NEAR(water.time() - before, 1.0f / 60.0f, 1.0e-3f);
    EXPECT_LT(water.time(), WaterWorld::kWaterTimePeriodSec);
}

TEST(WaterTime, StepsStayExactAcrossLongRuns)
{
    WaterWorld water;
    water.setTime(0.0f);
    const float dt = 1.0f / 60.0f;
    // 40 hours of frames.
    const int frames = 40 * 3600 * 60;
    for (int i = 0; i < frames; ++i)
        water.tick(dt);
    const double expected = std::fmod(static_cast<double>(frames) * static_cast<double>(dt), static_cast<double>(WaterWorld::kWaterTimePeriodSec));
    EXPECT_NEAR(water.time(), expected, 1.0e-3);
    EXPECT_GE(water.time(), 0.0f);
    EXPECT_LT(water.time(), WaterWorld::kWaterTimePeriodSec);
}

TEST(WaterTime, WrapHandlesNegativeAndNonFinite)
{
    const double period = WaterWorld::kWaterTimePeriodSec;
    EXPECT_DOUBLE_EQ(WaterWorld::wrapWaterTime(10.0), 10.0);
    EXPECT_DOUBLE_EQ(WaterWorld::wrapWaterTime(period + 1.0), 1.0);
    EXPECT_DOUBLE_EQ(WaterWorld::wrapWaterTime(-1.0), period - 1.0);
    EXPECT_LT(WaterWorld::wrapWaterTime(-1.0e-300), period);
    EXPECT_DOUBLE_EQ(WaterWorld::wrapWaterTime(std::numeric_limits<double>::quiet_NaN()), 0.0);
    EXPECT_DOUBLE_EQ(WaterWorld::wrapWaterTime(std::numeric_limits<double>::infinity()), 0.0);

    WaterWorld water;
    water.setTime(5.0f);
    water.tick(std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(water.time(), 5.0f);
}

TEST(WaterTime, FloatCastStaysInsideHalfOpenPeriod)
{
    WaterWorld water;
    water.setTime(4096.0f - 1.0f / 4096.0f);
    // The double clock is below the period, but its float cast rounds up to the period.
    water.tick(0.00015f);
    EXPECT_GE(water.time(), 0.0f);
    EXPECT_LT(water.time(), WaterWorld::kWaterTimePeriodSec);
}
