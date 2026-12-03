#include <gtest/gtest.h>

#include "Core/Json.h"

#include "third_party/nlohmann/json.hpp"

#include <cmath>
#include <string>

using Dark::jsonIntOr;
using Dark::jsonFloatOr;

namespace
{
    bool readInt(const char* text, int& out, std::string* error = nullptr)
    {
        const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
        return jsonIntOr(doc, "n", out, 7, "test", error);
    }
} // namespace

// DE6-001: casting a finite double outside int's range is undefined behavior, so it is rejected.
TEST(Json, IntOrRejectsNumbersOutsideIntRange)
{
    for (const char* text : { R"({"n": 1e20})", R"({"n": -1e20})", R"({"n": 2147483648})", R"({"n": -2147483649})", R"({"n": 9223372036854775807})" })
    {
        int         out = 0;
        std::string error;
        EXPECT_FALSE(readInt(text, out, &error)) << text;
        EXPECT_EQ(out, 7) << text;
        EXPECT_NE(error.find("int range"), std::string::npos) << text;
    }
}

TEST(Json, IntOrKeepsInRangeValues)
{
    int out = 0;
    EXPECT_TRUE(readInt(R"({"n": 2147483647})", out));
    EXPECT_EQ(out, 2147483647);
    EXPECT_TRUE(readInt(R"({"n": -2147483648})", out));
    EXPECT_EQ(out, -2147483648);
    EXPECT_TRUE(readInt(R"({"n": 2147483647.5})", out)); // truncates toward zero, as before
    EXPECT_EQ(out, 2147483647);
    EXPECT_TRUE(readInt(R"({"n": -2.9})", out));
    EXPECT_EQ(out, -2);
    EXPECT_TRUE(readInt(R"({"n": 3})", out));
    EXPECT_EQ(out, 3);
    EXPECT_TRUE(readInt(R"({})", out)); // missing: the fallback
    EXPECT_EQ(out, 7);
    EXPECT_FALSE(readInt(R"({"n": "3"})", out));
    EXPECT_EQ(out, 7);
}


namespace
{
    bool readFloat(const char* text, float& out, std::string* error = nullptr)
    {
        const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
        return jsonFloatOr(doc, "n", out, 0.5f, "test", error);
    }
} // namespace

// DE6-050: casting a finite double outside float's range is undefined, so it is rejected.
TEST(Json, FloatOrRejectsNumbersOutsideFloatRange)
{
    for (const char* text : { R"({"n": 1e300})", R"({"n": -1e300})", R"({"n": 3.5e38})", R"({"n": -3.5e38})" })
    {
        float       out = 0.0f;
        std::string error;
        EXPECT_FALSE(readFloat(text, out, &error)) << text;
        EXPECT_FLOAT_EQ(out, 0.5f) << text;
        EXPECT_NE(error.find("float range"), std::string::npos) << text;
    }
}

TEST(Json, FloatOrKeepsInRangeValues)
{
    float out = 0.0f;
    EXPECT_TRUE(readFloat(R"({"n": 1.25})", out));
    EXPECT_FLOAT_EQ(out, 1.25f);
    EXPECT_TRUE(readFloat(R"({"n": -3.402823466e38})", out)); // FLT_MAX
    EXPECT_TRUE(std::isfinite(out));
    EXPECT_TRUE(readFloat(R"({})", out));
    EXPECT_FLOAT_EQ(out, 0.5f);
    EXPECT_FALSE(readFloat(R"({"n": "1"})", out));
    EXPECT_FLOAT_EQ(out, 0.5f);
}
