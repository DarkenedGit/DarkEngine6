#include "Play/PlaySession.h"
#include "Play/SimTicks.h"
#include "Play/ReplicatedActors.h"
#include "Play/PlayPawnVital.h"
#include "Play/PlayPawnWeapon.h"

#include "AI/AiComponents.h"
#include "AI/Motive.h"
#include "ContentDb/ContentDb.h"
#include "AI/Exposure.h"
#include "AI/AiSystem.h"
#include "Collision/Occlusion.h"
#include "AI/HsmGraphComponent.h"
#include "Animation/AnimGraphComponent.h"
#include "Animation/Locomotion.h"
#include "Audio/SoundComponents.h"
#include "Character/ArmorView.h"
#include "Character/DamageEntity.h"
#include "Character/FallDamage.h"
#include "Character/HealthComponent.h"
#include "Character/HitReaction.h"
#include "Character/PlayerStealth.h"
#include "Character/ItemView.h"
#include "Character/PlayerMotorComponent.h"
#include "Character/ShieldView.h"
#include "Character/SkillComponent.h"
#include "Character/SkillXp.h"
#include "Character/SwordView.h"
#include "Character/ThrowableView.h"
#include "Collision/Collision.h"
#include "Collision/StaticCollision.h"
#include "Combat/ArmorComponent.h"
#include "Combat/ArmorPieces.h"
#include "Combat/DefenseComponent.h"
#include "Combat/PoiseComponent.h"
#include "Combat/StatusDot.h"
#include "Combat/HitVolumes.h"
#include "Combat/JumpAttackComponent.h"
#include "Combat/JumpAttackResolve.h"
#include "Combat/StatusEffectComponent.h"
#include "Core/Log.h"
#include "Gameplay/Item.h"
#include "ECS/Components.h"
#include "Gameplay/HealthPack.h"
#include "Gameplay/Inventory.h"
#include "Gameplay/LootMark.h"
#include "Gameplay/PowerComponents.h"
#include "Gameplay/PowerSystem.h"
#include "Gameplay/Quest.h"
#include "Gameplay/ThrowableBelt.h"
#include "Gameplay/ThrowableCatalog.h"
#include "Input/Input.h"
#include "Math/MathHelper.h"
#include "Math/Quaternion.h"
#include "Math/Ray3f.h"
#include "Math/Sphere3f.h"
#include "Particles/StatusFxDriver.h"
#include "Physics/FoliageCollision.h"
#include "Physics/PhysicsBodyComponent.h"
#include "Physics/PhysicsWorld.h"
#include "Play/AimPosture.h"
#include "Play/AimTuning.h"
#include "Play/AttachedLights.h"
#include "Weapons/AimCone.h"
#include "Play/Carry.h"
#include "Play/ContactGrind.h"
#include "Play/Crow.h"
#include "Play/GuardVoice.h"
#include "Play/HunterCue.h"
#include "Play/Interaction.h"
#include "Play/HunterTick.h"
#include "Play/PhysicsGround.h"
#include "Play/PlayerFlashlight.h"
#include "Play/PlayLean.h"
#include "Play/PlayLook.h"
#include "Play/PlayMotor.h"
#include "Play/ShoulderCamera.h"
#include "Play/Spawner.h"
#include "Play/ThrowableHost.h"
#include "Play/WeaponFire.h"
#include "Render/Camera3D.h"
#include "Water/Underwater.h"
#include "Save/ProgressComponents.h"
#include "Scene/EntityCombat.h"
#include "Terrain/TerrainGrid.h"
#include "Weapons/WeaponLoadoutComponent.h"

#include <cmath>
#include <cstring>

namespace Dark
{
    namespace
    {
        Entity listenerOf(const PlayHost& host)
        {
            return host.cameraEntity.valid() ? host.cameraEntity : host.player;
        }

        FacilityHost facilityHostOf(const PlayHost& host, const PlayRuntime& rt)
        {
            FacilityHost out;
            out.world      = host.world;
            out.ai         = host.ai;
            out.audio      = host.audio;
            out.assets     = host.assets;
            out.player     = host.player;
            out.listener   = listenerOf(host);
            out.cubes      = host.cubes;
            out.cubeCount  = host.cubeCount;
            out.heightAt   = host.heightAt;
            out.heightUser = host.user;
            out.submerged  = rt.submerged;
            return out;
        }

        void applyPlayerShieldSettings(PlayRuntime& runtime, World* world, Entity player)
        {
            const EntityCombat& combat = (world && player.valid()) ? entityCombatProfile(*world, player) : combatProfileForId("core:player");
            Combat::ShieldSettings shield;
            shield.raiseSeconds   = combat.shieldRaise;
            shield.moveSpeedScale = combat.shieldMoveScale;
            shield.blockArcDeg    = combat.shieldArc;
            runtime.offhand.shield.setSettings(shield);
            runtime.chargeSettings.parryStunSeconds        = combat.parryStun;
            runtime.chargeSettings.chargedParryStunSeconds = combat.chargedParryStun;
            runtime.chargeSettings.attackDamageScale       = weaponTuning().chargedScale;
        }

        void publishWeaponBlocks(PlayRuntime& runtime, FacilityState& facility, const PlayHost& host)
        {
            publishDoorBlocks(facility, facilityHostOf(host, runtime));
            runtime.weaponBlocks     = facility.blockCount > 0 ? facility.blocks : nullptr;
            runtime.weaponBlockCount = runtime.weaponBlocks ? facility.blockCount : 0;
        }

        bool playerReadyForTakedown(const PlayHost& host, const FacilityState& facility)
        {
            World* world = host.world;
            if (!world || !host.player.valid())
                return false;
            const HealthComponent* hp = world->get<HealthComponent>(host.player);
            if (!hp || !hp->health.alive())
                return false;
            const PlayerMotorComponent* pmc = world->get<PlayerMotorComponent>(host.player);
            if (!pmc)
                return false;
            const PlayerMoveState state = pmc->motor.state();
            if (state != PlayerMoveState::Grounded && state != PlayerMoveState::Crouch)
                return false;
            if (facility.hiddenIn.valid())
                return false;
            if (const PlayerStealthComponent* stealth = world->get<PlayerStealthComponent>(host.player))
            {
                if (stealth->hidden)
                    return false;
            }
            if (const HitReactionComponent* hr = world->get<HitReactionComponent>(host.player))
            {
                if (hr->hit.stunned())
                    return false;
            }
            if (const Combat::StatusEffectComponent* st = world->get<Combat::StatusEffectComponent>(host.player))
            {
                if (st->hasHardCc())
                    return false;
            }
            return true;
        }
    } // namespace

    int grantInventoryItem(World& world, Audio::AudioSystem& audio, AssetManager& assets, Entity listener, InventoryComponent& inv, const ItemStack& item)
    {
        if (!item.def || item.count <= 0)
            return 0;
        const int added = addItem(inv, *item.def, item.count);
        if (added <= 0)
        {
            DE_LOG_INFO("Inventory: bag full");
            return 0;
        }
        DE_LOG_INFO("Inventory: picked up {} x{}", item.def->name, added);
        playSoundCue(world, audio, assets, listener, "click");
        const bool wearable = item.def->slot != EquipSlot::None && (item.def->type == ItemType::Armor || item.def->type == ItemType::Tool);
        if (wearable && inv.equipped[static_cast<int>(item.def->slot)].empty())
        {
            for (int i = 0; i < InventoryComponent::kBagSize; ++i)
            {
                if (inv.bag[i].def == item.def && equipItem(inv, i))
                {
                    DE_LOG_INFO("Inventory: wearing {}", item.def->name);
                    break;
                }
            }
        }
        return added;
    }

    void PlaySession::bind(void (*fill)(void* user, PlayHost& host), void* user)
    {
        m_fill = fill;
        m_user = user;
    }

    void PlaySession::pull()
    {
        m_host = {};
        if (m_fill)
            m_fill(m_user, m_host);
        m_host.guardVoice    = m_guardVoice.get();
        m_host.crows         = m_crowModels.get();
        m_host.shield        = m_shield;
        m_host.muzzle        = m_muzzle;
        m_host.cameraEntity  = m_camera;
        m_host.session       = m_session;
        m_feedback.muzzle    = &m_muzzle;
        installPlayFeedback(m_host, &m_feedback);
    }

    void PlaySession::resetPawn()
    {
        m_simTimers.clear();
        pull();
        // Editor stop and Sandbox boot land here. Drop a hook that still points at the old AiSystem.
        if (m_host.audio)
            m_host.audio->setStimulusReport(nullptr, nullptr);
        PlayRuntime& r = m_rt;
        r.crouchLatch       = false;
        r.footstepAcc       = 0.0f;
        r.swingSide         = 1;
        r.jumpAttackBuffer  = 0.0f;
        r.swingLock         = 0.0f;
        r.lean              = 0.0f;
        r.leanApplied       = 0.0f;
        r.leanRightBlocked  = false;
        r.leanClipBlock     = false;
        r.leanSawShoot      = false;
        r.sprintApplied     = false;
        r.comboWindow       = 0.0f;
        r.blockRecoil       = 0.0f;
        r.faceYaw           = 0.0f;
        r.faceLeft          = 0.0f;
        r.shieldBump        = 0.0f;
        r.comboStep         = 0;
        r.comboCount        = 0;
        r.swingCharged      = false;
        r.fireQuick         = false;
        r.fireCharged       = false;
        r.wet               = false;
        r.submerged         = false;
        r.swimDiveEdge      = false;
        r.swimStandEdge     = false;
        r.deadTimer         = 0.0f;
        r.spawnAge          = 0.0f;
        r.hurtTimer         = 0.0f;
        r.shake             = 0.0f;
        r.shakeTime         = 0.0f;
        r.hitStop           = 0.0f;
        r.hitStopStamp      = 0;
        r.predictor.clear();
        r.underAmount       = 0.0f;
        r.groundProbeY      = 0.0f;
        r.climbOffer        = false;
        r.climbDown         = false;
        r.climbAt           = {};
        r.haveSpawn         = false;
        r.spawn             = {};
        r.lowerBodyYaw      = 0.0f;
        r.offhand.reset();
        r.aim.reset();
        r.aimOffset   = {};
        r.sway.t      = 0.0f;
        r.swayYaw     = 0.0f;
        r.swayPitch   = 0.0f;
        r.aimHold     = {};
        r.steadyMeter = 1.0f;
        r.showSteady  = false;
        applyPlayerShieldSettings(r, m_host.world, m_host.player);
        r.attackCharge.reset();
        r.blockCharge.reset();
        r.chargeWindup = {};
        for (const ItemDef*& worn : r.wornArmor)
            worn = nullptr;
    }

    void PlaySession::startQuest(std::string_view id)
    {
        m_rt.quest.start(id);
    }

    void PlaySession::setSimPaused(bool paused)
    {
        m_simPaused = paused;
        m_simStep   = false;
    }

    void PlaySession::requestSimStep()
    {
        if (m_simPaused)
            m_simStep = true;
    }

    void PlaySession::consumeSimStep()
    {
        m_simStep = false;
    }

    PlaySession::PlaySession() :
        m_guardVoice(std::make_unique<GuardVoice>()),
        m_crowModels(std::make_unique<CrowModels>())
    {
    }

    PlaySession::~PlaySession() = default;

    void PlaySession::setSimTimeScale(float scale)
    {
        if (!(scale > 0.0f))
            scale = 1.0f;
        if (scale < kSimTimeScaleMin)
            scale = kSimTimeScaleMin;
        if (scale > kSimTimeScaleMax)
            scale = kSimTimeScaleMax;
        m_simTimeScale = scale;
    }

    float PlaySession::scaleDt(float dt)
    {
        if (!(dt > 0.0f))
            return 0.0f;
        m_rt.predictor.tick(dt);
        dt = planSimTicks(dt, m_simTimeScale).total;
        if (m_rt.shake > 0.0f)
        {
            m_rt.shakeTime += dt;
            m_rt.shake = Math::Max(0.0f, m_rt.shake - dt * 0.5f);
        }
        if (m_rt.hitStop > 0.0f)
        {
            m_rt.hitStop -= dt;
            dt *= 0.05f;
        }
        return dt;
    }

    ImpactFxHost PlaySession::impact()
    {
        ImpactFxHost host;
        host.world       = m_host.world;
        host.scene       = m_host.scene;
        host.renderer    = m_host.renderer;
        host.terrain     = m_host.terrain;
        host.ground      = m_host.ground;
        host.contactGrid = (m_host.terrain && m_host.terrain->valid()) ? m_host.terrain : nullptr;
        host.targets     = &m_rt.targets;
        return host;
    }

