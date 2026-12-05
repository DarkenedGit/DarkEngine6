#include <gtest/gtest.h>

#include "ContentDb/ContentDb.h"
#include "Core/ContentRoots.h"
#include "Core/Json.h"
#include "Scene/SceneFile.h"
#include "Scene/SceneTypes.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

using namespace Dark;

namespace fs = std::filesystem;
using json   = nlohmann::json;

namespace
{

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
        EXPECT_TRUE(original[key] == saved[key]) << key << " changed";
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

        EXPECT_TRUE(first == second) << file.filename().string() << " did not reach a fixed point";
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
