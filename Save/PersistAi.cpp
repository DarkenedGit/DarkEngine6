#include "AI/AiComponents.h"
#include "AI/Motive.h"
#include "Core/Log.h"
#include "AI/WolfApproach.h"
#include "ECS/World.h"
#include "Save/SaveBinding.h"
#include "Save/SaveJson.h"
#include "Save/SaveTypes.h"

#include <string>
#include <vector>

namespace Dark
{
        const char* stalkName(AI::WolfStalk stalk)
        {
            switch (stalk)
            {
            case AI::WolfStalk::Inactive: return "Inactive";
            case AI::WolfStalk::BackOff:  return "BackOff";
            case AI::WolfStalk::Flank:    return "Flank";
            case AI::WolfStalk::Commit:   return "Commit";
            }
            return "Inactive";
        }

        const char* sideName(AI::WolfApproachSide side)
        {
            switch (side)
            {
            case AI::WolfApproachSide::Left:   return "Left";
            case AI::WolfApproachSide::Right:  return "Right";
            case AI::WolfApproachSide::Behind: return "Behind";
            }
            return "Behind";
        }

        bool stalkFromName(std::string_view name, AI::WolfStalk& out)
        {
            for (int i = 0; i <= static_cast<int>(AI::WolfStalk::Commit); ++i)
            {
                const auto stalk = static_cast<AI::WolfStalk>(i);
                if (name == stalkName(stalk))
                {
                    out = stalk;
                    return true;
                }
            }
            return false;
        }

        bool sideFromName(std::string_view name, AI::WolfApproachSide& out)
        {
            for (int i = 0; i <= static_cast<int>(AI::WolfApproachSide::Behind); ++i)
            {
                const auto side = static_cast<AI::WolfApproachSide>(i);
                if (name == sideName(side))
                {
                    out = side;
                    return true;
                }
            }
            return false;
        }

        using Save::SaveReader;
        using Save::SaveWriter;

        void captureAgent(const void* component, void* writer)
        {
            const auto& agent = *static_cast<const AiAgentComponent*>(component);
            auto&       out   = *static_cast<SaveWriter*>(writer);
            out.vec3("forward", agent.forward);
            out.vec3("planarVelocity", agent.planarVelocity);
            out.vec3("lastSeen", agent.lastSeen);
            out.vec3("wanderDest", agent.wanderDest);
            out.vec3("helpPos", agent.helpPos);
            out.f32("deadFor", agent.deadFor);
            out.f32("assistLeft", agent.assistLeft);
            out.f32("fleeLeft", agent.fleeLeft);
            out.f32("attackGap", agent.attackGap);
            out.f32("attackPause", agent.attackPause);
            out.f32("repositionLeft", agent.repositionLeft);
            out.f32("meleeWindup", agent.meleeWindup);
            out.i32("attackChain", agent.attackChain);
            out.i32("lastAttack", agent.lastAttack);
            out.i32("meleeAttack", agent.meleeAttack);
            out.boolean("preferOtherAttack", agent.preferOtherAttack);
            out.boolean("givenUp", agent.givenUp);
            out.vec3("repositionDest", agent.repositionDest);
            out.boolean("hasLastSeen", agent.hasLastSeen);
            out.string("stalk", stalkName(agent.stalk));
            out.string("stalkSide", sideName(agent.stalkSide));
            out.vec3("stalkDest", agent.stalkDest);
            out.f32("stalkLeft", agent.stalkLeft);
            out.boolean("hasHome", agent.hasHome);
            out.vec3("home", agent.home);
        }

