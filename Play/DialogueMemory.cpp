#include "Play/DialogueMemory.h"

#include "AI/Motive.h"
#include "Core/Log.h"
#include "ECS/World.h"

#include <algorithm>

namespace Dark
{
    namespace
    {
        bool containsId(const std::vector<std::string>& ids, const std::string& id)
        {
            return std::find(ids.begin(), ids.end(), id) != ids.end();
        }

        void pushId(std::vector<std::string>& ids, const std::string& id)
        {
            if (containsId(ids, id))
                return;
            if (ids.size() >= 128)
            {
                DE_LOG_WARN(LogCategory::AI, "Dialogue: heard-line cap reached, \"{}\" was not stored", id);
                return;
            }
            ids.push_back(id);
        }

        float random01(uint32_t& rng)
        {
            rng = rng * 1664525u + 1013904223u;
            return static_cast<float>((rng >> 8) & 0xFFFFFFu) / 16777216.0f;
        }

        bool inBank(const std::vector<DialogueLine>& bank, const std::string& id)
        {
            for (const DialogueLine& line : bank)
            {
                if (line.id == id)
                    return true;
            }
            return false;
        }

        void warnLineFallback(std::string_view graphId)
        {
            static std::string seen[32];
            static int         count = 0;
            for (int i = 0; i < count; ++i)
            {
                if (seen[i] == graphId)
                    return;
            }
            if (count < 32)
                seen[count++] = std::string(graphId);
            DE_LOG_WARN(LogCategory::AI, "Dialogue: no line matched motive tags in \"{}\"", graphId);
        }
    } // namespace

    bool dialogueHeard(const DialogueLineMemory& memory, const std::string& id)
    {
        return containsId(memory.onceHeard, id);
    }

    void rememberDialogueLine(DialogueLineMemory& memory, const DialogueLine& line)
    {
        if (line.once)
            pushId(memory.onceHeard, line.id);
        else
            pushId(memory.cycleHeard, line.id);
    }

    void rememberDialogueChoice(DialogueLineMemory& memory, const std::string& choiceId)
    {
        pushId(memory.onceHeard, choiceId);
    }

    const DialogueLine* pickDialogueLine(DialogueLineMemory& memory, const std::vector<DialogueLine>& bank)
    {
        return pickDialogueLine(memory, bank, 0, false);
    }

    const DialogueLine* pickDialogueLine(DialogueLineMemory& memory, const std::vector<DialogueLine>& bank, uint32_t tagMask, bool preferDuty, std::string_view graphId)
    {
        std::vector<const DialogueLine*> open;
        open.reserve(bank.size());
        for (const DialogueLine& line : bank)
        {
            if (line.once && containsId(memory.onceHeard, line.id))
                continue;
            if (!containsId(memory.cycleHeard, line.id))
                open.push_back(&line);
        }
        std::string previous;
        if (open.empty())
        {
            for (auto it = memory.cycleHeard.rbegin(); it != memory.cycleHeard.rend(); ++it)
            {
                if (inBank(bank, *it))
                {
                    previous = *it;
                    break;
                }
            }
            memory.cycleHeard.erase(std::remove_if(memory.cycleHeard.begin(), memory.cycleHeard.end(),
                                                   [&](const std::string& id) {
                                                       for (const DialogueLine& line : bank)
                                                       {
                                                           if (line.id == id && !line.once)
                                                               return true;
                                                       }
                                                       return false;
                                                   }),
                                    memory.cycleHeard.end());
            for (const DialogueLine& line : bank)
            {
                if (line.once && containsId(memory.onceHeard, line.id))
                    continue;
                open.push_back(&line);
            }
        }
        if (open.empty())
            return nullptr;

        const DialogueLine* filtered[AI::kMotiveSpeechCandidates];
        int                 filteredCount = 0;
        bool                useOpen       = tagMask == 0;
        if (tagMask != 0)
        {
            const DialogueLine* tagged[AI::kMotiveSpeechCandidates];
            const DialogueLine* plain[AI::kMotiveSpeechCandidates];
            int                 nTagged = 0;
            int                 nPlain  = 0;
            for (const DialogueLine* line : open)
            {
                if ((line->tags & tagMask) != 0u)
                {
                    if (nTagged < AI::kMotiveSpeechCandidates)
                        tagged[nTagged++] = line;
                }
                else if (line->tags == 0)
                {
                    if (nPlain < AI::kMotiveSpeechCandidates)
                        plain[nPlain++] = line;
                }
            }
            const DialogueLine* const* rows = nullptr;
            int                        n    = 0;
            if (nTagged > 0)
            {
                rows = tagged;
                n    = nTagged;
            }
            else if (nPlain > 0)
            {
                rows = plain;
                n    = nPlain;
            }
            else
            {
                warnLineFallback(graphId);
                useOpen = true;
            }
            if (!useOpen)
            {
                for (int i = 0; i < n; ++i)
                    filtered[i] = rows[i];
                filteredCount = n;
            }
        }

        const size_t n = useOpen ? open.size() : static_cast<size_t>(filteredCount);
        if (n == 0)
            return nullptr;
        size_t index = static_cast<size_t>(random01(memory.rng) * static_cast<float>(n)) % n;
        auto at = [&](size_t slot) -> const DialogueLine* {
            return useOpen ? open[slot] : filtered[slot];
        };
        if (n > 1 && at(index)->id == previous)
            index = (index + 1) % n;
        if (tagMask != 0 && preferDuty && n > 1)
        {
            bool hasDuty  = false;
            bool hasOther = false;
            for (size_t i = 0; i < n; ++i)
            {
                const bool duty = AI::motiveHasTag(at(i)->tags, AI::MotiveTag::Duty);
                hasDuty         = hasDuty || duty;
                hasOther        = hasOther || !duty;
            }
            if (hasDuty && hasOther && !AI::motiveHasTag(at(index)->tags, AI::MotiveTag::Duty))
                index = (index + 1) % n;
        }
        return at(index);
    }

    void clearDialogueMemory(World& world)
    {
        world.each<DialogueMemoryComponent>([](Entity, DialogueMemoryComponent& memory) { memory = {}; });
    }

    DialogueEntryKind chooseDialogueEntry(bool graphOk, bool dead, bool alert, bool inCombat, bool bookmarkMatches)
    {
        if (!graphOk)
            return DialogueEntryKind::Missing;
        if (dead || alert || inCombat)
            return DialogueEntryKind::Refusal;
        if (bookmarkMatches)
            return DialogueEntryKind::Resume;
        return DialogueEntryKind::Greeting;
    }

} // namespace Dark
