#include "Character/HealthComponent.h"
#include "Core/Log.h"
#include "Character/PlayerMotorComponent.h"
#include "Character/PlayerStealth.h"
#include "Character/SkillComponent.h"
#include "Character/SkillId.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Gameplay/Coin.h"
#include "Gameplay/HealthPack.h"
#include "Gameplay/Inventory.h"
#include "Gameplay/Item.h"
#include "Save/PersistentId.h"
#include "Save/ProgressComponents.h"
#include "Save/SaveBinding.h"
#include "Save/SaveJson.h"
#include "Save/SaveTypes.h"

#include <string>
#include <vector>

namespace Dark
{
        using Save::SaveReader;
        using Save::SaveWriter;

        bool namedSkill(std::string_view name, SkillId& out)
        {
            for (int i = 0; i < kSkillCount; ++i)
            {
                const char* text = skillIdName(static_cast<SkillId>(i));
                if (text && name == text)
                {
                    out = static_cast<SkillId>(i);
                    return true;
                }
            }
            return false;
        }

        const char* motorStateName(PlayerMoveState state)
        {
            switch (state)
            {
            case PlayerMoveState::Grounded: return "Grounded";
            case PlayerMoveState::Jumping:  return "Jumping";
            case PlayerMoveState::Falling:  return "Falling";
            case PlayerMoveState::Swimming: return "Swimming";
            case PlayerMoveState::Dodge:    return "Dodge";
            case PlayerMoveState::Crouch:   return "Crouch";
            case PlayerMoveState::WallRun:  return "WallRun";
            case PlayerMoveState::Hang:     return "Hang";
            }
            return "Grounded";
        }

        bool motorStateFromName(std::string_view name, PlayerMoveState& out)
        {
            for (int i = 0; i <= static_cast<int>(PlayerMoveState::Hang); ++i)
            {
                const auto state = static_cast<PlayerMoveState>(i);
                if (name == motorStateName(state))
                {
                    out = state;
                    return true;
                }
            }
            return false;
        }

        void captureTransform(const void* component, void* writer)
        {
            const auto& xf  = *static_cast<const TransformComponent*>(component);
            auto&       out = *static_cast<SaveWriter*>(writer);
            out.vec3("pos", xf.position);
            out.quat("rot", xf.rotation);
            out.vec3("scl", xf.scale);
        }

        void applyTransform(void* component, void* reader, uint16_t)
        {
            auto& xf = *static_cast<TransformComponent*>(component);
            auto& in = *static_cast<SaveReader*>(reader);
            Math::Vector3f pos = xf.position;
            Math::Quaternion rot = xf.rotation;
            Math::Vector3f scl = xf.scale;
            if (!in.vec3("pos", pos, Save::kMaxAbsPosition) || !in.quat("rot", rot) || !in.vec3("scl", scl, Save::kMaxAbsPosition))
                return;
            if (scl.x < Save::kMinScale || scl.y < Save::kMinScale || scl.z < Save::kMinScale
                || scl.x > Save::kMaxAbsScale || scl.y > Save::kMaxAbsScale || scl.z > Save::kMaxAbsScale)
                return;
            xf.position = pos;
            xf.rotation = rot;
            xf.scale    = scl;
        }

        void captureHealth(const void* component, void* writer)
        {
            const auto& health = static_cast<const HealthComponent*>(component)->health;
            auto&       out    = *static_cast<SaveWriter*>(writer);
            out.f32("hp", health.hp());
            out.f32("sinceDamage", health.timeSinceDamage());
        }

        void applyHealth(void* component, void* reader, uint16_t)
        {
            auto& health = static_cast<HealthComponent*>(component)->health;
            auto& in     = *static_cast<SaveReader*>(reader);
            float hp     = health.hp();
            float since  = health.timeSinceDamage();
            const float cap = health.maxHp() < 0.0f ? 0.0f : health.maxHp();
            if (!in.f32("hp", hp, 0.0f, cap) || !in.f32("sinceDamage", since, 0.0f, Save::kMaxTimerSeconds))
                return;
            health.restore(hp, since);
        }

        void captureHit(const void* component, void* writer)
        {
            const auto& hit = static_cast<const HitReactionComponent*>(component)->hit;
            auto&       out = *static_cast<SaveWriter*>(writer);
            out.f32("stun", hit.stunRemaining());
            out.f32("knock", hit.knockbackRemaining());
            out.f32("knockTime", hit.knockTimeLeft());
            out.vec3("dir", hit.knockDirection());
        }

