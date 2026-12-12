#include "Play/PlayerCombat.h"

#include "Play/PlaySession.h"

#include "AI/AiComponents.h"
#include "AI/AiSystem.h"
#include "AI/Motive.h"
#include "Animation/AnimGraphComponent.h"
#include "Audio/SoundComponents.h"
#include "Character/ArmorView.h"
#include "Character/HealthComponent.h"
#include "Character/HitReaction.h"
#include "Character/PlayerMotorComponent.h"
#include "Character/SkillComponent.h"
#include "Character/SkillXp.h"
#include "Combat/ArmorComponent.h"
#include "Combat/ArmorPieces.h"
#include "Combat/CombatSystem.h"
#include "Combat/DefenseComponent.h"
#include "Combat/HitVolumes.h"
#include "Combat/JumpAttackComponent.h"
#include "Combat/JumpAttackResolve.h"
#include "Combat/PoiseComponent.h"
#include "Combat/StatusEffectComponent.h"
#include "Combat/WeaponHitAdapter.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Gameplay/Inventory.h"
#include "Gameplay/ThrowableBelt.h"
#include "Input/Input.h"
#include "Math/MathHelper.h"
#include "Play/HunterCue.h"
#include "Play/ImpactFx.h"
#include "Play/ReplicatedActors.h"
#include "Play/ThrowableHost.h"
#include "Play/AimOffset.h"
#include "Play/AimTuning.h"
#include "Play/WeaponFire.h"
#include "Weapons/AimCone.h"
#include "Render/Camera3D.h"
#include "Scene/EntityCombat.h"
#include "Terrain/TerrainGrid.h"
#include "Weapons/WeaponLoadoutComponent.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace Dark
{
    namespace
    {
        void noteGuardHitBark(World& world, Entity victim, Combat::HitPart part)
        {
            AiAgentComponent* ai = world.get<AiAgentComponent>(victim);
            if (!ai || !world.get<AI::MotiveComponent>(victim))
                return;
            requestGuardBark(*ai, guardBarkForPart(part));
        }

        Entity listenerOf(const PlayHost& host)
        {
            return host.cameraEntity.valid() ? host.cameraEntity : host.player;
        }

        ImpactFxHost impactOf(PlayHost& host, PlayRuntime& runtime)
        {
            ImpactFxHost fx;
            fx.world       = host.world;
            fx.scene       = host.scene;
            fx.renderer    = host.renderer;
            fx.terrain     = host.terrain;
            fx.ground      = host.ground;
            fx.contactGrid = (host.terrain && host.terrain->valid()) ? host.terrain : nullptr;
            fx.targets     = &runtime.targets;
            return fx;
        }

        bool playSoundCueFallback(World& world, Audio::AudioSystem& audio, AssetManager& assets, Entity e, const char* primary, const char* fallback)
        {
            if (playSoundCue(world, audio, assets, e, primary))
                return true;
            return fallback && playSoundCue(world, audio, assets, e, fallback);
        }

        void faceTarget(PlayHost& host, PlayRuntime& runtime, Entity target)
        {
            World* world = host.world;
            if (!world)
                return;
            const TransformComponent* xf  = host.player.valid() ? world->get<TransformComponent>(host.player) : nullptr;
            const TransformComponent* txf = world->get<TransformComponent>(target);
            if (!xf || !txf)
                return;
            const float dx = txf->position.x - xf->position.x;
            const float dz = txf->position.z - xf->position.z;
            if (dx * dx + dz * dz < 1.0e-4f)
                return;
            runtime.faceYaw  = std::atan2f(dx, dz);
            runtime.faceLeft = entityCombatProfile(*world, host.player).faceSeconds;
        }

        // Matches HostAttackRules::eyeHeight: the host checks line of sight from the same height.
        constexpr float kRemoteAimHeight = 1.4f;

        NetAttackRequest remoteAttackRequest(const PlayHost& host, const WeaponHit& hit)
        {
            NetAttackRequest req;
            req.kind  = hit.weapon == WeaponKind::Melee ? NetAttackKind::Melee : NetAttackKind::Ranged;
            req.part  = static_cast<uint8_t>(hit.part);
            // The bit belongs to the fire that made the hit: a rifle round can land after a later swing.
            req.flags = hit.charged ? NetAttackFlags::Charged : 0;
            const TransformComponent* pxf = host.player.valid() && host.world ? host.world->get<TransformComponent>(host.player) : nullptr;
            req.aimOrigin = pxf ? pxf->position + Math::Vector3f{ 0.0f, kRemoteAimHeight, 0.0f } : hit.point - hit.direction;
            Math::Vector3f dir = hit.direction;
            if (dir.MagnitudeSqrd() > 1.0e-6f)
                dir.Normalize();
            else
                dir = Math::Vector3f{ 0.0f, 0.0f, 1.0f };
            req.aimDir   = dir;
            req.hitPoint = hit.point;
            req.amount   = hit.damage;
            return req;
        }

        WeaponLoadout* loadoutOf(World& world, Entity body)
        {
            WeaponLoadoutComponent* wlc = body.valid() ? world.get<WeaponLoadoutComponent>(body) : nullptr;
            return (wlc && wlc->loadout) ? wlc->loadout.get() : nullptr;
        }

    } // namespace

    bool playerOwnsWeapon(const PlayHost& host, WeaponKind kind)
    {
        World* world = host.world;
        if (!world || !host.player.valid())
            return kind != WeaponKind::Throwable;
        if (kind == WeaponKind::Throwable)
        {
            const ThrowableBeltComponent* belt = world->get<ThrowableBeltComponent>(host.player);
            return belt && belt->belt.any();
        }
        const InventoryComponent* inv = world->get<InventoryComponent>(host.player);
        const char*               id  = kind == WeaponKind::Melee ? "sword" : "rifle";
        return !inv || hasItem(*inv, id);
    }

    WeaponWorldQuery makePlayerWeaponQuery(PlayHost& host, PlayRuntime& runtime, const PlayerCombatHooks& hooks)
    {
        WeaponWorldQuery q{};
        if (!host.world)
            return q;
        runtime.targets.gather(*host.world, host.player);
        q.terrainUser    = hooks.terrainUser;
        q.raycastTerrain = hooks.raycastTerrain;
        q.heightAt       = hooks.terrainHeight;
        runtime.targets.bind(q);
        q.solids     = runtime.weaponBlocks;
        q.solidCount = runtime.weaponBlockCount;
        q.spheres    = host.sphereCount > 0 ? host.spheres : nullptr;
        q.sphereCount = q.spheres ? host.sphereCount : 0;
        q.maxRange   = (host.player.valid() ? entityCombatProfile(*host.world, host.player) : combatProfileForId("core:player")).weaponRange;
        return q;
    }

    void tickPlayerThrows(PlayHost& host, PlayRuntime& runtime, float dt, const PlayerCombatHooks& hooks)
    {
        if (!host.world)
            return;
        ThrowableFlightHost flight;
        flight.world    = host.world;
        flight.pins     = host.pins;
        flight.assets   = host.assets;
        flight.renderer = host.renderer;
        flight.physics  = host.physics;
        flight.audio    = host.audio;
        flight.ai       = host.ai;
        flight.solids.hasTerrain     = host.terrain != nullptr;
        flight.solids.terrainUser    = hooks.terrainUser;
        flight.solids.raycastTerrain = hooks.raycastTerrain;
        flight.solids.heightAt       = hooks.terrainHeight;
        flight.solids.cubes          = host.cubeCount > 0 ? host.cubes : nullptr;
        flight.solids.cubeCount      = flight.solids.cubes ? host.cubeCount : 0;
        flight.solids.spheres        = host.sphereCount > 0 ? host.spheres : nullptr;
        flight.solids.sphereCount    = flight.solids.spheres ? host.sphereCount : 0;
        tickThrowableFlightHost(runtime.throws, dt, flight);
    }

    bool releasePlayerThrow(PlayHost& host, PlayRuntime& runtime, bool charged)
    {
        World* world = host.world;
        if (!world || !host.camera || !host.player.valid())
            return false;
        WeaponLoadoutComponent* wlc     = world->get<WeaponLoadoutComponent>(host.player);
        WeaponLoadout*          weapons = loadoutOf(*world, host.player);
        if (!weapons || weapons->activeKind() != WeaponKind::Throwable)
            return false;
        ThrowableBelt&            belt = throwableBelt(*world, host.player);
        const TransformComponent* xf   = world->get<TransformComponent>(host.player);
        const float               muzzle = entityCombatProfile(*world, host.player).muzzleOffset;
        const WeaponFireRequest   req  = makeCameraFireRequest(host.camera->GetPosition(), host.camera->GetLook(), xf ? &xf->position : nullptr, 1.0f, muzzle);
        std::string               thrown;
        if (!throwFromLoadout(runtime.throws, *weapons, belt, req, host.player, charged, &thrown))
            return false;
        if (wlc)
            wlc->slot = weapons->slot();
        DE_LOG_INFO("Player: threw {}", thrown);
        return true;
    }

    namespace
    {
        // Same position and aim as makeCameraFireRequest, read when a delayed strike lands.
        bool playerOwnerAim(void* user, Math::Vector3f& outPos, Math::Vector3f& outDirection)
        {
            const PlayHost* host = static_cast<const PlayHost*>(user);
            if (!host || !host->world || !host->camera)
                return false;
            const TransformComponent* xf = host->player.valid() ? host->world->get<TransformComponent>(host->player) : nullptr;
            const WeaponFireRequest   req = makeCameraFireRequest(host->camera->GetPosition(), host->camera->GetLook(), xf ? &xf->position : nullptr, 1.0f, 0.0f);
            outPos       = req.ownerPos;
            outDirection = req.direction;
            return true;
        }
    } // namespace

    void tickPlayerLoadout(PlayHost& host, PlayRuntime& runtime, float dt, const PlayerCombatHooks& hooks)
    {
        World* world = host.world;
        if (!world)
            return;
        WeaponLoadout*   weapons = loadoutOf(*world, host.player);
        WeaponWorldQuery query   = makePlayerWeaponQuery(host, runtime, hooks);
        query.ownerAim  = playerOwnerAim;
        query.ownerUser = &host;
        if (weapons)
            weapons->tick(dt, query);
    }

    bool firePlayerLoadout(PlayHost& host, PlayRuntime& runtime, bool charged, const PlayerCombatHooks& hooks)
    {
        World* world = host.world;
        if (!world || !host.camera || !host.audio || !host.assets)
            return false;
        const Entity              body = host.player;
        const TransformComponent* xf   = body.valid() ? world->get<TransformComponent>(body) : nullptr;
        const float               muzzle = body.valid() ? entityCombatProfile(*world, body).muzzleOffset : combatProfileForId("core:player").muzzleOffset;
        WeaponFireRequest         req  = makeCameraFireRequest(host.camera->GetPosition(), host.camera->GetLook(), xf ? &xf->position : nullptr,
                                                               charged ? runtime.chargeSettings.attackDamageScale : 1.0f, muzzle);
        req.charged                    = charged;
        WeaponLoadout*            wFire = loadoutOf(*world, body);
        if (wFire && wFire->activeKind() == WeaponKind::Throwable)
            return false;

        SkillComponent* skill = nullptr;
        if (wFire && wFire->activeKind() == WeaponKind::Projectile && body.valid())
            skill = world->get<SkillComponent>(body);
        applyShootSkill(req, skill);

        const bool melee = wFire && wFire->activeKind() == WeaponKind::Melee;
        const bool rifle = wFire && wFire->activeKind() == WeaponKind::Projectile;
        if (rifle)
        {
            const AimViewFire aim = composeAimOffset(runtime.aimOffset.yaw.x, runtime.aimOffset.pitch.x, runtime.swayYaw, runtime.swayPitch,
                                                     aimTuning().view.offsetFraction);
            req.direction     = deflectAimDirection(req.direction, aim.fireYaw, aim.firePitch);
            req.spreadRadians = runtime.aim.spreadRadians();
            req.recoilScale *= runtime.aim.recoilScale();
        }
        if ((melee || rifle) && Combat::hitVolumesBlockFire(body.valid() ? world->get<Combat::HitVolumesComponent>(body) : nullptr))
            return false;
        if (melee && runtime.blockRecoil > 0.0f)
            return false;

        const WeaponWorldQuery query = makePlayerWeaponQuery(host, runtime, hooks);
        if (!wFire || !playerOwnsWeapon(host, wFire->activeKind()) || !wFire->fire(req, query))
            return false;
        if (skill)
            noteShotXp(*skill, true);
        if (melee)
        {
            const EntityCombat& swing = entityCombatProfile(*world, body);
            runtime.comboStep   = runtime.comboWindow > 0.0f ? 1 - runtime.comboStep : 0;
            runtime.comboCount  = runtime.comboWindow > 0.0f ? runtime.comboCount + 1 : 1;
            runtime.comboWindow = swing.comboWindow;
            runtime.swingLock   = swing.swingLock;
        }
        if (AnimGraphComponent* ag = body.valid() ? world->get<AnimGraphComponent>(body) : nullptr)
        {
            if (melee)
                ag->graph.setTrigger(runtime.comboStep ? "swing2" : "swing");
            else if (wFire->activeKind() == WeaponKind::Projectile)
            {
                if (ag->graph.setTrigger("shoot"))
                    runtime.leanClipBlock = true;
            }
        }
        if (melee)
        {
            runtime.swingCharged = charged;
            playSoundCue(*world, *host.audio, *host.assets, body, "swing");
        }
        else if (wFire && wFire->activeKind() == WeaponKind::Projectile)
        {
            if (host.onMuzzle)
                host.onMuzzle(playHookUser(host));
            const RecoilKick kick = wFire->projectile().takeRecoil();
            const AimKickSplit split = splitKick(kick.yaw, kick.pitch, aimTuning().recoil.climbFraction);
            runtime.lookYaw += split.climbYaw;
            runtime.lookPitch += split.climbPitch;
            impulseAimSpring(runtime.aimOffset.yaw, split.springYaw);
            impulseAimSpring(runtime.aimOffset.pitch, split.springPitch);
            runtime.lookYaw   = Math::WrapPi(runtime.lookYaw);
            runtime.lookPitch = Math::Clamp(runtime.lookPitch, -0.96f, 0.96f);
            if (hooks.refreshCamera)
                hooks.refreshCamera(hooks.cameraUser);
        }
        return true;
    }

    void switchPlayerWeapons(PlayHost& host)
    {
        World* world = host.world;
        Input* input = host.input;
        if (!world || !input || !host.audio || !host.assets || !host.player.valid())
            return;
        WeaponLoadoutComponent* wlc = world->get<WeaponLoadoutComponent>(host.player);
        WeaponLoadout*          w   = loadoutOf(*world, host.player);
        if (!w)
            return;
        const Entity listener = listenerOf(host);
        if (input->actionPressed("weapon_1") && playerOwnsWeapon(host, WeaponKind::Melee) && w->selectMelee())
        {
            wlc->slot = w->slot();
            playSoundCue(*world, *host.audio, *host.assets, listener, "click");
            DE_LOG_INFO("Player: weapon melee");
        }
        if (input->actionPressed("weapon_2") && playerOwnsWeapon(host, WeaponKind::Projectile) && w->selectProjectile())
        {
            wlc->slot = w->slot();
            playSoundCue(*world, *host.audio, *host.assets, listener, "click");
            DE_LOG_INFO("Player: weapon {}", w->projectile().name());
        }
        if (input->actionPressed("weapon_3") && w->selectSlot(2, throwableBelt(*world, host.player)))
        {
            wlc->slot = w->slot();
            playSoundCue(*world, *host.audio, *host.assets, listener, "click");
            const std::string held(throwableBelt(*world, host.player).hand());
            DE_LOG_INFO("Player: weapon {}", held);
        }
    }

    void reportActorHit(PlayHost& host, Entity target, Entity source, NetAttackKind kind, const WeaponHit& hit, const WeaponHitOutcome& out, uint8_t seq)
    {
        // A numbered request is always answered, even when it changed nothing, so its prediction settles.
        if (!host.simAuthority || !host.onActorHit || !(out.damaged || out.blocked || out.killed || seq != 0))
            return;
        NetHitEvent ev;
        ev.seq    = seq;
        ev.kind   = kind;
        ev.part   = static_cast<uint8_t>(hit.part);
        ev.result = static_cast<uint8_t>((out.damaged ? NetHitResult::Damaged : 0) | (out.killed ? NetHitResult::Killed : 0) | (out.blocked ? NetHitResult::Blocked : 0) |
                                         (out.staggered ? NetHitResult::Staggered : 0));
        ev.amount   = out.amount;
        ev.health   = out.health;
        ev.hitPoint = hit.point;
        Math::Vector3f dir = hit.direction;
        if (dir.MagnitudeSqrd() > 1.0e-6f)
            dir.Normalize();
        ev.hitDir = dir;
        host.onActorHit(host.user, target, source, ev);
    }

    void onDefended(PlayHost& host, PlayRuntime& runtime, Entity attacker, bool parried)
    {
        World* world = host.world;
        if (!world || !host.audio || !host.assets)
            return;
        const EntityCombat& combat = host.player.valid() ? entityCombatProfile(*world, host.player) : combatProfileForId("core:player");
        faceTarget(host, runtime, attacker);
        runtime.shieldBump = 0.2f;
        runtime.startHitStop(parried ? combat.hitStopParry : combat.hitStopBlock);
        runtime.shake      = parried ? combat.shakeParry : combat.shakeBlock;
        if (host.onDefenseText)
            host.onDefenseText(host.user, parried);
        playSoundCue(*world, *host.audio, *host.assets, host.player, "impact");
        if (!parried || !attacker.valid())
            return;
        // The host's copy of this actor is the one that must stagger; it answers with a HitEvent.
        if (!host.simAuthority && isReplicaActor(*world, attacker))
        {
            if (host.onRemoteAttack)
            {
                NetAttackRequest req;
                req.kind = NetAttackKind::Parry;
                const TransformComponent* pxf = host.player.valid() ? world->get<TransformComponent>(host.player) : nullptr;
                const TransformComponent* axf = world->get<TransformComponent>(attacker);
                req.aimOrigin = pxf ? pxf->position + Math::Vector3f{ 0.0f, kRemoteAimHeight, 0.0f } : Math::Vector3f{};
                req.hitPoint  = axf ? axf->position + Math::Vector3f{ 0.0f, kRemoteAimHeight, 0.0f } : req.aimOrigin;
                Math::Vector3f dir = req.hitPoint - req.aimOrigin;
                if (dir.MagnitudeSqrd() > 1.0e-6f)
                    dir.Normalize();
                else
                    dir = Math::Vector3f{ 0.0f, 0.0f, 1.0f };
                req.aimDir = dir;
                host.onRemoteAttack(host.user, attacker, req);
            }
            return;
        }
        punishParriedAttacker(host, attacker, host.player, combat.parryInterrupt);
    }

    void playHitCues(PlayHost& host, PlayRuntime& runtime, Entity target, Entity source, const NetHitEvent& hit, uint8_t cues)
    {
        World* world = host.world;
        if (cues == 0 || !world || !host.audio || !host.assets || !target.valid() || !world->alive(target))
            return;
        const bool          mine    = source.valid() && source == host.player;
        const EntityCombat& profile = host.player.valid() ? entityCombatProfile(*world, host.player) : combatProfileForId("core:player");
        const float         pitch   = AI::appliedCuePitch(world->get<AI::MotiveComponent>(target));
        const bool          blocked = (hit.result & NetHitResult::Blocked) != 0;
        if (cues & HitCue::Impact)
            playSoundCueAt(*world, *host.audio, *host.assets, target, "impact", hit.hitPoint);
        if ((cues & HitCue::HitStop) && mine)
        {
            faceTarget(host, runtime, target);
            runtime.startHitStop(blocked ? profile.hitStopBlock : (hit.result & NetHitResult::Killed) ? profile.hitStopHeavy : profile.hitStopLight);
        }
        if (cues & HitCue::Block)
        {
            if (AnimGraphComponent* vag = world->get<AnimGraphComponent>(target))
                vag->graph.setTrigger("block");
            if (mine)
            {
                runtime.shake       = profile.shakeBlock;
                runtime.blockRecoil = profile.blockRecoil;
                if (AnimGraphComponent* pag = world->get<AnimGraphComponent>(host.player))
                    pag->graph.setTrigger("hit");
            }
        }
        if (cues & HitCue::Grunt)
            playSoundCueAt(*world, *host.audio, *host.assets, target, "grunt", hit.hitPoint, pitch);
        if (cues & HitCue::Wound)
        {
            playSoundCueAt(*world, *host.audio, *host.assets, target, "pain", hit.hitPoint, pitch);
            playSoundCueAt(*world, *host.audio, *host.assets, target, "grunt", hit.hitPoint, pitch);
            if (host.onBloodBurst)
                host.onBloodBurst(playHookUser(host), hit.hitPoint);
            const Math::Vector3f normal = hit.hitDir * -1.0f;
            if (hit.result & NetHitResult::Killed)
            {
                spawnDeathBloodDecal(impactOf(host, runtime), hit.hitPoint, normal);
                if (!impactDecalsReady(impactOf(host, runtime)) && host.onBloodSplat)
                    host.onBloodSplat(playHookUser(host), hit.hitPoint.x, hit.hitPoint.z);
            }
            else
                spawnLivingBloodDecal(impactOf(host, runtime), target, hit.hitPoint, normal);
        }
    }

    void playRemoteHitFeedback(PlayHost& host, PlayRuntime& runtime, Entity target, Entity source, const NetHitEvent& hit, uint8_t alreadyPlayed)
    {
        const bool mine = source.valid() && source == host.player;
        playHitCues(host, runtime, target, source, hit, static_cast<uint8_t>(hostHitCues(hit, mine) & ~alreadyPlayed));
    }

    void punishParriedAttacker(PlayHost& host, Entity attacker, Entity parrier, float recover)
    {
        World* world = host.world;
        if (!world || !attacker.valid() || !world->alive(attacker) || !host.ai || !world->has<AiAgentComponent>(attacker))
            return;
        const TransformComponent* axf = world->get<TransformComponent>(attacker);
        const TransformComponent* pxf = parrier.valid() ? world->get<TransformComponent>(parrier) : nullptr;
        host.ai->interruptAttack(*world, attacker, recover);
        if (axf && pxf)
            host.ai->applyHunterHitReaction(*world, attacker, Math::Vector3f{ axf->position.x - pxf->position.x, 0.0f, axf->position.z - pxf->position.z });
        if (AnimGraphComponent* aag = world->get<AnimGraphComponent>(attacker))
            aag->graph.setTrigger("hit");
    }

    WeaponHitOutcome applyWeaponHitFrom(PlayHost& host, PlayRuntime& runtime, Combat::CombatSystem& combat, Entity attacker, Entity victim, const WeaponHit& hit, bool charged)
    {
        WeaponHitOutcome out;
        World*           world = host.world;
        if (!world || !host.audio || !host.assets || !victim.valid() || !world->alive(victim))
            return out;
        // Attacker-side feedback (facing, hit stop, shake, recoil) belongs to the local player only.
        const bool local = attacker.valid() && attacker == host.player;
        HealthComponent*          hp       = world->get<HealthComponent>(victim);
        const bool                wasAlive = hp && hp->health.alive();
        const float               beforeHp = hp ? hp->health.hp() : 0.0f;
        const TransformComponent* attackerXf = attacker.valid() ? world->get<TransformComponent>(attacker) : nullptr;
        const Math::Vector3f      knock    = Combat::partKnockbackDirection(hit.part, attackerXf, hit.point, hit.direction);
        const EntityCombat&       playerCombat = attacker.valid() ? entityCombatProfile(*world, attacker) : combatProfileForId("core:player");
        const bool                melee    = hit.weapon == WeaponKind::Melee;

        auto fillEvent = [&]() {
            Combat::DamageEvent ev = Combat::damageEventFromWeaponHit(hit, attacker);
            ev.skipHitReaction     = true;
            ev.target              = victim;
            ev.amount              = hit.damage;
            ev.type                = melee ? Combat::DamageType::Laceration : Combat::DamageType::Pierce;
            if (const Combat::DefenseComponent* defense = attacker.valid() ? world->get<Combat::DefenseComponent>(attacker) : nullptr)
                ev.teamSource = defense->team;
            else
                ev.teamSource = static_cast<uint8_t>(playerCombat.team);
            return ev;
        };
        auto knockArmor = [&](const Combat::ArmorBreak& broke) {
            if (broke.index >= 0 && host.physics)
                knockOffArmor(*world, *host.physics, victim, broke);
        };

        if (world->has<AiAgentComponent>(victim))
        {
            if (!host.ai)
                return out;
            const TransformComponent* playerXf  = attacker.valid() ? world->get<TransformComponent>(attacker) : nullptr;
            const Math::Vector3f      playerPos = playerXf ? playerXf->position : Math::Vector3f{};
            host.ai->forceAlert(*world, victim, playerPos);
            using MeleeResponse          = AiSystem::MeleeResponse;
            const MeleeResponse response = melee ? host.ai->respondToMelee(*world, victim, playerPos) : MeleeResponse::Stagger;
            if (response == MeleeResponse::Blocked)
            {
                if (local)
                {
                    faceTarget(host, runtime, victim);
                    runtime.startHitStop(playerCombat.hitStopBlock);
                    runtime.shake       = playerCombat.shakeBlock;
                    runtime.blockRecoil = playerCombat.blockRecoil;
                }
                playSoundCueAt(*world, *host.audio, *host.assets, victim, "impact", hit.point);
                if (AnimGraphComponent* vag = world->get<AnimGraphComponent>(victim))
                    vag->graph.setTrigger("block");
                if (AnimGraphComponent* pag = attacker.valid() ? world->get<AnimGraphComponent>(attacker) : nullptr)
                    pag->graph.setTrigger("hit");
                host.ai->onHunterAttacked(*world, victim, playerPos);
                out.blocked = true;
                out.health  = hp ? hp->health.hp() : 0.0f;
                return out;
            }
            Combat::ArmorBreak broke{};
            const Combat::ResolveResult resolved = combat.resolve(*world, fillEvent(), &broke);
            knockArmor(broke);
            if (resolved.killed)
                host.ai->noteHunterDown(*world, victim);
            hp = world->get<HealthComponent>(victim);
            const bool damaged = hp && hp->health.hp() < beforeHp;
            out.damaged = damaged;
            out.killed  = resolved.killed || (wasAlive && hp && !hp->health.alive());
            out.amount  = hp ? std::max(0.0f, beforeHp - hp->health.hp()) : resolved.finalDamage;
            out.health  = hp ? hp->health.hp() : 0.0f;
            if (!damaged && !resolved.killed)
                return out;
            if (AI::MotiveComponent* motive = world->get<AI::MotiveComponent>(victim))
            {
                const float maxHp = hp ? hp->health.maxHp() : 0.0f;
                if (maxHp > 0.0f)
                {
                    const EntityID source = attacker.valid() ? attacker.id() : 0u;
                    AI::noteAppraisal(motive->ring, motive->traits, motive->needs, AI::AppraisalKind::Damage, Math::Clamp(resolved.finalDamage / maxHp, 0.15f, 1.0f), source, false, AI::motiveTables().tuning);
                }
            }
            if (response == MeleeResponse::Stagger)
            {
                host.ai->applyHunterHitReaction(*world, victim, knock);
                out.staggered = true;
            }
            if (melee)
            {
                if (local)
                    faceTarget(host, runtime, victim);
                const HealthComponent* after = world->get<HealthComponent>(victim);
                if (AnimGraphComponent* vag = world->get<AnimGraphComponent>(victim); vag && after && after->health.alive() && response == MeleeResponse::Stagger)
                    vag->graph.setTrigger("hit");
                const bool heavy = charged || (wasAlive && hp && !hp->health.alive());
                if (local)
                    runtime.startHitStop(heavy ? playerCombat.hitStopHeavy : playerCombat.hitStopLight);
                playSoundCueAt(*world, *host.audio, *host.assets, victim, "impact", hit.point);
            }
            noteGuardHitBark(*world, victim, hit.part);
            const float cuePitch = AI::appliedCuePitch(world->get<AI::MotiveComponent>(victim));
            playSoundCueAt(*world, *host.audio, *host.assets, victim, "pain", hit.point, cuePitch);
            playSoundCueAt(*world, *host.audio, *host.assets, victim, "grunt", hit.point, cuePitch);
            host.ai->onHunterAttacked(*world, victim, playerPos);
            if (host.onBloodBurst)
                host.onBloodBurst(playHookUser(host), hit.point);
            spawnLivingBloodDecal(impactOf(host, runtime), victim, hit.point, hit.normal);
            if (wasAlive && hp && !hp->health.alive())
            {
                spawnDeathBloodDecal(impactOf(host, runtime), hit.point, hit.normal);
                if (!impactDecalsReady(impactOf(host, runtime)) && host.onBloodSplat)
                    host.onBloodSplat(playHookUser(host), hit.point.x, hit.point.z);
                host.ai->onHunterKilled(*world, victim);
            }
            return out;
        }
        if (!hp)
            return out;
        Combat::ArmorBreak broke{};
        combat.resolve(*world, fillEvent(), &broke);
        knockArmor(broke);
        out.health = hp->health.hp();
        if (!(hp->health.hp() < beforeHp))
            return out;
        out.damaged = true;
        out.killed  = wasAlive && !hp->health.alive();
        out.amount  = beforeHp - hp->health.hp();
        if (HitReactionComponent* hr = world->get<HitReactionComponent>(victim))
        {
            hr->hit.apply(knock);
            out.staggered = true;
        }
        playSoundCueAt(*world, *host.audio, *host.assets, victim, "pain", hit.point, AI::appliedCuePitch(world->get<AI::MotiveComponent>(victim)));
        return out;
    }

    void onPlayerWeaponHit(PlayHost& host, PlayRuntime& runtime, Combat::CombatSystem& combat, const WeaponHit& hit)
    {
        World* world = host.world;
        if (!world || !host.audio || !host.assets)
            return;
        spawnWeaponImpact(impactOf(host, runtime), hit);
        if (!hit.hitTarget)
            return;
        Entity victim = hit.targetEntity;
        if (!victim.valid())
            victim = runtime.targets.entityAt(hit.targetIndex);
        if (!victim.valid() || !world->alive(victim))
            return;
        // A host-simulated actor: the host checks and applies the hit and reports it back (HitEvent).
        if (!host.simAuthority && isReplicaActor(*world, victim))
        {
            if (!host.onRemoteAttack)
                return;
            // Predicted: the swing's impact and hit stop play now; the host's answer adds the rest
            // (block or wound) or cuts the prediction short.
            NetAttackRequest req = remoteAttackRequest(host, hit);
            const uint8_t    cues = predictedHitCues(req.kind);
            req.seq              = runtime.predictor.begin(victim.id(), req.kind, cues);
            if (!host.onRemoteAttack(host.user, victim, req))
            {
                uint8_t dropped = 0;
                float   age     = 0.0f;
                runtime.predictor.reject(req.seq, dropped, age);
                return;
            }
            NetHitEvent predicted;
            predicted.kind     = req.kind;
            predicted.part     = req.part;
            predicted.result   = NetHitResult::Damaged;
            predicted.hitPoint = hit.point;
            predicted.hitDir   = req.aimDir;
            playHitCues(host, runtime, victim, host.player, predicted, cues);
            if (cues & HitCue::HitStop)
                runtime.predictor.noteHitStop(req.seq, runtime.hitStopStamp);
            return;
        }
        const WeaponHitOutcome out = applyWeaponHitFrom(host, runtime, combat, host.player, victim, hit, hit.charged);
        reportActorHit(host, victim, host.player, hit.weapon == WeaponKind::Melee ? NetAttackKind::Melee : NetAttackKind::Ranged, hit, out);
    }

    void resolvePlayerJumpHits(PlayHost& host, PlayRuntime& runtime, Combat::CombatSystem& combat, const Combat::DamageEvent* events, int count)
    {
        World* world = host.world;
        if (count <= 0 || !events || !world || !host.audio || !host.assets)
            return;

        struct Snap
        {
            Entity e{};
            float  hp       = 0.0f;
            bool   wasAlive = false;
            bool   hunter   = false;
        };
        Snap      snaps[8]{};
        const int n = count < 8 ? count : 8;
        for (int i = 0; i < n; ++i)
        {
            const Entity t = events[i].target;
            snaps[i].e     = t;
            if (!t.valid() || !world->alive(t))
                continue;
            snaps[i].hunter = world->has<AiAgentComponent>(t);
            if (const HealthComponent* hp = world->get<HealthComponent>(t))
            {
                snaps[i].hp       = hp->health.hp();
                snaps[i].wasAlive = hp->health.alive();
            }
        }

        Combat::ResolveResult results[8]{};
        Combat::resolveJumpAttackEvents(*world, combat, events, count, count <= 8 ? results : nullptr);

        const Entity player = host.player;
        for (int i = 0; i < n; ++i)
        {
            if (player.valid() && snaps[i].e.id() == player.id() && (results[i].blocked || results[i].parried))
                onDefended(host, runtime, events[i].source, results[i].parried);
        }
        const TransformComponent* playerXf = player.valid() ? world->get<TransformComponent>(player) : nullptr;
        const Math::Vector3f      playerPos = playerXf ? playerXf->position : Math::Vector3f{};
        for (int i = 0; i < n; ++i)
        {
            if (!snaps[i].e.valid())
                continue;
            HealthComponent* hp = world->get<HealthComponent>(snaps[i].e);
            if (!hp)
                continue;
            const bool damaged = hp->health.hp() < snaps[i].hp;
            const bool killed  = snaps[i].wasAlive && !hp->health.alive();
            if (!damaged && !killed)
                continue;
            if (!snaps[i].hunter && hp->health.alive() && !results[i].blocked)
            {
                if (player.valid() && snaps[i].e.id() == player.id())
                    runtime.shake = entityCombatProfile(*world, player).shakeHit;
                if (AnimGraphComponent* ag = world->get<AnimGraphComponent>(snaps[i].e))
                    ag->graph.setTrigger("hit");
            }
            if (!snaps[i].hunter)
            {
                if (snaps[i].e.id() == player.id())
                    playSoundCue(*world, *host.audio, *host.assets, snaps[i].e, "pain", false, AI::appliedCuePitch(world->get<AI::MotiveComponent>(snaps[i].e)));
                continue;
            }
            // A frontal block still chips. The appraisal is the landed hit, not that chip.
            if (count <= 8 && !results[i].blocked)
            {
                if (AI::MotiveComponent* motive = world->get<AI::MotiveComponent>(snaps[i].e))
                {
                    const float maxHp = hp->health.maxHp();
                    if (maxHp > 0.0f)
                    {
                        const EntityID source = player.valid() ? player.id() : 0u;
                        AI::noteAppraisal(motive->ring, motive->traits, motive->needs, AI::AppraisalKind::Damage, Math::Clamp(results[i].finalDamage / maxHp, 0.15f, 1.0f), source, false, AI::motiveTables().tuning);
                    }
                }
            }
            noteGuardHitBark(*world, snaps[i].e, events[i].part);
            const float cuePitch = AI::appliedCuePitch(world->get<AI::MotiveComponent>(snaps[i].e));
            playSoundCueAt(*world, *host.audio, *host.assets, snaps[i].e, "pain", events[i].hitPoint, cuePitch);
            playSoundCueAt(*world, *host.audio, *host.assets, snaps[i].e, "grunt", events[i].hitPoint, cuePitch);
            if (host.ai && player.valid() && events[i].source.valid() && events[i].source.id() == player.id())
                host.ai->onHunterAttacked(*world, snaps[i].e, playerPos);
            if (host.onBloodBurst)
                host.onBloodBurst(playHookUser(host), events[i].hitPoint);
            spawnLivingBloodDecal(impactOf(host, runtime), snaps[i].e, events[i].hitPoint, -events[i].hitDir);
            if (killed)
            {
                spawnDeathBloodDecal(impactOf(host, runtime), events[i].hitPoint, Math::Vector3f(0.0f, 0.0f, 1.0f));
                if (!impactDecalsReady(impactOf(host, runtime)) && host.onBloodSplat)
                    host.onBloodSplat(playHookUser(host), events[i].hitPoint.x, events[i].hitPoint.z);
                if (host.ai)
                    host.ai->onHunterKilled(*world, snaps[i].e);
            }
        }
    }

    bool tickPlayerJumpAttack(PlayHost& host, PlayRuntime& runtime, Combat::CombatSystem& combat, Combat::JumpAttack& jump, Combat::PoiseComponent* poise, Entity body,
                              const Math::Vector3f& position, const Math::Vector3f& lookFlat, bool splashed, bool landed, bool alive, float dt, const PlayerCombatHooks& hooks)
    {
        World* world = host.world;
        if (!world)
            return false;
        jump.tick(dt);
        bool skipLandCue = false;
        if (alive)
        {
            if (splashed)
                jump.onSplashed();
            else if (landed)
            {
                jump.onLanded(position);
                if (jump.phase() == Combat::JumpAttackPhase::Pound)
                {
                    Combat::DamageEvent poundEvents[8]{};
                    const int           n = jump.tryPound(makePlayerWeaponQuery(host, runtime, hooks), position, poundEvents, 8);
                    DE_LOG_INFO("Player: ground pound");
                    if (host.audio && host.assets && playSoundCue(*world, *host.audio, *host.assets, body, "pound"))
                        skipLandCue = true;
                    resolvePlayerJumpHits(host, runtime, combat, poundEvents, n);
                }
            }
            else if (jump.phase() == Combat::JumpAttackPhase::Leap)
            {
                Combat::DamageEvent connectEv{};
                if (jump.tryConnect(makePlayerWeaponQuery(host, runtime, hooks), position, lookFlat, connectEv))
                {
                    DE_LOG_INFO("Player: pounce connect");
                    if (host.audio && host.assets)
                        playSoundCueFallback(*world, *host.audio, *host.assets, body, "pounce", "impact");
                    resolvePlayerJumpHits(host, runtime, combat, &connectEv, 1);
                }
            }
        }
        if (poise)
            poise->hyperArmor = jump.inAirCommit();
        return skipLandCue;
    }

    void tickPlayerAttack(PlayHost& host, PlayRuntime& runtime, float dt, const PlayerCombatHooks& hooks)
    {
        World* world = host.world;
        Input* input = host.input;
        if (!world || !input || !host.audio || !host.assets)
            return;

        const Entity                   body   = host.player;
        const TransformComponent*      xf     = body.valid() ? world->get<TransformComponent>(body) : nullptr;
        JumpAttackComponent*           jac    = body.valid() ? world->get<JumpAttackComponent>(body) : nullptr;
        Combat::JumpAttack*            jump   = jac ? &jac->jump : nullptr;
        Combat::StatusEffectComponent* status = body.valid() ? world->get<Combat::StatusEffectComponent>(body) : nullptr;
        HitReaction*                   hitRx  = nullptr;
        if (HitReactionComponent* hr = body.valid() ? world->get<HitReactionComponent>(body) : nullptr)
            hitRx = &hr->hit;
        PlayerMotor* motor = nullptr;
        if (PlayerMotorComponent* pmc = body.valid() ? world->get<PlayerMotorComponent>(body) : nullptr)
            motor = &pmc->motor;
        WeaponLoadout* weapons     = loadoutOf(*world, body);
        const bool     ccLocked    = (hitRx && hitRx->stunned()) || (status && status->hasHardCc());
        const bool     jumpBusy    = jump && jump->busy();

        if (runtime.jumpAttackBuffer > 0.0f)
            runtime.jumpAttackBuffer = Math::Max(0.0f, runtime.jumpAttackBuffer - dt);

        const bool attackPressed = input->actionPressed("attack") || (host.allowMouseButtons && input->actionMousePressed("attack"));
        const bool swimming      = motor && motor->state() == PlayerMoveState::Swimming;
        const bool airborne      = motor && (motor->state() == PlayerMoveState::Jumping || motor->state() == PlayerMoveState::Falling);
        const bool fireQuick     = runtime.fireQuick;
        const bool fireCharged   = runtime.fireCharged;
        runtime.fireQuick        = false;
        runtime.fireCharged      = false;
        WeaponAttackInput attackQuery{};
        attackQuery.airborne      = airborne;
        attackQuery.swimming      = swimming;
        attackQuery.attackPressed = attackPressed;
        attackQuery.jumpBuffered  = runtime.jumpAttackBuffer > 0.0f;
        attackQuery.fireQuick     = fireQuick;
        attackQuery.fireCharged   = fireCharged;
        attackQuery.ccLocked      = ccLocked;
        attackQuery.jumpBusy      = jumpBusy;
        if (weapons)
            classifyWeaponAttack(attackQuery, weapons->activeKind());
        const WeaponAttackDecision decision = decideWeaponAttack(attackQuery);

        auto noteSenses = [&]() {
            if (SkillComponent* sk = body.valid() ? world->get<SkillComponent>(body) : nullptr)
            {
                const bool foreign = host.audio->liveForeignSpatialVoices(body.id()) > 0;
                notePlayerSenseXp(*sk, sk->seeArmed, runtime.offhand.lightOn, foreign, dt);
            }
        };

        if (ccLocked || jumpBusy)
        {
            if (ccLocked)
                runtime.jumpAttackBuffer = 0.0f;
            noteSenses();
            return;
        }

        if (swimming)
        {
            runtime.jumpAttackBuffer = 0.0f;
            if (decision.throwOnRelease)
                releasePlayerThrow(host, runtime, fireCharged);
            else if (decision.fireLoadoutOnRelease)
                firePlayerLoadout(host, runtime, fireCharged, hooks);
            noteSenses();
            return;
        }

        auto tryBeginJumpAttack = [&]() -> bool {
            if (!jump || !xf || !motor)
                return false;
            const float groundY     = hooks.terrainHeight ? hooks.terrainHeight(hooks.terrainUser, xf->position.x, xf->position.z) : 0.0f;
            const float heightAbove = xf->position.y - groundY - motor->settings().groundOffset;
            const bool  airOk       = heightAbove >= jump->def().minHeight || motor->airTime() >= jump->def().minAirTime;
            if (!airOk)
                return false;
            Math::Vector3f lookFlat{ host.camera ? host.camera->GetLook().x : 0.0f, 0.0f, host.camera ? host.camera->GetLook().z : 1.0f };
            if (lookFlat.MagnitudeSqrd() > 1.0e-6f)
                lookFlat.Normalize();
            else
                lookFlat = Math::Vector3f{ 0.0f, 0.0f, 1.0f };
            Combat::JumpAttackBegin req{};
            req.attacker          = body;
            req.position          = xf->position;
            req.lookFlat          = lookFlat;
            req.velocity          = motor->velocity();
            req.heightAboveGround = heightAbove;
            req.airTime           = motor->airTime();
            if (!jump->begin(req))
                return false;
            motor->clearJumpBuffer();
            triggerJumpAttackAnim(*world, body);
            DE_LOG_INFO("Player: jump attack");
            return true;
        };

        if (airborne)
        {
            if (decision.beginJumpAttack)
            {
                if (tryBeginJumpAttack())
                    runtime.jumpAttackBuffer = 0.0f;
                else if (attackPressed)
                    runtime.jumpAttackBuffer = kPlayJumpAttackBuffer;
            }
            if (decision.throwOnRelease)
            {
                runtime.jumpAttackBuffer = 0.0f;
                releasePlayerThrow(host, runtime, fireCharged);
            }
            noteSenses();
            return;
        }

        if (decision.throwOnRelease)
        {
            runtime.jumpAttackBuffer = 0.0f;
            releasePlayerThrow(host, runtime, fireCharged);
        }
        else if (decision.fireLoadoutOnRelease)
        {
            runtime.jumpAttackBuffer = 0.0f;
            firePlayerLoadout(host, runtime, fireCharged, hooks);
        }
        else if (runtime.jumpAttackBuffer > 0.0f)
        {
            runtime.jumpAttackBuffer = 0.0f;
            firePlayerLoadout(host, runtime, false, hooks);
        }
        noteSenses();
    }

} // namespace Dark
