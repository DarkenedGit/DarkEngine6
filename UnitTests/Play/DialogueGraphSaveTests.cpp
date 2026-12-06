#include "Play/DialogueGraphJson.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <algorithm>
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

TEST(DialogueGraphIds, NextFreeUsesEveryIdInTheGraph)
{
    DialogueGraphDef graph;
    graph.id = "gate";
    DialogueNode first;
    first.id = "hello";
    first.lines.push_back(DialogueLine{ "Lines1", "Hold.", false, {} });
    DialogueChoice choice;
    choice.id = "hello_c1";
    first.choices.push_back(choice);
    graph.nodes.push_back(first);
    DialogueNode second;
    second.id = "bye";
    graph.nodes.push_back(second);
    graph.refusal.push_back(DialogueLine{ "Refusal1", "No.", false, {} });
    graph.resume.push_back(DialogueLine{ "Resume1", "Back.", false, {} });

    const std::vector<std::string> used = usedDialogueIds(graph);
    // Add Lines on the second node must not reuse the first node's Lines1.
    EXPECT_EQ(nextFreeDialogueId("Lines", used), "Lines2");
    // Add choice must not reuse this node's existing choice, or a line/node id.
    EXPECT_EQ(nextFreeDialogueId("hello_c", used), "hello_c2");
    EXPECT_EQ(nextFreeDialogueId("bye_c", used), "bye_c1");
    EXPECT_EQ(nextFreeDialogueId("Refusal", used), "Refusal2");
    EXPECT_EQ(nextFreeDialogueId("node", used), "node1");
    // The graph id is not in the parser's unique set, so it does not block a matching prefix.
    EXPECT_TRUE(std::find(used.begin(), used.end(), "gate") == used.end());
}