        void applyHit(void* component, void* reader, uint16_t)
        {
            auto& hit = static_cast<HitReactionComponent*>(component)->hit;
            auto& in  = *static_cast<SaveReader*>(reader);
            float stun = hit.stunRemaining();
            float knock = hit.knockbackRemaining();
            float knockTime = hit.knockTimeLeft();
            Math::Vector3f dir{ 0.0f, 0.0f, 1.0f };
            if (!in.f32("stun", stun, 0.0f, Save::kMaxTimerSeconds) || !in.f32("knock", knock, 0.0f, Save::kMaxTimerSeconds) || !in.f32("knockTime", knockTime, 0.0f, Save::kMaxTimerSeconds) || !in.vec3("dir", dir, Save::kMaxAbsPosition))
                return;
            hit.restore(stun, knock, knockTime, dir);
        }

        void captureSkill(const void* component, void* writer)
        {
            const auto* skill = static_cast<const SkillComponent*>(component);
            auto&       out   = *static_cast<SaveWriter*>(writer);
            out.arrayObjects("ranks", kSkillCount, [](SaveWriter& item, int index, void* user) {
                const auto* ranks = static_cast<const SkillComponent*>(user);
                item.string("id", skillIdName(static_cast<SkillId>(index)));
                item.i32("level", ranks->ranks[index].level);
                item.f32("xp", ranks->ranks[index].xp);
            }, const_cast<SkillComponent*>(skill));
            out.i32("grantMask", skill->grantMask);
        }

        struct SkillRead
        {
            SkillComponent* skill = nullptr;
        };

        void readRank(SaveReader& item, int, void* user)
        {
            auto* ctx = static_cast<SkillRead*>(user);
            std::string name;
            if (!item.string("id", name, Save::kMaxStringBytes))
                return;
            SkillId id = SkillId::Shoot;
            if (!namedSkill(name, id))
            {
                DE_LOG_WARN("Save: unknown skill '{}'", name);
                return;
            }
            int   level = ctx->skill->ranks[static_cast<int>(id)].level;
            float xp    = ctx->skill->ranks[static_cast<int>(id)].xp;
            if (!item.i32("level", level, 1, 100) || !item.f32("xp", xp, 0.0f, 1.0e7f))
                return;
            ctx->skill->ranks[static_cast<int>(id)].level = level;
            ctx->skill->ranks[static_cast<int>(id)].xp    = xp;
        }

        void applySkill(void* component, void* reader, uint16_t)
        {
            auto& skill = *static_cast<SkillComponent*>(component);
            auto& in    = *static_cast<SaveReader*>(reader);
            SkillComponent staged = skill;
            SkillRead ctx{ &staged };
            int count = 0;
            if (!in.arrayObjects("ranks", kSkillCount, count, &readRank, &ctx))
                return;
            int mask = staged.grantMask;
            if (!in.i32("grantMask", mask, 0, 255))
                return;
            staged.grantMask = static_cast<uint8_t>(mask);
            for (int i = 0; i < kSkillCount; ++i)
                skill.ranks[i] = staged.ranks[i];
            skill.grantMask = staged.grantMask;
        }

        void capturePack(const void* component, void* writer)
        {
            const auto& pack = *static_cast<const HealthPackComponent*>(component);
            auto&       out  = *static_cast<SaveWriter*>(writer);
            out.boolean("active", pack.active);
            out.f32("respawnIn", pack.respawnIn);
        }

        void applyPack(void* component, void* reader, uint16_t)
        {
            auto& pack = *static_cast<HealthPackComponent*>(component);
            auto& in   = *static_cast<SaveReader*>(reader);
            bool  active = pack.active;
            float respawn = pack.respawnIn;
            if (!in.boolean("active", active) || !in.f32("respawnIn", respawn, 0.0f, Save::kMaxTimerSeconds))
                return;
            pack.active    = active;
            pack.respawnIn = respawn;
        }

        struct ItemRow
        {
            std::string id;
            int         count = 0;
            int         slot  = -1;
        };