        void applyAgent(void* component, void* reader, uint16_t)
        {
            auto& agent = *static_cast<AiAgentComponent*>(component);
            auto& in    = *static_cast<SaveReader*>(reader);
            AiAgentComponent next = agent;
            std::string stalk = stalkName(agent.stalk);
            std::string side = sideName(agent.stalkSide);
            if (!in.vec3("forward", next.forward, Save::kMaxAbsPosition) || !in.vec3("planarVelocity", next.planarVelocity, Save::kMaxAbsPosition) || !in.vec3("lastSeen", next.lastSeen, Save::kMaxAbsPosition) || !in.vec3("wanderDest", next.wanderDest, Save::kMaxAbsPosition) || !in.vec3("helpPos", next.helpPos, Save::kMaxAbsPosition))
                return;
            if (!in.f32("deadFor", next.deadFor, 0.0f, Save::kMaxTimerSeconds) || !in.f32("assistLeft", next.assistLeft, 0.0f, Save::kMaxTimerSeconds) || !in.f32("fleeLeft", next.fleeLeft, 0.0f, Save::kMaxTimerSeconds) || !in.f32("attackGap", next.attackGap, 0.0f, Save::kMaxTimerSeconds) || !in.f32("attackPause", next.attackPause, 0.0f, Save::kMaxTimerSeconds))
                return;
            if (!in.f32("repositionLeft", next.repositionLeft, 0.0f, Save::kMaxTimerSeconds) || !in.f32("meleeWindup", next.meleeWindup, 0.0f, Save::kMaxTimerSeconds))
                return;
            if (!in.i32("attackChain", next.attackChain, 0, 16) || !in.i32("lastAttack", next.lastAttack, -8, 64) || !in.i32("meleeAttack", next.meleeAttack, -8, 64))
                return;
            if (!in.boolean("preferOtherAttack", next.preferOtherAttack) || !in.boolean("givenUp", next.givenUp) || !in.vec3("repositionDest", next.repositionDest, Save::kMaxAbsPosition) || !in.boolean("hasLastSeen", next.hasLastSeen))
                return;
            if (!in.string("stalk", stalk, 32) || !in.string("stalkSide", side, 32) || !in.vec3("stalkDest", next.stalkDest, Save::kMaxAbsPosition) || !in.f32("stalkLeft", next.stalkLeft, 0.0f, Save::kMaxTimerSeconds))
                return;
            if (!in.boolean("hasHome", next.hasHome) || !in.vec3("home", next.home, Save::kMaxAbsPosition))
                return;
            if (!stalkFromName(stalk, next.stalk))
            {
                DE_LOG_WARN("Save: unknown wolf stalk '{}'", stalk);
                next.stalk = agent.stalk;
            }
            if (!sideFromName(side, next.stalkSide))
            {
                DE_LOG_WARN("Save: unknown wolf side '{}'", side);
                next.stalkSide = agent.stalkSide;
            }
            next.footstepAcc = agent.footstepAcc;
            agent = next;
        }

        bool includeBrain(const void* component)
        {
            return static_cast<const BrainComponent*>(component)->brain != nullptr;
        }

        struct HistoryItem
        {
            std::string composite;
            std::string shallow;
            std::vector<std::string> deep;
        };

        struct HistoryCollect
        {
            std::vector<HistoryItem>* items = nullptr;
        };

        void collectHistory(AI::HsmState* composite, AI::HsmState* shallow, const std::vector<AI::HsmState*>& deep, void* user)
        {
            if (!composite)
                return;
            HistoryItem item;
            item.composite = composite->name();
            if (shallow)
                item.shallow = shallow->name();
            for (AI::HsmState* state : deep)
            {
                if (state)
                    item.deep.push_back(state->name());
            }
            static_cast<HistoryCollect*>(user)->items->push_back(std::move(item));
        }

        void captureBrain(const void* component, void* writer)
        {
            const auto& brain = *static_cast<const BrainComponent*>(component)->brain;
            auto&       out   = *static_cast<SaveWriter*>(writer);
            const auto& path  = brain.graph().machine().activePath();
            out.arrayObjects("path", static_cast<int>(path.size()), [](SaveWriter& item, int index, void* user) {
                const auto& states = *static_cast<const std::vector<AI::HsmState*>*>(user);
                item.string("name", states[static_cast<size_t>(index)] ? states[static_cast<size_t>(index)]->name() : "");
            }, const_cast<std::vector<AI::HsmState*>*>(&path));
            out.f32("memoryLeft", brain.memoryLeft());
            std::vector<HistoryItem> history;
            HistoryCollect collect{ &history };
            brain.graph().machine().visitHistory(&collectHistory, &collect);
            out.arrayObjects("history", static_cast<int>(history.size()), [](SaveWriter& item, int index, void* user) {
                const auto& row = (*static_cast<const std::vector<HistoryItem>*>(user))[static_cast<size_t>(index)];
                item.string("composite", row.composite);
                item.string("shallow", row.shallow);
                item.arrayObjects("deep", static_cast<int>(row.deep.size()), [](SaveWriter& deepItem, int deepIndex, void* deepUser) {
                    const auto& names = *static_cast<const std::vector<std::string>*>(deepUser);
                    deepItem.string("name", names[static_cast<size_t>(deepIndex)]);
                }, const_cast<std::vector<std::string>*>(&row.deep));
            }, &history);
        }

