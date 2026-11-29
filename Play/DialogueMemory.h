#pragma once

#include "ECS/Persist.h"
#include "Play/DialogueGraph.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Dark
{

    class World;

    struct DialogueLineMemory
    {
        std::vector<std::string> onceHeard;
        std::vector<std::string> cycleHeard;
        uint32_t                 rng = 0x9E3779B9u;
    };

    enum class DialoguePending : uint8_t
    {
        Line,
        Choice
    };

    struct DialogueBookmark
    {
        bool             valid   = false;
        std::string      graphId;
        std::string      nodeId;
        DialoguePending  pending = DialoguePending::Line;
    };

    struct DialogueMemoryComponent
    {
        static constexpr const char* kTypeName    = "DialogueMemory";
        static constexpr uint16_t    kSaveVersion = 1;
        static const PersistFns      kPersist;

        DialogueLineMemory lines;
        DialogueBookmark   bookmark;
    };

    enum class DialogueEntryKind : uint8_t
    {
        Missing,
        Refusal,
        Resume,
        Greeting
    };

    const DialogueLine* pickDialogueLine(DialogueLineMemory& memory, const std::vector<DialogueLine>& bank);
    const DialogueLine* pickDialogueLine(DialogueLineMemory& memory, const std::vector<DialogueLine>& bank, uint32_t tagMask, bool preferDuty,
                                         std::string_view graphId = {});
    bool                dialogueHeard(const DialogueLineMemory& memory, const std::string& id);
    void                rememberDialogueLine(DialogueLineMemory& memory, const DialogueLine& line);
    void                rememberDialogueChoice(DialogueLineMemory& memory, const std::string& choiceId);

    // Drops resume bookmarks and heard lines. The component stays so a later talk can record again.
    void clearDialogueMemory(World& world);

    DialogueEntryKind chooseDialogueEntry(bool graphOk, bool dead, bool alert, bool inCombat, bool bookmarkMatches);

} // namespace Dark
