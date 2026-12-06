#include <gtest/gtest.h>

#include "Save/ProgressComponents.h"
#include "Save/SaveJson.h"

#include "third_party/nlohmann/json.hpp"

using namespace Dark;

TEST(AiClockSave, RoundTripKeepsPrecisionPastFloatRange)
{
    AiClockComponent comp;
    comp.time          = 1234567.890625;
    comp.packAttackGap = 0.5f;

    nlohmann::ordered_json obj = nlohmann::ordered_json::object();
    Save::SaveWriter       out(obj, nullptr);
    AiClockComponent::kPersist.capture(&comp, &out);
    ASSERT_TRUE(out.ok());
    ASSERT_TRUE(obj.contains("time"));
    EXPECT_TRUE(obj["time"].is_number());

    AiClockComponent back;
    Save::SaveReader in(obj, nullptr);
    AiClockComponent::kPersist.apply(&back, &in, AiClockComponent::kSaveVersion);
    EXPECT_FALSE(in.failed());
    EXPECT_EQ(back.time, 1234567.890625);
    EXPECT_NEAR(back.packAttackGap, 0.5f, 1.0e-6f);
}

TEST(AiClockSave, LoadsTheNumberAFloatClockWrote)
{
    nlohmann::ordered_json obj = nlohmann::ordered_json::object();
    Save::SaveWriter       out(obj, nullptr);
    out.f32("time", 12.5f);
    out.f32("packAttackGap", 0.25f);

    AiClockComponent back;
    Save::SaveReader in(obj, nullptr);
    AiClockComponent::kPersist.apply(&back, &in, AiClockComponent::kSaveVersion);
    EXPECT_FALSE(in.failed());
    EXPECT_EQ(back.time, 12.5);
}

TEST(AiClockSave, RejectsNegativeAndWrongTypes)
{
    const nlohmann::ordered_json bad[] = { nlohmann::ordered_json{ { "time", -1.0 } }, nlohmann::ordered_json{ { "time", "late" } }, nlohmann::ordered_json{ { "time", 2.0e12 } } };
    for (const auto& obj : bad)
    {
        AiClockComponent kept;
        kept.time = 4.0;
        Save::SaveReader in(obj, nullptr);
        AiClockComponent::kPersist.apply(&kept, &in, AiClockComponent::kSaveVersion);
        EXPECT_TRUE(in.failed());
        EXPECT_EQ(kept.time, 4.0);
    }
}