    bool PlaySession::boneWorld(Entity e, const char* bone, Math::Vector3f& out) const
    {
        World* world = m_host.world;
        if (!world || !bone)
            return false;
        const TransformComponent* xf = world->get<TransformComponent>(e);
        const AnimGraphComponent* ag = world->get<AnimGraphComponent>(e);
        const Skeleton*           sk = ag ? ag->graph.skeleton() : nullptr;
        if (!xf || !sk)
            return false;
        const AnimPose& pose = ag->graph.player().pose();
        for (size_t j = 0; j < sk->joints.size() && j < pose.boneCount; ++j)
        {
            if (sk->joints[j].name == bone)
            {
                out = (pose.jointWorld[j] * worldMatrix(*xf)).GetTranslation();
                return true;
            }
        }
        return false;
    }

    float PlaySession::terrainHeight(float x, float z) const
    {
        if (m_host.terrain && m_host.terrain->valid())
            return m_host.terrain->heightAtWorld(x, z);
        if (m_host.heightAt)
            return m_host.heightAt(m_host.user, x, z);
        return 0.0f;
    }

    Collision::RayHit3D PlaySession::onTerrainRay(void* user, const Math::Ray3f& ray, float maxDistance)
    {
        auto* self = static_cast<PlaySession*>(user);
        if (!self || !self->m_host.terrain)
            return {};
        return self->m_host.terrain->raycast(ray, maxDistance);
    }

    float PlaySession::onTerrainHeight(void* user, float x, float z)
    {
        auto* self = static_cast<PlaySession*>(user);
        return self ? self->terrainHeight(x, z) : 0.0f;
    }

    PlayerCombatHooks PlaySession::combatHooks()
    {
        PlayerCombatHooks hooks;
        hooks.raycastTerrain = &PlaySession::onTerrainRay;
        hooks.terrainHeight  = &PlaySession::onTerrainHeight;
        hooks.terrainUser    = this;
        hooks.refreshCamera  = &PlaySession::onRefreshCamera;
        hooks.cameraUser     = this;
        return hooks;
    }

    void PlaySession::onRefreshCamera(void* user)
    {
        if (auto* self = static_cast<PlaySession*>(user))
            self->tickCamera();
    }

    float PlaySession::onCarryHeight(void* user, float x, float z)
    {
        return onTerrainHeight(user, x, z);
    }

    void PlaySession::onCarryHidden(void* user)
    {
        auto* self = static_cast<PlaySession*>(user);
        if (self)
            self->m_rt.quest.event("body_hidden");
    }

    void PlaySession::onPowerClick(void* user)
    {
        auto* self = static_cast<PlaySession*>(user);
        if (!self || !self->m_host.world || !self->m_host.audio || !self->m_host.assets)
            return;
        playSoundCue(*self->m_host.world, *self->m_host.audio, *self->m_host.assets, listenerOf(self->m_host), "click");
    }

    float PlaySession::audioOcclusion(void* user, const Math::Vector3f& listener, const Math::Vector3f& source)
    {
        const auto* self = static_cast<const PlaySession*>(user);
        return self ? Collision::soundOcclusion(self->m_facility.blocks, self->m_facility.blockCount, listener, source) : 0.0f;
    }

    void PlaySession::onJumpHits(void* user, const Combat::DamageEvent* events, int count)
    {
        if (auto* self = static_cast<PlaySession*>(user))
            resolvePlayerJumpHits(self->m_host, self->m_rt, self->m_combat, events, count);
    }

    void PlaySession::applyHostHit(const Combat::DamageEvent& ev)
    {
        pull();
        if (!m_host.world || !ev.target.valid() || ev.target != m_host.player)
            return;
        resolvePlayerJumpHits(m_host, m_rt, m_combat, &ev, 1);
    }

    void PlaySession::onHunterCue(void* user, Entity hunter, const char* cue)
    {
        auto* self = static_cast<PlaySession*>(user);
        if (!self || !self->m_host.world || !self->m_host.audio || !self->m_host.assets)
            return;
        playHunterCue(
            *self->m_host.world, *self->m_host.audio, *self->m_host.assets, hunter, cue,
            [](void* stepUser, Entity e, const char* stepCue) { return impactIsStepCue(static_cast<PlaySession*>(stepUser)->impact(), e, stepCue); },
            [](void* markUser, Entity e) { spawnHunterFootmark(static_cast<PlaySession*>(markUser)->impact(), e); }, self);
    }

    WeaponWorldQuery PlaySession::weaponQuery()
    {
        pull();
        return makePlayerWeaponQuery(m_host, m_rt, combatHooks());
    }

    void PlaySession::respawn()
    {
        World*       world = m_host.world;
        const Entity body  = m_host.player;
        if (!world)
            return;
        if (TransformComponent* xf = body.valid() ? world->get<TransformComponent>(body) : nullptr)
            xf->position = m_rt.spawn;
        if (PlayerMotorComponent* pmc = body.valid() ? world->get<PlayerMotorComponent>(body) : nullptr)
            pmc->motor.reset();
        m_rt.lowerBodyYaw      = 0.0f;
        m_rt.lean              = 0.0f;
        m_rt.leanApplied       = 0.0f;
        m_rt.leanRightBlocked  = false;
        m_rt.leanClipBlock     = false;
        m_rt.leanSawShoot      = false;
        m_rt.sprintApplied     = false;
        if (AnimGraphComponent* ag = body.valid() ? world->get<AnimGraphComponent>(body) : nullptr)
            ag->graph.player().setLowerBodyYaw(0.0f);
        if (HealthComponent* hc = body.valid() ? world->get<HealthComponent>(body) : nullptr)
            hc->health.revive();
        if (HitReactionComponent* hr = body.valid() ? world->get<HitReactionComponent>(body) : nullptr)
        {
            hr->hit.reset();
            if (Combat::HitVolumesComponent* volumes = world->get<Combat::HitVolumesComponent>(body))
                Combat::clearHitPartState(*volumes);
        }
        if (JumpAttackComponent* jac = body.valid() ? world->get<JumpAttackComponent>(body) : nullptr)
            jac->jump.cancel(Combat::JumpAttackCancel::ForceIdle);
        if (Combat::StatusEffectComponent* st = body.valid() ? world->get<Combat::StatusEffectComponent>(body) : nullptr)
            st->reset();
        if (body.valid() && m_host.audio)
            clearStatusFx(*world, m_host.audio, body);
        if (Combat::PoiseComponent* poise = body.valid() ? world->get<Combat::PoiseComponent>(body) : nullptr)
        {
            poise->reset();
            poise->hyperArmor = false;
        }
        m_rt.wet             = false;
        m_rt.submerged       = false;
        m_rt.underAmount     = 0.0f;
        m_rt.deadTimer       = 0.0f;
        m_rt.spawnAge        = 0.0f;
        m_rt.hurtTimer       = 0.0f;
        m_rt.jumpAttackBuffer = 0.0f;
        m_rt.offhand.reset();
        m_rt.aim.reset();
        applyPlayerShieldSettings(m_rt, world, body);
        if (SkillComponent* sk = body.valid() ? world->get<SkillComponent>(body) : nullptr)
            sk->seeArmed = false;
        m_rt.attackCharge.reset();
        m_rt.blockCharge.reset();
        m_rt.chargeWindup = {};
        m_rt.fireQuick    = false;
        m_rt.fireCharged  = false;
        if (WeaponLoadoutComponent* wlc = body.valid() ? world->get<WeaponLoadoutComponent>(body) : nullptr)
        {
            if (wlc->loadout)
                wlc->loadout->clear();
        }
        if (m_host.onRespawn)
            m_host.onRespawn(playHookUser(m_host));
        reportLocalPawnVital(m_host);
        DE_LOG_INFO("Player: respawned");
    }

    void PlaySession::onWeaponHit(const WeaponHit& hit)
    {
        pull();
        onPlayerWeaponHit(m_host, m_rt, m_combat, hit);
    }

    void PlaySession::switchWeapons()
    {
        pull();
        switchPlayerWeapons(m_host);
    }

    void stockPlayerKit(World& world, Entity player)
    {
        if (!player.valid() || !world.alive(player))
            return;
        if (!world.has<InventoryComponent>(player))
            world.emplace<InventoryComponent>(player);
        InventoryComponent* inv = world.get<InventoryComponent>(player);
        if (!inv)
            return;
        std::vector<LoadoutGrant> grants;
        if (!loadStartingLoadout(grants))
            reportCatalogIssue("Play", "player/loadout.json did not load; the player starts without the authored kit");
        const bool hadSword = hasItem(*inv, "sword");
        const bool hadRifle = hasItem(*inv, "rifle");
        for (const LoadoutGrant& grant : grants)
        {
            if (grant.id == "medkit")
            {
                if (hadSword || hadRifle || countItem(*inv, "medkit") > 0)
                    continue;
            }
            else if (countItem(*inv, grant.id) > 0)
                continue;
            if (const ItemDef* def = tryFindItemDef(grant.id))
                addItem(*inv, *def, grant.count);
            else
                DE_LOG_WARN("Play: '{}' is not in the item catalog", grant.id);
        }
        ensurePlayerFlashlight(world, player);
    }

    void PlaySession::stockPlayer(Entity player)
    {
        pull();
        World* world = m_host.world;
        if (!world || !player.valid() || !world->alive(player))
            return;
        stockPlayerKit(*world, player);
        if (m_host.pins && m_host.assets && m_host.renderer)
            equipSword(*world, *m_host.pins, *m_host.assets, *m_host.renderer, player);
    }

    void PlaySession::stockHunter(Entity hunter)
    {
        pull();
        World* world = m_host.world;
        if (!world || !hunter.valid() || !m_host.pins || !m_host.assets || !m_host.renderer || !m_host.physics)
            return;
        const ItemDef* med = tryFindItemDef("medkit");
        if (!med)
        {
            DE_LOG_WARN("Play: medkit is not in the item catalog");
            return;
        }
        InventoryComponent inv;
        addItem(inv, *med, 1);
        if (InventoryComponent* existing = world->get<InventoryComponent>(hunter))
            *existing = inv;
        else
            world->emplace<InventoryComponent>(hunter, inv);
        removeArmor(*world, *m_host.pins, *m_host.physics, hunter);
        equipHunterArmor(*world, *m_host.pins, *m_host.assets, *m_host.renderer, hunter);
        equipSword(*world, *m_host.pins, *m_host.assets, *m_host.renderer, hunter);
    }

    PlayInteractPick PlaySession::pickInteract()
    {
        pull();
        World* world = m_host.world;
        if (!world || !m_host.camera)
            return {};
        return pickInteractable(*world, m_host.player, m_host.camera->GetPosition(), m_host.camera->GetLook(), 0.94f);
    }

    namespace
    {
        // Host: a client's takedown is checked a little wider than the client's own pick, for latency.
        // Takedowns check the guard's current pose: its awareness and facing must be current too.
        constexpr float kRemoteTakedownSlack = 0.75f;

        void reportTakedown(PlayHost& host, Entity target, Entity source, uint8_t seq)
        {
            World* world = host.world;
            if (!world || !host.onActorHit)
                return;
            const TransformComponent* gxf = world->get<TransformComponent>(target);
            const HealthComponent*    hp  = world->get<HealthComponent>(target);
            NetHitEvent               ev;
            ev.kind     = NetAttackKind::Takedown;
            ev.seq      = seq;
            ev.result   = NetHitResult::Damaged | NetHitResult::Killed;
            ev.health   = hp ? hp->health.hp() : 0.0f;
            ev.hitPoint = gxf ? gxf->position : Math::Vector3f{};
            host.onActorHit(host.user, target, source, ev);
        }
    } // namespace

    Entity PlaySession::takedownTarget()
    {
        pull();
        World* world = m_host.world;
        if (!world || !playerReadyForTakedown(m_host, m_facility))
            return {};
        publishWeaponBlocks(m_rt, m_facility, m_host);
        const EntityCombat& combat  = entityCombatProfile(*world, m_host.player);
        const Math::Sphere3f* spheres = m_host.sphereCount > 0 ? m_host.spheres : nullptr;
        // A client has no AI to read awareness from: it asks about the replica it stands behind.
        if (!m_host.simAuthority)
            return findReplicaTakedownTarget(*world, m_host.player, m_host.chaseReady, combat.takedownRange, combat.takedownHeight, combat.takedownBackDot, m_rt.weaponBlocks,
                                             m_rt.weaponBlockCount, spheres, m_host.sphereCount);
        return findTakedownTarget(*world, m_host.player, m_host.chaseReady, combat.takedownRange, combat.takedownHeight, combat.takedownBackDot, m_rt.weaponBlocks,
                                  m_rt.weaponBlockCount, spheres, m_host.sphereCount);
    }

