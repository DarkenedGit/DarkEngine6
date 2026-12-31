#include <gtest/gtest.h>

#include "Play/AimTuning.h"
#include "TestContentFile.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace Dark;

namespace
{
    bool readShipped(std::string& out)
    {
        const std::filesystem::path path = Dark::Test::findCheckedInContent("weapons/aim.json");
        if (path.empty())
            return false;
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        std::ostringstream ss;
        ss << in.rdbuf();
        out = ss.str();
        return !out.empty();
    }
}

TEST(AimTuning, ParsesRecoilAndView)
{
    std::string text;
    ASSERT_TRUE(readShipped(text));
    AimTuning shipped;
    std::string error;
    ASSERT_TRUE(parseAimTuning(text, shipped, &error));
    EXPECT_TRUE(error.empty());
    const AimTuning defaults;
    EXPECT_FLOAT_EQ(shipped.recoil.climbFraction, defaults.recoil.climbFraction);
    EXPECT_FLOAT_EQ(shipped.recoil.recoveryHalfLifeSeconds, defaults.recoil.recoveryHalfLifeSeconds);
    EXPECT_FLOAT_EQ(shipped.view.offsetFraction, defaults.view.offsetFraction);

    AimTuning missing;
    ASSERT_TRUE(parseAimTuning(R"({"version":1})", missing, nullptr));
    EXPECT_FLOAT_EQ(missing.recoil.climbFraction, defaults.recoil.climbFraction);
    EXPECT_FLOAT_EQ(missing.recoil.recoveryHalfLifeSeconds, defaults.recoil.recoveryHalfLifeSeconds);
    EXPECT_FLOAT_EQ(missing.view.offsetFraction, defaults.view.offsetFraction);

    AimTuning clamped;
    ASSERT_TRUE(parseAimTuning(R"({"recoil":{"climbFraction":2,"recoveryHalfLifeSeconds":0.001},"view":{"offsetFraction":2}})", clamped, nullptr));
    EXPECT_FLOAT_EQ(clamped.recoil.climbFraction, 1.0f);
    EXPECT_FLOAT_EQ(clamped.recoil.recoveryHalfLifeSeconds, defaults.recoil.recoveryHalfLifeSeconds);
    EXPECT_FLOAT_EQ(clamped.view.offsetFraction, 1.0f);

    AimTuning kept;
    kept.recoil.climbFraction = 0.4f;
    EXPECT_FALSE(parseAimTuning("[]", kept, nullptr));
    EXPECT_FLOAT_EQ(kept.recoil.climbFraction, 0.4f);
}

TEST(AimTuning, ParsesSway)
{
    std::string text;
    ASSERT_TRUE(readShipped(text));
    AimTuning shipped;
    ASSERT_TRUE(parseAimTuning(text, shipped, nullptr));
    const SwayTuning defaults;
    EXPECT_FLOAT_EQ(shipped.sway.ampYawDeg, defaults.ampYawDeg);
    EXPECT_FLOAT_EQ(shipped.sway.ampPitchDeg, defaults.ampPitchDeg);
    EXPECT_FLOAT_EQ(shipped.sway.freqHz, defaults.freqHz);
    EXPECT_EQ(shipped.sway.octaves, defaults.octaves);
    EXPECT_FLOAT_EQ(shipped.sway.breathHz, defaults.breathHz);
    EXPECT_FLOAT_EQ(shipped.sway.breathAmpDeg, defaults.breathAmpDeg);
    EXPECT_FLOAT_EQ(shipped.sway.adsScale, defaults.adsScale);

    AimTuning bad;
    ASSERT_TRUE(parseAimTuning(R"({"sway":{"ampYawDeg":-1}})", bad, nullptr));
    EXPECT_FLOAT_EQ(bad.sway.ampYawDeg, defaults.ampYawDeg);
}

TEST(AimTuning, ParsesSwing)
{
    std::string text;
    ASSERT_TRUE(readShipped(text));
    AimTuning shipped;
    ASSERT_TRUE(parseAimTuning(text, shipped, nullptr));
    const SwingTuning defaults;
    EXPECT_FLOAT_EQ(shipped.swing.yawDeg, defaults.yawDeg);
    EXPECT_FLOAT_EQ(shipped.swing.pitchDeg, defaults.pitchDeg);
    EXPECT_FLOAT_EQ(shipped.swing.yawSpeed, defaults.yawSpeed);
    EXPECT_FLOAT_EQ(shipped.swing.adsScale, defaults.adsScale);

    AimTuning bad;
    ASSERT_TRUE(parseAimTuning(R"({"swing":{"yawDeg":-1}})", bad, nullptr));
    EXPECT_FLOAT_EQ(bad.swing.yawDeg, defaults.yawDeg);
}

TEST(AimTuning, ParsesStance)
{
    std::string text;
    ASSERT_TRUE(readShipped(text));
    AimTuning shipped;
    ASSERT_TRUE(parseAimTuning(text, shipped, nullptr));
    const StanceTuning defaults;
    EXPECT_FLOAT_EQ(shipped.stance.still, defaults.still);
    EXPECT_FLOAT_EQ(shipped.stance.walk, defaults.walk);
    EXPECT_FLOAT_EQ(shipped.stance.run, defaults.run);
    EXPECT_FLOAT_EQ(shipped.stance.crouch, defaults.crouch);
    EXPECT_FLOAT_EQ(shipped.stance.air, defaults.air);

    AimTuning high;
    ASSERT_TRUE(parseAimTuning(R"({"stance":{"run":9}})", high, nullptr));
    EXPECT_FLOAT_EQ(high.stance.run, 3.0f);
    EXPECT_FLOAT_EQ(high.stance.still, defaults.still);
}

TEST(AimTuning, ParsesHold)
{
    std::string text;
    ASSERT_TRUE(readShipped(text));
    AimTuning shipped;
    ASSERT_TRUE(parseAimTuning(text, shipped, nullptr));
    const HoldTuning defaults;
    EXPECT_FLOAT_EQ(shipped.hold.seconds, defaults.seconds);
    EXPECT_FLOAT_EQ(shipped.hold.swayScale, defaults.swayScale);
    EXPECT_FLOAT_EQ(shipped.hold.exhaleSeconds, defaults.exhaleSeconds);
    EXPECT_FLOAT_EQ(shipped.hold.exhaleScale, defaults.exhaleScale);
    EXPECT_FLOAT_EQ(shipped.hold.regenPerSecond, defaults.regenPerSecond);
    EXPECT_FLOAT_EQ(shipped.hold.minToStart, defaults.minToStart);

    AimTuning bad;
    ASSERT_TRUE(parseAimTuning(R"({"hold":{"seconds":-2}})", bad, nullptr));
    EXPECT_FLOAT_EQ(bad.hold.seconds, 4.0f);
}
