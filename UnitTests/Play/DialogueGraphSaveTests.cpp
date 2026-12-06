#include "Play/DialogueGraphJson.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace Dark;

namespace
{
    const char* kSmallGraph = R"({
        "version": 1, "id": "gate", "entry": "hello",
        "nodes": [ { "id": "hello", "x": 0, "y": 0, "lines": [ { "id": "hi", "text": "Hold.", "once": false } ], "choices": [] } ]
    })";

    std::string slurp(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    struct TempDir
    {
        std::filesystem::path path;
        TempDir()
        {
            path = std::filesystem::temp_directory_path() / "de6_dialogue_save_tests";
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
            std::filesystem::create_directories(path, ec);
        }
        ~TempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    };
} // namespace

TEST(DialogueGraphSave, WritesParseableFileAndReplacesAnExistingOne)
{
    TempDir dir;
    DialogueGraphDef graph;
    ASSERT_TRUE(parseDialogueGraph(kSmallGraph, graph));
    const std::filesystem::path file = dir.path / "a.dlg.json";

    ASSERT_TRUE(saveDialogueGraphJsonFile(graph, file));
    graph.speaker = "Guard";
    ASSERT_TRUE(saveDialogueGraphJsonFile(graph, file));

    DialogueGraphDef back;
    ASSERT_TRUE(parseDialogueGraph(slurp(file), back));
    EXPECT_EQ(back.speaker, "Guard");
    EXPECT_FALSE(std::filesystem::exists(file.string() + ".tmp"));
}

TEST(DialogueGraphSave, SavingAnotherFileLeavesTheFirstUntouched)
{
    TempDir dir;
    DialogueGraphDef graph;
    ASSERT_TRUE(parseDialogueGraph(kSmallGraph, graph));
    const std::filesystem::path first  = dir.path / "first.dlg.json";
    const std::filesystem::path second = dir.path / "second.dlg.json";
    ASSERT_TRUE(saveDialogueGraphJsonFile(graph, first));
    const std::string firstText = slurp(first);

    graph.speaker = "Changed";
    ASSERT_TRUE(saveDialogueGraphJsonFile(graph, second));
    EXPECT_EQ(slurp(first), firstText);
}

TEST(DialogueGraphSave, EmptyPathFails)
{
    DialogueGraphDef graph;
    ASSERT_TRUE(parseDialogueGraph(kSmallGraph, graph));
    EXPECT_FALSE(saveDialogueGraphJsonFile(graph, std::filesystem::path()));
}

TEST(DialogueGraphIds, NextFreeIdSkipsUsedAndFillsGaps)
{
    EXPECT_EQ(nextFreeDialogueId("n_c", {}), "n_c1");
    EXPECT_EQ(nextFreeDialogueId("n_c", { "n_c1", "n_c2" }), "n_c3");
    // add, add, delete the first, add again: the old size+1 rule produced the duplicate "n_c2"
    EXPECT_EQ(nextFreeDialogueId("n_c", { "n_c2" }), "n_c1");
    EXPECT_EQ(nextFreeDialogueId("n_c", { "n_c1", "n_c3" }), "n_c2");
    EXPECT_EQ(nextFreeDialogueId("Lines", { "other", "Lines1" }), "Lines2");
}