    bool PlaySession::tryTakedown()
    {
        const Entity target = takedownTarget();
        World*       world  = m_host.world;
        if (!target.valid() || !world)
            return false;
        if (!m_host.simAuthority)
        {
            if (!m_host.onRemoteAttack)
                return false;
            NetAttackRequest req;
            req.kind = NetAttackKind::Takedown;
            const TransformComponent* pxf = world->get<TransformComponent>(m_host.player);
            const TransformComponent* gxf = world->get<TransformComponent>(target);
            if (!pxf || !gxf)
                return false;
            req.aimOrigin      = pxf->position;
            req.hitPoint       = gxf->position;
            Math::Vector3f dir = gxf->position - pxf->position;
            if (dir.MagnitudeSqrd() > 1.0e-6f)
                dir.Normalize();
            else
                dir = Math::Vector3f{ 0.0f, 0.0f, 1.0f };
            req.aimDir = dir;
            return m_host.onRemoteAttack(m_host.user, target, req);
        }
        if (!m_host.ai || !m_host.audio || !m_host.assets)
            return false;
        m_host.ai->applyHunterDamage(*world, target, 1.0e6f);
        if (const TransformComponent* gxf = world->get<TransformComponent>(target))
        {
            playSoundCueAt(*world, *m_host.audio, *m_host.assets, target, "grunt", gxf->position, AI::appliedCuePitch(world->get<AI::MotiveComponent>(target)));
            reportTakedown(m_host, target, m_host.player, 0);
        }
        DE_LOG_INFO("Player: takedown");
        m_rt.quest.event("takedown");
        return true;
    }

    HostWeaponStats PlaySession::hostWeaponStats() const
    {
        HostWeaponStats stats;
        if (World* world = m_host.world; world && m_host.player.valid())
        {
            const WeaponLoadoutComponent* wlc = world->get<WeaponLoadoutComponent>(m_host.player);
            if (wlc && wlc->loadout)
            {
                stats.meleeDamage  = wlc->loadout->melee().desc().damage;
                stats.meleeRange   = wlc->loadout->melee().desc().range;
                stats.rangedDamage = wlc->loadout->projectile().desc().damage;
                stats.rangedRange  = wlc->loadout->projectile().desc().maxRange;
            }
        }
        stats.chargedScale = m_rt.chargeSettings.attackDamageScale;
        return stats;
    }

    AttackVerdict PlaySession::applyRemoteAttack(Entity attacker, Entity target, const NetAttackRequest& request, uint32_t hostTick)
    {
        pull();
        World* world = m_host.world;
        if (!world || !m_host.simAuthority || !attacker.valid() || !target.valid() || !world->alive(attacker) || !world->alive(target))
            return AttackVerdict::TargetDead;
        const TransformComponent* axf = world->get<TransformComponent>(attacker);
        const TransformComponent* txf = world->get<TransformComponent>(target);
        const HealthComponent*    hp  = world->get<HealthComponent>(target);
        if (!axf || !txf)
            return AttackVerdict::TargetDead;
        // A reported death leaves the pawn in the world at hp 0. Local swings already
        // require a living pawn; a request after that restore must not land or spend
        // a cooldown or parry window.
        const HealthComponent* atkHp = world->get<HealthComponent>(attacker);
        if (!atkHp || !atkHp->health.alive())
            return AttackVerdict::TargetDead;
        publishWeaponBlocks(m_rt, m_facility, m_host);
        m_attackGate.setTuning(weaponTuning());
        m_attackGate.setWeapons(hostWeaponStats());
        AttackCheck check;
        check.attacker    = attacker.id();
        check.target      = target.id();
        check.attackerPos = axf->position;
        check.targetPos   = txf->position;
        check.targetAlive = hp && hp->health.alive() && world->has<AiAgentComponent>(target);
        check.request     = request;
        check.hostTick    = hostTick;
        if (const NetworkedComponent* nc = world->get<NetworkedComponent>(attacker))
        {
            check.weaponSlot     = nc->weaponSlot;
            check.weaponSlotTick = nc->weaponSlotTick;
            check.riflePutAway     = nc->riflePutAway;
            check.riflePutAwayTick = nc->riflePutAwayTick;
        }
        check.solids      = m_rt.weaponBlocks;
        check.solidCount  = m_rt.weaponBlockCount;
        check.spheres     = m_host.sphereCount > 0 ? m_host.spheres : nullptr;
        check.sphereCount = m_host.sphereCount;
        const AttackVerdict verdict = m_attackGate.check(check);
        if (verdict != AttackVerdict::Accepted)
            return verdict;

        const EntityCombat& profile = entityCombatProfile(*world, attacker);
        switch (request.kind)
        {
        case NetAttackKind::Melee:
        case NetAttackKind::Ranged:
        {
            WeaponHit hit;
            hit.point        = request.hitPoint;
            hit.direction    = request.aimDir;
            hit.normal       = request.aimDir * -1.0f;
            hit.damage       = m_attackGate.damageFor(request.kind, (request.flags & NetAttackFlags::Charged) != 0);
            hit.targetEntity = target;
            hit.hitTarget    = true;
            hit.weapon       = request.kind == NetAttackKind::Melee ? WeaponKind::Melee : WeaponKind::Projectile;
            hit.part         = request.part <= static_cast<uint8_t>(Combat::HitPart::Waist) ? static_cast<Combat::HitPart>(request.part) : Combat::HitPart::None;
            const WeaponHitOutcome out = applyWeaponHitFrom(m_host, m_rt, m_combat, attacker, target, hit, (request.flags & NetAttackFlags::Charged) != 0);
            reportActorHit(m_host, target, attacker, request.kind, hit, out, request.seq);
            return AttackVerdict::Accepted;
        }
        case NetAttackKind::Takedown:
        {
            const Math::Sphere3f* spheres = m_host.sphereCount > 0 ? m_host.spheres : nullptr;
            // Awareness and facing are the host's: a guard that turned or became alert since the client saw it refuses.
            if (!m_host.ai || !takedownAllowed(*world, attacker, target, profile.takedownRange + kRemoteTakedownSlack, profile.takedownHeight, profile.takedownBackDot,
                                                 m_rt.weaponBlocks, m_rt.weaponBlockCount, spheres, m_host.sphereCount))
                return AttackVerdict::NotFromBehind;
            m_attackGate.noteAccepted(attacker.id(), NetAttackKind::Takedown, request.tick, hostTick);
            m_host.ai->applyHunterDamage(*world, target, 1.0e6f);
            if (m_host.audio && m_host.assets)
                playSoundCueAt(*world, *m_host.audio, *m_host.assets, target, "grunt", txf->position, AI::appliedCuePitch(world->get<AI::MotiveComponent>(target)));
            reportTakedown(m_host, target, attacker, request.seq);
            return AttackVerdict::Accepted;
        }
        case NetAttackKind::Parry:
        {
            punishParriedAttacker(m_host, target, attacker, profile.parryInterrupt);
            if (m_host.onActorHit)
            {
                NetHitEvent ev;
                ev.kind     = NetAttackKind::Parry;
                ev.seq      = request.seq;
                ev.result   = NetHitResult::Parried | NetHitResult::Staggered;
                ev.health   = hp ? hp->health.hp() : 0.0f;
                ev.hitPoint = txf->position;
                ev.hitDir   = request.aimDir;
                m_host.onActorHit(m_host.user, target, attacker, ev);
            }
            return AttackVerdict::Accepted;
        }
        default:
            return AttackVerdict::BadKind;
        }
    }

    bool PlaySession::rejectPrediction(uint8_t seq)
    {
        uint8_t  cues  = 0;
        float    age   = 0.0f;
        uint32_t stamp = 0;
        if (!m_rt.predictor.reject(seq, cues, age, &stamp))
            return false;
        // Sounds already played; cut hit stop only if this prediction still owns it (a later
        // block or parry will have advanced hitStopStamp).
        if ((cues & HitCue::HitStop) && stamp != 0 && stamp == m_rt.hitStopStamp)
            m_rt.hitStop = 0.0f;
        return true;
    }

    void PlaySession::recordActorPoses(uint32_t hostTick)
    {
        pull();
        World* world = m_host.world;
        if (!world || !m_host.simAuthority)
            return;
        world->each<AiAgentComponent>([&](Entity e, AiAgentComponent&) {
            if (const TransformComponent* xf = world->get<TransformComponent>(e))
                m_attackGate.recordPose(e.id(), hostTick, xf->position);
        });
        m_attackGate.prunePoses(hostTick);
    }

    void PlaySession::noteHitOnRemotePawn(Entity pawn, Entity source, uint32_t hostTick)
    {
        m_attackGate.noteHitOnPawn(pawn.id(), source.id(), hostTick);
    }

    void PlaySession::forgetRemoteAttacker(Entity pawn)
    {
        m_attackGate.forget(pawn.id());
    }

    void PlaySession::playActorHitFeedback(Entity target, Entity source, const NetHitEvent& hit)
    {
        pull();
        if (!m_host.world)
            return;
        uint8_t predicted = 0;
        if (hit.seq != 0 && source.valid() && source == m_host.player &&
            m_rt.predictor.confirm(hit.seq, predicted) == HitReconcile::Duplicate)
            return;
        playRemoteHitFeedback(m_host, m_rt, target, source, hit, predicted);
        if (hit.kind == NetAttackKind::Takedown && source.valid() && source == m_host.player)
        {
            DE_LOG_INFO("Player: takedown");
            m_rt.quest.event("takedown");
        }
    }

    bool PlaySession::tryPickup()
    {
        World* world = m_host.world;
        if (!world || !m_host.player.valid())
            return false;
        const PlayInteractPick pick = pickInteract();
        if (handleFacilityUse(m_facility, facilityHostOf(m_host, m_rt), pick))
            return true;
        if (m_host.onUse && m_host.onUse(m_host.user, pick))
            return true;
        if (!m_host.pins || !m_host.physics || !m_host.audio || !m_host.assets)
            return false;
        if (carriedBody(*world).valid())
        {
            CarryView view{};
            view.world      = world;
            view.carrier    = m_host.player;
            view.look       = m_host.camera ? m_host.camera->GetLook() : Math::Vector3f{ 0.0f, 0.0f, 1.0f };
            view.heightAt   = &PlaySession::onCarryHeight;
            view.heightUser = this;
            dropCarriedBody(view);
            return true;
        }
        if (pick.kind == PlayInteract::Body)
        {
            takeCarriedBody(*world, m_host.player, pick.e, &PlaySession::onCarryHeight, this);
            DE_LOG_INFO("Player: picked up body");
            return true;
        }
        if (pick.kind == PlayInteract::Power)
        {
            const PowerBoxComponent* box = pick.e.valid() ? world->get<PowerBoxComponent>(pick.e) : nullptr;
            if (box)
            {
                const AI::Walkability* walk = m_host.ai ? &m_host.ai->walkability() : nullptr;
                setPowerCircuit(*world, pick.e, !box->on, true, walk, m_host.cloudTime, &m_rt.quest.tracker(), &PlaySession::onPowerClick, this);
            }
            return true;
        }
        if (pick.kind != PlayInteract::Item)
            return false;
        InventoryComponent* inv = world->get<InventoryComponent>(m_host.player);
        if (!inv)
            return false;
        const Entity e = pick.e;
        if (e.valid() && world->has<LootComponent>(e))
        {
            if (m_host.onLoot)
                m_host.onLoot(m_host.user, e);
            return true;
        }
        ItemPickupComponent* pickup = e.valid() ? world->get<ItemPickupComponent>(e) : nullptr;
        if (!pickup || pickup->item.empty() || !pickup->item.def)
            return false;
        if (throwableCatalog().find(pickup->item.def->id))
        {
            const std::string       id   = std::string(pickup->item.def->id);
            const CarryPickupResult took = takeCarryPickup(*world, *m_host.pins, *m_host.physics, e, throwableBelt(*world, m_host.player), nullptr);
            if (took.throwable)
            {
                DE_LOG_INFO("Throwable: picked up {}", id);
                playSoundCue(*world, *m_host.audio, *m_host.assets, listenerOf(m_host), "click");
            }
            return true;
        }
        const int added = grantInventoryItem(*world, *m_host.audio, *m_host.assets, listenerOf(m_host), *inv, pickup->item);
        pickup->item.count -= added;
        if (pickup->item.count <= 0)
            destroyPickup(*world, *m_host.pins, *m_host.physics, e);
        return true;
    }

