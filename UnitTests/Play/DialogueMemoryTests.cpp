#include "Play/DialogueMemory.h"

#include "AI/Motive.h"
#include "ECS/World.h"

#include <gtest/gtest.h>

using namespace Dark;

TEST(DialogueMemory, TwoSpeakersCycleIndependently)
{
    const std::vector<DialogueLine> bank = {
        { "a", "Alpha", false, {} },
        { "b", "Beta", false, {} },
    };
    DialogueLineMemory first;
    DialogueLineMemory second;
    second.rng = 99u;

    const DialogueLine* line = pickDialogueLine(first, bank);
    ASSERT_NE(line, nullptr);
    rememberDialogueLine(first, *line);
    EXPECT_EQ(first.cycleHeard.size(), 1u);
    EXPECT_TRUE(second.cycleHeard.empty());

    std::string last;
    for (int i = 0; i < 2; ++i)
    {
        const DialogueLine* picked = pickDialogueLine(first, bank);
        ASSERT_NE(picked, nullptr);
        last = picked->id;
        rememberDialogueLine(first, *picked);
    }
    const DialogueLine* skipped = pickDialogueLine(first, bank);
    ASSERT_NE(skipped, nullptr);
    EXPECT_NE(skipped->id, last);
}

TEST(DialogueMemory, EntryRouter)
{
    EXPECT_EQ(chooseDialogueEntry(false, false, false, false, true), DialogueEntryKind::Missing);
    EXPECT_EQ(chooseDialogueEntry(true, true, false, false, true), DialogueEntryKind::Refusal);
    EXPECT_EQ(chooseDialogueEntry(true, false, true, false, true), DialogueEntryKind::Refusal);
    EXPECT_EQ(chooseDialogueEntry(true, false, false, true, true), DialogueEntryKind::Refusal);
    EXPECT_EQ(chooseDialogueEntry(true, false, false, false, true), DialogueEntryKind::Resume);
    EXPECT_EQ(chooseDialogueEntry(true, false, false, false, false), DialogueEntryKind::Greeting);
}

TEST(DialogueMemory, ClearDropsBookmarkAndOnceLines)
{
    World world;
    const Entity npc = world.createEntity();
    DialogueMemoryComponent& memory = world.emplace<DialogueMemoryComponent>(npc);
    memory.bookmark.valid   = true;
    memory.bookmark.graphId = "hunter_gate";
    memory.bookmark.nodeId  = "gate";
    memory.bookmark.pending = DialoguePending::Choice;
    memory.lines.onceHeard.push_back("why_hunters");
    memory.lines.onceHeard.push_back("offer_file");
    memory.lines.cycleHeard.push_back("gate_hold");

    clearDialogueMemory(world);

    const DialogueMemoryComponent* after = world.get<DialogueMemoryComponent>(npc);
    ASSERT_NE(after, nullptr);
    EXPECT_FALSE(after->bookmark.valid);
    EXPECT_TRUE(after->bookmark.graphId.empty());
    EXPECT_TRUE(after->bookmark.nodeId.empty());
    EXPECT_TRUE(after->lines.onceHeard.empty());
    EXPECT_TRUE(after->lines.cycleHeard.empty());
}

TEST(DialogueMemory, OnceChoiceIsRememberedApartFromRepeatableLines)
{
    DialogueLineMemory memory;
    rememberDialogueChoice(memory, "ask");
    EXPECT_TRUE(dialogueHeard(memory, "ask"));
    DialogueLine repeat{ "hi", "Hello", false, {} };
    rememberDialogueLine(memory, repeat);
    EXPECT_FALSE(dialogueHeard(memory, "hi"));
    EXPECT_EQ(memory.cycleHeard.size(), 1u);
}

TEST(DialogueMemory, ZeroMaskMatchesTheOneArgumentRoll)
{
    const std::vector<DialogueLine> bank = {
        { "a", "Alpha", false, {} },
        { "b", "Beta", false, {} },
    };
    DialogueLineMemory plain;
    DialogueLineMemory masked;
    plain.rng = masked.rng = 0x9E3779B9u;
    const DialogueLine* a = pickDialogueLine(plain, bank);
    const DialogueLine* b = pickDialogueLine(masked, bank, 0, true, "gate");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(a->id, b->id);
    EXPECT_EQ(plain.rng, masked.rng);
}

TEST(DialogueMemory, TagMaskFallsBackAndPreferDutySkipsOnce)
{
    const uint32_t shaken = static_cast<uint32_t>(AI::MotiveTag::Shaken);
    const uint32_t duty = shaken | static_cast<uint32_t>(AI::MotiveTag::Duty);
    DialogueLine tagged;
    tagged.id = "shaken";
    tagged.text = "Easy.";
    tagged.tags = shaken;
    DialogueLine plain;
    plain.id = "plain";
    plain.text = "Hello.";
    const std::vector<DialogueLine> mixed = { plain, tagged };
    DialogueLineMemory memory;
    const DialogueLine* hit = pickDialogueLine(memory, mixed, shaken, false, "gate");
    ASSERT_NE(hit, nullptr);
    EXPECT_EQ(hit->id, "shaken");

    DialogueLineMemory untagged;
    const std::vector<DialogueLine> plainBank = { plain };
    const DialogueLine* fallback = pickDialogueLine(untagged, plainBank, static_cast<uint32_t>(AI::MotiveTag::Hungry), false, "gate");
    ASSERT_NE(fallback, nullptr);
    EXPECT_EQ(fallback->id, "plain");

    DialogueLine only;
    only.id = "duty-only";
    only.text = "Post.";
    only.tags = static_cast<uint32_t>(AI::MotiveTag::Duty);
    DialogueLineMemory full;
    const std::vector<DialogueLine> onlyBank = { only };
    const DialogueLine* open = pickDialogueLine(full, onlyBank, static_cast<uint32_t>(AI::MotiveTag::Hungry), false, "gate");
    ASSERT_NE(open, nullptr);
    EXPECT_EQ(open->id, "duty-only");

    DialogueLineMemory empty;
    EXPECT_EQ(pickDialogueLine(empty, {}, shaken, false, "gate"), nullptr);

    DialogueLine nonDuty;
    nonDuty.id = "soft";
    nonDuty.text = "Soft.";
    nonDuty.tags = shaken;
    DialogueLine onDuty;
    onDuty.id = "post";
    onDuty.text = "Post.";
    onDuty.tags = duty;
    const std::vector<DialogueLine> both = { nonDuty, onDuty };
    uint32_t seed = 1;
    for (; seed < 100000u; ++seed)
    {
        uint32_t rng = seed;
        rng = rng * 1664525u + 1013904223u;
        const float roll = static_cast<float>((rng >> 8) & 0xFFFFFFu) / 16777216.0f;
        if (static_cast<size_t>(roll * 2.0f) % 2u == 0u)
            break;
    }
    ASSERT_LT(seed, 100000u);
    DialogueLineMemory prefer;
    prefer.rng = seed;
    const DialogueLine* picked = pickDialogueLine(prefer, both, shaken, true, "gate");
    ASSERT_NE(picked, nullptr);
    EXPECT_EQ(picked->id, "post");
}
