#include <gtest/gtest.h>

#include "AI/Motive.h"
#include "Core/Log.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Dark;
using namespace Dark::AI;

namespace
{
    // A content root under the temp dir with ai/motives.json and ai/personalities.json.
    struct TempRoot
    {
        std::filesystem::path root;

        explicit TempRoot(const char* name) : root(std::filesystem::temp_directory_path() / name)
        {
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
            std::filesystem::create_directories(root / "ai", ec);
        }
        ~TempRoot()
        {
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
        void write(const char* file, const std::string& text) const
        {
            std::ofstream out(root / "ai" / file, std::ios::binary | std::ios::trunc);
            out << text;
        }
    };

    const char* kGoodTuning = R"({"applyOutputs": true, "fleeEnter": 0.5})";
    const char* kGoodPeople = R"({"archetypes": {"guard": {"neuroticism": 0.2}, "guard_calm": {"neuroticism": -0.3}}})";
} // namespace

TEST(MotiveTables, BadFilesStillMarkReadyWithDefaults)
{
    const TempRoot temp("de6_motive_bad");
    temp.write("motives.json", "{not json");
    temp.write("personalities.json", "[]");

    MotiveTables tables;
    loadMotiveTables(tables, { temp.root });
    EXPECT_TRUE(tables.ready) << "a bad file must not make every later call retry the load";
    EXPECT_FALSE(tables.tuning.applyOutputs);
    EXPECT_NEAR(tables.tuning.fleeEnter, MotiveTuning{}.fleeEnter, 0.0f);
    ASSERT_EQ(tables.personalities.count, 1);
    TraitVector guard;
    EXPECT_TRUE(traitsForArchetype(tables.personalities, "guard", guard));
}

TEST(MotiveTables, MissingFilesStillMarkReady)
{
    MotiveTables tables;
    loadMotiveTables(tables, {});
    EXPECT_TRUE(tables.ready);
    EXPECT_EQ(tables.personalities.count, fallbackPersonalityCatalog().count);
}

TEST(MotiveTables, BadReloadKeepsLastGoodTables)
{
    const TempRoot temp("de6_motive_reload");
    temp.write("motives.json", kGoodTuning);
    temp.write("personalities.json", kGoodPeople);

    MotiveTables tables;
    loadMotiveTables(tables, { temp.root });
    ASSERT_TRUE(tables.tuning.applyOutputs);
    ASSERT_EQ(tables.personalities.count, 2);

    temp.write("motives.json", "{");
    temp.write("personalities.json", "{\"archetypes\": 3}");
    loadMotiveTables(tables, { temp.root });
    EXPECT_TRUE(tables.ready);
    EXPECT_TRUE(tables.tuning.applyOutputs);
    EXPECT_NEAR(tables.tuning.fleeEnter, 0.5f, 1.0e-6f);
    EXPECT_EQ(tables.personalities.count, 2);
}

TEST(MotiveTables, FirstRootWithTheFileWins)
{
    const TempRoot first("de6_motive_first");
    const TempRoot second("de6_motive_second");
    second.write("motives.json", kGoodTuning);
    second.write("personalities.json", kGoodPeople);

    MotiveTables tables;
    loadMotiveTables(tables, { first.root, second.root });
    EXPECT_TRUE(tables.tuning.applyOutputs);
    EXPECT_EQ(tables.personalities.count, 2);
}

namespace
{
    std::vector<std::string> g_motiveLog;

    void captureMotiveLog(LogLevel level, LogCategory, const char* message)
    {
        if (level >= LogLevel::Warn && message)
            g_motiveLog.emplace_back(message);
    }

    bool anyLogContains(const char* a, const char* b)
    {
        for (const std::string& line : g_motiveLog)
        {
            if (line.find(a) != std::string::npos && line.find(b) != std::string::npos)
                return true;
        }
        return false;
    }
} // namespace

TEST(MotiveTables, ReloadOfMissingFilesSaysTheLastGoodTablesAreKept)
{
    const TempRoot temp("de6_motive_missing_reload");
    temp.write("motives.json", kGoodTuning);
    temp.write("personalities.json", kGoodPeople);
    MotiveTables tables;
    loadMotiveTables(tables, { temp.root });
    ASSERT_EQ(tables.personalities.count, 2);

    std::error_code ec;
    std::filesystem::remove(temp.root / "ai" / "motives.json", ec);
    std::filesystem::remove(temp.root / "ai" / "personalities.json", ec);
    for (int pass = 0; pass < 2; ++pass)
    {
        g_motiveLog.clear();
        Log::addCapture(captureMotiveLog);
        loadMotiveTables(tables, { temp.root });
        Log::removeCapture(captureMotiveLog);
        EXPECT_TRUE(anyLogContains("motives.json", "keeping")) << "pass " << pass;
        EXPECT_TRUE(anyLogContains("personalities.json", "keeping")) << "pass " << pass;
        EXPECT_FALSE(anyLogContains("personalities.json", "zero guard")) << "pass " << pass;
    }
    EXPECT_TRUE(tables.tuning.applyOutputs);
    EXPECT_EQ(tables.personalities.count, 2);
}

TEST(MotiveTables, ReloadReadsTheAuthoringTreeNotTheBuildCopy)
{
    // repo/content is what the Editor's content poll watches; repo/build/bin/Debug/content is the
    // copy made at build time and is the first contentRootCandidates() entry.
    const std::filesystem::path repo = std::filesystem::temp_directory_path() / "de6_motive_authoring";
    std::error_code             ec;
    std::filesystem::remove_all(repo, ec);
    const std::filesystem::path exeDir = repo / "build" / "bin" / "Debug";
    std::filesystem::create_directories(exeDir / "content" / "ai", ec);
    std::filesystem::create_directories(repo / "content" / "ai", ec);
    {
        std::ofstream copy(exeDir / "content" / "ai" / "motives.json", std::ios::binary);
        copy << R"({"applyOutputs": false, "fleeEnter": 0.6})";
        std::ofstream authored(repo / "content" / "ai" / "motives.json", std::ios::binary);
        authored << R"({"applyOutputs": true, "fleeEnter": 0.4})";
    }

    MotiveTables tables;
    loadMotiveTables(tables, motiveReloadRoots(exeDir, exeDir));
    EXPECT_TRUE(tables.tuning.applyOutputs);
    EXPECT_NEAR(tables.tuning.fleeEnter, 0.4f, 1.0e-6f);

    std::filesystem::remove_all(repo, ec);
}