    void PlaySession::tickCarry()
    {
        World* world = m_host.world;
        if (!world || !m_host.player.valid())
            return;
        CarryView view{};
        view.world      = world;
        view.carrier    = m_host.player;
        view.look       = m_host.camera ? m_host.camera->GetLook() : Math::Vector3f{ 0.0f, 0.0f, 1.0f };
        view.heightAt   = &PlaySession::onCarryHeight;
        view.heightUser = this;
        view.onHidden   = &PlaySession::onCarryHidden;
        view.user       = this;
        if (m_host.ai)
        {
            const std::vector<Math::AABox3f>& volumes = m_host.ai->concealVolumes();
            view.conceal      = volumes.empty() ? nullptr : volumes.data();
            view.concealCount = static_cast<int>(volumes.size());
        }
        tickCarriedBody(view);
    }

    bool playButtonHeld(const PlayHost& host, const char* action)
    {
        Input* input = host.input;
        if (!input || !action)
            return false;
        return (input->actionMouseDown(action) && !host.uiMouse) || (!host.uiKeys && input->actionDown(action)) || input->actionAxisHeld(action);
    }

    void PlaySession::tickSimulation(float dt)
    {
        if (!simAdvances())
            return;
        const SimTickPlan plan = planSimTicks(dt, 1.0f);
        for (int i = 0; i < plan.ticks; ++i)
        {
            if (m_host.input)
                m_host.input->setRepeatSimTick(i > 0);
            tickPawn(plan.tickDt);
            // The camera follows the last pawn tick, before the last world tick, as with a single tick.
            if (i + 1 == plan.ticks)
                tickCamera();
            tickWorld(plan.tickDt);
        }
        if (m_host.input)
            m_host.input->setRepeatSimTick(false);
        if (plan.ticks == 0)
        {
            // No time this frame (the first frame, or dt rounded to 0). Same calls as a single tick.
            tickPawn(0.0f);
            tickCamera();
            tickWorld(0.0f);
        }
    }

    namespace
    {
        bool rifleInHand(World* world, Entity body)
        {
            if (!world || !body.valid())
                return false;
            const WeaponLoadoutComponent* wlc = world->get<WeaponLoadoutComponent>(body);
            return wlc && wlc->loadout && wlc->loadout->activeKind() == WeaponKind::Projectile;
        }

        // Spring, sway, stance, and the steady meter share this pawn dt. The sample is stored so fire
        // and the reticle do not advance sway time again.
        void stepAimFeel(PlayRuntime& rt, float dt, const PlayerMotor* motor, bool rifleOut)
        {
            const AimTuning& tune = aimTuning();
            stepAimSpring(rt.aimOffset.yaw, tune.recoil.recoveryHalfLifeSeconds, dt);
            stepAimSpring(rt.aimOffset.pitch, tune.recoil.recoveryHalfLifeSeconds, dt);

            AimPostureInput posture;
            if (motor)
            {
                posture.state  = motor->state();
                posture.sprint = rt.sprintApplied;
                const Math::Vector3f vel = motor->velocity();
                posture.horizontalSpeed  = std::sqrt(vel.x * vel.x + vel.z * vel.z);
            }
            const float    stance    = stanceScale(classifyAimPosture(posture), tune.stance);
            const AimGait  gait      = aimGait(posture.horizontalSpeed);
            const HoldStep hold      = stepAimHold(rt.aimHold, tune.hold, rifleOut && rt.steadyAim, dt);
            rt.steadyMeter           = hold.meter01;
            rt.showSteady            = rifleOut && hold.showMeter;
            const float    holdScale = rifleOut ? hold.swayScale : 1.0f;
            const float    bodyScale = stance * holdScale;
            // A full walk keeps the authored sway. Slower movement shrinks and slows it.
            // Faster movement does the opposite. The stance bucket still multiplies.
            const float swayDt = (std::isfinite(dt) && dt > 0.0f) ? dt * gait.timeScale : dt;
            const AimAngles sway = sampleSway(rt.sway, tune.sway, rt.aim.alpha(), bodyScale * gait.amplitude, swayDt);
            const bool striding = posture.horizontalSpeed >= kAimStrideSpeed
                                && (posture.state == PlayerMoveState::Grounded || posture.state == PlayerMoveState::Swimming);
            const AimAngles swing = sampleArmSwing(tune.swing, rt.footstepAcc, rt.swingSide, posture.horizontalSpeed, striding, rt.aim.alpha(), bodyScale);
            rt.swayYaw   = sway.yaw + swing.yaw;
            rt.swayPitch = sway.pitch + swing.pitch;
        }
    } // namespace

