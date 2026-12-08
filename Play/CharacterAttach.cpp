#include "Play/CharacterAttach.h"
#include "Core/PathText.h"

#include "Play/CharacterAudio.h"
#include "Play/Interaction.h"

#include "AI/HsmGraph.h"
#include "AI/HsmGraphComponent.h"
#include "Animation/AnimGraph.h"
#include "Animation/AnimGraphComponent.h"
#include "Assets/AssetManager.h"
#include "Assets/Model.h"
#include "Character/HealthComponent.h"
#include "Character/PlayerMotorComponent.h"
#include "Character/SkillXp.h"
#include "Combat/HitVolumes.h"
#include "Combat/JumpAttackComponent.h"
#include "Combat/PoiseComponent.h"
#include "Combat/Shield.h"
#include "Combat/StatusEffectComponent.h"
#include "Core/EntityPins.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Gameplay/ThrowableBelt.h"
#include "Render/GpuUpload.h"
#include "AI/AiComponents.h"
#include "AI/HunterJump.h"
#include "ContentDb/ContentDb.h"
#include "ContentDb/SceneObjectSpawn.h"
#include "Core/Json.h"
#include "Scene/EntityCombat.h"
#include "Scene/EntityMaster.h"
#include "Scene/EntityMovement.h"

#include "ContentDb/ArchetypeParams.h"

#include "third_party/nlohmann/json.hpp"

