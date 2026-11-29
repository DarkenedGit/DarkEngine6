#pragma once

// ImGui motive HUD shared by Sandbox and Editor.
// Do not include this from a DarkEngine translation unit. Play/*.cpp is compiled into
// DarkEngine, and DarkEngine does not link Dear ImGui. UnitTests must not include it either.
//
// Reads MotiveComponent and MotiveComponent::last. Does not score. The cursor hit wins.
// The debug target is the fallback when the ray misses. Fear CC is a live status name,
// not the horror float. Horror has no stored age; the appraisal age is the 8s slot.

#include "AI/Motive.h"
#include "Combat/StatusEffectComponent.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/Ray3f.h"
#include "Weapons/HittableComponent.h"

#include <imgui.h>

#include <cstdio>

namespace Dark
{

    struct MotiveHudView
    {
        World*      world       = nullptr;
        Math::Ray3f cursorRay{};
        bool        useCursor   = false;
        Entity      debugTarget{};
    };

    inline void motiveHudAppendWord(char* buf, int cap, int& used, const char* word)
    {
        if (!buf || !word || word[0] == '\0' || cap <= 1 || used >= cap - 1)
            return;
        const int n = std::snprintf(buf + used, static_cast<size_t>(cap - used), "%s%s", used > 0 ? " " : "", word);
        if (n <= 0)
            return;
        used += n;
        if (used >= cap)
            used = cap - 1;
        buf[used] = '\0';
    }

    inline const char* motiveHudStatusName(Combat::StatusId id, const char* fallback)
    {
        const Combat::StatusDef* def = Combat::statusDef(id);
        if (def && def->name && def->name[0] != '\0')
            return def->name;
        return fallback;
    }

