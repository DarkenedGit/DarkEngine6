#include <gtest/gtest.h>

#include "ContentDb/ContentDb.h"
#include "Core/ContentRoots.h"
#include "Core/Json.h"
#include "Scene/SceneFile.h"
#include "Scene/SceneTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

using namespace Dark;

namespace fs = std::filesystem;
using json   = nlohmann::json;

namespace
{

    struct JsonCompare
    {
        std::vector<std::string> mismatches;
        std::vector<std::string> tolerated;
        bool                     truncated = false;
    };

    std::string numberText(double value)
    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.9g", value);
        return buf;
    }

    std::string fieldPath(const std::string& parent, const std::string& child)
    {
        if (parent.empty())
            return child;
        return parent + "/" + child;
    }

    bool jsonNumber(const json& value, double& out)
    {
        if (const auto* asFloat = value.get_ptr<const json::number_float_t*>())
        {
            out = *asFloat;
            return true;
        }
        if (const auto* asInt = value.get_ptr<const json::number_integer_t*>())
        {
            out = static_cast<double>(*asInt);
            return true;
        }
        if (const auto* asUint = value.get_ptr<const json::number_unsigned_t*>())
        {
            out = static_cast<double>(*asUint);
            return true;
        }
        return false;
    }

    // Scene DTOs store float. JSON numbers that collapse to the same float32 are one field.
    bool sameFloatField(double left, double right)
    {
        if (!std::isfinite(left) || !std::isfinite(right))
            return false;
        return static_cast<float>(left) == static_cast<float>(right);
    }

    std::string jsonSnippet(const json& value)
    {
        if (const auto* text = value.get_ptr<const json::string_t*>())
        {
            if (text->size() <= 80)
                return *text;
            return text->substr(0, 80) + "...";
        }
        double number = 0.0;
        if (jsonNumber(value, number))
            return numberText(number);
        if (const auto* flag = value.get_ptr<const json::boolean_t*>())
            return *flag ? "true" : "false";
        return value.type_name();
    }

    void addMismatch(JsonCompare& diff, const std::string& text)
    {
        if (diff.mismatches.size() >= 8)
        {
            diff.truncated = true;
            return;
        }
        diff.mismatches.push_back(text);
    }

    void walkJson(const json& left, const json& right, const std::string& path, const char* leftName, const char* rightName, JsonCompare& diff)
    {
        double     leftNumber    = 0.0;
        double     rightNumber   = 0.0;
        const bool leftIsNumber  = jsonNumber(left, leftNumber);
        const bool rightIsNumber = jsonNumber(right, rightNumber);
        if (leftIsNumber || rightIsNumber)
        {
            const std::string field = path.empty() ? std::string("<root>") : path;
            if (!leftIsNumber || !rightIsNumber)
            {
                addMismatch(diff, field + " type " + left.type_name() + std::string(" vs ") + right.type_name());
                return;
            }
            if (leftNumber == rightNumber)
                return;
            if (sameFloatField(leftNumber, rightNumber))
            {
                diff.tolerated.push_back(field + " " + numberText(leftNumber) + " vs " + numberText(rightNumber));
                return;
            }
            addMismatch(diff, field + " " + numberText(leftNumber) + " vs " + numberText(rightNumber));
            return;
        }

        if (left.is_null() || right.is_null() || left.is_string() || right.is_string() || left.is_boolean() || right.is_boolean())
        {
            if (left != right)
            {
                const std::string field = path.empty() ? std::string("<root>") : path;
                addMismatch(diff, field + " " + jsonSnippet(left) + " vs " + jsonSnippet(right));
            }
            return;
        }

        if (left.is_array() && right.is_array())
        {
            if (left.size() != right.size())
            {
                const std::string field = path.empty() ? std::string("<root>") : path;
                addMismatch(diff, field + " array size " + std::to_string(left.size()) + " vs " + std::to_string(right.size()));
            }
            const size_t count = left.size() < right.size() ? left.size() : right.size();
            for (size_t i = 0; i < count; ++i)
                walkJson(left[i], right[i], fieldPath(path, std::to_string(i)), leftName, rightName, diff);
            return;
        }

        if (!left.is_object() || !right.is_object())
        {
            const std::string field = path.empty() ? std::string("<root>") : path;
            addMismatch(diff, field + " type " + left.type_name() + std::string(" vs ") + right.type_name());
            return;
        }

        for (auto it = left.begin(); it != left.end(); ++it)
        {
            const std::string child = fieldPath(path, it.key());
            const auto        found = right.find(it.key());
            if (found == right.end())
                addMismatch(diff, child + " missing in " + rightName);
            else
                walkJson(it.value(), found.value(), child, leftName, rightName, diff);
        }
        for (auto it = right.begin(); it != right.end(); ++it)
        {
            if (left.find(it.key()) == left.end())
                addMismatch(diff, fieldPath(path, it.key()) + " missing in " + leftName);
        }
    }

    JsonCompare compareJson(const json& left, const json& right, const char* leftName, const char* rightName)
    {
        JsonCompare diff;
        if (left == right)
            return diff;
        walkJson(left, right, {}, leftName, rightName, diff);
        if (diff.truncated)
            diff.mismatches.push_back("more differences omitted");
        return diff;
    }

    void reportTolerated(const std::string& scene, const JsonCompare& diff)
    {
        for (const std::string& field : diff.tolerated)
            std::cout << "SceneRoundTrip float tolerance: " << scene << " " << field << "\n";
    }

    std::string mismatchText(const JsonCompare& diff)
    {
        std::string text;
        for (const std::string& line : diff.mismatches)
        {
            text += "\n  ";
            text += line;
        }
        return text;
    }

    bool readText(const fs::path& path, std::string& text)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    }

    fs::path tempSceneFile(const std::string& name)
    {
        std::error_code ec;
        const fs::path  dir = fs::temp_directory_path(ec);
        if (ec || dir.empty())
            return {};
        return dir / name;
    }

    struct DeleteFile
    {
        fs::path path;
        ~DeleteFile()
        {
            if (path.empty())
                return;
            std::error_code ec;
            fs::remove(path, ec);
        }
    };

    fs::path scenePath(const std::string& name)
    {
        for (const fs::path& root : contentRootCandidates())
        {
            const fs::path  path = root / "scenes" / name;
            std::error_code ec;
            if (fs::is_regular_file(path, ec) && !ec)
                return path;
        }
        return {};
    }

    // *.height next to these documents is terrain, not a scene.
    std::vector<fs::path> contentSceneJsons()
    {
        std::vector<fs::path>    files;
        std::vector<std::string> seen;
        for (const fs::path& root : contentRootCandidates())
        {
            const fs::path  dir = root / "scenes";
            std::error_code ec;
            if (!fs::is_directory(dir, ec) || ec)
                continue;

            fs::directory_iterator it(dir, ec);
            if (ec)
                continue;
            const fs::directory_iterator end;
            while (it != end)
            {
                std::error_code fileEc;
                const bool      regular = it->is_regular_file(fileEc) && !fileEc;
                if (regular)
                {
                    const fs::path    path   = it->path();
                    const std::string name   = path.filename().string();
                    const bool        json   = path.extension() == ".json";
                    const bool        seenIt = std::find(seen.begin(), seen.end(), name) != seen.end();
                    if (json && !name.ends_with(".height") && !seenIt)
                    {
                        seen.push_back(name);
                        files.push_back(path);
                    }
                }
                it.increment(ec);
                if (ec)
                    break;
            }
        }
        std::sort(files.begin(), files.end(), [](const fs::path& left, const fs::path& right) { return left.filename().string() < right.filename().string(); });
        return files;
    }

    void expectSection(const json& original, const json& saved, const char* key)
    {
        if (!original.contains(key))
        {
            ADD_FAILURE() << key << " missing in stealth_test.json";
            return;
        }
        if (!saved.contains(key))
        {
            ADD_FAILURE() << key << " missing after the first save";
            return;
        }
        const JsonCompare diff = compareJson(original[key], saved[key], "file", "save");
        reportTolerated(std::string("stealth_test.json ") + key, diff);
        EXPECT_TRUE(diff.mismatches.empty()) << key << " changed" << mismatchText(diff);
    }

} // namespace