        bool includeInventory(const void* component)
        {
            const auto& inv = *static_cast<const InventoryComponent*>(component);
            for (const ItemStack& stack : inv.bag)
            {
                if (!stack.empty())
                    return true;
            }
            for (const ItemStack& stack : inv.equipped)
            {
                if (!stack.empty())
                    return true;
            }
            return false;
        }

        void writeItem(SaveWriter& item, int index, void* user)
        {
            const auto& rows = *static_cast<const std::vector<ItemRow>*>(user);
            const ItemRow& row = rows[static_cast<size_t>(index)];
            item.string("id", row.id);
            item.i32("count", row.count);
            if (row.slot >= 0)
                item.i32("slot", row.slot);
        }

        void readItem(SaveReader& item, int, void* user)
        {
            ItemRow row;
            int slot = -1;
            if (!item.string("id", row.id, Save::kMaxStringBytes) || !item.i32("count", row.count, 1, 100000) || !item.i32("slot", slot, -1, 7))
                return;
            row.slot = slot;
            static_cast<std::vector<ItemRow>*>(user)->push_back(std::move(row));
        }

        void captureInventory(const void* component, void* writer)
        {
            const auto& inv = *static_cast<const InventoryComponent*>(component);
            auto&       out = *static_cast<SaveWriter*>(writer);
            std::vector<ItemRow> bag;
            std::vector<ItemRow> equipped;
            for (const ItemStack& stack : inv.bag)
            {
                if (!stack.empty() && stack.def->id)
                    bag.push_back(ItemRow{ stack.def->id, stack.count, -1 });
            }
            for (int i = 0; i < static_cast<int>(EquipSlot::Count); ++i)
            {
                const ItemStack& stack = inv.equipped[i];
                if (!stack.empty() && stack.def->id)
                    equipped.push_back(ItemRow{ stack.def->id, stack.count, i });
            }
            out.arrayObjects("bag", static_cast<int>(bag.size()), writeItem, &bag);
            out.arrayObjects("equipped", static_cast<int>(equipped.size()), writeItem, &equipped);
        }

        void applyInventory(void* component, void* reader, uint16_t)
        {
            auto& inv = *static_cast<InventoryComponent*>(component);
            auto& in  = *static_cast<SaveReader*>(reader);
            std::vector<ItemRow> bagRows;
            std::vector<ItemRow> equippedRows;
            int bagCount = -1;
            int equippedCount = -1;
            if (!in.arrayObjects("bag", InventoryComponent::kBagSize, bagCount, readItem, &bagRows))
                return;
            if (!in.arrayObjects("equipped", static_cast<int>(EquipSlot::Count), equippedCount, readItem, &equippedRows) || in.failed())
                return;
            if (bagCount < 0 && equippedCount < 0)
                return;
            ItemStack bag[InventoryComponent::kBagSize]{};
            ItemStack equipped[static_cast<int>(EquipSlot::Count)]{};
            int slot = 0;
            for (const ItemRow& row : bagRows)
            {
                const ItemDef* def = findItemDef(row.id);
                if (!def)
                {
                    DE_LOG_ERROR("Inventory: unknown item \"{}\"", row.id);
                    continue;
                }
                if (slot >= InventoryComponent::kBagSize)
                    break;
                bag[slot++] = ItemStack{ def, row.count };
            }
            for (const ItemRow& row : equippedRows)
            {
                const ItemDef* def = findItemDef(row.id);
                if (!def)
                {
                    DE_LOG_ERROR("Inventory: unknown item \"{}\"", row.id);
                    continue;
                }
                int index = row.slot;
                if (index < 0)
                    index = static_cast<int>(def->slot);
                if (index < 0 || index >= static_cast<int>(EquipSlot::Count) || def->slot == EquipSlot::None)
                    continue;
                equipped[index] = ItemStack{ def, row.count };
            }
            if (bagCount >= 0)
            {
                for (int i = 0; i < InventoryComponent::kBagSize; ++i)
                    inv.bag[i] = bag[i];
            }
            if (equippedCount >= 0)
            {
                for (int i = 0; i < static_cast<int>(EquipSlot::Count); ++i)
                    inv.equipped[i] = equipped[i];
            }
        }

        void captureCoin(const void* component, void* writer)
        {
            const auto& coin = *static_cast<const CoinComponent*>(component);
            static_cast<SaveWriter*>(writer)->boolean("collected", coin.collected);
        }

