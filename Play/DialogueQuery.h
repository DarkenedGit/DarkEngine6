#pragma once

#include "Play/DialogueGraph.h"

namespace Dark
{

    class QuestRuntime;
    struct AiAgentComponent;
    struct DialogueFactsComponent;
    struct HealthComponent;
    struct InventoryComponent;

    namespace AI
    {
        struct MotiveComponent;
    }

    struct DialogueQueryView
    {
        const DialogueFactsComponent* facts        = nullptr;
        const InventoryComponent*     inventory    = nullptr;
        const HealthComponent*        playerHealth = nullptr;
        const HealthComponent*        npcHealth    = nullptr;
        const AiAgentComponent*       npc          = nullptr;
        const QuestRuntime*           quest        = nullptr;
        const AI::MotiveComponent*    motive       = nullptr;
    };

    // False hides the choice. Unknown ops are logged once on the graph.
    bool dialogueConditionPasses(const DialogueGraphDef& graph, const DialogueCondition& condition, const DialogueQueryView& view);

    // Unknown effects are skipped. A short give applies the remaining effects.
    // Every take is checked first. If the bag cannot cover them, no effect is applied.
    bool applyDialogueEffects(const DialogueGraphDef& graph, const std::vector<DialogueEffect>& effects, DialogueFactsComponent* facts,
                              InventoryComponent* inventory, QuestRuntime* quest);

} // namespace Dark