    void PlaySession::tickPawn(float dt)
    {
        pull();
        World* world = m_host.world;
        Input* input = m_host.input;
        if (!world || !input)
            return;
        publishWeaponBlocks(m_rt, m_facility, m_host);

        m_rt.swimDiveEdge  = false;
        m_rt.swimStandEdge = false;
        m_rt.climbOffer    = false;
        m_rt.climbDown     = false;
        const Entity    body   = m_host.player;
        SkillComponent* skills = body.valid() ? world->get<SkillComponent>(body) : nullptr;
        if (skills)
            tickSkill(*skills, dt);
        TransformComponent* xf = body.valid() ? world->get<TransformComponent>(body) : nullptr;
        if (!xf)
        {
            if (!m_host.uiKeys)
                switchWeapons();
            return;
        }

        if (m_rt.swingLock > 0.0f)
            m_rt.swingLock -= dt;
        if (m_rt.comboWindow > 0.0f)
            m_rt.comboWindow -= dt;
        if (m_rt.blockRecoil > 0.0f)
            m_rt.blockRecoil -= dt;
        if (m_rt.faceLeft > 0.0f)
        {
            m_rt.faceLeft -= dt;
            m_rt.lookYaw = approachAngle(m_rt.lookYaw, m_rt.faceYaw, 12.0f, dt);
        }
        accumulatePlayLook(m_rt.lookYaw, m_rt.lookPitch, static_cast<float>(input->mouseDeltaX()), static_cast<float>(input->mouseDeltaY()), m_host.applyMouseLook,
                           input->actionAxis("look_yaw"), input->actionAxis("look_pitch"), dt);

        const float     mx    = m_host.uiKeys ? 0.0f : input->actionAxis("move_x");
        const float     mz    = m_host.uiKeys ? 0.0f : input->actionAxis("move_z");
        const PlayBasis basis = playBasis(m_rt.lookYaw, m_rt.lookPitch, mx, mz);
        const Math::Vector3f& flat  = basis.flat;
        const Math::Vector3f& right = basis.right;
        const Math::Vector3f& wish  = basis.wish;

        if (!m_rt.haveSpawn)
        {
            m_rt.spawn     = xf->position;
            m_rt.haveSpawn = true;
        }

        HealthComponent*               hc     = world->get<HealthComponent>(body);
        Health*                        hp     = hc ? &hc->health : nullptr;
        HitReactionComponent*          hr     = world->get<HitReactionComponent>(body);
        HitReaction*                   hitRx  = hr ? &hr->hit : nullptr;
        PlayerMotorComponent*          pmc    = world->get<PlayerMotorComponent>(body);
        PlayerMotor*                   motor  = pmc ? &pmc->motor : nullptr;
        JumpAttackComponent*           jac    = world->get<JumpAttackComponent>(body);
        Combat::JumpAttack*            jump   = jac ? &jac->jump : nullptr;
        Combat::StatusEffectComponent* status = world->get<Combat::StatusEffectComponent>(body);
        Combat::PoiseComponent*        poise  = world->get<Combat::PoiseComponent>(body);
        if (jump && (!hp || !hp->alive()))
            jump->cancel(Combat::JumpAttackCancel::NoPound);
        const bool ccLocked    = (hitRx && hitRx->stunned()) || (status && status->hasHardCc());
        const bool jumpBusy    = jump && jump->busy();
        const bool inAirCommit = jump && jump->inAirCommit();
        const bool canSteer    = hp && hp->alive() && !ccLocked && !(jump && jump->phase() == Combat::JumpAttackPhase::Pound);
        const Combat::HitVolumesComponent* partVolumes = world->get<Combat::HitVolumesComponent>(body);
        const bool shieldBlocked = Combat::hitVolumesBlockShield(partVolumes);
        const bool carriesLight = flashlightEquipped(world->get<InventoryComponent>(body));
        const bool toggleLight  = carriesLight && canSteer && !m_host.uiKeys && input->actionPressed("flashlight");
        bool       climbPressed = false;
        bool       pickupTook   = false;
        bool       takedownTook = false;
        if (!m_host.uiKeys && input->actionPressed("pickup"))
        {
            pickupTook   = tryPickup();
            climbPressed = canSteer && !pickupTook;
        }
        if (!m_host.uiKeys && input->actionPressed("takedown"))
            takedownTook = tryTakedown();
        if (toggleLight)
        {
            if (SkillComponent* sk = world->get<SkillComponent>(body))
                sk->seeArmed = true;
        }
        const bool attackDown = canSteer && !m_host.uiKeys && (input->actionDown("attack") || (m_host.allowMouseButtons && input->actionMouseDown("attack")));
        const bool airborneNow = motor && (motor->state() == PlayerMoveState::Jumping || motor->state() == PlayerMoveState::Falling);
        WeaponAttackInput chargeQuery{};
        chargeQuery.airborne  = airborneNow;
        chargeQuery.swimming  = motor && motor->state() == PlayerMoveState::Swimming;
        chargeQuery.ccLocked  = ccLocked;
        chargeQuery.jumpBusy  = jumpBusy;
        // Apply the weapon key before aim, so switching off the rifle drops the scope this tick.
        if (!m_host.uiKeys)
            switchWeapons();
        WeaponLoadout* held = nullptr;
        if (WeaponLoadoutComponent* wlc = world->get<WeaponLoadoutComponent>(body))
            held = (wlc->loadout) ? wlc->loadout.get() : nullptr;
        if (held)
            classifyWeaponAttack(chargeQuery, held->activeKind());
        const WeaponAttackDecision chargeDecision = decideWeaponAttack(chargeQuery);
        AimShieldInput hands{};
        hands.aimHeld       = canSteer && playButtonHeld(m_host, "aim");
        hands.shieldHeld    = canSteer && playButtonHeld(m_host, "shield");
        hands.rifleOut      = held && held->activeKind() == WeaponKind::Projectile;
        hands.shieldBlocked = shieldBlocked;
        const AimShieldDecision handsOut = decideAimOrShield(hands);
        const bool aimUp = handsOut.wantAim && !m_host.frozen && !m_facility.hiddenIn.valid();
        m_rt.aim.tick(dt, aimUp);
        const bool holdShield = handsOut.wantShield;
        Combat::DefenseComponent*  defense        = world->get<Combat::DefenseComponent>(body);
        if (defense)
            defense->tick(dt);
        Combat::PlayerChargeInput chargeIn{};
        chargeIn.dt              = dt;
        chargeIn.attackDown      = attackDown;
        chargeIn.canChargeAttack = canSteer && chargeDecision.allowCharge;
        chargeIn.holdShield      = holdShield;
        chargeIn.canHoldShield   = canSteer && !shieldBlocked;
        chargeIn.chargedParryUp  = defense && defense->chargedParry && defense->inParryWindow();
        Combat::PlayerChargeStep charge{};
        Combat::stepPlayerCharge(m_rt.attackCharge, m_rt.blockCharge, m_rt.chargeSettings, chargeIn, charge);
        m_rt.fireQuick   = charge.fireQuick;
        m_rt.fireCharged = charge.fireCharged;
        const bool wasBlocking = m_rt.offhand.shield.blocking();
        m_rt.offhand.tick(dt, charge.wantShield, toggleLight);
        if (defense)
        {
            if (charge.openChargedParry)
                Combat::openShieldParry(*defense, true, m_rt.chargeSettings);
            else if (!wasBlocking && m_rt.offhand.shield.blocking() && !m_rt.blockCharge.isCharged())
                Combat::openShieldParry(*defense, false, m_rt.chargeSettings);
            Combat::syncShieldDefense(*defense, m_rt.offhand.shield, m_rt.lookYaw);
        }

        PlayerMotorInput motorIn{};
        PlayMotorEdges   edges{};
        edges.sprintDown    = input->actionDown("sprint");
        edges.crouchPressed = input->actionPressed("crouch");
        edges.crouchDown    = input->actionDown("crouch");
        edges.jumpPressed   = input->actionPressed("jump");
        edges.jumpDown      = input->actionDown("jump");
        edges.forward       = input->actionPressed("dodge_forward");
        edges.back          = input->actionPressed("dodge_back");
        edges.left          = input->actionPressed("dodge_left");
        edges.right         = input->actionPressed("dodge_right");
        const bool leanRightHeld = input->actionDown("lean_right");
        if (!leanRightHeld)
            m_rt.leanRightBlocked = false;
        else if (pickupTook || takedownTook)
            m_rt.leanRightBlocked = true;
        const bool leanLeftDown  = !m_host.uiKeys && input->actionDown("lean_left");
        const bool leanRightDown = !m_host.uiKeys && leanRightHeld && !m_rt.leanRightBlocked;
        const bool leanStance    = motor && (motor->state() == PlayerMoveState::Grounded || motor->state() == PlayerMoveState::Crouch);
        const bool leanAllowed   = leanStance && canSteer && !jumpBusy && m_rt.swingLock <= 0.0f && !m_rt.leanClipBlock && !m_host.uiKeys && !m_host.frozen
                                && !m_facility.hiddenIn.valid();
        const float leanTarget   = cornerLeanTarget(leanLeftDown, leanRightDown, leanAllowed);
        const bool sprintAllowed = canSteer && !jumpBusy && !m_host.uiKeys && m_rt.swingLock <= 0.0f;
        buildPlayMotorInput(motorIn, m_rt.crouchLatch, wish, flat, right, canSteer, jumpBusy, m_host.uiKeys, inAirCommit, jump, sprintAllowed, edges);
        if (leanTarget != 0.0f || m_rt.aim.alpha() > 0.0f)
            motorIn.sprint = false;
        if (m_host.frozen || m_facility.hiddenIn.valid())
            motorIn = PlayerMotorInput{};
        else
            motorIn.climbPressed = climbPressed;
        m_rt.sprintApplied = motorIn.sprint;
        const bool onGround = motor && (motor->state() == PlayerMoveState::Grounded || motor->state() == PlayerMoveState::Crouch || motor->state() == PlayerMoveState::Dodge);
        const Terrain::GroundContact groundSurf = (onGround && m_host.groundContact) ? m_host.groundContact(m_host.user, xf->position.x, xf->position.z) : Terrain::GroundContact{};
        const EntityCombat& playerCombat = entityCombatProfile(*world, body);
        const float swingSlow = m_rt.blockRecoil > 0.0f ? playerCombat.swingSlowRecoil : (m_rt.swingLock <= 0.0f ? 1.0f : (m_rt.comboCount > 1 ? playerCombat.swingSlowCombo : playerCombat.swingSlowSingle));
        float speedScale = (status ? status->moveSpeedScale() : 1.0f) * m_rt.offhand.shield.speedScale() * m_rt.aim.speedScale() * (onGround ? groundSurf.moveSpeed : 1.0f) * swingSlow
                         * (carriedBody(*world).valid() ? playerCombat.carrySlow : 1.0f);
        if (partVolumes)
            speedScale = Combat::hitVolumesSpeedScale(partVolumes, speedScale);
        motorIn.speedScale = speedScale;
        if (skills)
        {
            motorIn.runScale  = skillScalar(SkillId::Run, SkillScalar::RunScale, skills->level(SkillId::Run));
            motorIn.swimScale = skillScalar(SkillId::Swim, SkillScalar::SwimScale, skills->level(SkillId::Swim));
            motorIn.jumpScale = skillScalar(SkillId::Jump, SkillScalar::JumpScale, skills->level(SkillId::Jump));
        }

        m_rt.groundProbeY = xf->position.y;
        if (m_host.groundProbeY && m_host.groundProbeY != &m_rt.groundProbeY)
            *m_host.groundProbeY = m_rt.groundProbeY;
        Physics::PhysicsBodyId ignore = Physics::kNullPhysicsBody;
        if (m_host.physics && m_host.physics->valid())
            ignore = m_host.physics->bodyOf(body);
        if (m_host.groundIgnore)
            *m_host.groundIgnore = ignore;

        PlayerGroundQuery ground{};
        ground.user     = m_host.user;
        ground.waterY   = m_host.waterLevel;
        ground.heightAt = m_host.heightAt;
        const PlayWallProbe walls{ m_host.physics, ignore, m_host.groundBody };
        bindWallProbe(ground, walls);

        const Math::Vector3f before = xf->position;
        PlayerMotorResult    motorOut{};
        if (motor)
            motorOut = motor->tick(xf->position, motorIn, dt, ground);
        m_rt.lean         = stepCornerLean(m_rt.lean, leanTarget, dt);
        m_rt.swimDiveEdge  = motorOut.splashed;
        m_rt.swimStandEdge = motorOut.stood;
        if (motor && !m_host.frozen && !m_facility.hiddenIn.valid() && !carriedBody(*world).valid())
        {
            const ClimbGrab grab = motor->findClimbGrab(ground, xf->position);
            if (grab.valid && pickInteract().kind == PlayInteract::None)
            {
                m_rt.climbOffer = true;
                m_rt.climbDown  = grab.downward;
                m_rt.climbAt    = grab.point;
            }
        }
        if (jump && jump->inAirCommit() && motor && !motorOut.landed && !motorOut.splashed)
        {
            Math::Vector3f vel = motor->velocity();
            Math::Vector3f targetPos{};
            const Math::Vector3f* targetPtr = nullptr;
            bool                  hasTarget = false;
            if (jump->phase() == Combat::JumpAttackPhase::Connected && jump->connectedTarget().valid())
            {
                if (const TransformComponent* txf = world->get<TransformComponent>(jump->connectedTarget()))
                {
                    targetPos = txf->position;
                    targetPtr = &targetPos;
                    hasTarget = true;
                }
            }
            jump->applyAirSteering(vel, xf->position, flat, targetPtr, hasTarget, dt);
            motor->setHorizontalVelocity(vel.x, vel.z);
            xf->position.x = before.x + vel.x * dt;
            xf->position.z = before.z + vel.z * dt;
        }
        if (jump && jump->phase() == Combat::JumpAttackPhase::Connected && !motorOut.landed && !motorOut.splashed)
        {
            if (const TransformComponent* txf = jump->connectedTarget().valid() ? world->get<TransformComponent>(jump->connectedTarget()) : nullptr)
                jump->applyConnectSnap(xf->position, txf->position, dt);
        }
        Math::Vector3f hitSlide{};
        if (hitRx)
        {
            hitSlide = hitRx->tick(dt);
            xf->position += hitSlide;
        }
        if (Combat::HitVolumesComponent* volumes = world->get<Combat::HitVolumesComponent>(body))
            Combat::tickHitVolumes(*volumes, dt);

        if (m_host.preparePlayer)
            m_host.preparePlayer(m_host.user);
        if (m_host.physics && m_host.foliageCollision && m_host.terrain)
            Physics::syncFoliageCollision(*m_host.physics, *m_host.foliageCollision, *m_host.terrain, m_host.foliage, xf->position.x, xf->position.z);

        auto liveDynamic = [&](Entity solid) {
            if (!m_host.physics || !solid.valid())
                return false;
            const PhysicsBodyComponent* pb = world->get<PhysicsBodyComponent>(solid);
            return pb && pb->valid && pb->mode != PhysicsBodyMode::Static && m_host.physics->bodyValid(pb->body);
        };
        const bool airborne = motor && (motor->state() == PlayerMoveState::Jumping || motor->state() == PlayerMoveState::Falling);
        if (motor && !motorOut.climbed && motor->state() != PlayerMoveState::Hang && motor->state() != PlayerMoveState::WallRun &&
            motor->state() != PlayerMoveState::Swimming)
        {
            // A spawn, hit slide, snap or teleport can leave the body inside a solid, and the sweep ignores
            // solids it already overlaps. Push it out sideways first, a capped step per frame.
            Math::Sphere3f ball{ Math::Vector3f(xf->position.x, xf->position.y + motor->crouchOffset(), xf->position.z), kPlayBodyRadius };
            float          budget = kMaxDepenetrationMetres;
            for (int i = 0; i < m_host.cubeCount && budget > 0.0f; ++i)
            {
                if (m_host.cubeEntities && i < m_host.cubeEntityCount && liveDynamic(m_host.cubeEntities[i]))
                    continue;
                const Math::Vector3f push = takeDepenetration(depenetrateBallFromBox(ball, m_host.cubes[i]), budget);
                xf->position += push;
                ball.Center += push;
            }
            for (int i = 0; i < m_host.sphereCount && budget > 0.0f; ++i)
            {
                if (m_host.sphereEntities && i < m_host.sphereEntityCount && liveDynamic(m_host.sphereEntities[i]))
                    continue;
                const Math::Vector3f push = takeDepenetration(depenetrateBallFromSphere(ball, m_host.spheres[i]), budget);
                xf->position += push;
                ball.Center += push;
            }
        }
        if (airborne && !motorOut.climbed && xf->position.y > before.y + 1.0e-5f)
        {
            // Jumping or knocked upward under an overhang: stop at the ceiling instead of passing through it.
            const float          rise = xf->position.y - before.y;
            const Math::Vector3f from(xf->position.x, before.y + motor->crouchOffset(), xf->position.z);
            const Math::Sphere3f ball{ from, kPlayBodyRadius };
            float                t = 1.0f;
            for (int i = 0; i < m_host.cubeCount; ++i)
            {
                if (m_host.cubeEntities && i < m_host.cubeEntityCount && liveDynamic(m_host.cubeEntities[i]))
                    continue;
                t = Math::Min(t, ceilingFraction(ball, rise, m_host.cubes[i]));
            }
            for (int i = 0; i < m_host.sphereCount; ++i)
            {
                if (m_host.sphereEntities && i < m_host.sphereEntityCount && liveDynamic(m_host.sphereEntities[i]))
                    continue;
                t = Math::Min(t, ceilingFraction(ball, rise, m_host.spheres[i]));
            }
            if (m_host.physics)
            {
                Physics::PhysicsWorld::MoverCast cast;
                cast.origin      = from;
                cast.radius      = kPlayBodyRadius;
                cast.bottom      = -kPlayBodyRadius;
                cast.top         = 1.35f;
                cast.translation = Math::Vector3f(0.0f, rise, 0.0f);
                cast.ignore      = ignore;
                cast.ignore2     = m_host.groundBody;
                cast.staticOnly  = true;
                t                = Math::Min(t, m_host.physics->clipMover(cast));
            }
            if (t < 1.0f)
            {
                xf->position.y = before.y + rise * t;
                motor->stopRising();
            }
        }

        Math::Vector3f delta{ xf->position.x - before.x, 0.0f, xf->position.z - before.z };
        if (delta.MagnitudeSqrd() > 1.0e-10f && !motorOut.climbed)
        {
            // Leaves stay out of host.cubes so a route can cross the doorway. The shut box is current open, not last frame.
            publishDoorBlocks(m_facility, facilityHostOf(m_host, m_rt));
            // The crouch clip folds the legs and the motor lowers the root. The capsule stays standing size, planted at the standing height.
            const float bodyY = xf->position.y + (motor ? motor->crouchOffset() : 0.0f);
            auto        sweep = [&](const Math::Vector3f& origin, const Math::Vector3f& step) -> PlanarContact {
                PlanarContact  host{};
                Math::Sphere3f ball{ origin, kPlayBodyRadius };
                for (int i = 0; i < m_host.cubeCount; ++i)
                {
                    if (m_host.cubeEntities && i < m_host.cubeEntityCount && liveDynamic(m_host.cubeEntities[i]))
                        continue;
                    if (Collision::Intersects(ball, m_host.cubes[i]))
                        continue;
                    const PlanarContact hit = contactSphereSolid(ball, step, m_host.cubes[i]);
                    if (hit.hit && hit.t < host.t)
                        host = hit;
                }
                for (int i = 0; i < m_host.sphereCount; ++i)
                {
                    if (m_host.sphereEntities && i < m_host.sphereEntityCount && liveDynamic(m_host.sphereEntities[i]))
                        continue;
                    if (Collision::Intersects(ball, m_host.spheres[i]))
                        continue;
                    const PlanarContact hit = contactSphereSolid(ball, step, m_host.spheres[i]);
                    if (hit.hit && hit.t < host.t)
                        host = hit;
                }
                // A shut leaf is about 0.18 m thick, so the body overlaps it on contact. Skipping that overlap
                // would drop the only solid the leaf has. t == 0 still keeps a step that is not into the face.
                const int doorCount  = static_cast<int>(m_facility.shutIds.size());
                const int solidCount = static_cast<int>(m_facility.solids.size());
                if (doorCount > 0 && solidCount >= doorCount)
                {
                    const int begin = solidCount - doorCount;
                    for (int i = begin; i < solidCount; ++i)
                    {
                        const PlanarContact hit = contactSphereSolid(ball, step, m_facility.solids[static_cast<size_t>(i)]);
                        if (hit.hit && hit.t < host.t)
                            host = hit;
                    }
                }
                Physics::PhysicsWorld::MoverHit phys{};
                phys.fraction = 1.0f;
                if (m_host.physics)
                {
                    Physics::PhysicsWorld::MoverCast cast;
                    cast.origin      = origin;
                    cast.radius      = kPlayBodyRadius;
                    cast.bottom      = -kPlayBodyRadius;
                    cast.top         = 1.35f;
                    cast.translation = step;
                    cast.ignore      = ignore;
                    cast.ignore2     = m_host.groundBody;
                    cast.staticOnly  = true;
                    phys             = m_host.physics->clipMoverHit(cast);
                    if constexpr (kPlanarSlideCounters)
                    {
                        if (phys.fraction < 1.0f && !phys.hasNormal)
                            ++m_rt.planarShapeRejects;
                    }
                }
                return preferPlanarContact(host, phys, step.Magnitude());
            };
            PlanarSlideCounts slideCounts;
            const float       minWallXZ = motor ? motor->settings().slideMinWallXZ : kPlanarMinWallXZ;
            slidePlanar(xf->position, before, delta, dt, motor, bodyY, minWallXZ, sweep, kPlanarSlideCounters ? &slideCounts : nullptr);
            if constexpr (kPlanarSlideCounters)
            {
                m_rt.planarSubsteps += slideCounts.substeps;
                m_rt.planarHardStops += slideCounts.hardStops;
            }
        }
        if (motor && skills)
        {
            MotorXpSample sample{};
            sample.state        = motor->state();
            sample.sprint       = motorIn.sprint;
            sample.crouch       = motorIn.crouch;
            sample.dodged       = motorOut.dodged;
            sample.jumped       = motorOut.jumped;
            sample.doubleJump   = motorOut.doubleJumped;
            sample.jumpBusy     = jump && jump->busy();
            sample.planarMetres = locomotionMetres(xf->position - before, hitSlide);
            noteMotorXp(*skills, sample);
        }
        if (motor && (motor->state() == PlayerMoveState::Grounded || motor->state() == PlayerMoveState::Crouch) && m_host.heightAt)
        {
            const float plantY = xf->position.y + motor->crouchOffset();
            m_rt.groundProbeY = Math::Max(m_rt.groundProbeY, plantY);
            if (m_host.groundProbeY && m_host.groundProbeY != &m_rt.groundProbeY)
                *m_host.groundProbeY = m_rt.groundProbeY;
            xf->position.y = m_host.heightAt(m_host.user, xf->position.x, xf->position.z) + motor->settings().groundOffset - motor->crouchOffset();
        }

        m_rt.wet       = motor && motor->state() == PlayerMoveState::Swimming;
        m_rt.submerged = motor && motor->submerged();
        if (m_rt.wet && hp && hp->alive() && motor->breath() <= 0.0f)
            damageEntity(*world, body, playerCombat.drownDps * dt);
        if (motor && motorOut.landed && !motorOut.climbed && hp && hp->alive())
        {
            const Combat::ResolveResult fell = applyFallDamage(*world, m_combat, body, motorOut.landSpeed, playerCombat, xf->position);
            if (fell.killed)
            {
                DE_LOG_INFO("Player: fall");
                if (m_host.audio && m_host.assets)
                    playSoundCue(*world, *m_host.audio, *m_host.assets, body, "death");
            }
            else if (fell.applied && fell.finalDamage > 0.0f && m_rt.hurtTimer <= 0.0f)
            {
                if (m_host.audio && m_host.assets)
                    playSoundCue(*world, *m_host.audio, *m_host.assets, body, "pain");
                m_rt.hurtTimer = 0.40f;
            }
        }

        bool skipLandCue = false;
        if (jump)
            skipLandCue = tickPlayerJumpAttack(m_host, m_rt, m_combat, *jump, poise, body, xf->position, flat, motorOut.splashed, motorOut.landed, hp && hp->alive(), dt,
                                               combatHooks());

        if (HsmGraphComponent* hsm = world->get<HsmGraphComponent>(body))
        {
            if (hsm->instance)
            {
                const uint8_t motorState = motor ? static_cast<uint8_t>(motor->state()) : 0;
                syncPlayerHsm(*hsm->instance, motorState, hp && hp->alive());
            }
        }

        if (canSteer && flat.MagnitudeSqrd() > 1.0e-6f)
            xf->rotation = Math::Quaternion::FromLookRotation(flat, Math::Vector3f::Y_AXIS);
        if (canSteer && motor && motor->swimPose() > 1.0e-4f)
            xf->rotation = swimBodyRotation(xf->rotation, motor->swimPose());
        const bool blockStriking = defense && defense->chargedParry && defense->inParryWindow();
        stepChargeWindup(m_rt.chargeWindup, dt, m_rt.attackCharge.phase() != Combat::HoldChargePhase::Idle, m_rt.attackCharge.heldSeconds(), m_rt.chargeSettings.attackWindowSeconds,
                         m_rt.blockCharge.phase() != Combat::HoldChargePhase::Idle, m_rt.blockCharge.heldSeconds(), m_rt.chargeSettings.blockWindowSeconds, blockStriking);
        if (TransformComponent* shieldXf = m_host.shield.valid() ? world->get<TransformComponent>(m_host.shield) : nullptr)
        {
            Math::Vector3f grip{};
            const bool     inHand = boneWorld(body, "L_Hand", grip);
            if (m_rt.shieldBump > 0.0f)
            {
                m_rt.shieldBump -= dt;
                const float k = Math::Max(0.0f, m_rt.shieldBump) / 0.2f;
                grip += flat * (-0.1f * k) + right * (std::sinf(m_rt.shieldBump * 120.0f) * 0.03f * k);
            }
            placePlayerShield(*shieldXf, *xf, m_rt.offhand.shield.alpha(), m_rt.chargeWindup.block, m_rt.chargeWindup.blockStrike, inHand ? &grip : nullptr);
        }

        if (m_host.audio && m_host.assets)
        {
            if (motorOut.jumped)
                playSoundCue(*world, *m_host.audio, *m_host.assets, body, "jump");
            if (motorOut.landed && !skipLandCue)
                playSoundCue(*world, *m_host.audio, *m_host.assets, body, "land");
            if (motorOut.splashed || motorOut.leapt)
                playSoundCue(*world, *m_host.audio, *m_host.assets, body, "splash");
        }
        if (motorOut.landed || motorOut.splashed)
            m_rt.footstepAcc = 0.0f;

        const float stepSpeed = Math::Vector3f{ delta.x, 0.0f, delta.z }.Magnitude() / Math::Max(dt, 1.0e-4f);
        const bool  stepping  = motor && (motor->state() == PlayerMoveState::Grounded || motor->state() == PlayerMoveState::Swimming) && stepSpeed > kAimStrideSpeed;
        if (stepping)
        {
            const float cadence = motor->state() == PlayerMoveState::Swimming ? playerCombat.footstepSwim : playerCombat.footstepWalk;
            m_rt.footstepAcc += dt * (stepSpeed * cadence);
            if (m_rt.footstepAcc >= 1.0f)
            {
                m_rt.footstepAcc = 0.0f;
                m_rt.swingSide   = -m_rt.swingSide;
                if (motor->state() == PlayerMoveState::Swimming)
                {
                    if (m_host.audio && m_host.assets)
                        playSoundCue(*world, *m_host.audio, *m_host.assets, body, "swim_step");
                }
                else
                {
                    const Terrain::GroundContact stepGround = m_host.groundContact ? m_host.groundContact(m_host.user, xf->position.x, xf->position.z) : Terrain::GroundContact{};
                    const char*                  cue       = (stepGround.cue && stepGround.cue[0]) ? stepGround.cue : "step";
                    Math::Vector3f               facing    = flat;
                    if (facing.MagnitudeSqrd() <= 1.0e-6f)
                        facing = xf->rotation.Rotate(Math::Vector3f::Z_AXIS);
                    spawnFootmark(impact(), xf->position, facing);
                    if (m_host.audio && m_host.assets && !playSoundCue(*world, *m_host.audio, *m_host.assets, body, cue))
                        playSoundCue(*world, *m_host.audio, *m_host.assets, body, "step");
                }
            }
        }
        else
            m_rt.footstepAcc = 0.0f;

        if (SoundEmitterComponent* se = world->get<SoundEmitterComponent>(body))
            se->play = m_rt.wet;

        stepAimFeel(m_rt, dt, motor, rifleInHand(world, body));
    }