        void applyCoin(void* component, void* reader, uint16_t)
        {
            auto& coin = *static_cast<CoinComponent*>(component);
            auto& in   = *static_cast<SaveReader*>(reader);
            bool  collected = coin.collected;
            if (!in.boolean("collected", collected))
                return;
            coin.collected = collected;
        }

        void captureLook(const void* component, void* writer)
        {
            const auto& look = *static_cast<const LookComponent*>(component);
            auto&       out  = *static_cast<SaveWriter*>(writer);
            out.f32("yaw", look.yaw);
            out.f32("pitch", look.pitch);
            out.boolean("lightOn", look.lightOn);
        }

        void applyLook(void* component, void* reader, uint16_t)
        {
            auto& look = *static_cast<LookComponent*>(component);
            auto& in   = *static_cast<SaveReader*>(reader);
            float yaw = look.yaw;
            float pitch = look.pitch;
            bool  light = look.lightOn;
            if (!in.f32("yaw", yaw, -100.0f, 100.0f) || !in.f32("pitch", pitch, -100.0f, 100.0f) || !in.boolean("lightOn", light))
                return;
            look.yaw     = yaw;
            look.pitch   = pitch;
            look.lightOn = light;
        }

        void captureClock(const void* component, void* writer)
        {
            const auto& clock = *static_cast<const WorldClockComponent*>(component);
            auto&       out   = *static_cast<SaveWriter*>(writer);
            out.f64("playTimeSec", clock.playTimeSec);
            out.f32("simTimeSec", clock.simTimeSec);
            out.f32("envTimeOfDay", clock.envTimeOfDay);
            out.f32("cloudTime", clock.cloudTime);
            out.f32("waterTime", clock.waterTime);
        }

        void applyClock(void* component, void* reader, uint16_t)
        {
            auto& clock = *static_cast<WorldClockComponent*>(component);
            auto& in    = *static_cast<SaveReader*>(reader);
            double play = clock.playTimeSec;
            float sim = clock.simTimeSec;
            float env = clock.envTimeOfDay;
            float cloud = clock.cloudTime;
            float water = clock.waterTime;
            if (!in.f64("playTimeSec", play, 0.0, 1.0e12) || !in.f32("simTimeSec", sim, 0.0f, 1.0e7f) || !in.f32("envTimeOfDay", env, -1.0e6f, 1.0e6f) || !in.f32("cloudTime", cloud, -1.0e6f, 1.0e6f) || !in.f32("waterTime", water, -1.0e6f, 1.0e6f))
                return;
            clock.playTimeSec  = play;
            clock.simTimeSec   = sim;
            clock.envTimeOfDay = env;
            clock.cloudTime    = cloud;
            clock.waterTime    = water;
        }

        void captureAiClock(const void* component, void* writer)
        {
            const auto& clock = *static_cast<const AiClockComponent*>(component);
            auto&       out   = *static_cast<SaveWriter*>(writer);
            out.f64("time", clock.time);
            out.f32("packAttackGap", clock.packAttackGap);
            out.entity("token", clock.token);
        }

        void applyAiClock(void* component, void* reader, uint16_t)
        {
            auto& clock = *static_cast<AiClockComponent*>(component);
            auto& in    = *static_cast<SaveReader*>(reader);
            double time = clock.time;
            float  gap  = clock.packAttackGap;
            if (!in.f64("time", time, 0.0, 1.0e12) || !in.f32("packAttackGap", gap, 0.0f, Save::kMaxTimerSeconds))
                return;
            clock.time          = time;
            clock.packAttackGap = gap;
        }

        void bindAiClock(void* component, void* reader)
        {
            auto& clock = *static_cast<AiClockComponent*>(component);
            auto& in    = *static_cast<SaveReader*>(reader);
            Entity token = clock.token;
            if (!in.entityRef("token", token))
                return;
            clock.token = token;
        }

        void captureRun(const void* component, void* writer)
        {
            const auto& run = *static_cast<const RunProgressComponent*>(component);
            auto&       out = *static_cast<SaveWriter*>(writer);
            out.f32("deadTimer", run.deadTimer);
            out.f32("spawnAge", run.spawnAge);
            out.boolean("hasSpawn", run.hasSpawn);
            out.vec3("spawn", run.spawn);
        }