        struct PathRead
        {
            std::vector<std::string>* names = nullptr;
        };

        void readPathName(SaveReader& item, int, void* user)
        {
            std::string name;
            if (!item.string("name", name, Save::kMaxStringBytes))
                return;
            static_cast<PathRead*>(user)->names->push_back(std::move(name));
        }

        struct HistoryRead
        {
            std::vector<HistoryItem>* items = nullptr;
        };

        void readDeepName(SaveReader& item, int, void* user)
        {
            std::string name;
            if (!item.string("name", name, Save::kMaxStringBytes))
                return;
            static_cast<std::vector<std::string>*>(user)->push_back(std::move(name));
        }

        void readHistory(SaveReader& item, int, void* user)
        {
            HistoryItem row;
            if (!item.string("composite", row.composite, Save::kMaxStringBytes) || !item.string("shallow", row.shallow, Save::kMaxStringBytes))
                return;
            int deepCount = -1;
            if (!item.arrayObjects("deep", 16, deepCount, &readDeepName, &row.deep))
                return;
            static_cast<HistoryRead*>(user)->items->push_back(std::move(row));
        }

        void applyBrain(void* component, void* reader, uint16_t)
        {
            auto* brain = static_cast<BrainComponent*>(component)->brain.get();
            if (!brain)
                return;
            auto& in = *static_cast<SaveReader*>(reader);
            std::vector<std::string> path;
            PathRead pathCtx{ &path };
            int pathCount = -1;
            if (!in.arrayObjects("path", 16, pathCount, &readPathName, &pathCtx))
                return;
            float memory = brain->memoryLeft();
            if (!in.f32("memoryLeft", memory, 0.0f, Save::kMaxTimerSeconds))
                return;
            std::vector<HistoryItem> history;
            HistoryRead historyCtx{ &history };
            int historyCount = -1;
            if (!in.arrayObjects("history", 32, historyCount, &readHistory, &historyCtx))
                return;
            if (pathCount >= 0 && !brain->restore(path, memory))
            {
                DE_LOG_WARN("Save: brain path did not match the graph");
                return;
            }
            if (pathCount < 0)
                brain->restore({}, memory);
            if (historyCount >= 0)
            {
                for (const HistoryItem& row : history)
                {
                    if (!brain->restoreHistoryRecord(row.composite, row.shallow, row.deep))
                        DE_LOG_WARN("Save: brain history '{}' did not match the graph", row.composite);
                }
            }
        }

        const char* appraisalKindName(AI::AppraisalKind kind)
        {
            switch (kind)
            {
            case AI::AppraisalKind::None:        return "none";
            case AI::AppraisalKind::Damage:      return "damage";
            case AI::AppraisalKind::AllyDown:    return "allyDown";
            case AI::AppraisalKind::BodyFound:   return "bodyFound";
            case AI::AppraisalKind::SoundWeapon: return "soundWeapon";
            case AI::AppraisalKind::SoundImpact: return "soundImpact";
            case AI::AppraisalKind::SoundVoice:  return "soundVoice";
            case AI::AppraisalKind::SeePlayer:   return "seePlayer";
            case AI::AppraisalKind::LosePlayer:  return "losePlayer";
            case AI::AppraisalKind::Dialogue:    return "dialogue";
            case AI::AppraisalKind::Count:       break;
            }
            return "none";
        }

        bool appraisalKindFromName(std::string_view name, AI::AppraisalKind& out)
        {
            for (int i = 0; i < static_cast<int>(AI::AppraisalKind::Count); ++i)
            {
                const auto kind = static_cast<AI::AppraisalKind>(i);
                if (name == appraisalKindName(kind))
                {
                    out = kind;
                    return true;
                }
            }
            return false;
        }

        const char* const kOverrideKeys[] = {
            "overrideOpenness",
            "overrideConscientiousness",
            "overrideExtraversion",
            "overrideAgreeableness",
            "overrideNeuroticism",
        };

        void writeLatch(SaveWriter& item, int index, void* user)
        {
            const auto& latch = static_cast<const AI::MotiveComponent*>(user)->horrorLatch[index];
            item.entity("source", Entity{ latch.source });
            item.f32("applied", latch.applied);
        }