    Collision::RayHit3D shoulderBoomRay(void* user, const Math::Ray3f& ray, float maxDistance)
    {
        Collision::RayHit3D best{};
        const auto*         query = static_cast<const ShoulderRayQuery*>(user);
        if (!query)
            return best;
        if (query->terrain)
            best = shoulderTerrainRay(query->terrain, ray, maxDistance);
        if (!query->physics || !query->physics->valid())
            return best;

        Physics::PhysicsWorld::RayQuery cast;
        cast.origin      = ray.Origin;
        cast.direction   = ray.Direction;
        cast.maxDistance = maxDistance;
        cast.ignore      = query->ignore;
        Physics::PhysicsWorld::RayHit solid;
        if (!query->physics->castRay(cast, solid))
            return best;
        if (!best.hit || solid.distance < best.t)
        {
            best.hit    = true;
            best.t      = solid.distance;
            best.point  = solid.point;
            best.normal = solid.normal;
        }
        return best;
    }

    void PlaySession::tickCamera()
    {
        pull();
        World* world = m_host.world;
        if (!world || !m_host.camera)
            return;
        const TransformComponent* xf = m_host.player.valid() ? world->get<TransformComponent>(m_host.player) : nullptr;
        if (!xf)
            return;
        const PlayerMotor* motor    = nullptr;
        if (const PlayerMotorComponent* pmc = world->get<PlayerMotorComponent>(m_host.player))
            motor = &pmc->motor;
        const bool crouched = motor && motor->state() == PlayerMoveState::Crouch;
        const float pose    = motor ? motor->swimPose() : 0.0f;
        const bool surface  = m_rt.wet && motor && motor->depth() < 0.25f && pose < 0.05f;
        ShoulderRayQuery rays;
        rays.terrain = m_host.terrain;
        rays.physics = m_host.physics;
        if (m_host.physics && m_host.player.valid())
            rays.ignore = m_host.physics->bodyOf(m_host.player);
        const bool rayOk = rays.terrain != nullptr || (rays.physics && rays.physics->valid());
        const AimViewFire aimView = composeAimOffset(m_rt.aimOffset.yaw.x, m_rt.aimOffset.pitch.x, m_rt.swayYaw, m_rt.swayPitch, aimTuning().view.offsetFraction);
        const float camYaw   = m_rt.lookYaw + aimView.cameraYaw;
        const float camPitch = Math::Clamp(m_rt.lookPitch + aimView.cameraPitch, -0.96f, 0.96f);
        ShoulderView view = solveShoulderCamera(xf->position, camYaw, camPitch, crouched, m_rt.shake, m_rt.shakeTime, surface, m_host.waterLevel,
                                                rayOk ? &shoulderBoomRay : nullptr, rayOk ? &rays : nullptr, m_rt.aim.alpha());
        const Math::Vector3f pivot{ xf->position.x, xf->position.y + 1.15f, xf->position.z };
        const Math::Vector3f playRight = playBasis(m_rt.lookYaw, 0.0f, 0.0f, 0.0f).right;
        float leanApplied = m_rt.lean;
        view = leanShoulderEye(view, pivot, playRight, m_rt.lean, rayOk ? &shoulderBoomRay : nullptr, rayOk ? &rays : nullptr, leanApplied);
        m_rt.leanApplied = leanApplied;
        if (pose > 0.0f)
        {
            const ShoulderView swim = solveSwimCamera(xf->position, m_rt.lookYaw, rayOk ? &shoulderBoomRay : nullptr, rayOk ? &rays : nullptr);
            view.eye = view.eye + (swim.eye - view.eye) * pose;
            view.aim = view.aim + (swim.aim - view.aim) * pose;
        }
        m_rt.underAmount = underwaterAmount(m_rt.wet, view.eye.y, m_host.waterLevel);
        Camera3D& camera = *m_host.camera;
        camera.SetLens(m_rt.aim.fovRadians(), camera.GetAspect(), camera.GetNearZ(), camera.GetFarZ());
        camera.LookAt(view.eye, view.aim, Math::Vector3f{ 0.0f, 1.0f, 0.0f });
        if (TransformComponent* cxf = m_host.cameraEntity.valid() ? world->get<TransformComponent>(m_host.cameraEntity) : nullptr)
            cxf->position = camera.GetPosition();
        syncPlayerFlashlight(*world, m_host.player, camera.GetPosition(), camera.GetLook(), camera.GetRight(), camera.GetUp(), m_rt.offhand.lightOn);
    }