struct SceneRoundTrip : ::testing::Test
{
    void SetUp() override
    {
        if (!contentHasArchetype("core:cube"))
            ASSERT_TRUE(loadContentDatabase(nullptr));
    }
};

TEST_F(SceneRoundTrip, ContentScenesReachAFixedPoint)
{
    const std::vector<fs::path> files = contentSceneJsons();
    ASSERT_FALSE(files.empty()) << "no content/scenes/*.json via contentRootCandidates()";

    for (const fs::path& file : files)
    {
        SCOPED_TRACE(file.string());

        SceneFileData loaded;
        std::string   error;
        if (!loadSceneFromJson(file, loaded, &error))
        {
            ADD_FAILURE() << file.filename().string() << " first load failed: " << error;
            continue;
        }

        DeleteFile firstSave;
        DeleteFile secondSave;
        firstSave.path  = tempSceneFile("darkengine6_rt_s1_" + file.filename().string());
        secondSave.path = tempSceneFile("darkengine6_rt_s2_" + file.filename().string());
        if (firstSave.path.empty() || secondSave.path.empty())
        {
            ADD_FAILURE() << "temp directory unavailable";
            continue;
        }

        if (!saveSceneToJson(firstSave.path, loaded, &error))
        {
            ADD_FAILURE() << file.filename().string() << " first save failed: " << error;
            continue;
        }

        SceneFileData again;
        if (!loadSceneFromJson(firstSave.path, again, &error))
        {
            ADD_FAILURE() << file.filename().string() << " load of first save failed: " << error;
            continue;
        }
        if (!saveSceneToJson(secondSave.path, again, &error))
        {
            ADD_FAILURE() << file.filename().string() << " second save failed: " << error;
            continue;
        }

        std::string firstText;
        std::string secondText;
        if (!readText(firstSave.path, firstText) || !readText(secondSave.path, secondText))
        {
            ADD_FAILURE() << file.filename().string() << " failed to read a saved scene";
            continue;
        }

        const json first  = json::parse(firstText, nullptr, false);
        const json second = json::parse(secondText, nullptr, false);
        if (first.is_discarded() || second.is_discarded() || !first.is_object() || !second.is_object())
        {
            ADD_FAILURE() << file.filename().string() << " saved scene is not a JSON object";
            continue;
        }

        const JsonCompare diff = compareJson(first, second, "s1", "s2");
        reportTolerated(file.filename().string(), diff);
        EXPECT_TRUE(diff.mismatches.empty()) << file.filename().string() << " did not reach a fixed point" << mismatchText(diff);
    }
}

