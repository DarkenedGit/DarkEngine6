#include <gtest/gtest.h>

// Includes json.hpp without Core/Json.h. The compiler forced-include of
// Core/JsonThrowConfig.h must still hook throws, or this test fails.
#include "third_party/nlohmann/json.hpp"

TEST(JsonThrow, DirectJsonHppIncludeStillAborts)
{
    EXPECT_DEATH(
        {
            const nlohmann::json parsed = nlohmann::json::parse("{");
            (void)parsed;
        },
        "nlohmann json throw");
}