    AimHudState PlaySession::aimHud(const Camera3D& camera, float viewportW, float viewportH) const
    {
        AimHudState hud;
        hud.adsAlpha    = m_rt.aim.alpha();
        hud.steadyMeter = m_rt.steadyMeter;
        hud.showSteady  = m_rt.showSteady;
        hud.valid       = true;
        hud.reticleX    = viewportW * 0.5f;
        hud.reticleY    = viewportH * 0.5f;

        World* world = m_host.world;
        if (world && m_host.player.valid())
        {
            if (const WeaponLoadoutComponent* wlc = world->get<WeaponLoadoutComponent>(m_host.player))
            {
                if (wlc->loadout)
                    hud.weapon = wlc->loadout->activeKind();
            }
            if (const ThrowableBeltComponent* carried = world->get<ThrowableBeltComponent>(m_host.player))
                hud.throwableSlot = carried->belt.any();
        }
        if (!(viewportW > 0.0f) || !(viewportH > 0.0f))
            return hud;

        // The recoil spring is the rifle kick. Sway follows the body on every weapon.
        float springYaw   = 0.0f;
        float springPitch = 0.0f;
        if (hud.weapon == WeaponKind::Projectile)
        {
            springYaw   = m_rt.aimOffset.yaw.x;
            springPitch = m_rt.aimOffset.pitch.x;
        }
        const float swayYaw   = m_rt.swayYaw;
        const float swayPitch = m_rt.swayPitch;
        const AimViewFire fired = composeAimOffset(springYaw, springPitch, swayYaw, swayPitch, aimTuning().view.offsetFraction);
        const Math::Vector3f look = camera.GetLook();
        const Math::Vector3f fire = deflectAimDirection(look, fired.fireYaw, fired.firePitch);
        if (!(fire.Dot(look) > 0.0f))
            return hud;
        const Math::Vector3f screen = camera.WorldToScreen(camera.GetPosition() + fire * 30.0f, viewportW, viewportH);
        if (!std::isfinite(screen.x) || !std::isfinite(screen.y))
            return hud;
        hud.reticleX = screen.x;
        hud.reticleY = screen.y;
        return hud;
    }

    void PlaySession::tickCombat(float dt)
    {
        World* world = m_host.world;
        if (!world || !m_host.input || !m_host.audio || !m_host.assets)
            return;
        const PlayerCombatHooks hooks = combatHooks();
        tickPlayerThrows(m_host, m_rt, dt, hooks);
        if (m_rt.hurtTimer > 0.0f)
            m_rt.hurtTimer -= dt;

        const Entity     body   = m_host.player;
        HealthComponent* hc     = body.valid() ? world->get<HealthComponent>(body) : nullptr;
        Health*          hpTick = hc ? &hc->health : nullptr;
        if (hpTick)
            hpTick->tick(dt);
        reportLocalPawnVital(m_host);
        if (Combat::StatusEffectComponent* st = body.valid() ? world->get<Combat::StatusEffectComponent>(body) : nullptr)
            st->tick(dt);
        tickPlayerLoadout(m_host, m_rt, dt, hooks);
        publishLocalWeaponSlot(m_host);

        if (!hpTick || !hpTick->alive())
        {
            m_rt.fireQuick   = false;
            m_rt.fireCharged = false;
            m_rt.deadTimer += dt;
            if (m_rt.deadTimer >= kPlayDeathSeconds)
                respawn();
            return;
        }

        const TransformComponent* xf   = body.valid() ? world->get<TransformComponent>(body) : nullptr;
        Combat::JumpAttack*       jump = nullptr;
        if (JumpAttackComponent* jac = body.valid() ? world->get<JumpAttackComponent>(body) : nullptr)
            jump = &jac->jump;
        HitReaction* hitRx = nullptr;
        if (HitReactionComponent* hr = body.valid() ? world->get<HitReactionComponent>(body) : nullptr)
            hitRx = &hr->hit;
        const bool inAirCommit = jump && jump->inAirCommit();

        if (m_host.chaseReady && xf && !inAirCommit)
        {
            if (Combat::DefenseComponent* defense = world->get<Combat::DefenseComponent>(body))
                Combat::syncShieldDefense(*defense, m_rt.offhand.shield, m_rt.lookYaw);
            const ContactGrindResult grind = applyContactGrind(*world, m_combat, body, xf->position, dt, m_rt.weaponBlocks, m_rt.weaponBlockCount,
                                                                m_host.sphereCount > 0 ? m_host.spheres : nullptr, m_host.sphereCount);
            if (grind.killed)
            {
                DE_LOG_INFO("Player: down");
                playSoundCue(*world, *m_host.audio, *m_host.assets, body, "death");
            }
            if (grind.damaged && m_rt.hurtTimer <= 0.0f)
            {
                playSoundCue(*world, *m_host.audio, *m_host.assets, body, "pain");
                m_rt.hurtTimer = 0.40f;
                if (hitRx && !hitRx->stunned() && !hitRx->knockingBack())
                    hitRx->nudge(grind.away, 0.35f, 0.08f);
            }
        }

        tickPlayerAttack(m_host, m_rt, dt, hooks);
    }

    void PlaySession::lightAndExposure(float dt, const Math::AABox3f* cubes, int cubeCount)
    {
        World* world = m_host.world;
        if (!world || !m_host.ai || !m_host.chaseReady)
            return;
        const bool sprintDown = m_rt.sprintApplied;
        AI::tickPlayerExposure(*world, m_host.player, *m_host.ai, dt, sprintDown, m_host.camouflage, m_host.sunElevation, m_host.sunDir, cubes, cubeCount, m_host.muzzle);
    }

    void PlaySession::clearFacility()
    {
        pull();
        clearFacilitySession(m_facility, m_host.world, m_host.player);
        if (m_host.audio)
            m_host.audio->updateOcclusion(0.0f, nullptr, nullptr);
    }

    void PlaySession::refreshUpgrades()
    {
        pull();
        refreshFacilityUpgrades(m_facility, facilityHostOf(m_host, m_rt));
    }

    void PlaySession::forgetFacilitySave(World& world, Entity session)
    {
        if (session.valid())
            world.remove<FacilityProgressComponent>(session);
    }

    void PlaySession::captureFacilitySave(World& world, Entity session)
    {
        if (!session.valid())
            return;
        FacilityProgressComponent* saved = world.get<FacilityProgressComponent>(session);
        if (!saved)
            saved = &world.emplace<FacilityProgressComponent>(session);
        writeFacilityProgress(m_facility, *saved);
    }

    void PlaySession::applyFacilitySave(World& world, Entity session, Entity body)
    {
        const FacilityProgressComponent* saved = session.valid() ? world.get<FacilityProgressComponent>(session) : nullptr;
        readFacilityProgress(saved ? *saved : FacilityProgressComponent{}, m_facility, world, body);
        refreshUpgrades();
    }

    void PlaySession::applyArmor()
    {
        World* world = m_host.world;
        if (!world || !m_host.player.valid() || !m_host.pins || !m_host.physics || !m_host.assets || !m_host.renderer)
            return;
        const InventoryComponent* inv = world->get<InventoryComponent>(m_host.player);
        if (!inv)
            return;
        Combat::ArmorComponent* armor = world->get<Combat::ArmorComponent>(m_host.player);
        if (!armor)
            armor = &world->emplace<Combat::ArmorComponent>(m_host.player);
        armor->stats.armor = equippedArmor(*inv);

        bool changed = false;
        for (int s = 0; s < static_cast<int>(EquipSlot::Count); ++s)
        {
            if (static_cast<EquipSlot>(s) == EquipSlot::Light)
                continue;
            if (m_rt.wornArmor[s] != inv->equipped[s].def)
            {
                m_rt.wornArmor[s] = inv->equipped[s].def;
                changed           = true;
            }
        }
        if (!changed)
            return;
        removeArmor(*world, *m_host.pins, *m_host.physics, m_host.player);
        Combat::ArmorPiecesComponent worn;
        for (const ItemStack& eq : inv->equipped)
        {
            if (eq.empty() || eq.def->type != ItemType::Armor)
                continue;
            worn.count += Combat::armorPiecesForItem(eq.def->id, eq.def->armor, worn.pieces + worn.count, Combat::ArmorPiecesComponent::kMaxPieces - worn.count);
        }
        if (worn.count > 0)
            equipArmorPieces(*world, *m_host.pins, *m_host.assets, *m_host.renderer, m_host.player, worn);
    }

    void PlaySession::lootHunters()
    {
        World* world = m_host.world;
        if (!world || !m_host.pins || !m_host.physics || !m_host.assets || !m_host.renderer)
            return;
        std::vector<Entity> hunters;
        world->each<AiAgentComponent>([&](Entity e, AiAgentComponent&) {
            if (world->has<InventoryComponent>(e))
                hunters.push_back(e);
        });
        for (Entity e : hunters)
        {
            const HealthComponent*    hp = world->get<HealthComponent>(e);
            const TransformComponent* xf = world->get<TransformComponent>(e);
            if (!hp || !xf)
                continue;
            const bool dead    = !hp->health.alive();
            const bool dropped = world->has<LootDroppedComponent>(e);
            if (!dead && dropped)
            {
                world->remove<LootDroppedComponent>(e);
                stockHunter(e);
                continue;
            }
            auto holdingLoot = [](const InventoryComponent& inv) {
                if (itemCount(inv) > 0)
                    return true;
                for (const ItemStack& stack : inv.equipped)
                    if (!stack.empty())
                        return true;
                return false;
            };
            const InventoryComponent* held = world->get<InventoryComponent>(e);
            if (dropped && (!held || !holdingLoot(*held)))
                continue;
            if (!dead)
                continue;
            if (!dropped)
                world->emplace<LootDroppedComponent>(e);
            InventoryComponent contents = *world->get<InventoryComponent>(e);
            *world->get<InventoryComponent>(e) = {};
            if (const Combat::ArmorPiecesComponent* armor = world->get<Combat::ArmorPiecesComponent>(e))
            {
                for (int p = 0; p < armor->count; ++p)
                {
                    const ItemDef* def = findItemDef(armor->pieces[p].name);
                    if (armor->pieces[p].attached && def && !hasItem(contents, def->id))
                        addItem(contents, *def, 1);
                }
            }
            removeArmor(*world, *m_host.pins, *m_host.physics, e);
            const Math::Vector3f bagPos{ xf->position.x, terrainHeight(xf->position.x, xf->position.z) + 0.18f, xf->position.z };
            spawnLootBag(*world, *m_host.pins, *m_host.assets, *m_host.renderer, bagPos, "Hunter loot", contents);
        }
    }

    void PlaySession::presentQuestNotes()
    {
        World* world = m_host.world;
        if (!world)
            return;
        for (QuestNoteEvent& note : m_rt.quest.takeNotes())
        {
            const char* label = "QUEST";
            switch (note.kind)
            {
            case QuestNote::Started:
                label = "NEW QUEST";
                break;
            case QuestNote::NewObjective:
                label = "NEW OBJECTIVE";
                break;
            case QuestNote::ObjectiveDone:
                label = "OBJECTIVE COMPLETE";
                break;
            case QuestNote::QuestDone:
                label = "QUEST COMPLETE";
                break;
            }
            DE_LOG_INFO("Quest: {} - {}", label, note.text);
            if (m_host.onQuestNote)
                m_host.onQuestNote(m_host.user, note);
        }
        // QuestDone is one note. A full bag has to be able to pay on a later frame.
        if (m_rt.quest.complete() && !m_rt.quest.rewardsGranted())
        {
            const int granted = m_rt.quest.grantRewards(*world, m_host.player);
            if (m_host.audio && m_host.assets)
            {
                for (int i = 0; i < granted; ++i)
                    playSoundCue(*world, *m_host.audio, *m_host.assets, listenerOf(m_host), "click");
            }
        }
    }