        void writeAppraisal(SaveWriter& item, int index, void* user)
        {
            const auto& slot = static_cast<const AI::MotiveComponent*>(user)->ring[index];
            item.string("kind", appraisalKindName(slot.kind));
            item.f32("intensity", slot.intensity);
            item.f32("age", slot.age);
            item.entity("source", Entity{ slot.source });
            item.f32("fear", slot.color[static_cast<int>(AI::AffectId::Fear)]);
            item.f32("anger", slot.color[static_cast<int>(AI::AffectId::Anger)]);
            item.f32("affiliation", slot.color[static_cast<int>(AI::AffectId::Affiliation)]);
            item.f32("duty", slot.color[static_cast<int>(AI::AffectId::Duty)]);
        }

        void captureMotive(const void* component, void* writer)
        {
            const auto& motive = *static_cast<const AI::MotiveComponent*>(component);
            auto&       out    = *static_cast<SaveWriter*>(writer);
            out.string("archetype", motive.archetype);
            out.i32("traitMask", motive.traitOverrideMask);
            for (int i = 0; i < static_cast<int>(AI::TraitId::Count); ++i)
                out.f32(kOverrideKeys[i], motive.traitOverride.v[i]);
            out.f32("hunger", motive.needs.hunger);
            out.f32("hungerEmptyFor", motive.hungerEmptyFor);
            out.f32("fatigue", motive.needs.fatigue);
            out.f32("horror", motive.horror);
            out.f32("safety", motive.needs.safety);
            out.f32("squad", motive.needs.squad);
            out.f32("duty", motive.needs.duty);
            out.arrayObjects("horrorLatch", AI::kHorrorLatchSlots, &writeLatch, const_cast<AI::MotiveComponent*>(&motive));
            out.arrayObjects("ring", AI::kAppraisalSlots, &writeAppraisal, const_cast<AI::MotiveComponent*>(&motive));
        }

        struct MotiveRead
        {
            AI::MotiveComponent* next = nullptr;
        };

        void readLatch(SaveReader& item, int index, void* user)
        {
            auto* next = static_cast<MotiveRead*>(user)->next;
            if (!next || index < 0 || index >= AI::kHorrorLatchSlots)
                return;
            AI::HorrorLatch latch = next->horrorLatch[index];
            Entity          source{ latch.source };
            if (!item.entityRef("source", source) || !item.f32("applied", latch.applied, 0.0f, 1.0f))
                return;
            latch.source             = source.id();
            next->horrorLatch[index] = latch;
        }

        void readAppraisal(SaveReader& item, int index, void* user)
        {
            auto* next = static_cast<MotiveRead*>(user)->next;
            if (!next || index < 0 || index >= AI::kAppraisalSlots)
                return;
            AI::Appraisal slot     = next->ring[index];
            std::string   kindName = appraisalKindName(slot.kind);
            Entity        source{ slot.source };
            if (!item.string("kind", kindName, 32) || !item.f32("intensity", slot.intensity, 0.0f, 1.0f) || !item.f32("age", slot.age, 0.0f, Save::kMaxTimerSeconds) || !item.entityRef("source", source))
                return;
            if (!item.f32("fear", slot.color[static_cast<int>(AI::AffectId::Fear)], 0.0f, 1.0f) || !item.f32("anger", slot.color[static_cast<int>(AI::AffectId::Anger)], 0.0f, 1.0f))
                return;
            if (!item.f32("affiliation", slot.color[static_cast<int>(AI::AffectId::Affiliation)], 0.0f, 1.0f) || !item.f32("duty", slot.color[static_cast<int>(AI::AffectId::Duty)], 0.0f, 1.0f))
                return;
            AI::AppraisalKind kind = AI::AppraisalKind::None;
            if (!appraisalKindFromName(kindName, kind))
            {
                DE_LOG_WARN("Save: unknown appraisal kind '{}'", kindName);
                next->ring[index] = {};
                return;
            }
            slot.kind         = kind;
            slot.source       = source.id();
            next->ring[index] = slot;
        }

        void resolveSavedTraits(AI::MotiveComponent& motive)
        {
            AI::PersonalityCatalog catalog{};
            AI::loadPersonalityCatalog(catalog);
            AI::traitsForArchetype(catalog, motive.archetype, motive.traits);
            for (int i = 0; i < static_cast<int>(AI::TraitId::Count); ++i)
            {
                if ((motive.traitOverrideMask & static_cast<uint8_t>(1u << i)) != 0)
                    motive.traits.v[i] = motive.traitOverride.v[i];
            }
        }

