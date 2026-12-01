#include <gtest/gtest.h>

#include "AI/Motive.h"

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