TEST_F(SceneRoundTrip, EngineSectionsSurviveRoundTrip)
{
    const fs::path path = scenePath("stealth_test.json");
    ASSERT_FALSE(path.empty()) << "stealth_test.json not found via contentRootCandidates()";

    std::string originalText;
    ASSERT_TRUE(readText(path, originalText)) << path.string();
    const json original = json::parse(originalText, nullptr, false);
    ASSERT_FALSE(original.is_discarded());
    ASSERT_TRUE(original.is_object());

    SceneFileData scene;
    std::string   error;
    ASSERT_TRUE(loadSceneFromJson(path, scene, &error)) << error;

    DeleteFile saved;
    saved.path = tempSceneFile("darkengine6_rt_stealth_sections.json");
    ASSERT_FALSE(saved.path.empty());
    ASSERT_TRUE(saveSceneToJson(saved.path, scene, &error)) << error;

    std::string savedText;
    ASSERT_TRUE(readText(saved.path, savedText));
    const json written = json::parse(savedText, nullptr, false);
    ASSERT_FALSE(written.is_discarded());
    ASSERT_TRUE(written.is_object());

    expectSection(original, written, "stealth");
    expectSection(original, written, "quest");
    expectSection(original, written, "buildings");
}

// This pins today's behavior: an unknown top-level key is dropped. P6 (scene v4 extensions) will change it on purpose. Update this test then, not before.
TEST_F(SceneRoundTrip, CharacterizationUnknownTopLevelKey)
{
    DeleteFile file;
    file.path = tempSceneFile("darkengine6_rt_unknown_top.json");
    ASSERT_FALSE(file.path.empty());
    {
        std::ofstream out(file.path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(static_cast<bool>(out));
        out << R"({
  "version": 3,
  "name": "unknown_top",
  "mode": "3d",
  "zzUnknown": {"a": 1},
  "objects": [{"archetype": "core:cube", "position": [0, 0, 0]}]
})";
    }

    SceneFileData scene;
    std::string   error;
    ASSERT_TRUE(loadSceneFromJson(file.path, scene, &error)) << error;
    ASSERT_TRUE(saveSceneToJson(file.path, scene, &error)) << error;

    std::string savedText;
    ASSERT_TRUE(readText(file.path, savedText));
    const json saved = json::parse(savedText, nullptr, false);
    ASSERT_FALSE(saved.is_discarded());
    ASSERT_TRUE(saved.is_object());
    EXPECT_FALSE(saved.contains("zzUnknown"));

    ASSERT_TRUE(saved.contains("name"));
    const auto* name = saved["name"].get_ptr<const json::string_t*>();
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(*name, "unknown_top");
    ASSERT_TRUE(saved.contains("objects"));
    EXPECT_TRUE(saved["objects"].is_array());
    EXPECT_EQ(saved["objects"].size(), 1u);
}

// This pins today's behavior. A bump is a deliberate act. See Scene/SceneTypes.h lines 21-23.
TEST_F(SceneRoundTrip, SceneVersionIsPinned)
{
    EXPECT_EQ(kSceneVersion, 3);
}