        void applyRun(void* component, void* reader, uint16_t)
        {
            auto& run = *static_cast<RunProgressComponent*>(component);
            auto& in  = *static_cast<SaveReader*>(reader);
            float dead = run.deadTimer;
            float age  = run.spawnAge;
            bool  has  = run.hasSpawn;
            Math::Vector3f spawn = run.spawn;
            if (!in.f32("deadTimer", dead, 0.0f, Save::kMaxTimerSeconds) || !in.f32("spawnAge", age, 0.0f, 1.0e7f) || !in.boolean("hasSpawn", has) || !in.vec3("spawn", spawn, Save::kMaxAbsPosition))
                return;
            run.deadTimer = dead;
            run.spawnAge  = age;
            run.hasSpawn  = has;
            run.spawn     = spawn;
        }

        static float clampedStamina(float stamina)
        {
            if (!(stamina >= 0.0f))
                return 0.0f;
            if (stamina > 1.0f)
                return 1.0f;
            return stamina;
        }

        void captureStealth(const void* component, void* writer)
        {
            const auto& stealth = *static_cast<const PlayerStealthComponent*>(component);
            auto&       out     = *static_cast<SaveWriter*>(writer);
            const PlayerStealthSettings& s = stealth.settings;
            out.f32("stillSpeed", s.stillSpeed);
            out.f32("sightCrouchWalk", s.sightCrouchWalk);
            out.f32("sightCrouchStill", s.sightCrouchStill);
            out.f32("hearStand", s.hearStand);
            out.f32("hearWalk", s.hearWalk);
            out.f32("hearSprint", s.hearSprint);
            out.f32("hearCrouchWalk", s.hearCrouchWalk);
            out.f32("hearCrouchStill", s.hearCrouchStill);
            out.f32("standoff", s.standoff);
            out.f32("standoffCrouchWalk", s.standoffCrouchWalk);
            out.f32("standoffCrouchStill", s.standoffCrouchStill);
            out.f32("standTargetHeight", s.standTargetHeight);
            out.f32("crouchTargetHeight", s.crouchTargetHeight);
            out.f32("lightLevel", stealth.lightLevel);
            out.f32("exposure", stealth.exposure);
            out.f32("strideLeft", stealth.strideLeft);
        }

        void applyStealth(void* component, void* reader, uint16_t)
        {
            auto& stealth = *static_cast<PlayerStealthComponent*>(component);
            auto& in      = *static_cast<SaveReader*>(reader);
            PlayerStealthSettings s = stealth.settings;
            float light    = stealth.lightLevel;
            float exposure = stealth.exposure;
            float stride   = stealth.strideLeft;
            const float hi = 1000.0f;
            if (!in.f32("stillSpeed", s.stillSpeed, 0.0f, hi))
                return;
            if (!in.f32("sightCrouchWalk", s.sightCrouchWalk, 0.0f, hi) || !in.f32("sightCrouchStill", s.sightCrouchStill, 0.0f, hi))
                return;
            if (!in.f32("hearStand", s.hearStand, 0.0f, hi) || !in.f32("hearWalk", s.hearWalk, 0.0f, hi) || !in.f32("hearSprint", s.hearSprint, 0.0f, hi))
                return;
            if (!in.f32("hearCrouchWalk", s.hearCrouchWalk, 0.0f, hi) || !in.f32("hearCrouchStill", s.hearCrouchStill, 0.0f, hi))
                return;
            if (!in.f32("standoff", s.standoff, 0.0f, hi) || !in.f32("standoffCrouchWalk", s.standoffCrouchWalk, 0.0f, hi))
                return;
            if (!in.f32("standoffCrouchStill", s.standoffCrouchStill, 0.0f, hi))
                return;
            if (!in.f32("standTargetHeight", s.standTargetHeight, 0.0f, hi) || !in.f32("crouchTargetHeight", s.crouchTargetHeight, 0.0f, hi))
                return;
            if (!in.f32("lightLevel", light, 0.0f, 1.0f) || !in.f32("exposure", exposure, 0.0f, 1.0f))
                return;
            if (!in.f32("strideLeft", stride, -10.0f, hi))
                return;
            stealth.settings   = s;
            stealth.lightLevel = light;
            stealth.exposure   = exposure;
            stealth.strideLeft = stride;
        }