    inline void drawMotiveHud(const MotiveHudView& view)
    {
        if (!ImGui::CollapsingHeader("Motive##MotiveHud", ImGuiTreeNodeFlags_DefaultOpen))
            return;
        if (!view.world)
        {
            ImGui::TextDisabled("No world.");
            return;
        }

        World&      world = *view.world;
        Entity      guard{};
        const char* picked = nullptr;
        if (view.useCursor)
        {
            // Closest motive body along the ray. Hittable half extents, else a standing box.
            Entity best{};
            float  bestT = 1.0e30f;
            world.each<AI::MotiveComponent>([&](Entity e, AI::MotiveComponent&) {
                if (!world.alive(e))
                    return;
                const TransformComponent* xf = world.get<TransformComponent>(e);
                if (!xf)
                    return;
                Math::Vector3f half{ 0.4f, 0.9f, 0.4f };
                if (const HittableComponent* body = world.get<HittableComponent>(e))
                    half = body->halfExtents;
                const Math::Vector3f center{ xf->position.x, xf->position.y + half.y, xf->position.z };
                const Math::AABox3f  box = Math::AABox3f::FromCenterExtents(center, half);
                float                tMin = 0.0f;
                float                tMax = 0.0f;
                if (!view.cursorRay.IntersectAabb(box, tMin, tMax))
                    return;
                if (tMin < bestT)
                {
                    bestT = tMin;
                    best  = e;
                }
            });
            if (best.valid())
            {
                guard  = best;
                picked = "cursor";
            }
        }
        if (!guard.valid() && view.debugTarget.valid() && world.alive(view.debugTarget) && world.get<AI::MotiveComponent>(view.debugTarget) != nullptr)
        {
            guard  = view.debugTarget;
            picked = "debug target";
        }
        if (!guard.valid() || !picked)
        {
            ImGui::TextDisabled("No motive guard under the cursor.");
            if (view.debugTarget.valid())
                ImGui::TextDisabled("Debug target %u has no motive.", static_cast<unsigned>(view.debugTarget.id()));
            return;
        }

        const AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(guard);
        if (!motive)
            return;

        auto traitName = [](AI::TraitId id) -> const char* {
            switch (id)
            {
            case AI::TraitId::Openness:
                return "Openness";
            case AI::TraitId::Conscientiousness:
                return "Conscientiousness";
            case AI::TraitId::Extraversion:
                return "Extraversion";
            case AI::TraitId::Agreeableness:
                return "Agreeableness";
            case AI::TraitId::Neuroticism:
                return "Neuroticism";
            case AI::TraitId::Count:
                break;
            }
            return "?";
        };
        // Named HUD band from the design (low <= -0.35, high >= 0.35). Not a score weight.
        auto traitBand = [](float value) -> const char* {
            if (value >= 0.35f)
                return "high";
            if (value <= -0.35f)
                return "low";
            return "mid";
        };
        auto painBand = [](uint32_t tags) -> const char* {
            if (AI::motiveHasTag(tags, AI::MotiveTag::Crippled))
                return "crippled";
            if (AI::motiveHasTag(tags, AI::MotiveTag::Hurt))
                return "hurt";
            if (AI::motiveHasTag(tags, AI::MotiveTag::Sore))
                return "sore";
            return "none";
        };
        auto appraisalKind = [](AI::AppraisalKind kind) -> const char* {
            switch (kind)
            {
            case AI::AppraisalKind::None:
                return "none";
            case AI::AppraisalKind::Damage:
                return "damage";
            case AI::AppraisalKind::AllyDown:
                return "allyDown";
            case AI::AppraisalKind::BodyFound:
                return "bodyFound";
            case AI::AppraisalKind::SoundWeapon:
                return "soundWeapon";
            case AI::AppraisalKind::SoundImpact:
                return "soundImpact";
            case AI::AppraisalKind::SoundVoice:
                return "soundVoice";
            case AI::AppraisalKind::SeePlayer:
                return "seePlayer";
            case AI::AppraisalKind::LosePlayer:
                return "losePlayer";
            case AI::AppraisalKind::Dialogue:
                return "dialogue";
            case AI::AppraisalKind::Count:
                break;
            }
            return "none";
        };

        const char* tagName = "guard";
        if (const TagComponent* tag = world.get<TagComponent>(guard))
        {
            if (!tag->name.empty())
                tagName = tag->name.c_str();
        }
        ImGui::Text("%s  %u  %s  via %s", tagName, static_cast<unsigned>(guard.id()), motive->archetype.c_str(), picked);

        for (int i = 0; i < static_cast<int>(AI::TraitId::Count); ++i)
        {
            const auto  id    = static_cast<AI::TraitId>(i);
            const float value = motive->traits.v[i];
            ImGui::Text("%s  %.2f  %s", traitName(id), static_cast<double>(value), traitBand(value));
        }

        const AI::NeedVector& needs = motive->needs;
        const float           pain  = AI::painLevelFromInjury(needs.injury);
        ImGui::Text("Hunger  %.2f", static_cast<double>(needs.hunger));
        ImGui::Text("Fatigue  %.2f", static_cast<double>(needs.fatigue));
        ImGui::Text("Injury  %.2f   pain %.1f  %s", static_cast<double>(needs.injury), static_cast<double>(pain), painBand(motive->last.tags));
        ImGui::Text("Safety  %.2f", static_cast<double>(needs.safety));
        ImGui::Text("Squad  %.2f", static_cast<double>(needs.squad));
        ImGui::Text("Duty  %.2f", static_cast<double>(needs.duty));

        ImGui::Text("Horror  %.2f", static_cast<double>(motive->horror));
        for (int i = 0; i < AI::kHorrorLatchSlots; ++i)
        {
            const AI::HorrorLatch& latch = motive->horrorLatch[i];
            if (latch.source == 0 && !(latch.applied > 0.0f))
                continue;
            ImGui::Text("  latch %d  source %u  applied %.2f", i, static_cast<unsigned>(latch.source), static_cast<double>(latch.applied));
        }
        ImGui::TextDisabled("Horror is the decaying strain. It has no slot age. It is not Fear CC.");

        const AI::Appraisal* newest = nullptr;
        for (const AI::Appraisal& slot : motive->ring)
        {
            if (slot.kind == AI::AppraisalKind::None)
                continue;
            if (!newest || slot.age < newest->age)
                newest = &slot;
        }
        if (!newest)
        {
            ImGui::TextUnformatted("Appraisal  none");
        }
        else
        {
            ImGui::Text("Appraisal  %s  intensity %.2f  age %.2fs  source %u", appraisalKind(newest->kind), static_cast<double>(newest->intensity),
                        static_cast<double>(newest->age), static_cast<unsigned>(newest->source));
            ImGui::Text("  color  fear %.2f  anger %.2f  affiliation %.2f  duty %.2f", static_cast<double>(newest->color[static_cast<int>(AI::AffectId::Fear)]),
                        static_cast<double>(newest->color[static_cast<int>(AI::AffectId::Anger)]),
                        static_cast<double>(newest->color[static_cast<int>(AI::AffectId::Affiliation)]),
                        static_cast<double>(newest->color[static_cast<int>(AI::AffectId::Duty)]));
        }

        const AI::MotiveOutput& last = motive->last;
        ImGui::Text("fearScore  %.2f   outputs %s   %s", static_cast<double>(last.fearScore), last.apply ? "on" : "off", last.hardFlee ? "hardFlee" : "no flee");

        char tags[384];
        tags[0] = '\0';
        int tagUsed = 0;
        const struct
        {
            AI::MotiveTag tag;
            const char*   name;
        } tagNames[] = {
            { AI::MotiveTag::Open, "open" },
            { AI::MotiveTag::Closed, "closed" },
            { AI::MotiveTag::Duty, "duty" },
            { AI::MotiveTag::Slack, "slack" },
            { AI::MotiveTag::Talkative, "talkative" },
            { AI::MotiveTag::Terse, "terse" },
            { AI::MotiveTag::Kind, "kind" },
            { AI::MotiveTag::Harsh, "harsh" },
            { AI::MotiveTag::Shaken, "shaken" },
            { AI::MotiveTag::Steady, "steady" },
            { AI::MotiveTag::Sore, "sore" },
            { AI::MotiveTag::Hurt, "hurt" },
            { AI::MotiveTag::Crippled, "crippled" },
            { AI::MotiveTag::Bleeding, "bleeding" },
            { AI::MotiveTag::Poisoned, "poisoned" },
            { AI::MotiveTag::Burning, "burning" },
            { AI::MotiveTag::Limb, "limb" },
            { AI::MotiveTag::Feared, "feared" },
            { AI::MotiveTag::Shocked, "shocked" },
            { AI::MotiveTag::Hungry, "hungry" },
            { AI::MotiveTag::Tired, "tired" },
            { AI::MotiveTag::Horror, "horror" },
            { AI::MotiveTag::Afraid, "afraid" },
            { AI::MotiveTag::Squad, "squad" },
            { AI::MotiveTag::Acute, "acute" },
        };
        for (const auto& row : tagNames)
        {
            if (AI::motiveHasTag(last.tags, row.tag))
                motiveHudAppendWord(tags, static_cast<int>(sizeof(tags)), tagUsed, row.name);
        }
        ImGui::Text("Tags  %s", tags[0] != '\0' ? tags : "none");

        char live[192];
        live[0] = '\0';
        int liveUsed = 0;
        const Combat::StatusEffectComponent* status = world.get<Combat::StatusEffectComponent>(guard);
        const struct
        {
            Combat::StatusId id;
            const char*      fallback;
        } liveIds[] = {
            { Combat::StatusId::Bleed, "Bleed" },
            { Combat::StatusId::Poison, "Poison" },
            { Combat::StatusId::Ignite, "Ignite" },
            { Combat::StatusId::Fear, "Fear" },
            { Combat::StatusId::Shock, "Shock" },
        };
        for (const auto& row : liveIds)
        {
            char word[48];
            const bool on = status && status->has(row.id);
            if (on)
                std::snprintf(word, sizeof(word), "%s %.2fs", motiveHudStatusName(row.id, row.fallback), static_cast<double>(status->remaining(row.id)));
            else
                std::snprintf(word, sizeof(word), "%s off", motiveHudStatusName(row.id, row.fallback));
            motiveHudAppendWord(live, static_cast<int>(sizeof(live)), liveUsed, word);
        }
        ImGui::Text("Live  %s", live);
        ImGui::TextDisabled("Bleed, Poison, Ignite, Fear, and Shock are status names. Fear is the one-second CC.");

        ImGui::Text("delay %.2f  investigate %.2f  search %.2f  radius %.2f", static_cast<double>(last.soundDelayMul), static_cast<double>(last.investigateTimeMul),
                    static_cast<double>(last.searchTimeMul), static_cast<double>(last.searchRadiusMul));
        ImGui::Text("patrol %.2f  investigate pace %.2f  memory %.2f", static_cast<double>(last.patrolPaceMul), static_cast<double>(last.investigatePaceMul),
                    static_cast<double>(last.memoryMul));
        ImGui::Text("pause %.2f  gap %.2f  bark %.2f  cue %.2f", static_cast<double>(last.attackPauseMul), static_cast<double>(last.attackGapMul),
                    static_cast<double>(last.barkVolumeMul), static_cast<double>(last.cuePitchMul));
        ImGui::Text("pitch %+d  rate %+d  %s  %s  %s", last.pitchAdd, last.rateAdd, last.quietBark ? "quiet" : "speaks", last.assistNow ? "assist" : "no assist",
                    last.preferDuty ? "prefer duty" : "no duty tie");
    }

} // namespace Dark