#include "Weapons/HittableComponent.h"
#include "Weapons/MeleeWeapon.h"
#include "Weapons/WeaponLoadoutComponent.h"
#include "Weapons/WeaponTuning.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace Dark
{
    namespace
    {
        bool sameContentPath(std::string_view a, std::string_view b)
        {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
            {
                unsigned char ca = static_cast<unsigned char>(a[i]);
                unsigned char cb = static_cast<unsigned char>(b[i]);
                if (ca == '\\')
                    ca = '/';
                if (cb == '\\')
                    cb = '/';
                if (ca >= 'A' && ca <= 'Z')
                    ca = static_cast<unsigned char>(ca - 'A' + 'a');
                if (cb >= 'A' && cb <= 'Z')
                    cb = static_cast<unsigned char>(cb - 'A' + 'a');
                if (ca != cb)
                    return false;
            }
            return true;
        }
    }

    bool contentModelFitsMode(const Model* model, ModelAttach mode)
    {
        if (!model || !model->valid())
            return false;
        if (!model->skeleton() && mode == ModelAttach::AnimatedOnly)
            return false;
        return true;
    }

    ContentModelResult attachContentModel(const CharacterHost& host, Entity e, const char* gltfPath, ModelAttach mode)
    {
        ContentModelResult result;
        if (!host.world.alive(e) || !gltfPath || gltfPath[0] == '\0')
            return result;

        AssetRef<Model> model = loadAndUploadModelOrFallback(host.renderer, host.assets, gltfPath);
        if (!contentModelFitsMode(model.get(), mode))
        {
            if (!model || !model->valid())
                DE_LOG_WARN("Play: model '{}' failed to load", gltfPath);
            else
                DE_LOG_WARN("Play: '{}' has no skeleton", gltfPath);
            return result;
        }

        ModelComponent mc{};
        mc.modelAssetID = model->id;
        mc.castShadow   = model->hasOpaque();
        setModelComponent(host.world, host.pins, host.assets, e, mc);

        if (MeshComponent* mesh = host.world.get<MeshComponent>(e))
        {
            MeshComponent next = *mesh;
            next.primitive     = PrimitiveMesh::None;
            setMeshComponent(host.world, host.pins, host.assets, e, next);
        }

        if (!model->skeleton())
        {
            result.attached = true;
            DE_LOG_INFO("Play: attached '{}' (static)", gltfPath);
            return result;
        }

        const std::string modelStem    = pathUtf8(pathFromText(gltfPath).stem());
        const EntityMaster modelMaster = loadEntityMasterType(modelStem);
        // Two files can share a stem (models/wolf.gltf and AnimatedAnimals/Wolf.gltf).
        // The master graph applies only when its gltf is the file being attached.
        const bool masterForThisFile = !modelMaster.gltf.empty() && sameContentPath(modelMaster.gltf, gltfPath);
        AssetRef<AnimGraphDef> graph;
        if (masterForThisFile && !modelMaster.anim.empty())
            graph = host.assets.loadAnimGraph(modelMaster.anim);
        if (!graph)
            graph = host.assets.tryLoadAnimGraphForModel(gltfPath);
        if (!graph)
            DE_LOG_WARN("Play: '{}' has no anim graph sidecar", gltfPath);

        if (mode == ModelAttach::AnimatedOnly)
        {
            if (TransformComponent* xf = host.world.get<TransformComponent>(e))
                xf->scale = Math::Vector3f{ 1.0f, 1.0f, 1.0f };
        }

        AnimGraphComponent ag;
        ag.model    = model;
        ag.animSet  = model->animationSet();
        ag.graphDef = graph;
        if (graph)
            ag.graph.bind(graph.get(), model->skeleton());
        else if (ag.animSet)
        {
            ag.graph.player().bind(model->skeleton(), ag.animSet.get());
            if (!ag.graph.player().play("Idle", 0.0f))
                ag.graph.player().playIndex(0, 0.0f);
        }
        ag.graph.setApplyRootMotion(false);
        host.world.emplace<AnimGraphComponent>(e, std::move(ag));

        result.attached = true;
        result.skinned  = true;
        DE_LOG_INFO("Play: attached '{}' graph={}", gltfPath, graph ? "yes" : "no");
        return result;
    }

    namespace
    {

        void noteMissingHealth(std::string_view id)
        {
            static std::string seen[8];
            static int         count = 0;
            for (int i = 0; i < count; ++i)
            {
                if (seen[i] == id)
                    return;
            }
            if (count < 8)
                seen[count++] = std::string(id);
            DE_LOG_WARN(LogCategory::Core, "Health: '{}' has no Health component, using defaults", id);
        }

        bool applyHealthObject(const nlohmann::json& object, HealthSettings& settings)
        {
            if (!object.is_object())
                return false;
            bool  any   = false;
            float maxHp = settings.maxHp;
            if (object.contains("max") && jsonFloatOr(object, "max", maxHp, settings.maxHp, "Health"))
            {
                settings.maxHp = maxHp;
                any            = true;
            }
            float regen = settings.regenPerSec;
            if (object.contains("regen") && jsonFloatOr(object, "regen", regen, settings.regenPerSec, "Health"))
            {
                settings.regenPerSec = regen;
                any                  = true;
            }
            float delay = settings.regenDelay;
            if (object.contains("regenDelay") && jsonFloatOr(object, "regenDelay", delay, settings.regenDelay, "Health"))
            {
                settings.regenDelay = delay;
                any                 = true;
            }
            return any;
        }

        bool healthFromArchetype(const Archetype& archetype, HealthSettings& settings)
        {
            for (const ArchetypeComponent& entry : archetype.components)
            {
                if (entry.name != "Health")
                    continue;
                const nlohmann::json parsed = nlohmann::json::parse(entry.paramsJson.empty() ? "{}" : entry.paramsJson, nullptr, false);
                return applyHealthObject(parsed, settings);
            }
            return false;
        }

        // The same cap ContentDb applies to an archetype file.
        constexpr std::uint64_t kMaxArchetypeJsonBytes = 256u * 1024u;

        // Before the content database is loaded, the archetype file is the only Health source.
        // A loaded database is authoritative: a missing entry does not fall through to a stripped filename.
        bool healthFromArchetypeFile(std::string_view archetypeId, HealthSettings& settings)
        {
            const auto colon = archetypeId.rfind(':');
            const std::string_view bare = colon == std::string_view::npos ? archetypeId : archetypeId.substr(colon + 1);
            if (bare.empty())
                return false;
            const std::filesystem::path path = resolveContentFile(std::string("archetypes/") + std::string(bare) + ".archetype.json");
            if (path.empty())
                return false;
            std::string text;
            if (readTextFileCapped(path, kMaxArchetypeJsonBytes, text) != TextFileStatus::Ok)
                return false;
            const nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
            if (root.is_discarded() || !root.is_object() || !root.contains("components") || !root["components"].is_object())
                return false;
            const nlohmann::json& components = root["components"];
            if (!components.contains("Health"))
                return false;
            return applyHealthObject(components["Health"], settings);
        }

    } // namespace

    HealthSettings archetypeHealthSettings(std::string_view archetypeId)
    {
        HealthSettings settings;
        if (const Archetype* archetype = findArchetype(archetypeId))
        {
            if (!healthFromArchetype(*archetype, settings))
                noteMissingHealth(archetypeId.empty() ? std::string_view("entity") : archetypeId);
            return settings;
        }
        if (!contentDatabaseLoaded() && healthFromArchetypeFile(archetypeId, settings))
            return settings;
        noteMissingHealth(archetypeId.empty() ? std::string_view("entity") : archetypeId);
        return settings;
    }

    void ensureHumanoidBody(World& world, Entity e, const HealthSettings& hp, const Math::Vector3f& halfExtents)
    {
        if (!world.alive(e))
            return;

        if (!world.has<HealthComponent>(e))
        {
            HealthComponent hc{};
            hc.health = Health{ hp };
            world.emplace<HealthComponent>(e, std::move(hc));
        }
        if (!world.has<HitReactionComponent>(e))
        {
            HitReactionSettings hit{};
            hit.stunSeconds       = 0.28f;
            hit.knockbackDistance = 1.1f;
            hit.knockbackSeconds  = 0.14f;
            HitReactionComponent hr{};
            hr.hit.setSettings(hit);
            world.emplace<HitReactionComponent>(e, std::move(hr));
        }
        if (!world.has<HittableComponent>(e))
        {
            HittableComponent h{};
            h.halfExtents = halfExtents;
            world.emplace<HittableComponent>(e, h);
        }
        if (!world.has<Combat::HitVolumesComponent>(e))
            world.emplace<Combat::HitVolumesComponent>(e);
    }

    namespace
    {
        void applyPlayerMovementFile(PlayerMotorSettings& settings)
        {
            EntityMovement move;
            move.walkSpeed       = settings.walkSpeed;
            move.runSpeed        = settings.sprintSpeed;
            move.acceleration    = settings.acceleration;
            move.gravity         = settings.gravity;
            move.jumpSpeed       = settings.jumpSpeed;
            move.doubleJumpSpeed = settings.doubleJumpSpeed;
            move.slideMinWallXZ  = settings.slideMinWallXZ;
            if (!loadEntityMovementType("player", move))
                return;
            settings.walkSpeed       = move.walkSpeed;
            settings.sprintSpeed     = move.runSpeed;
            settings.acceleration    = move.acceleration;
            settings.gravity         = move.gravity;
            settings.jumpSpeed       = move.jumpSpeed;
            settings.doubleJumpSpeed = move.doubleJumpSpeed;
            settings.slideMinWallXZ  = move.slideMinWallXZ;
        }

        bool tagIsWolf(const TagComponent* tag)
        {
            return tag && (tag->name == "Wolf" || tag->name == "wolf");
        }

        void applyNpcMovementFile(World& world, Entity e, const char* typeName)
        {
            if (!typeName || typeName[0] == '\0' || !world.alive(e))
                return;

            EntityMovement move;
            const AI::PackSettings pack{};
            move.walkSpeed    = pack.walkSpeed;
            move.runSpeed     = pack.sprintSpeed;
            move.acceleration = pack.acceleration;

            Combat::JumpAttackDef def{};
            JumpAttackComponent*   jac = world.get<JumpAttackComponent>(e);
            if (jac)
                def = jac->jump.def();
            move.gravity             = def.gravity;
            move.jumpSpeed           = def.leapVerticalSpeed;
            move.leapForwardSpeed    = def.leapForwardSpeed;
            move.leapForwardSpeedMax = def.leapForwardSpeedMax;

            if (!loadEntityMovementType(typeName, move))
                return;

            if (AiAgentComponent* ai = world.get<AiAgentComponent>(e))
            {
                ai->walkSpeed     = move.walkSpeed;
                ai->runSpeed      = move.runSpeed;
                ai->acceleration  = move.acceleration;
                ai->authoredMove  = true;
                ai->slideMinWallXZ = move.slideMinWallXZ;
            }
            if (jac)
            {
                def.gravity             = move.gravity;
                def.leapVerticalSpeed   = move.jumpSpeed;
                def.leapForwardSpeed    = move.leapForwardSpeed;
                def.leapForwardSpeedMax = move.leapForwardSpeedMax;
                jac->jump.setDef(def);
            }
        }
    } // namespace

    void ensureLocalPlayerRig(const CharacterHost& host, Entity e, WeaponHitFn hitFn, void* hitUser)
    {
        if (!host.world.alive(e))
            return;

        if (!host.world.has<PlayerMotorComponent>(e))
            host.world.emplace<PlayerMotorComponent>(e);
        if (PlayerMotorComponent* motor = host.world.get<PlayerMotorComponent>(e))
            applyPlayerMovementFile(motor->motor.settings());
        if (!host.world.has<HsmGraphComponent>(e))
        {
            HsmGraphComponent hsm{};
            const EntityMaster playerMaster = loadEntityMasterType("player");
            const std::string  hsmPath      = playerMaster.hsm.empty() ? std::string("ai/player.hsm.json") : playerMaster.hsm;
            hsm.def                         = host.assets.tryLoadHsmGraph(hsmPath);
            hsm.instance                    = std::make_unique<HsmGraphInstance>();
            const bool built                = hsm.def ? hsm.instance->build(*hsm.def) : hsm.instance->build(makePlayerHsmGraph());
            if (!built)
                DE_LOG_WARN(LogCategory::AI, "Play: player HSM build failed");
            else
            {
                hsm.instance->start();
                host.world.emplace<HsmGraphComponent>(e, std::move(hsm));
            }
        }
        const EntityCombat& playerCombat = entityCombatProfile(host.world, e);
        if (!host.world.has<WeaponLoadoutComponent>(e))
        {
            auto& wlc   = host.world.emplace<WeaponLoadoutComponent>(e);
            wlc.loadout = std::make_unique<WeaponLoadout>();
            wlc.loadout->setHitListener(hitFn, hitUser);
            const WeaponTuning& tuning = weaponTuning();
            MeleeWeaponDesc sword = wlc.loadout->melee().desc();
            sword.damage          = tuning.swordDamage;
            sword.range           = tuning.swordRange;
            sword.hitDelay        = playerCombat.swordHitDelay;
            sword.maxVertical     = playerCombat.meleeVertical;
            sword.singleTarget    = true;
            wlc.loadout->melee().setDesc(sword);
            ProjectileWeaponDesc rifle = wlc.loadout->projectile().desc();
            rifle.damage               = tuning.rifleDamage;
            rifle.maxRange             = tuning.rifleRange;
            wlc.loadout->projectile().setDesc(rifle);
            wlc.slot = wlc.loadout->slot();
        }
        else if (WeaponLoadoutComponent* wlc = host.world.get<WeaponLoadoutComponent>(e); wlc && wlc->loadout)
        {
            wlc->loadout->setHitListener(hitFn, hitUser);
            // The weapons JSON is the source of damage and range, also for a loadout that already exists.
            const WeaponTuning& tuning = weaponTuning();
            MeleeWeaponDesc     sword  = wlc->loadout->melee().desc();
            sword.damage               = tuning.swordDamage;
            sword.range                = tuning.swordRange;
            wlc->loadout->melee().setDesc(sword);
            ProjectileWeaponDesc rifle = wlc->loadout->projectile().desc();
            rifle.damage               = tuning.rifleDamage;
            rifle.maxRange             = tuning.rifleRange;
            wlc->loadout->projectile().setDesc(rifle);
        }
        if (!host.world.has<ThrowableBeltComponent>(e))
            host.world.emplace<ThrowableBeltComponent>(e);
        if (!host.world.has<JumpAttackComponent>(e))
        {
            auto& jac                 = host.world.emplace<JumpAttackComponent>(e);
            Combat::JumpAttackDef def = jac.jump.def();
            def.telegraphSeconds      = 0.0f;
            def.cooldown              = playerCombat.jumpCooldown;
            def.teamFilter            = static_cast<uint8_t>(playerCombat.team);
            def.connectDamage         = playerCombat.jumpConnectDamage;
            def.connectPoise          = playerCombat.jumpConnectPoise;
            def.poundDamage           = playerCombat.jumpPoundDamage;
            def.poundPoise            = playerCombat.jumpPoundPoise;
            def.knockdownDuration     = playerCombat.jumpKnockdown;
            def.knockdownForce        = playerCombat.jumpKnockdownForce;
            def.leapVerticalSpeed     = playerCombat.jumpLeapVertical;
            def.homingRate            = playerCombat.jumpHoming;
            def.connectFlags          = Combat::DamageFlags::CanBlock | Combat::DamageFlags::HardCc | Combat::DamageFlags::Knockdown;
            jac.jump.setDef(def);
        }
        if (!host.world.has<Combat::StatusEffectComponent>(e))
            host.world.emplace<Combat::StatusEffectComponent>(e);
        if (!host.world.has<Combat::PoiseComponent>(e))
        {
            Combat::PoiseComponent poise{};
            poise.maxPoise    = playerCombat.poiseMax;
            poise.regenPerSec = playerCombat.poiseRegen;
            poise.regenDelay  = playerCombat.poiseRegenDelay;
            poise.reset();
            host.world.emplace<Combat::PoiseComponent>(e, poise);
        }
        Combat::equipPlayerShield(host.world, e);
        attachPlayerSounds(host.world, host.pins, host.assets, host.audio, e, host.ground);
        applySkillProfile(host.world, e, "player");
    }

    void configureNpc(const CharacterHost& host, Entity e, NpcKind kind)
    {
        if (!host.world.alive(e))
            return;

        const bool wolf = kind == NpcKind::Wolf;
        const ArchetypeParamsComponent* params = host.world.get<ArchetypeParamsComponent>(e);
        if (HittableComponent* hit = host.world.get<HittableComponent>(e))
            hit->halfExtents = wolf ? Math::Vector3f{ 0.45f, 0.45f, 0.70f } : Math::Vector3f{ 0.4f, 0.7f, 0.4f };
        if (wolf)
        {
            if (TagComponent* tag = host.world.get<TagComponent>(e))
                tag->name = "Wolf";
            applySpeciesCombat(host.world, e);
            clearInteractable(host.world, e);
        }
        else if (!host.world.has<InteractableComponent>(e))
            setInteractable(host.world, e, InteractKind::Guard, kInteractBodyRange);
        if (params && !params->skillProfile.empty())
            applySkillProfile(host.world, e, params->skillProfile.c_str());
        else if (wolf)
            applySkillProfile(host.world, e, "wolf");
        attachHunterSounds(host.world, host.pins, host.assets, host.audio, e, host.ground, wolf);
        applyNpcMovementFile(host.world, e, npcMovementProfile(host.world, e, wolf));
    }

    ContentModelResult attachNpcVisual(const CharacterHost& host, Entity e, NpcKind kind, ModelAttach mode)
    {
        const char* archetypeId = kind == NpcKind::Wolf ? "core:wolf" : "core:hunter";
        const std::string path = archetypeModelPath(archetypeId);
        if (path.empty())
        {
            DE_LOG_WARN(LogCategory::Core, "Play: '{}' has no Model path", archetypeId);
            configureNpc(host, e, kind);
            return {};
        }
        const ContentModelResult result = attachContentModel(host, e, path.c_str(), mode);
        configureNpc(host, e, kind);
        return result;
    }

    const char* npcMovementProfile(World& world, Entity e, bool wolf)
    {
        // An explicit mod profile wins over the species default, here and after a save load.
        if (const ArchetypeParamsComponent* params = world.get<ArchetypeParamsComponent>(e); params && !params->movementType.empty())
            return params->movementType.c_str();
        return wolf ? "wolf" : "hunter";
    }

    void applyAuthoredMovement(World& world)
    {
        world.each<PlayerMotorComponent>([&](Entity, PlayerMotorComponent& motor) {
            applyPlayerMovementFile(motor.motor.settings());
        });
        world.each<AiAgentComponent>([&](Entity e, AiAgentComponent&) {
            const TagComponent* tag  = world.get<TagComponent>(e);
            const bool          wolf = tagIsWolf(tag);
            applyNpcMovementFile(world, e, npcMovementProfile(world, e, wolf));
            if (!wolf && !world.has<InteractableComponent>(e))
                setInteractable(world, e, InteractKind::Guard, kInteractBodyRange);
        });
    }

} // namespace Dark