        void applyMotive(void* component, void* reader, uint16_t)
        {
            auto& motive = *static_cast<AI::MotiveComponent*>(component);
            auto& in     = *static_cast<SaveReader*>(reader);
            AI::MotiveComponent next = motive;
            if (!in.string("archetype", next.archetype, Save::kMaxStringBytes))
                return;
            int mask = next.traitOverrideMask;
            if (!in.i32("traitMask", mask, 0, 31))
                return;
            next.traitOverrideMask = static_cast<uint8_t>(mask);
            for (int i = 0; i < static_cast<int>(AI::TraitId::Count); ++i)
            {
                if (!in.f32(kOverrideKeys[i], next.traitOverride.v[i], -1.0f, 1.0f))
                    return;
            }
            if (!in.f32("hunger", next.needs.hunger, 0.0f, 1.0f) || !in.f32("hungerEmptyFor", next.hungerEmptyFor, 0.0f, 1.0e7f) || !in.f32("fatigue", next.needs.fatigue, 0.0f, 1.0f) || !in.f32("horror", next.horror, 0.0f, 1.0f))
                return;
            if (!in.f32("safety", next.needs.safety, 0.0f, 1.0f) || !in.f32("squad", next.needs.squad, 0.0f, 1.0f) || !in.f32("duty", next.needs.duty, 0.0f, 1.0f))
                return;
            MotiveRead staged{ &next };
            int        latchCount = -1;
            int        ringCount  = -1;
            if (!in.arrayObjects("horrorLatch", AI::kHorrorLatchSlots, latchCount, &readLatch, &staged))
                return;
            if (!in.arrayObjects("ring", AI::kAppraisalSlots, ringCount, &readAppraisal, &staged))
                return;
            if (latchCount >= 0)
            {
                for (int i = latchCount; i < AI::kHorrorLatchSlots; ++i)
                    next.horrorLatch[i] = {};
            }
            if (ringCount >= 0)
            {
                for (int i = ringCount; i < AI::kAppraisalSlots; ++i)
                    next.ring[i] = {};
            }
            resolveSavedTraits(next);
            motive = next;
        }

        void bindLatchSource(SaveReader& item, int index, void* user)
        {
            auto* motive = static_cast<AI::MotiveComponent*>(user);
            if (!motive || index < 0 || index >= AI::kHorrorLatchSlots)
                return;
            Entity source{ motive->horrorLatch[index].source };
            if (!item.entityRef("source", source))
                return;
            motive->horrorLatch[index].source = source.id();
        }

        void bindAppraisalSource(SaveReader& item, int index, void* user)
        {
            auto* motive = static_cast<AI::MotiveComponent*>(user);
            if (!motive || index < 0 || index >= AI::kAppraisalSlots || motive->ring[index].kind == AI::AppraisalKind::None)
                return;
            Entity source{ motive->ring[index].source };
            if (!item.entityRef("source", source))
                return;
            motive->ring[index].source = source.id();
        }

        void bindMotive(void* component, void* reader)
        {
            auto& motive = *static_cast<AI::MotiveComponent*>(component);
            auto& in     = *static_cast<SaveReader*>(reader);
            int   count  = -1;
            in.arrayObjects("horrorLatch", AI::kHorrorLatchSlots, count, &bindLatchSource, &motive);
            in.arrayObjects("ring", AI::kAppraisalSlots, count, &bindAppraisalSource, &motive);
        }

    const PersistFns AiAgentComponent::kPersist{ "AiAgent", AiAgentComponent::kSaveVersion, 100, nullptr, captureAgent, applyAgent, nullptr };
    const PersistFns BrainComponent::kPersist{ "Brain", BrainComponent::kSaveVersion, 100, includeBrain, captureBrain, applyBrain, nullptr };
    const PersistFns AI::MotiveComponent::kPersist{ "Motive", AI::MotiveComponent::kSaveVersion, 100, nullptr, captureMotive, applyMotive, bindMotive };

    namespace
    {
        struct PersistReg
        {
            PersistReg()
            {
                Save::bindPersist<AiAgentComponent>();
                Save::bindPersist<BrainComponent>();
                Save::bindPersist<AI::MotiveComponent>();
            }
        };
        const PersistReg g_persistAi;
    }

} // namespace Dark