        void captureMotor(const void* component, void* writer)
        {
            const auto& motor = static_cast<const PlayerMotorComponent*>(component)->motor;
            auto&       out   = *static_cast<SaveWriter*>(writer);
            out.string("state", motorStateName(motor.state()));
            out.vec3("velocity", motor.velocity());
            out.f32("airTime", motor.airTime());
            out.f32("coyote", motor.coyoteLeft());
            out.boolean("didFirstJump", motor.didFirstJump());
            out.boolean("didDoubleJump", motor.didDoubleJump());
            out.f32("dodgeLeft", motor.dodgeTimeLeft());
            out.vec3("dodgeWish", motor.dodgeWish());
            out.f32("stamina", clampedStamina(motor.stamina()));
            out.f32("ledgeY", motor.ledgeY());
            out.vec3("wallDir", motor.wallDir());
        }

        void applyMotor(void* component, void* reader, uint16_t version)
        {
            auto& motor = static_cast<PlayerMotorComponent*>(component)->motor;
            auto& in    = *static_cast<SaveReader*>(reader);
            std::string stateName = motorStateName(motor.state());
            Math::Vector3f velocity = motor.velocity();
            float air = motor.airTime();
            float coyote = 0.0f;
            bool first = motor.didFirstJump();
            bool second = motor.didDoubleJump();
            float dodge = motor.dodgeTimeLeft();
            Math::Vector3f wish = motor.dodgeWish();
            if (!in.string("state", stateName, 32) || !in.vec3("velocity", velocity, Save::kMaxAbsPosition) || !in.f32("airTime", air, 0.0f, Save::kMaxTimerSeconds) || !in.f32("coyote", coyote, 0.0f, Save::kMaxTimerSeconds) || !in.boolean("didFirstJump", first) || !in.boolean("didDoubleJump", second) || !in.f32("dodgeLeft", dodge, 0.0f, Save::kMaxTimerSeconds) || !in.vec3("dodgeWish", wish, Save::kMaxAbsPosition))
                return;
            // Version 1 never wrote climb fields. Leaving the live motor keeps a fresh body's stamina at 1.
            float stamina = motor.stamina();
            float ledgeY = motor.ledgeY();
            Math::Vector3f wallDir = motor.wallDir();
            if (version >= 2)
            {
                if (!in.f32("stamina", stamina, 0.0f, 1.0f) || !in.f32("ledgeY", ledgeY, -Save::kMaxAbsPosition, Save::kMaxAbsPosition) || !in.vec3("wallDir", wallDir, Save::kMaxAbsPosition))
                    return;
            }
            PlayerMoveState state = motor.state();
            if (!motorStateFromName(stateName, state))
            {
                DE_LOG_WARN("Save: unknown motor state '{}'", stateName);
                state = motor.state();
            }
            // findWall follows wallDir. A climb saved with no horizontal direction would stick.
            const float wallHoriz = wallDir.x * wallDir.x + wallDir.z * wallDir.z;
            if ((state == PlayerMoveState::WallRun || state == PlayerMoveState::Hang) && wallHoriz < 1.0e-8f)
                state = PlayerMoveState::Falling;
            motor.restoreProgress(state, velocity, air, coyote, first, second, dodge, wish);
            if (version >= 2)
                motor.restoreClimb(stamina, ledgeY, wallDir);
        }

        bool includeQuest(const void* component)
        {
            const auto& quest = *static_cast<const QuestProgressComponent*>(component);
            return !quest.id.empty() || quest.rewardsGranted;
        }

        void writeQuestObjective(SaveWriter& item, int index, void* user)
        {
            const auto& rows = *static_cast<const std::vector<QuestObjectiveRecord>*>(user);
            item.i32("progress", rows[static_cast<size_t>(index)].progress);
            item.boolean("done", rows[static_cast<size_t>(index)].done);
        }

        void readQuestObjective(SaveReader& item, int, void* user)
        {
            auto& rows = *static_cast<std::vector<QuestObjectiveRecord>*>(user);
            QuestObjectiveRecord row;
            if (!item.i32("progress", row.progress, 0, 1000000) || !item.boolean("done", row.done))
                return;
            rows.push_back(row);
        }

        void captureQuest(const void* component, void* writer)
        {
            const auto& quest = *static_cast<const QuestProgressComponent*>(component);
            auto&       out   = *static_cast<SaveWriter*>(writer);
            out.string("id", quest.id);
            out.boolean("rewardsGranted", quest.rewardsGranted);
            out.arrayObjects("objectives", static_cast<int>(quest.objectives.size()), &writeQuestObjective, const_cast<std::vector<QuestObjectiveRecord>*>(&quest.objectives));
        }

