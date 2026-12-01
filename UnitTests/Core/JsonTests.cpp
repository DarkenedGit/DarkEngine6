#include <gtest/gtest.h>

#include "Core/Json.h"

#include "third_party/nlohmann/json.hpp"

#include <string>

using Dark::jsonIntOr;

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