    void PlaySession::characterAnims(float dt)
    {
        World* world = m_host.world;
        if (!world)
            return;
        const Entity body = m_host.player;
        if (AnimGraphComponent* ag = body.valid() ? world->get<AnimGraphComponent>(body) : nullptr)
        {
            if (ag->graphDef)
            {
                AimLocomotion aim{};
                const HealthComponent*     hc    = world->get<HealthComponent>(body);
                const TransformComponent*  xf    = world->get<TransformComponent>(body);
                const PlayerMotorComponent* pmc  = world->get<PlayerMotorComponent>(body);
                const bool                 alive = !(hc && !hc->health.alive());
                const PlayerMotor*         motor = pmc ? &pmc->motor : nullptr;
                if (xf && alive && motor)
                    aim = aimLocomotion(motor->velocity(), xf->rotation);
                const bool crouched = motor && motor->state() == PlayerMoveState::Crouch;
                if (crouched)
                {
                    aim.strafe   = 0.0f;
                    aim.backward = false;
                }
                ag->graph.setBool("crouch", crouched);
                ag->graph.setBool("climb", motor && motor->state() == PlayerMoveState::WallRun);
                ag->graph.setBool("hang", motor && motor->state() == PlayerMoveState::Hang);
                const bool swimming   = motor && motor->state() == PlayerMoveState::Swimming;
                const bool standingUp = motor && motor->posture() == SwimPosture::Standing;
                if (swimming || standingUp)
                {
                    aim.strafe   = 0.0f;
                    aim.backward = false;
                    aim.lowerYaw = 0.0f;
                }
                ag->graph.setFloat("speed", aim.speed);
                ag->graph.setFloat("strafe", aim.strafe);
                ag->graph.setBool("backward", aim.backward);
                ag->graph.setBool("swimming", swimming);
                ag->graph.setBool("swimMove", motor && motor->swimPushing());
                if (m_rt.swimDiveEdge)
                    ag->graph.setTrigger("dive");
                if (m_rt.swimStandEdge)
                    ag->graph.setTrigger("standup");
                m_rt.swimDiveEdge  = false;
                m_rt.swimStandEdge = false;
                m_rt.lowerBodyYaw = approachAngle(m_rt.lowerBodyYaw, aim.lowerYaw, 10.0f, dt);
                ag->graph.player().setLowerBodyYaw(m_rt.lowerBodyYaw);
                ag->graph.player().setChargeWindup(m_rt.chargeWindup.attack, m_rt.chargeWindup.block, m_rt.chargeWindup.blockStrike);
                ag->graph.player().setShieldGuard(m_rt.offhand.shield.alpha());
                const char* stateName = ag->graph.currentStateName();
                if (stateName && std::strcmp(stateName, "Shoot") == 0)
                    m_rt.leanSawShoot = true;
                else if (m_rt.leanSawShoot)
                {
                    m_rt.leanClipBlock = false;
                    m_rt.leanSawShoot  = false;
                }
                ag->graph.player().setCornerLean(m_rt.leanApplied);
                const char* clip      = ag->graph.player().clipName();
                const float playScale = (motor && motor->state() == PlayerMoveState::Dodge) ? motor->settings().dodgeAnimSpeed
                                                                                            : locomotionPlaybackScale(clip ? clip : "", aim.speed);
                ag->graph.setPlaybackScale(playScale);
            }
        }

        world->each<AiAgentComponent>([&](Entity e, AiAgentComponent& ai) {
            AnimGraphComponent* ag = world->get<AnimGraphComponent>(e);
            if (!ag || !ag->graphDef)
                return;
            const HealthComponent* hp = world->get<HealthComponent>(e);
            const bool alive = hp && hp->health.alive();
            TransformComponent* xf = world->get<TransformComponent>(e);
            if (alive && xf)
            {
                Math::Vector3f fwd = ai.forward;
                fwd.y              = 0.0f;
                if (fwd.MagnitudeSqrd() > 1.0e-6f)
                {
                    fwd.Normalize();
                    xf->rotation = Math::Quaternion::FromLookRotation(fwd, Math::Vector3f::Y_AXIS);
                }
            }
            NpcAnimInputs in;
            in.alive          = alive;
            in.planarVelocity = xf ? ai.planarVelocity : Math::Vector3f::ZERO;
            in.windup         = ai.meleeWindup;
            in.wolf           = !isInteractGuard(*world, e);
            applyNpcAnimInputs(*ag, xf ? xf->rotation : Math::Quaternion{}, in);
        });
        driveReplicaActorAnims(*world);
    }

    namespace
    {
        void reportPlayStimulus(void* user, const Math::Vector3f& pos, uint32_t sourceId, const Audio::SoundStimulus& stimulus, const Math::Vector3f& aim)
        {
            auto* ai = static_cast<AiSystem*>(user);
            if (!ai)
                return;
            ai->addNoise(pos, stimulus.radius, stimulus.loudness, sourceId, stimulus.kind, aim);
        }

        // Sets the report for this tick and clears it on every return, including the early ones below.
        struct StimulusReportGuard
        {
            Audio::AudioSystem* audio = nullptr;

            StimulusReportGuard(Audio::AudioSystem* audioIn, AiSystem* ai)
            {
                if (!audioIn || !ai)
                    return;
                audioIn->setStimulusReport(&reportPlayStimulus, ai);
                audio = audioIn;
            }

            ~StimulusReportGuard()
            {
                if (audio)
                    audio->setStimulusReport(nullptr, nullptr);
            }

            StimulusReportGuard(const StimulusReportGuard&)            = delete;
            StimulusReportGuard& operator=(const StimulusReportGuard&) = delete;
        };
    }

    namespace
    {
        // The local player senses through the AiSystem's own exposure and motor state. Other pawns have
        // no light sample or motor on this peer: they count as fully exposed and still, and their water
        // depth is read against the level water surface.
        std::vector<AiPlayerTarget> gatherAiTargets(World& world, Entity local, bool localSubmerged, const Entity* others, int otherCount, float waterLevel)
        {
            std::vector<AiPlayerTarget> out;
            AiPlayerTarget self;
            self.e              = local;
            self.inWater        = localSubmerged;
            self.useSystemSense = true;
            out.push_back(self);
            if (!others || otherCount <= 0)
                return out;
            const PlayerMotorSettings motor{};
            for (int i = 0; i < otherCount; ++i)
            {
                const Entity e = others[i];
                if (!e.valid() || !world.alive(e) || e == local)
                    continue;
                const TransformComponent* xf = world.get<TransformComponent>(e);
                if (!xf)
                    continue;
                AiPlayerTarget t;
                t.e              = e;
                const float depth = waterLevel - xf->position.y;
                t.depth          = depth > 0.0f ? depth : 0.0f;
                t.swimming       = depth >= motor.swimDepth;
                t.inWater        = depth >= motor.submergeDepth;
                out.push_back(t);
            }
            return out;
        }
    } // namespace

    void PlaySession::tickWorld(float dt)
    {
        pull();
        World* world = m_host.world;
        if (!world)
            return;
        const StimulusReportGuard stimulusReport(m_host.audio, m_host.ai);
        if (WorldClockComponent* clock = m_host.session.valid() ? world->get<WorldClockComponent>(m_host.session) : nullptr)
            clock->playTimeSec += static_cast<double>(dt);

        // Rest of this tickWorld sees the callback. tickPawn and the last substep's camera already ran.
        m_simTimers.tick(static_cast<double>(dt));

        tickFacility(m_facility, facilityHostOf(m_host, m_rt), dt);
        const Math::AABox3f* blocks     = m_facility.blocks;
        const int            blockCount = m_facility.blockCount;
        lightAndExposure(dt, blocks, blockCount);
        if (m_host.audio)
            m_host.audio->updateOcclusion(dt, &PlaySession::audioOcclusion, this);
        if (m_host.chaseReady && m_host.simAuthority && m_host.spawnUnit)
            tickSpawnerJobs(*world, dt, m_host.spawnUnit, m_host.user);
        if (m_host.chaseReady && m_host.crows && m_host.assets && m_host.pins && m_host.audio)
        {
            const Terrain::TerrainGrid* grid = (m_host.terrain && m_host.terrain->valid()) ? m_host.terrain : nullptr;
            simulateCrows(*world, grid, m_host.crows, m_host.assets, m_host.pins, m_host.audio, dt);
        }
        if (m_host.chaseReady && m_host.simAuthority && m_host.ai && m_host.terrain)
        {
            bindHunterGround(*m_host.ai, m_host.ground, m_host.terrain);
            m_host.ai->setJumpAttackHits(&PlaySession::onJumpHits, this);
            m_host.ai->setHunterCue(&PlaySession::onHunterCue, this);
            m_host.ai->setWaterLevel(m_host.waterLevel);
            const PlayerMotorComponent* swimmer = m_host.player.valid() ? world->get<PlayerMotorComponent>(m_host.player) : nullptr;
            m_host.ai->setPlayerDepth(swimmer ? swimmer->motor.depth() : 0.0f);
            m_host.ai->setPlayerSwimming(swimmer && swimmer->motor.state() == PlayerMoveState::Swimming);
            const std::vector<AiPlayerTarget> targets =
                gatherAiTargets(*world, m_host.player, m_rt.submerged, m_host.otherPlayers, m_host.otherPlayerCount, m_host.waterLevel);
            m_host.ai->tickHunters(*world, *m_host.terrain, dt, targets.data(), static_cast<int>(targets.size()), blockCount > 0 ? blocks : nullptr, blockCount,
                                   m_host.sphereCount > 0 ? m_host.spheres : nullptr, m_host.sphereCount);
        }
        m_rt.weaponBlocks     = blockCount > 0 ? blocks : nullptr;
        m_rt.weaponBlockCount = m_rt.weaponBlocks ? blockCount : 0;
        world->each<Combat::PoiseComponent>([&](Entity, Combat::PoiseComponent& poise) { poise.tick(dt); });
        if (m_host.chaseReady && m_host.guardVoice && m_host.audio && m_host.assets)
        {
            if (const TransformComponent* pxf = m_host.player.valid() ? world->get<TransformComponent>(m_host.player) : nullptr)
                m_host.guardVoice->tick(*world, *m_host.audio, *m_host.assets, pxf->position, dt);
        }
        tickCombat(dt);
        syncArmorVisuals(*world);
        if (m_host.stepPhysics)
            m_host.stepPhysics(m_host.user, dt);
        Combat::harvestAndResolveDots(*world, m_combat);
        if (m_host.audio)
            tickStatusFx(*world, m_host.audio, m_host.assets);
        if (m_host.player.valid())
        {
            const int taken = tickHealthPacks(*world, m_host.player, dt);
            for (int i = 0; i < taken && m_host.audio && m_host.assets; ++i)
                playSoundCue(*world, *m_host.audio, *m_host.assets, m_host.player, "heal");
        }
        applyArmor();
        lootHunters();
        if (m_host.ai)
        {
            const AI::Walkability* walk = &m_host.ai->walkability();
            tickPower(*world, dt, walk, m_host.cloudTime, &m_rt.quest.tracker(), &PlaySession::onPowerClick, this);
        }
        else
            tickPower(*world, dt, nullptr, m_host.cloudTime, &m_rt.quest.tracker(), &PlaySession::onPowerClick, this);
        m_rt.quest.tick(*world, m_host.player);
        presentQuestNotes();
        tickCarry();
        tickAttachedLights(*world, m_host.sunElevation);
        characterAnims(dt);
        if (HealthComponent* hc = m_host.player.valid() ? world->get<HealthComponent>(m_host.player) : nullptr)
        {
            if (hc->health.alive())
                m_rt.spawnAge += dt;
        }
    }

    void PlaySession::tickHeldItems()
    {
        pull();
        World* world = m_host.world;
        if (!world)
            return;
        if (SwordComponent* sword = m_host.player.valid() ? world->get<SwordComponent>(m_host.player) : nullptr)
        {
            WeaponLoadout* weapons = nullptr;
            if (WeaponLoadoutComponent* wlc = world->get<WeaponLoadoutComponent>(m_host.player))
                weapons = (wlc->loadout) ? wlc->loadout.get() : nullptr;
            sword->shown = weapons && weapons->activeKind() == WeaponKind::Melee && playerOwnsWeapon(m_host, WeaponKind::Melee);
        }
        syncSwordVisuals(*world);
        if (m_host.pins && m_host.assets && m_host.renderer)
            syncThrowableHands(*world, *m_host.pins, *m_host.assets, *m_host.renderer);
    }

} // namespace Dark