        void applyQuest(void* component, void* reader, uint16_t)
        {
            auto& quest = *static_cast<QuestProgressComponent*>(component);
            auto& in    = *static_cast<SaveReader*>(reader);
            std::string id = quest.id;
            bool        rewards = quest.rewardsGranted;
            if (!in.string("id", id, 64) || !in.boolean("rewardsGranted", rewards))
                return;
            std::vector<QuestObjectiveRecord> rows;
            int                               count = 0;
            if (!in.arrayObjects("objectives", 32, count, &readQuestObjective, &rows) || in.failed() || count < 0)
                return;
            quest.id              = std::move(id);
            quest.rewardsGranted  = rewards;
            quest.objectives      = std::move(rows);
        }

    const PersistFns TransformComponent::kPersist{ "Transform", TransformComponent::kSaveVersion, 10, nullptr, &captureTransform, &applyTransform, nullptr };
    const PersistFns HealthComponent::kPersist{ "Health", HealthComponent::kSaveVersion, 100, nullptr, &captureHealth, &applyHealth, nullptr };
    const PersistFns HitReactionComponent::kPersist{ "HitReaction", HitReactionComponent::kSaveVersion, 100, nullptr, &captureHit, &applyHit, nullptr };
    const PersistFns SkillComponent::kPersist{ "Skill", SkillComponent::kSaveVersion, 100, nullptr, &captureSkill, &applySkill, nullptr };
    const PersistFns HealthPackComponent::kPersist{ "HealthPack", HealthPackComponent::kSaveVersion, 100, nullptr, &capturePack, &applyPack, nullptr };
    const PersistFns CoinComponent::kPersist{ "Coin", CoinComponent::kSaveVersion, 100, nullptr, &captureCoin, &applyCoin, nullptr };
    const PersistFns InventoryComponent::kPersist{ "Inventory", InventoryComponent::kSaveVersion, 100, includeInventory, &captureInventory, &applyInventory, nullptr };
    const PersistFns LookComponent::kPersist{ "Look", LookComponent::kSaveVersion, 100, nullptr, &captureLook, &applyLook, nullptr };
    const PersistFns WorldClockComponent::kPersist{ "WorldClock", WorldClockComponent::kSaveVersion, 100, nullptr, &captureClock, &applyClock, nullptr };
    const PersistFns AiClockComponent::kPersist{ "AiClock", AiClockComponent::kSaveVersion, 100, nullptr, &captureAiClock, &applyAiClock, &bindAiClock };
    const PersistFns RunProgressComponent::kPersist{ "RunProgress", RunProgressComponent::kSaveVersion, 100, nullptr, &captureRun, &applyRun, nullptr };
    const PersistFns PlayerMotorComponent::kPersist{ "PlayerMotor", PlayerMotorComponent::kSaveVersion, 100, nullptr, &captureMotor, &applyMotor, nullptr };
    const PersistFns PlayerStealthComponent::kPersist{ "PlayerStealth", PlayerStealthComponent::kSaveVersion, 100, nullptr, &captureStealth, &applyStealth, nullptr };
    const PersistFns QuestProgressComponent::kPersist{ "QuestProgress", QuestProgressComponent::kSaveVersion, 100, includeQuest, &captureQuest, &applyQuest, nullptr };

    namespace
    {
        struct PersistReg
        {
            PersistReg()
            {
                Save::bindPersist<TransformComponent>();
                Save::bindPersist<HealthComponent>();
                Save::bindPersist<HitReactionComponent>();
                Save::bindPersist<SkillComponent>();
                Save::bindPersist<HealthPackComponent>();
                Save::bindPersist<CoinComponent>();
                Save::bindPersist<InventoryComponent>();
                Save::bindPersist<LookComponent>();
                Save::bindPersist<WorldClockComponent>();
                Save::bindPersist<AiClockComponent>();
                Save::bindPersist<RunProgressComponent>();
                Save::bindPersist<PlayerMotorComponent>();
                Save::bindPersist<PlayerStealthComponent>();
                Save::bindPersist<QuestProgressComponent>();
            }
        };

        const PersistReg g_persistCore;
    } // namespace

} // namespace Dark
