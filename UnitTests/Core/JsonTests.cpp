#include <gtest/gtest.h>

#include "Core/Json.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

using Dark::jsonIntOr;
using Dark::jsonFloatOr;
using Dark::readTextFileCapped;
using Dark::TextFileStatus;

namespace
{
    struct TextDir
    {
        std::filesystem::path path;

        explicit TextDir(const char* name) : path(std::filesystem::temp_directory_path() / name)
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
            std::filesystem::create_directories(path, ec);
        }
        ~TextDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
        std::filesystem::path write(const char* name, const std::string& bytes) const
        {
            const std::filesystem::path file = path / name;
            std::ofstream               out(file, std::ios::binary);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            return file;
        }
    };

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

// DE6-002: one capped reader for the JSON and text loaders.
TEST(Json, ReadTextFileCappedReturnsTheBytesUpToTheCap)
{
    const TextDir dir("de6_text_capped_ok");
    const std::string bytes = std::string("{\"a\":1}\r\n") + std::string(1, '\0') + "tail";
    std::string text = "stale";
    EXPECT_EQ(readTextFileCapped(dir.write("a.json", bytes), bytes.size(), text), TextFileStatus::Ok);
    EXPECT_EQ(text, bytes);

    std::string big(10000, 'x');
    EXPECT_EQ(readTextFileCapped(dir.write("big.json", big), big.size(), text), TextFileStatus::Ok);
    EXPECT_EQ(text, big);
}

TEST(Json, ReadTextFileCappedRejectsOneByteOverAndLeavesNoText)
{
    const TextDir dir("de6_text_capped_over");
    const std::string bytes(10001, 'x');
    std::string       text = "stale";
    EXPECT_EQ(readTextFileCapped(dir.write("a.json", bytes), bytes.size() - 1, text), TextFileStatus::TooLarge);
    EXPECT_TRUE(text.empty());
    EXPECT_EQ(readTextFileCapped(dir.write("a.json", bytes), 0, text), TextFileStatus::TooLarge);
    EXPECT_TRUE(text.empty());
}

TEST(Json, ReadTextFileCappedEmptyFileIsOkWithEmptyText)
{
    const TextDir dir("de6_text_capped_empty");
    std::string   text = "stale";
    EXPECT_EQ(readTextFileCapped(dir.write("empty.json", ""), 16, text), TextFileStatus::Ok);
    EXPECT_TRUE(text.empty());
    EXPECT_EQ(readTextFileCapped(dir.write("empty.json", ""), 0, text), TextFileStatus::Ok);
}

TEST(Json, ReadTextFileCappedNamesMissingEmptyAndDirectoryPaths)
{
    const TextDir dir("de6_text_capped_missing");
    std::string   text = "stale";
    EXPECT_EQ(readTextFileCapped(dir.path / "nope.json", 16, text), TextFileStatus::NotAFile);
    EXPECT_TRUE(text.empty());
    text = "stale";
    EXPECT_EQ(readTextFileCapped(std::filesystem::path(), 16, text), TextFileStatus::NotAFile);
    EXPECT_TRUE(text.empty());
    EXPECT_EQ(readTextFileCapped(dir.path, 16, text), TextFileStatus::NotAFile);
}

TEST(JsonThrow, ForcedParseErrorLogsAndAborts)
{
    // parse() throws by default; JSON_THROW_USER must log and abort instead of throwing.
    EXPECT_DEATH(
        {
            const nlohmann::json parsed = nlohmann::json::parse("{");
            (void)parsed;
        },
        "nlohmann json throw");
}
