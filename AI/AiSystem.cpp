#include "AI/AiSystem.h"
#include "AI/AiRandom.h"
#include "AI/HunterJump.h"
#include "AI/Motive.h"
#include "AI/MotiveSample.h"

#include "AI/HsmGraph.h"
#include "AI/Sight.h"
#include "AI/WaterPeek.h"
#include "Character/DamageEntity.h"
#include "Character/FallDamage.h"
#include "Character/PlayerMotor.h"
#include "Character/SkillSense.h"
#include "Character/SkillXp.h"
#include "Assets/AssetManager.h"
#include "Character/SkillXp.h"
#include "Collision/StaticCollision.h"
#include "Collision/SweptCollision.h"
#include "Combat/CombatSystem.h"
#include "Combat/DefenseComponent.h"
#include "Combat/HitVolumes.h"
#include "Combat/JumpAttackComponent.h"
#include "Combat/JumpAttackResolve.h"
#include "Combat/PoiseComponent.h"
#include "Combat/StatusEffectComponent.h"
#include "Core/EntityPins.h"
#include "Core/Log.h"
#include "ECS/World.h"
#include "Save/PersistentId.h"
#include "Math/MathHelper.h"
#include "Math/Sphere3f.h"
#include "Terrain/HeightMap.h"
#include "Terrain/TerrainGrid.h"
#include "Play/CharacterAttach.h"
#include "Play/Crow.h"
#include "Play/PlayMotor.h"
#include "Play/Spawner.h"
#include "Play/WeaponTargets.h"
#include "Scene/EntityCombat.h"
#include "Weapons/HittableComponent.h"
#include "Weapons/Weapon.h"

#include <cmath>
#include <random>

namespace Dark
{
    using Math::Vector3f;
    using Math::Vect3f;

    namespace
    {
        // Shortest gap between replans while chasing a goal that keeps moving.
        constexpr float kMovingGoalRepathSec = 0.2f;
        constexpr float kPeerShown = 0.6f;

        float terrainHeightAt(void* user, float x, float z)
        {
            return static_cast<Terrain::TerrainGrid*>(user)->heightAtWorld(x, z);
        }

        constexpr float kLureSearchSeconds = 9.0f;
        constexpr float kLureSearchRadius  = 4.0f;
        constexpr float kSweepRadius       = 0.45f;
        constexpr float kBackStepMeters    = 0.5f;
        constexpr int   kBackStepTries     = 8;
        constexpr float kClimbOutRadius    = 12.0f;
        constexpr float kLookEps           = 1.0e-6f;
        // A sighting is called in once, after this delay, with the position from that first spot.
        constexpr float kSquadRadioDelay   = 0.6f;
        constexpr float kHorrorLivingAlly  = 0.45f;
        constexpr float kHorrorCorpse      = 0.65f;
        constexpr float kHorrorSquadCorpse = 0.15f;
        constexpr float kHorrorKill        = 0.80f;
        constexpr float kMissingSquadPulse = 0.10f;

        void noteMotive(AI::MotiveComponent& motive, AI::AppraisalKind kind, float intensity, EntityID source, bool sameSquad)
        {
            AI::noteAppraisal(motive.ring, motive.traits, motive.needs, kind, intensity, source, sameSquad, AI::motiveTables().tuning);
        }

        void finishAssistNeeds(World& world, Entity e)
        {
            AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(e);
            if (!motive)
                return;
            const AI::MotiveTuning& tuning = AI::motiveTables().tuning;
            AI::decaySquad(motive->needs.squad, false, true, 0.0f, tuning);
            AI::driftDuty(motive->needs.duty, false, false, true, 0.0f, tuning);
        }

        SenseQuery authoredSight(const SightComponent* sight)
        {
            SenseQuery base;
            if (!sight)
                return base;
            base.range   = sight->range;
            base.coneDeg = sight->coneDeg;
            return base;
        }

        struct NpcSenseScales
        {
            float seeRange = kSkillIdentity;
            float seeCone  = kSkillIdentity;
            float hear     = kSkillIdentity;
        };

        NpcSenseScales npcSenseScales(const SkillComponent* skill)
        {
            NpcSenseScales scales;
            if (!skill)
                return scales;
            const int seeLevel  = skill->level(SkillId::See);
            const int hearLevel = skill->level(SkillId::Hear);
            scales.seeRange = skillScalar(SkillId::See, SkillScalar::SeeRangeScale, seeLevel);
            scales.seeCone  = skillScalar(SkillId::See, SkillScalar::SeeConeScale, seeLevel);
            scales.hear     = skillScalar(SkillId::Hear, SkillScalar::HearScale, hearLevel);
            return scales;
        }

        Vector3f flattenDir(const Vector3f& v, const Vector3f& fallback)
        {
            Vector3f d{ v.x, 0.0f, v.z };
            if (d.MagnitudeSqrd() > kLookEps)
            {
                d.Normalize();
                return d;
            }
            Vector3f f{ fallback.x, 0.0f, fallback.z };
            if (f.MagnitudeSqrd() > kLookEps)
            {
                f.Normalize();
                return f;
            }
            return Vector3f{ Vect3f::Z_AXIS };
        }

        bool withinAlertShare(const Vector3f& a, const Vector3f& b, float radius)
        {
            if (radius <= 0.0f)
                return false;
            return (a - b).MagnitudeSqrd() <= radius * radius;
        }

        bool sightBlocked(const Vector3f& eye, const Vector3f& target, const Math::AABox3f* cubes, int cubeCount)
        {
            Vector3f    dir  = target - eye;
            const float dist = dir.Magnitude();
            if (!cubes || cubeCount <= 0 || dist < 1.0e-3f)
                return false;
            dir *= (1.0f / dist);
            const Math::Ray3f ray{ eye, dir };
            for (int i = 0; i < cubeCount; ++i)
            {
                const Collision::RayHit3D hit = Collision::Intersect(ray, cubes[i]);
                if (hit.hit && hit.t > 0.0f && hit.t < dist)
                    return true;
            }
            return false;
        }

        // The peer cone only knows distance and depth. This is the line from the eye to where the swimmer meets the air.
        // Cubes carry walls and shut doors. Cover is the conceal list. A bridge is terrain the ray has to pass through.
        bool swimmerBlocked(const AI::SightQuery& eyeQuery, const Vector3f& playerPos, float waterLevel, const Math::AABox3f* cubes, int cubeCount,
                            const Math::AABox3f* cover, int coverCount)
        {
            float spotY = playerPos.y;
            if (waterLevel > -1.0e8f && spotY < waterLevel)
                spotY = waterLevel;
            const Vector3f spot{ playerPos.x, spotY, playerPos.z };
            if (sightBlocked(eyeQuery.eye, spot, cubes, cubeCount))
                return true;
            if (sightBlocked(eyeQuery.eye, spot, cover, coverCount))
                return true;
            if (!eyeQuery.heightMap || !eyeQuery.heightMap->valid())
                return false;
            AI::SightQuery los = eyeQuery;
            los.target         = spot;
            los.coneDeg        = 359.0f;
            const float dist   = (spot - los.eye).Magnitude();
            if (dist > los.range)
                los.range = dist + 1.0f;
            return !AI::sees(los);
        }

        bool lureInRange(const Vector3f& eye, const Vector3f& feet, const Vector3f& point, float callDistance, float wallScale, const Math::AABox3f* cubes, int cubeCount)
        {
            if (!(callDistance > 0.0f))
                return false;
            const float dx   = point.x - feet.x;
            const float dz   = point.z - feet.z;
            const float dist = std::sqrt(dx * dx + dz * dz);
            const float openReach   = callDistance;
            const float wallReach   = callDistance * wallScale;
            const bool  wallSmaller = wallReach < openReach;
            const float nearReach   = wallSmaller ? wallReach : openReach;
            const float farReach    = wallSmaller ? openReach : wallReach;
            // A wall only changes the result between the open reach and the walled reach.
            if (!(farReach > 0.0f) || !(dist < farReach))
                return false;
            if (nearReach > 0.0f && dist < nearReach)
                return true;
            const float reach = sightBlocked(eye, point, cubes, cubeCount) ? wallReach : openReach;
            return reach > 0.0f && dist < reach;
        }

        void sweepSolids(Vector3f& position, const Vector3f& before, const Math::AABox3f* cubes, int cubeCount, const Math::Sphere3f* spheres, int sphereCount, float minWallXZ)
        {
            if ((!cubes || cubeCount <= 0) && (!spheres || sphereCount <= 0))
                return;
            Vector3f delta{ position.x - before.x, 0.0f, position.z - before.z };
            if (delta.MagnitudeSqrd() <= 1.0e-10f)
                return;
            const float sweepY = position.y;
            auto        sweep  = [&](const Vector3f& origin, const Vector3f& step) -> PlanarContact {
                PlanarContact        host{};
                const Math::Sphere3f ball{ origin, kSweepRadius };
                if (cubes)
                {
                    for (int i = 0; i < cubeCount; ++i)
                    {
                        const PlanarContact hit = contactSphereSolid(ball, step, cubes[i]);
                        if (hit.hit && hit.t < host.t)
                            host = hit;
                    }
                }
                if (spheres)
                {
                    for (int i = 0; i < sphereCount; ++i)
                    {
                        const PlanarContact hit = contactSphereSolid(ball, step, spheres[i]);
                        if (hit.hit && hit.t < host.t)
                            host = hit;
                    }
                }
                return host;
            };
            slidePlanar(position, before, delta, 0.0f, nullptr, sweepY, minWallXZ, sweep, nullptr);
        }
    } // namespace

    bool AiSystem::bake(const AI::WalkabilityDesc& desc)
    {
        m_agentR = desc.agentRadius > 0.0f ? desc.agentRadius : 0.8f;
        m_waterY = desc.waterLevel;
        if (!m_walk.bake(desc))
            return false;
        if (!m_finder.bind(&m_walk))
            return false;
        // Every level bakes here, so the first long trip finds the cluster graph already built.
        m_finder.prepareClusters();
        return true;
    }

    void AiSystem::clearLevel()
    {
        m_walk.clear();
        m_finder.unbind();
        m_jumpAttackToken = {};
        m_duelToken       = {};
        m_noises.clear();
        m_radios.clear();
        m_hideSpots.clear();
        m_conceal.clear();
        m_scratch.clear();
        m_jumpTargets.clear();
        m_ground         = nullptr;
        m_groundHeight   = nullptr;
        m_groundSplat    = nullptr;
        m_time           = 0.0;
        m_waterY         = -1.0e9f;
        m_waterLevel     = -1.0e9f;
        m_playerDepth    = 0.0f;
        m_playerSwimming = false;
        m_playerMotion   = 0.0f;
        m_playerExposure = 1.0f;
    }

    void AiSystem::setHunterHitReaction(World& world, const HitReactionSettings& settings)
    {
        m_hunterHit = settings;
        world.each<HitReactionComponent>([&](Entity e, HitReactionComponent& hit) {
            if (!world.has<AiAgentComponent>(e))
                return;
            hit.hit.setSettings(m_hunterHit);
        });
    }

    bool AiSystem::attachHunter(World& world, Entity e, AssetPinTable& pins, AssetManager& assets)
    {
        if (!e.valid() || !world.alive(e) || !world.get<TransformComponent>(e))
            return false;
        if (world.has<AiAgentComponent>(e))
            return true;

        const EntityCombat& combat = entityCombatProfile(world, e);
        if (!world.has<HitReactionComponent>(e))
        {
            HitReactionComponent hr{};
            hr.hit.setSettings(m_hunterHit);
            hr.hit.reset();
            world.emplace<HitReactionComponent>(e, std::move(hr));
        }
        if (!world.has<HittableComponent>(e))
        {
            HittableComponent hit{};
            hit.halfExtents = Vect3f::ONE;
            world.emplace<HittableComponent>(e, hit);
        }
        if (!world.has<Combat::HitVolumesComponent>(e))
            world.emplace<Combat::HitVolumesComponent>(e);

        AiAgentComponent ai{};
        ai.forward = Vect3f::Z_AXIS;
        if (const TransformComponent* homeXf = world.get<TransformComponent>(e))
        {
            ai.hasHome = true;
            ai.home    = homeXf->position;
        }
        world.emplace<AiAgentComponent>(e, ai);

        if (!world.has<PathAgentComponent>(e))
        {
            PathAgentComponent path{};
            path.radius = m_agentR;
            world.emplace<PathAgentComponent>(e, path);
        }
        if (!world.has<SightComponent>(e))
            world.emplace<SightComponent>(e);

        BrainComponent brain{};
        brain.brain = std::make_unique<AI::Brain>();
        if (AssetRef<HsmGraphDef> graph = assets.tryLoadHsmGraph("ai/hunter.hsm.json"))
        {
            if (!brain.brain->load(*graph))
                DE_LOG_WARN(LogCategory::AI, "AiSystem: hunter.hsm.json failed, using built-in graph");
        }
        if (!brain.brain || !brain.brain->start())
        {
            DE_LOG_ERROR(LogCategory::AI, "AiSystem: hunter brain start failed");
            return false;
        }
        world.emplace<BrainComponent>(e, std::move(brain));
        if (!world.has<Combat::StatusEffectComponent>(e))
            world.emplace<Combat::StatusEffectComponent>(e);
        if (!world.has<Combat::PoiseComponent>(e))
        {
            Combat::PoiseComponent poise{};
            poise.maxPoise    = combat.poiseMax;
            poise.regenPerSec = combat.poiseRegen;
            poise.regenDelay  = combat.poiseRegenDelay;
            poise.reset();
            world.emplace<Combat::PoiseComponent>(e, poise);
        }
        if (!world.has<Combat::DefenseComponent>(e))
        {
            Combat::DefenseComponent defense{};
            defense.team = static_cast<uint8_t>(combat.team);
            world.emplace<Combat::DefenseComponent>(e, defense);
        }
        if (!world.has<JumpAttackComponent>(e))
        {
            ensureAttackPatterns();
            JumpAttackComponent jac{};
            jac.jump.setDef(hunterJumpDefFromPattern(m_hunterAttacks.loaded ? &m_hunterAttacks : nullptr));
            world.emplace<JumpAttackComponent>(e, std::move(jac));
        }
        (void)pins;
        applySkillProfile(world, e, "hunter");
        return true;
    }

    void AiSystem::attachMotive(World& world, Entity e)
    {
        if (!e.valid() || !world.alive(e) || world.has<AI::MotiveComponent>(e))
            return;
        AI::MotiveComponent motive;
        motive.archetype = "guard";
        AI::traitsForArchetype(AI::motiveTables().personalities, motive.archetype, motive.traits);
        world.emplace<AI::MotiveComponent>(e, std::move(motive));
    }

    Entity AiSystem::spawnHunter(World& world, AssetPinTable& pins, AssetManager& assets, const TransformComponent& xf)
    {
        Entity e = world.createEntity();
        world.emplace<TagComponent>(e, "Hunter");
        world.emplace<TransformComponent>(e, xf);
        assignCombatProfile(world, e, "core:hunter");
        if (!attachHunter(world, e, pins, assets))
        {
            onEntityRemoved(world, e, &pins);
            world.destroyEntity(e);
            return {};
        }
        ensureHumanoidBody(world, e, archetypeHealthSettings("core:hunter"), Math::Vector3f{ 0.35f, 0.7f, 0.35f });
        return e;
    }

    void AiSystem::setJumpAttackHits(void (*fn)(void* user, const Combat::DamageEvent* events, int count), void* user)
    {
        m_jumpHitsFn   = fn;
        m_jumpHitsUser = user;
    }

    void AiSystem::setHunterCue(void (*fn)(void* user, Entity hunter, const char* cue), void* user)
    {
        m_hunterCueFn   = fn;
        m_hunterCueUser = user;
    }

    void AiSystem::setGroundSurface(const Terrain::TerrainGround* ground, const Terrain::HeightMap* height, const Terrain::SplatMap* splat)
    {
        m_ground       = ground;
        m_groundHeight = height;
        m_groundSplat  = splat;
    }

    void AiSystem::ensureAttackPatterns()
    {
        if (m_attacksLoaded)
            return;
        m_attacksLoaded = true;
        m_hunterAttacks = AI::loadAttackPattern("ai/hunter.attacks.json");
        m_wolfAttacks   = AI::loadAttackPattern("ai/wolf.attacks.json");
    }

    const AI::AttackPattern* AiSystem::attackPatternFor(World& world, Entity e) const
    {
        if (const TagComponent* tag = world.get<TagComponent>(e))
        {
            if (tag->name == "Wolf" && m_wolfAttacks.loaded)
                return &m_wolfAttacks;
        }
        if (m_hunterAttacks.loaded)
            return &m_hunterAttacks;
        return nullptr;
    }

    void AiSystem::commitAttack(AiAgentComponent& ai, const AI::AttackPattern& pattern, int attackIndex, const Vector3f& selfPos, const Vector3f& playerPos)
    {
        ai.lastAttack        = attackIndex;
        ai.preferOtherAttack = false;
        AI::AttackClock clock;
        clock.gap         = ai.attackGap;
        clock.pause       = ai.attackPause;
        clock.reposition  = ai.repositionLeft;
        clock.chain       = ai.attackChain;
        clock.lastAttack  = ai.lastAttack;
        clock.preferOther = ai.preferOtherAttack;
        AI::noteAttackStarted(pattern, clock, m_packAttackGap);
        ai.attackGap      = clock.gap;
        ai.attackPause    = clock.pause;
        ai.repositionLeft = clock.reposition;
        ai.attackChain    = clock.chain;
        ai.preferOtherAttack = clock.preferOther;
        if (ai.repositionLeft > 0.0f)
        {
            Vector3f away{ selfPos.x - playerPos.x, 0.0f, selfPos.z - playerPos.z };
            if (away.MagnitudeSqrd() < 1.0e-4f)
                away = Vector3f{ ai.forward.z, 0.0f, -ai.forward.x };
            if (away.MagnitudeSqrd() < 1.0e-4f)
                away = Vect3f::X_AXIS;
            away.Normalize();
            ai.repositionDest = selfPos + away * pattern.repositionDistance;
        }
    }

    void AiSystem::releaseMelee(World& world, View& v, const AI::AttackPattern& pattern, Entity player, const Vector3f& playerPos, const Math::AABox3f* cubes, int cubeCount, const Math::Sphere3f* spheres, int sphereCount)
    {
        v.ai->meleeWindup = 0.0f;
        const int index = v.ai->meleeAttack;
        v.ai->meleeAttack = -1;
        if (Combat::hitVolumesBlockHunterRelease(world.get<Combat::HitVolumesComponent>(v.e)))
            return;
        if (index < 0 || index >= static_cast<int>(pattern.attacks.size()) || !player.valid())
            return;
        const AI::AttackMove& move = pattern.attacks[static_cast<size_t>(index)];
        const float dx = playerPos.x - v.xf->position.x;
        const float dz = playerPos.z - v.xf->position.z;
        const float dist = std::sqrt(dx * dx + dz * dz);
        const EntityCombat& combat = entityCombatProfile(world, v.e);
        const float reach = move.maxRange + combat.meleeReachPad;

        Vector3f        hitPoint = playerPos;
        Combat::HitPart part     = Combat::HitPart::None;
        const Combat::HitVolumesComponent* volumes = world.get<Combat::HitVolumesComponent>(player);
        const Combat::HitSegment*          segments = nullptr;
        int                                segmentCount = 0;
        if (volumes)
        {
            segments     = volumes->segment;
            segmentCount = Combat::HitVolumesComponent::kSlotCount;
        }
        if (weaponCapsulesActive(segments, segmentCount))
        {
            WeaponPartContact contact{};
            if (!weaponPickCapsuleReach(segments, segmentCount, v.xf->position, Vector3f{ dx, 0.0f, dz }, reach, 0.0f, contact, combat.meleeVertical))
                return;
            if (weaponSegmentBlocked(cubes, cubeCount, spheres, sphereCount, v.xf->position, contact.point))
                return;
            hitPoint = contact.point;
            part     = contact.part;
        }
        else if (dist > reach || std::fabs(playerPos.y - v.xf->position.y) > combat.meleeVertical)
            return;
        else if (weaponSegmentBlocked(cubes, cubeCount, spheres, sphereCount, v.xf->position, playerPos))
            return;

        Combat::DamageEvent ev{};
        ev.source          = v.e;
        ev.target          = player;
        ev.type            = Combat::DamageType::Laceration;
        ev.amount          = move.damage;
        ev.poiseDamage     = move.poise;
        ev.hitPoint        = hitPoint;
        ev.part            = part;
        ev.hitDir          = Vector3f{ dx, 0.0f, dz };
        if (ev.hitDir.MagnitudeSqrd() > 1.0e-6f)
            ev.hitDir.Normalize();
        ev.flags           = Combat::DamageFlags::CanBlock | Combat::DamageFlags::CanParry | Combat::DamageFlags::HardCc;
        ev.statusDuration  = move.stunSeconds;
        ev.knockbackMetres  = move.knockback;
        ev.knockbackSeconds = move.knockbackSeconds;
        if (const Combat::DefenseComponent* defense = world.get<Combat::DefenseComponent>(v.e))
            ev.teamSource = defense->team;
        resolveJumpHits(world, &ev, 1);
        DE_LOG_INFO(LogCategory::AI, "Hunter: melee {}", move.id);
    }

    bool AiSystem::bind(World& world, Entity e, View& v)
    {
        v.e      = e;
        v.xf     = world.get<TransformComponent>(e);
        v.ai     = world.get<AiAgentComponent>(e);
        v.path   = world.get<PathAgentComponent>(e);
        v.health = world.get<HealthComponent>(e);
        v.hit    = world.get<HitReactionComponent>(e);
        v.brain  = world.get<BrainComponent>(e);
        v.sight  = world.get<SightComponent>(e);
        v.skill  = world.get<SkillComponent>(e);
        return v.xf && v.ai && v.path && v.health && v.hit && v.brain && v.brain->brain;
    }

    void AiSystem::tickMotive(World& world, View& v, float dt, AI::AppraisalKind soundKind, float soundIntensity, EntityID soundSource)
    {
        if (!m_awarenessOn || entityIsWolf(world, v.e))
            return;
        AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(v.e);
        if (!motive)
            return;

        const AI::MotiveTuning& tuning = AI::motiveTables().tuning;
        AI::MotiveBodySample    sample{};
        if (!AI::fillMotiveBodySample(world, v.e, sample))
            sample = {};
        motive->needs.injury = AI::sampleInjury(sample);

        const AI::Alertness alert    = v.ai->aware.alertness;
        const AI::Leaf      leaf     = v.brain->brain->leaf();
        const bool          notCalm  = alert != AI::Alertness::Calm;
        const bool          combatExert = alert == AI::Alertness::Alert || alert == AI::Alertness::Searching || leaf == AI::Leaf::Chase || leaf == AI::Leaf::Assist || leaf == AI::Leaf::Flee;
        const bool          calmWander  = alert == AI::Alertness::Calm && leaf == AI::Leaf::Wander;
        const bool          alertSeen   = alert == AI::Alertness::Alert && v.ai->aware.seesNow;
        AI::driftMotiveState(motive->needs, motive->hungerEmptyFor, motive->horror, tuning, notCalm, combatExert, calmWander, alertSeen, dt);

        for (AI::Appraisal& slot : motive->ring)
        {
            if (slot.kind == AI::AppraisalKind::None)
                continue;
            slot.age += dt;
            if (!(slot.age < tuning.appraisalSeconds))
                slot = {};
        }

        bool deadMate = false;
        if (v.ai->squad != 0)
        {
            for (Entity other : m_scratch)
            {
                if (other.id() == v.e.id())
                    continue;
                const AiAgentComponent* oai = world.get<AiAgentComponent>(other);
                const HealthComponent*  ohp = oai ? world.get<HealthComponent>(other) : nullptr;
                if (!ohp || ohp->health.alive() || oai->squad != v.ai->squad)
                    continue;
                deadMate = true;
                break;
            }
        }
        AI::decaySquad(motive->needs.squad, alert == AI::Alertness::Calm && !deadMate, false, dt, tuning);

        const PatrolComponent* patrol = world.get<PatrolComponent>(v.e);
        const bool calmOnPatrol = alert == AI::Alertness::Calm && patrol && (patrol->waitLeft > 0.0f || (leaf == AI::Leaf::Wander && !patrol->points.empty()));
        const bool offPost      = notCalm && !v.ai->aware.seesNow && leaf != AI::Leaf::Assist;
        AI::driftDuty(motive->needs.duty, offPost, calmOnPatrol, false, dt, tuning);

        // One note, then one score, so soundDelayMul reads the post-push safety.
        if (soundKind != AI::AppraisalKind::None)
            noteMotive(*motive, soundKind, soundIntensity, soundSource, false);

        float color[static_cast<int>(AI::AffectId::Count)]{};
        const AI::Appraisal* newest = nullptr;
        for (const AI::Appraisal& slot : motive->ring)
        {
            if (slot.kind == AI::AppraisalKind::None)
                continue;
            // A same-frame pair shares an age. The later note carries the greater stamp.
            if (!newest || slot.age < newest->age)
                newest = &slot;
            else if (slot.age == newest->age && slot.stamp > newest->stamp)
                newest = &slot;
        }
        if (newest)
        {
            for (int i = 0; i < static_cast<int>(AI::AffectId::Count); ++i)
                color[i] = newest->color[i];
        }
        motive->last = AI::scoreMotive(motive->traits, motive->needs, motive->horror, sample, color, tuning);
    }

    void AiSystem::collectHunters(World& world)
    {
        m_scratch.clear();
        world.each<AiAgentComponent>([&](Entity e, AiAgentComponent&) {
            if (world.has<HealthComponent>(e) && world.has<TransformComponent>(e))
                m_scratch.push_back(e);
        });
    }

    void AiSystem::tickHealthAndRespawn(World& world, float dt)
    {
        for (Entity e : m_scratch)
        {
            View v{};
            if (!bind(world, e, v))
                continue;
            if (v.health->health.alive())
            {
                if (!v.ai->hasHome)
                {
                    v.ai->hasHome = true;
                    v.ai->home    = v.xf->position;
                }
                v.health->health.tick(dt);
                continue;
            }
            if (JumpAttackComponent* jac = world.get<JumpAttackComponent>(e))
            {
                if (jac->jump.busy())
                    DE_LOG_INFO(LogCategory::AI, "Hunter: jump death-cancel");
            }
            cancelJumpAndToken(world, e, false);
            v.ai->deadFor += dt;
            const EntityCombat& combat = entityCombatProfile(world, e);
            if (v.ai->deadFor < combat.respawnSeconds || !v.ai->hasHome || (m_awarenessOn && !entityIsWolf(world, e)))
                continue;

            v.xf->position = v.ai->home;
            if (const Terrain::HeightMap* hm = m_walk.heightMap())
                v.xf->position.y = hm->heightAtWorld(v.ai->home.x, v.ai->home.z) + combat.groundOffset;
            else
                v.xf->position.y = v.ai->home.y;
            v.health->health.revive();
            v.hit->hit.setSettings(m_hunterHit);
            v.hit->hit.reset();
            if (Combat::HitVolumesComponent* volumes = world.get<Combat::HitVolumesComponent>(e))
                Combat::clearHitPartState(*volumes);
            cancelJumpAndToken(world, e, true);
            if (Combat::StatusEffectComponent* st = world.get<Combat::StatusEffectComponent>(e))
                st->reset();
            if (Combat::PoiseComponent* poise = world.get<Combat::PoiseComponent>(e))
                poise->reset();
            if (AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(e))
            {
                motive->horror = 0.0f;
                for (AI::HorrorLatch& latch : motive->horrorLatch)
                    latch = {};
                motive->needs.injury = 0.0f;
                motive->sawPlayer    = false;
            }
            v.ai->assistLeft  = 0.0f;
            v.ai->fleeLeft    = 0.0f;
            v.ai->deadFor     = 0.0f;
            v.path->path.points.clear();
            v.path->waypoint  = 0;
            v.ai->givenUp     = false;
            v.ai->hasLastSeen = false;
            v.ai->stalk       = AI::WolfStalk::Inactive;
            v.ai->stalkLeft   = 0.0f;
            v.ai->aware       = {};
            v.ai->soundInvestigateDelay = 0.0f;
            v.ai->soundCueLoudness      = 0.0f;
            v.ai->soundCueDistance      = 0.0f;
            v.ai->hearingAlert          = false;
            v.ai->forward     = Vect3f::Z_AXIS;
            v.ai->lureSearch  = false;
            v.ai->lureReached = false;
            v.ai->lureLeft    = 0.0f;
            v.brain->brain->start();
            DE_LOG_INFO(LogCategory::AI, "Hunter recovered");
        }
    }

    void AiSystem::integrateHitReaction(World& world, View& v, float dt, Terrain::TerrainGrid& terrain)
    {
        const Vector3f d = v.hit->hit.tick(dt);
        if (d.MagnitudeSqrd() < 1.0e-10f)
            return;

        const float nx = v.xf->position.x + d.x;
        const float nz = v.xf->position.z + d.z;
        if (!m_walk.valid())
        {
            v.xf->position.x = nx;
            v.xf->position.z = nz;
        }
        else if (m_walk.walkableWorld(nx, nz))
        {
            v.xf->position.x = nx;
            v.xf->position.z = nz;
        }
        else if (m_walk.walkableWorld(nx, v.xf->position.z))
            v.xf->position.x = nx;
        else if (m_walk.walkableWorld(v.xf->position.x, nz))
            v.xf->position.z = nz;

        v.xf->position.y = terrain.heightAtWorld(v.xf->position.x, v.xf->position.z) + entityCombatProfile(world, v.e).groundOffset;
        Vector3f face{ d.x, 0.0f, d.z };
        if (face.MagnitudeSqrd() > 1.0e-8f)
        {
            face.Normalize();
            v.ai->forward = face;
        }
    }

    void AiSystem::follow(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, float speed)
    {
        if (v.ai->givenUp || v.path->path.points.empty())
            return;
        if (speed < 0.0f)
            speed = 0.0f;
        float remain = speed * dt;
        while (remain > 0.0f && v.path->waypoint < static_cast<int>(v.path->path.points.size()))
        {
            const Vector3f& wp = v.path->path.points[static_cast<size_t>(v.path->waypoint)];
            Vector3f        d{ wp.x - v.xf->position.x, 0.0f, wp.z - v.xf->position.z };
            const float     dist = d.Magnitude();
            if (dist < 1.0f)
            {
                ++v.path->waypoint;
                continue;
            }
            const float step = remain < dist ? remain : dist;
            d *= (1.0f / dist);
            const Vector3f next{ v.xf->position.x + d.x * step, 0.0f, v.xf->position.z + d.z * step };
            if (!m_walk.walkableWorld(next.x, next.z))
                break;
            v.xf->position.x = next.x;
            v.xf->position.z = next.z;
            remain -= step;
        }
        v.xf->position.y = terrain.heightAtWorld(v.xf->position.x, v.xf->position.z) + entityCombatProfile(world, v.e).groundOffset;
    }

    void AiSystem::guardMove(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, float speed, const char* stepCue)
    {
        AI::AwarenessState& aw     = v.ai->aware;
        const Vector3f      before = v.xf->position;

        auto turnTo = [&](const Vector3f& dir, float rate) {
            Vector3f d{ dir.x, 0.0f, dir.z };
            if (d.MagnitudeSqrd() < 1.0e-6f)
                return;
            d.Normalize();
            const float yaw  = std::atan2(v.ai->forward.x, v.ai->forward.z);
            const float want = std::atan2(d.x, d.z);
            const float step = Math::Clamp(Math::WrapPi(want - yaw), -rate * dt, rate * dt);
            v.ai->forward    = Vector3f{ std::sin(yaw + step), 0.0f, std::cos(yaw + step) };
        };
        auto hash = [&](float salt) {
            return AI::aiUnit(v.e.id(), salt);
        };
        auto lookAround = [&]() {
            v.ai->glanceLeft -= dt;
            if (v.ai->glanceLeft <= 0.0f)
            {
                const float base  = std::atan2(v.ai->forward.x, v.ai->forward.z);
                const float swing = (0.6f + 0.8f * hash(AI::aiClockSalt(m_time))) * (hash(AI::aiClockSalt(m_time) + 3.1f) < 0.5f ? -1.0f : 1.0f);
                v.ai->holdYaw     = base + swing;
                v.ai->glanceLeft  = 1.2f + hash(AI::aiClockSalt(m_time) + 7.7f);
            }
            turnTo(Vector3f{ std::sin(v.ai->holdYaw), 0.0f, std::cos(v.ai->holdYaw) }, 1.6f);
        };
        auto faceCue = [&](float rate) {
            const Vector3f toCue = aw.noticePos - v.xf->position;
            turnTo(toCue, rate);
            if (v.ai->reactLeft > -0.5f && flattenDir(v.ai->forward, toCue).Dot(flattenDir(toCue, v.ai->forward)) > 0.94f)
            {
                v.ai->boostLeft = 0.6f;
                v.ai->reactLeft = -1.0f;
            }
        };
        if (v.ai->boostLeft > 0.0f)
            v.ai->boostLeft -= dt;
        const AI::MotiveComponent* moveMotive = world.get<AI::MotiveComponent>(v.e);
        const bool applyMove = moveMotive && moveMotive->last.apply;
        const float patrolMul = applyMove ? moveMotive->last.patrolPaceMul : 1.0f;
        const float investigateMul = applyMove ? moveMotive->last.investigatePaceMul : 1.0f;
        const float searchRadius = 12.0f * (applyMove ? moveMotive->last.searchRadiusMul : 1.0f);
        auto walkTo = [&](const Vector3f& goal, float pace) {
            const float dx = goal.x - v.xf->position.x;
            const float dz = goal.z - v.xf->position.z;
            if (dx * dx + dz * dz < 1.0f)
                return true;
            const float gx = goal.x - v.ai->wanderDest.x;
            const float gz = goal.z - v.ai->wanderDest.z;
            const bool  done = v.path->path.points.empty() || v.path->waypoint >= static_cast<int>(v.path->path.points.size());
            const bool goalMoved = gx * gx + gz * gz > 0.25f && m_time >= v.path->repathMinAt;
            if (done || m_time >= v.path->repathAt || goalMoved)
            {
                v.ai->wanderDest = Vector3f{ goal.x, 0.0f, goal.z };
                repath(world, v, goal.x, goal.z);
            }
            const Vector3f from = v.xf->position;
            follow(world, v, dt, terrain, speed * pace);
            if (!m_walk.valid() && (v.xf->position - from).MagnitudeSqrd() < 1.0e-10f)
                seekToward(world, v, dt, terrain, speed * pace, goal.x, goal.z);
            Vector3f moved{ v.xf->position.x - from.x, 0.0f, v.xf->position.z - from.z };
            if (moved.MagnitudeSqrd() < 1.0e-10f)
            {
                v.ai->stuckFor += dt;
                if (v.ai->stuckFor > 1.5f)
                {
                    v.ai->stuckFor = 0.0f;
                    return true;
                }
            }
            else
            {
                v.ai->stuckFor = 0.0f;
                turnTo(moved, 3.5f);
            }
            return false;
        };

        switch (aw.alertness)
        {
        case AI::Alertness::Calm:
        {
            if (aw.meter >= m_aware.reactMeter)
            {
                if (!v.ai->reacting)
                {
                    v.ai->reacting  = true;
                    v.ai->reactLeft = 0.2f;
                }
                if (v.ai->reactLeft > 0.0f)
                    v.ai->reactLeft -= dt;
                else
                    faceCue(4.2f);
                break;
            }
            v.ai->reacting = false;
            PatrolComponent* patrol = world.get<PatrolComponent>(v.e);
            if (!patrol || patrol->points.empty())
            {
                lookAround();
                break;
            }
            if (patrol->waitLeft > 0.0f)
            {
                patrol->waitLeft -= dt;
                if (patrol->peering)
                    turnTo(patrol->peerDir, 1.6f);
                else
                    lookAround();
                if (patrol->waitLeft <= 0.0f)
                {
                    patrol->peering = false;
                    patrol->next    = (patrol->next + 1) % static_cast<int>(patrol->points.size());
                }
            }
            else if (walkTo(patrol->points[static_cast<size_t>(patrol->next)], (0.32f + 0.08f * hash(1.0f)) * patrolMul))
            {
                patrol->waitLeft = (entityCombatProfile(world, v.e).patrolWait + 3.0f * hash(static_cast<float>(patrol->next) + AI::aiClockPhase(m_time, 0.37, 0.0, AI::kAiSaltPeriodSec))) * (aw.wary ? 1.8f : 1.0f);
                patrol->peering  = AI::findWaterBeside(&terrainHeightAt, &terrain, v.xf->position, m_waterLevel, patrol->peerDir);
                if (patrol->peering)
                    patrol->waitLeft += 2.5f;
            }
            break;
        }
        case AI::Alertness::Suspicious:
            faceCue(3.0f);
            break;
        case AI::Alertness::Investigating:
            if (walkTo(aw.noticePos, 0.45f * investigateMul))
                lookAround();
            break;
        case AI::Alertness::Alert:
            if (walkTo(aw.noticePos, 1.0f))
                lookAround();
            break;
        case AI::Alertness::Searching:
            if ((v.ai->searchDest - aw.noticePos).MagnitudeSqrd() > 64.0f)
                v.ai->searchDest = aw.noticePos;
            if (v.ai->lookLeft > 0.0f)
            {
                v.ai->lookLeft -= dt;
                lookAround();
            }
            else if (walkTo(v.ai->searchDest, 0.6f))
            {
                v.ai->lookLeft = 1.5f;
                const int spot = nearestUncheckedHide(m_hideSpots, v.ai->checkedHides, aw.noticePos, searchRadius * searchRadius);
                if (spot >= 0)
                {
                    markHideSpotChecked(v.ai->checkedHides, static_cast<size_t>(spot));
                    v.ai->searchDest = m_hideSpots[static_cast<size_t>(spot)];
                    v.ai->lookLeft   = 0.3f;
                    break;
                }
                for (int tries = 0; tries < 8; ++tries)
                {
                    const float a = AI::aiClockPhase(m_time, 2.39, static_cast<double>(tries) * 1.7, 6.2831853);
                    const float r = 2.0f + AI::aiClockPhase(m_time, 3.1, static_cast<double>(tries), 3.5);
                    const Vector3f p{ aw.noticePos.x + std::sin(a) * r, 0.0f, aw.noticePos.z + std::cos(a) * r };
                    if (m_walk.valid() && !m_walk.walkableWorld(p.x, p.z))
                        continue;
                    v.ai->searchDest = p;
                    break;
                }
            }
            break;
        }

        const float traveled  = Vector3f{ v.xf->position.x - before.x, 0.0f, v.xf->position.z - before.z }.Magnitude();
        const float stepSpeed = traveled / Math::Max(dt, 1.0e-4f);
        if (stepSpeed > 0.8f && m_hunterCueFn)
        {
            v.ai->footstepAcc += dt * stepSpeed * 0.5f;
            if (v.ai->footstepAcc >= 1.0f)
            {
                v.ai->footstepAcc = 0.0f;
                m_hunterCueFn(m_hunterCueUser, v.e, stepCue);
            }
        }
    }

    void AiSystem::seekToward(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, float speed, float destX, float destZ)
    {
        Vector3f d{ destX - v.xf->position.x, 0.0f, destZ - v.xf->position.z };
        const float dist = d.Magnitude();
        if (dist < 0.45f)
            return;
        if (speed < 0.0f)
            speed = 0.0f;
        d *= (1.0f / dist);
        float step = speed * dt;
        if (step > dist)
            step = dist;
        float nx = v.xf->position.x + d.x * step;
        float nz = v.xf->position.z + d.z * step;
        // A straight seek keeps to walkable ground, so a swimmer out of reach is watched from the bank instead of followed in.
        if (m_walk.valid() && m_walk.walkableWorld(v.xf->position.x, v.xf->position.z) && !m_walk.walkableWorld(nx, nz))
        {
            if (m_walk.walkableWorld(nx, v.xf->position.z))
                nz = v.xf->position.z;
            else if (m_walk.walkableWorld(v.xf->position.x, nz))
                nx = v.xf->position.x;
            else
            {
                v.ai->forward = d;
                return;
            }
        }
        v.xf->position.x = nx;
        v.xf->position.z = nz;
        v.xf->position.y = terrain.heightAtWorld(v.xf->position.x, v.xf->position.z) + entityCombatProfile(world, v.e).groundOffset;
        v.ai->forward    = d;
        v.ai->givenUp    = false;
    }

    void AiSystem::clearLureSearch(View& v, bool leaveAssist)
    {
        v.ai->lureSearch  = false;
        v.ai->lureReached = false;
        v.ai->lureLeft    = 0.0f;
        v.path->path.points.clear();
        v.path->waypoint = 0;
        v.path->repathAt = 0.0;
        if (v.brain->brain->leaf() == AI::Leaf::Flee)
        {
            v.ai->fleeLeft = 0.0f;
            v.brain->brain->onFleeDone();
        }
        else if (leaveAssist && v.brain->brain->leaf() == AI::Leaf::Assist)
        {
            v.ai->assistLeft = 0.0f;
            v.brain->brain->onAssistDone();
        }
    }

    void AiSystem::moveLureSearch(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, float speed)
    {
        constexpr float kArrive = 0.6f;
        const float dx = v.ai->lureDest.x - v.xf->position.x;
        const float dz = v.ai->lureDest.z - v.xf->position.z;
        if (dx * dx + dz * dz <= kArrive * kArrive)
        {
            if (!v.ai->lureReached)
            {
                v.ai->lureReached = true;
                v.ai->lureDest = v.ai->lurePoint;
            }
            else
            {
                uint32_t roll = v.ai->lureSalt * 1664525u + 1013904223u;
                if (roll == 0u)
                    roll = 1u;
                v.ai->lureSalt = roll;
                const float ang = static_cast<float>(roll & 0xFFFFu) * (6.2831853f / 65536.0f);
                float rad = 1.25f + static_cast<float>((roll >> 16) & 0xFFFFu) * (2.5f / 65536.0f);
                if (rad > kLureSearchRadius)
                    rad = kLureSearchRadius;
                v.ai->lureDest.x = v.ai->lurePoint.x + std::cos(ang) * rad;
                v.ai->lureDest.y = v.ai->lurePoint.y;
                v.ai->lureDest.z = v.ai->lurePoint.z + std::sin(ang) * rad;
            }
        }
        seekToward(world, v, dt, terrain, speed, v.ai->lureDest.x, v.ai->lureDest.z);
    }

    void AiSystem::postThrowableLanding(World& world, const ThrowableLanding& landing, float callDistance, const Math::AABox3f* cubes, int cubeCount)
    {
        if (landing.expired)
            return;
        ensureAwarenessSettings();
        const Vector3f point{ landing.position.x, landing.position.y, landing.position.z };
        const float wall = m_aware.wallScale;
        world.each<AiAgentComponent>([&](Entity e, AiAgentComponent& ai) {
            if (world.has<SpawnerComponent>(e))
                return;
            const HealthComponent* hp = world.get<HealthComponent>(e);
            const TransformComponent* xf = world.get<TransformComponent>(e);
            BrainComponent* brain = world.get<BrainComponent>(e);
            if (!hp || !hp->health.alive() || !xf || !brain || !brain->brain)
                return;
            if (brain->brain->leaf() == AI::Leaf::Chase)
                return;
            const float eyeLift = entityCombatProfile(world, e).eyeHeight;
            const Vector3f eye{ xf->position.x, xf->position.y + eyeLift, xf->position.z };
            if (!lureInRange(eye, xf->position, point, callDistance, wall, cubes, cubeCount))
                return;
            ai.lureSearch  = true;
            ai.lureReached = false;
            ai.lureLeft    = kLureSearchSeconds;
            ai.lurePoint   = point;
            ai.lureDest    = point;
            if (PathAgentComponent* path = world.get<PathAgentComponent>(e))
            {
                path->path.points.clear();
                path->waypoint = 0;
                path->repathAt = 0.0;
            }
        });
        world.each<CrowComponent>([&](Entity e, CrowComponent& crow) {
            if (world.has<SpawnerComponent>(e))
                return;
            const HealthComponent* hp = world.get<HealthComponent>(e);
            if (hp && !hp->health.alive())
                return;
            const Vector3f eye = crow.brain.position;
            if (!lureInRange(eye, eye, point, callDistance, wall, cubes, cubeCount))
                return;
            beginCrowLure(crow.brain, point);
        });
    }

    void AiSystem::repath(World& world, View& v, float destX, float destZ)
    {
        struct Near
        {
            float  d2 = 0.0f;
            Entity e{};
        };
        Near closest[8]{};
        int  n = 0;
        for (Entity other : m_scratch)
        {
            if (other.id() == v.e.id())
                continue;
            const AiAgentComponent*   oai = world.get<AiAgentComponent>(other);
            const HealthComponent*    ohp = world.get<HealthComponent>(other);
            const TransformComponent* ox  = world.get<TransformComponent>(other);
            if (!oai || !ox || oai->carried || !ohp || !ohp->health.alive())
                continue;
            const float dx = ox->position.x - v.xf->position.x;
            const float dz = ox->position.z - v.xf->position.z;
            const float d2 = dx * dx + dz * dz;
            int slot = n;
            if (n < 8)
                ++n;
            else
            {
                slot = 0;
                for (int i = 1; i < 8; ++i)
                {
                    if (closest[i].d2 > closest[slot].d2)
                        slot = i;
                }
                if (d2 >= closest[slot].d2)
                    continue;
            }
            closest[slot].d2 = d2;
            closest[slot].e  = other;
        }
        AI::AgentStamp stamps[8];
        for (int i = 0; i < n; ++i)
        {
            const TransformComponent* ox = world.get<TransformComponent>(closest[i].e);
            const PathAgentComponent* op = world.get<PathAgentComponent>(closest[i].e);
            stamps[i].x      = ox->position.x;
            stamps[i].z      = ox->position.z;
            stamps[i].radius = op ? op->radius : m_agentR;
        }
        AI::PathRequest req;
        req.startX     = v.xf->position.x;
        req.startZ     = v.xf->position.z;
        req.destX      = destX;
        req.destZ      = destZ;
        req.others     = stamps;
        req.otherCount = n;
        AI::PathResult next;
        v.path->repathMinAt = m_time + kMovingGoalRepathSec;
        if (!m_finder.find(req, next) || next.points.empty())
        {
            v.ai->givenUp = true;
            v.path->path.points.clear();
            v.path->waypoint = 0;
            v.path->repathAt = m_time + entityCombatProfile(world, v.e).repathBackoff;
            return;
        }
        v.ai->givenUp    = false;
        v.path->path     = std::move(next);
        v.path->waypoint = 0;
        v.path->repathAt = m_time + entityCombatProfile(world, v.e).repathBackoff;
    }

    bool AiSystem::pickWanderDest(World& world, View& v)
    {
        const EntityCombat&                   combat = entityCombatProfile(world, v.e);
        std::mt19937                          rng{ AI::aiAgentSeed(v.e.id(), m_time) };
        std::uniform_real_distribution<float> off(-combat.wanderRadius, combat.wanderRadius);
        const int                             island = m_walk.islandWorld(v.xf->position.x, v.xf->position.z);
        for (int tries = 0; tries < 48; ++tries)
        {
            const float x = v.xf->position.x + off(rng);
            const float z = v.xf->position.z + off(rng);
            if (!m_walk.walkableWorld(x, z))
                continue;
            if (m_walk.islandWorld(x, z) != island)
                continue;
            const float dx = x - v.xf->position.x;
            const float dz = z - v.xf->position.z;
            if (dx * dx + dz * dz < combat.wanderMin * combat.wanderMin)
                continue;
            v.ai->wanderDest = Vector3f{ x, 0.0f, z };
            return true;
        }
        return false;
    }

    bool AiSystem::pickFleeDest(World& world, View& v, const Vector3f& playerPos)
    {
        Vector3f away{ v.xf->position.x - playerPos.x, 0.0f, v.xf->position.z - playerPos.z };
        if (away.MagnitudeSqrd() < 1.0e-6f)
            away = v.ai->forward;
        away.y = 0.0f;
        if (away.MagnitudeSqrd() < 1.0e-6f)
            away = Vect3f::Z_AXIS;
        else
            away.Normalize();
        Vector3f    side{ -away.z, 0.0f, away.x };
        const EntityCombat& combat = entityCombatProfile(world, v.e);
        const float          half  = combat.fleeLateral * 0.5f;
        const int            island = m_walk.islandWorld(v.xf->position.x, v.xf->position.z);
        const float          dists[] = { combat.fleeMin + combat.fleeLateral * 0.75f, combat.fleeMax - half, combat.fleeMin + combat.fleeLateral * 0.25f, combat.fleeMax, combat.fleeMin };
        const float          laterals[] = { 0.0f, half, -half, combat.fleeLateral, -combat.fleeLateral };
        for (float dist : dists)
        {
            for (float lat : laterals)
            {
                const float x = v.xf->position.x + away.x * dist + side.x * lat;
                const float z = v.xf->position.z + away.z * dist + side.z * lat;
                if (!m_walk.walkableWorld(x, z))
                    continue;
                if (m_walk.islandWorld(x, z) != island)
                    continue;
                v.ai->wanderDest = Vector3f{ x, 0.0f, z };
                return true;
            }
        }
        return pickWanderDest(world, v);
    }

    bool AiSystem::hunterSeesPoint(World& world, const View& v, const Vector3f& worldPos) const
    {
        const NpcSenseScales scales = npcSenseScales(v.skill);
        // Crouch is prey stealth. Packmate LOS keeps the prey scale at 1.
        const SenseQuery sight = scaleNpcSight(authoredSight(v.sight), 1.0f, scales.seeRange, scales.seeCone);
        AI::SightQuery q;
        const float eye = entityCombatProfile(world, v.e).eyeHeight;
        q.eye       = Vector3f{ v.xf->position.x, v.xf->position.y + eye, v.xf->position.z };
        q.forward   = v.ai->forward;
        q.target    = Vector3f{ worldPos.x, worldPos.y + eye, worldPos.z };
        q.coneDeg   = sight.coneDeg;
        q.range     = sight.range;
        q.heightMap = m_walk.heightMap();
        return q.heightMap && AI::sees(q);
    }

    void AiSystem::beginAssist(View& v, const Vector3f& helpPos)
    {
        if (v.brain->brain->leaf() == AI::Leaf::Flee)
            return;
        v.ai->assistLeft = m_pack.assistSeconds;
        v.ai->helpPos    = helpPos;
        v.path->repathAt = 0.0;
        v.brain->brain->onAssist();
    }

    void AiSystem::beginFlee(World& world, View& v)
    {
        cancelJumpAndToken(world, v.e, false);
        v.ai->fleeLeft   = m_pack.fleeSeconds;
        v.ai->assistLeft = 0.0f;
        v.path->path.points.clear();
        v.path->waypoint = 0;
        v.path->repathAt = 0.0;
        v.brain->brain->onFlee();
    }

    void AiSystem::cancelJumpAndToken(World& world, Entity e, bool forceIdle)
    {
        if (JumpAttackComponent* jac = world.get<JumpAttackComponent>(e))
            jac->jump.cancel(forceIdle ? Combat::JumpAttackCancel::ForceIdle : Combat::JumpAttackCancel::NoPound);
        if (AiAgentComponent* ai = world.get<AiAgentComponent>(e))
        {
            ai->rushWindup    = 0.0f;
            ai->rushLeft      = 0.0f;
            ai->rushAttack    = -1;
            ai->approachClose = false;
        }
        if (m_jumpAttackToken.valid() && m_jumpAttackToken.id() == e.id())
        {
            m_jumpAttackToken = {};
            DE_LOG_INFO(LogCategory::AI, "Hunter: jump token clear");
        }
    }

    void AiSystem::fallDeadAgent(World& world, View& v, float dt, Terrain::TerrainGrid& terrain, const Math::AABox3f* cubes, int cubeCount, const Math::Sphere3f* spheres, int sphereCount)
    {
        JumpAttackComponent* jac = world.get<JumpAttackComponent>(v.e);
        if (!jac || !v.xf)
            return;
        Combat::JumpAttack& jump = jac->jump;
        const float          groundY = terrain.heightAtWorld(v.xf->position.x, v.xf->position.z);
        const float          feet    = groundY + jump.def().groundOffset;
        // Still on the stance height. A telegraph death cancels here. An airborne
        // body is left for the freefall below, including after cancel() which
        // keeps the leap velocity.
        if (v.xf->position.y <= feet + 0.15f)
        {
            v.xf->position.y = feet;
            if (jump.busy())
                cancelJumpAndToken(world, v.e, false);
            return;
        }

        const Vector3f before  = v.xf->position;
        const bool     landed  = jump.stepFreefall(v.xf->position, dt, groundY);
        sweepSolids(v.xf->position, before, cubes, cubeCount, spheres, sphereCount, v.ai->slideMinWallXZ);
        if (m_walk.valid() && !m_walk.walkableWorld(v.xf->position.x, v.xf->position.z))
            walkableBackStep(v.xf->position, Vector3f{ v.xf->position.x - before.x, 0.0f, v.xf->position.z - before.z });

        const float landedFeet = terrain.heightAtWorld(v.xf->position.x, v.xf->position.z) + jump.def().groundOffset;
        if (landed || v.xf->position.y <= landedFeet)
        {
            v.xf->position.y = landedFeet;
            if (jump.busy())
                cancelJumpAndToken(world, v.e, false);
            DE_LOG_INFO(LogCategory::AI, "Hunter: corpse landed");
        }
    }

    void AiSystem::collectJumpTargets(World& world)
    {
        WeaponTargetList gathered;
        gathered.gather(world, {});
        m_jumpTargets.clear();
        m_jumpTargets.reserve(gathered.targets().size());
        for (const WeaponTarget& src : gathered.targets())
        {
            JumpTargetScratch    t{};
            t.e           = src.entity;
            t.center      = src.center;
            t.alive       = src.alive;
            t.hasCapsules = src.hasCapsules;
            if (src.hasCapsules)
            {
                for (int s = 0; s < Combat::HitVolumesComponent::kSlotCount; ++s)
                    t.segments[s] = src.segments[s];
            }
            m_jumpTargets.push_back(t);
        }
    }

    void AiSystem::resolveJumpHits(World& world, const Combat::DamageEvent* events, int count)
    {
        if (count <= 0 || !events)
            return;
        if (m_jumpHitsFn)
        {
            m_jumpHitsFn(m_jumpHitsUser, events, count);
            return;
        }
        Combat::CombatSystem combat;
        Combat::resolveJumpAttackEvents(world, combat, events, count);
    }

    void AiSystem::walkableBackStep(Vector3f& position, const Vector3f& incomingXZ) const
    {
        if (!m_walk.valid() || m_walk.walkableWorld(position.x, position.z))
            return;
        Vector3f dir{ incomingXZ.x, 0.0f, incomingXZ.z };
        if (dir.MagnitudeSqrd() < 1.0e-8f)
            return;
        dir.Normalize();
        dir = Vector3f{ -dir.x, 0.0f, -dir.z };
        for (int i = 1; i <= kBackStepTries; ++i)
        {
            const float x = position.x + dir.x * kBackStepMeters * static_cast<float>(i);
            const float z = position.z + dir.z * kBackStepMeters * static_cast<float>(i);
            if (m_walk.walkableWorld(x, z))
            {
                position.x = x;
                position.z = z;
                return;
            }
        }
        // A leap far into water lands past the back-step reach. Climb out at the nearest walkable ground instead.
        for (float r = 1.0f; r <= kClimbOutRadius; r += 1.0f)
        {
            for (int s = 0; s < 16; ++s)
            {
                const float a = 6.2831853f * static_cast<float>(s) / 16.0f;
                const float x = position.x + std::sin(a) * r;
                const float z = position.z + std::cos(a) * r;
                if (m_walk.walkableWorld(x, z))
                {
                    position.x = x;
                    position.z = z;
                    return;
                }
            }
        }
    }

    bool AiSystem::packTokenBusy(World& world, Entity self) const
    {
        if (!m_jumpAttackToken.valid() || m_jumpAttackToken.id() == self.id())
            return false;
        if (const AiAgentComponent* holder = world.get<AiAgentComponent>(m_jumpAttackToken))
        {
            if (holder->rushWindup > 0.0f || holder->rushLeft > 0.0f)
                return true;
        }
        const JumpAttackComponent* other = world.get<JumpAttackComponent>(m_jumpAttackToken);
        return other && other->jump.busy();
    }

    bool AiSystem::entityIsWolf(World& world, Entity e) const
    {
        const TagComponent* tag = world.get<TagComponent>(e);
        return tag && tag->name == "Wolf";
    }

    int AiSystem::wolfPackNear(World& world, Entity self) const
    {
        const TransformComponent* selfXf = world.get<TransformComponent>(self);
        if (!selfXf)
            return 1;
        const float r2 = AI::kWolfPackRadius * AI::kWolfPackRadius;
        int         count = 1;
        for (Entity other : m_scratch)
        {
            if (other.id() == self.id() || !entityIsWolf(world, other))
                continue;
            const HealthComponent* hp = world.get<HealthComponent>(other);
            if (!hp || !hp->health.alive())
                continue;
            const TransformComponent* ox = world.get<TransformComponent>(other);
            if (!ox)
                continue;
            const float dx = ox->position.x - selfXf->position.x;
            const float dz = ox->position.z - selfXf->position.z;
            if (dx * dx + dz * dz <= r2)
                ++count;
        }
        return count;
    }

    Vector3f AiSystem::nudgeWolfPoint(const Vector3f& islandAt, const Vector3f& origin, const Vector3f& ideal) const
    {
        Vector3f best{ ideal.x, 0.0f, ideal.z };
        if (!m_walk.valid())
            return best;
        const int island = m_walk.islandWorld(islandAt.x, islandAt.z);
        auto      fits   = [&](float x, float z) {
            return m_walk.walkableWorld(x, z) && m_walk.islandWorld(x, z) == island;
        };
        if (fits(best.x, best.z))
            return best;

        Vector3f dir{ best.x - origin.x, 0.0f, best.z - origin.z };
        const float full = dir.Magnitude();
        if (full < 1.0e-3f)
            return best;
        dir *= (1.0f / full);
        const Vector3f side{ -dir.z, 0.0f, dir.x };
        const float    scales[]   = { 0.8f, 0.55f, 0.35f, 1.1f };
        const float    laterals[] = { 0.0f, 1.6f, -1.6f, 3.2f, -3.2f };
        for (float scale : scales)
        {
            for (float lat : laterals)
            {
                const float x = origin.x + dir.x * full * scale + side.x * lat;
                const float z = origin.z + dir.z * full * scale + side.z * lat;
                if (!fits(x, z))
                    continue;
                return Vector3f{ x, 0.0f, z };
            }
        }
        return best;
    }

    void AiSystem::updateWolfApproach(World& world, View& v, AI::Leaf leaf, bool sees, bool playerAlive, bool standoff, const Vector3f& playerPos, const Vector3f& playerForward, float horiz, float dt)
    {
        if (!entityIsWolf(world, v.e))
            return;

        auto dropPath = [&]() {
            v.path->path.points.clear();
            v.path->waypoint = 0;
            v.path->repathAt = 0.0;
        };
        auto clearStalk = [&]() {
            v.ai->stalk     = AI::WolfStalk::Inactive;
            v.ai->stalkLeft = 0.0f;
            v.ai->stalkSide = AI::WolfApproachSide::Behind;
        };
        auto cue = [&](const char* name) {
            if (m_hunterCueFn)
                m_hunterCueFn(m_hunterCueUser, v.e, name);
        };
        auto commitFront = [&]() {
            v.ai->stalk     = AI::WolfStalk::Commit;
            v.ai->stalkLeft = 0.0f;
            dropPath();
            // The snarl is the last sound before the lunge. A circle uses the growl instead.
            cue("bark");
        };

        if (leaf == AI::Leaf::Wander || leaf == AI::Leaf::Flee)
        {
            if (v.ai->stalk != AI::WolfStalk::Inactive)
            {
                clearStalk();
                dropPath();
            }
            return;
        }

        const bool circling = v.ai->stalk == AI::WolfStalk::BackOff || v.ai->stalk == AI::WolfStalk::Flank;
        // Assist is already a rush at the player, so a half-finished circle should not resume afterwards.
        if (leaf == AI::Leaf::Assist && circling)
        {
            commitFront();
            return;
        }

        const bool close = horiz <= AI::kWolfCloseNotice || standoff;
        if (circling && (close || wolfPackNear(world, v.e) >= 2))
        {
            commitFront();
            DE_LOG_INFO(LogCategory::AI, "Wolf: closing from the front");
            return;
        }

        if (leaf == AI::Leaf::Chase && sees && playerAlive && v.ai->stalk == AI::WolfStalk::Inactive)
        {
            AI::WolfNotice notice;
            notice.wolf          = v.xf->position;
            notice.player        = playerPos;
            notice.playerForward = playerForward;
            notice.horizDistance = horiz;
            notice.packCount     = wolfPackNear(world, v.e);
            uint32_t saltEntity = static_cast<uint32_t>(v.e.id());
            if (const PersistentIdComponent* pid = world.get<PersistentIdComponent>(v.e))
                saltEntity = static_cast<uint32_t>(static_cast<uint64_t>(pid->id));
            notice.salt = saltEntity * 0x9E3779B9u ^ AI::aiClockTicks(m_time, 1000.0);
            const AI::WolfApproachPlan plan = AI::planWolfApproach(notice);
            v.ai->stalkSide                  = plan.side;
            if (plan.direct || standoff)
            {
                commitFront();
                DE_LOG_INFO(LogCategory::AI, "Wolf: closing from the front");
            }
            else
            {
                v.ai->stalk     = AI::WolfStalk::BackOff;
                v.ai->stalkDest = nudgeWolfPoint(v.xf->position, v.xf->position, plan.backOff);
                v.ai->stalkLeft = AI::kWolfBackOffSeconds;
                dropPath();
                DE_LOG_INFO(LogCategory::AI, "Wolf: backing off to circle");
                cue("growl");
            }
            return;
        }

        if (v.ai->stalk == AI::WolfStalk::BackOff)
        {
            v.ai->stalkLeft -= dt;
            const float dx = v.ai->stalkDest.x - v.xf->position.x;
            const float dz = v.ai->stalkDest.z - v.xf->position.z;
            if (v.ai->stalkLeft <= 0.0f || dx * dx + dz * dz <= AI::kWolfBackOffArrive * AI::kWolfBackOffArrive)
            {
                v.ai->stalk     = AI::WolfStalk::Flank;
                v.ai->stalkLeft = AI::kWolfFlankSeconds;
                dropPath();
            }
        }
        else if (v.ai->stalk == AI::WolfStalk::Flank)
        {
            v.ai->stalkLeft -= dt;
            float stageX = 0.0f;
            float stageZ = 0.0f;
            wolfApproachDest(v, playerPos, playerForward, stageX, stageZ);
            const float dx = stageX - v.xf->position.x;
            const float dz = stageZ - v.xf->position.z;
            // A player who keeps moving can drag the stage point forever. After the cap, close from wherever the circle reached.
            if (v.ai->stalkLeft <= 0.0f || dx * dx + dz * dz <= AI::kWolfStageArrive * AI::kWolfStageArrive)
                commitFront();
        }
    }

    bool AiSystem::wolfApproachDest(const View& v, const Vector3f& playerPos, const Vector3f& playerForward, float& destX, float& destZ) const
    {
        if (v.ai->stalk == AI::WolfStalk::BackOff)
        {
            destX = v.ai->stalkDest.x;
            destZ = v.ai->stalkDest.z;
            return true;
        }
        if (v.ai->stalk == AI::WolfStalk::Flank)
        {
            const Vector3f stage = nudgeWolfPoint(v.xf->position, playerPos, AI::wolfStagePoint(playerPos, playerForward, v.ai->stalkSide));
            destX = stage.x;
            destZ = stage.z;
            return true;
        }
        return false;
    }

    void AiSystem::setAwarenessSettings(const AI::AwarenessSettings& settings)
    {
        m_aware = settings;
        AI::sanitizeAwarenessSettings(m_aware);
        m_awareFromData = true;
    }

    void AiSystem::ensureAwarenessSettings()
    {
        if (m_awareFromData)
            return;
        m_awareFromData = true;
        AI::loadAwarenessSettings(m_aware);
    }

    void AiSystem::tickHunters(World& world, Terrain::TerrainGrid& terrain, bool playerInWater, float dt, Entity player, const Math::AABox3f* cubes, int cubeCount, const Math::Sphere3f* spheres, int sphereCount)
    {
        AiPlayerTarget only;
        only.e              = player;
        only.inWater        = playerInWater;
        only.useSystemSense = true;
        tickHunters(world, terrain, dt, &only, 1, cubes, cubeCount, spheres, sphereCount);
    }

    // State shared by every guard in one tickHunters call.
    struct AiSystem::HunterTick
    {
        HunterTick(World& w, Terrain::TerrainGrid& tg, float step, const AiPlayerTarget* tgts, int tgtCount, const Math::AABox3f* c, int cc, const Math::Sphere3f* sp, int spc)
            : world(w), terrain(tg), dt(step), targets(tgts), targetCount(tgts && tgtCount > 0 ? tgtCount : 0), cubes(c), cubeCount(cc), spheres(sp), sphereCount(spc)
        {
        }

        World&                world;
        Terrain::TerrainGrid& terrain;
        float                 dt;
        const AiPlayerTarget* targets;
        int                   targetCount;
        const Math::AABox3f*  cubes;
        int                   cubeCount;
        const Math::Sphere3f* spheres;
        int                   sphereCount;
        // The target the current guard thinks about. bindHunterTarget rebinds these before each guard.
        Entity                player{};
        bool                  playerInWater = false;
        Vector3f              playerPos{};
        Vector3f              playerForward{ 0.0f, 0.0f, 1.0f };
        bool                  playerAlive = false;
        // The local player's sense values. Other players bring their own, and finishHunterTick restores these.
        float                 sysExposure = 0.0f;
        float                 sysMotion   = 0.0f;
        float                 sysDepth    = 0.0f;
        bool                  sysSwimming = false;
        std::vector<AI::TargetCandidate> candidates;
        WeaponWorldQuery      jumpQuery{};
        std::vector<Entity>   hunters;
    };

    // One guard's state across the phases of its step. A phase reads what earlier phases wrote.
    struct AiSystem::HunterStep
    {
        Entity                         e{};
        float                          dt = 0.0f;
        View                           v{};
        Vector3f                       planarOrigin{};
        Combat::JumpAttack*            jump  = nullptr;
        Combat::PoiseComponent*        poise = nullptr;
        Combat::StatusEffectComponent* stCc  = nullptr;
        // Sensing.
        float                          dx = 0.0f;
        float                          dz = 0.0f;
        float                          distSq = 0.0f;
        const EntityCombat*            agentCombat = nullptr;
        bool                           standoff = false;
        bool                           guard    = false;
        SenseQuery                     sight{};
        AI::SightQuery                 q{};
        bool                           sees   = false;
        bool                           walled = false;
        bool                           hears  = false;
        // Attack and duel.
        AI::Leaf                       leaf{};
        float                          horiz = 0.0f;
        const AI::AttackPattern*       pattern = nullptr;
        bool                           pacing   = false;
        bool                           jumpBusy = false;
        float                          duelRing = 0.0f;
        bool                           duelist  = false;
        bool                           lunging  = false;
        bool                           wolfCircling = false;
        // Movement.
        Terrain::GroundContact         ground{};
        float                          walk          = 0.0f;
        float                          run           = 0.0f;
        float                          accel         = 0.0f;
        float                          pace          = 0.0f;
        float                          speed         = 0.0f;
        float                          currentPlanar = 0.0f;
        float                          paced         = 0.0f;
        float                          aimX          = 0.0f;
        float                          aimZ          = 0.0f;

        // Planar velocity of this step's move, for the next step's acceleration.
        void stampPlanarVelocity()
        {
            Vector3f vel{ Vect3f::ZERO };
            if (dt > 1.0e-4f)
            {
                vel.x = (v.xf->position.x - planarOrigin.x) / dt;
                vel.z = (v.xf->position.z - planarOrigin.z) / dt;
            }
            v.ai->planarVelocity = vel;
        }
    };

    void AiSystem::tickHunters(World& world, Terrain::TerrainGrid& terrain, float dt, const AiPlayerTarget* targets, int targetCount, const Math::AABox3f* cubes, int cubeCount, const Math::Sphere3f* spheres, int sphereCount)
    {
        ensureAwarenessSettings();
        m_time += dt;
        releaseDeadJumpToken(world);
        collectHunters(world);
        tickStatusEffects(world, dt);
        tickHealthAndRespawn(world, dt);

        HunterTick t(world, terrain, dt, targets, targetCount, cubes, cubeCount, spheres, sphereCount);
        prepareHunterTick(t);
        for (Entity e : t.hunters)
            tickHunter(t, e);
        finishHunterTick(t);
    }

    // A dead leaper must not keep the pack token. Reaper kills by HP, and the entity stays alive.
    void AiSystem::releaseDeadJumpToken(World& world)
    {
        if (!m_jumpAttackToken.valid())
            return;
        bool release = !world.alive(m_jumpAttackToken);
        if (!release)
        {
            if (const HealthComponent* tokenHp = world.get<HealthComponent>(m_jumpAttackToken))
                release = !tokenHp->health.alive();
        }
        if (release)
            cancelJumpAndToken(world, m_jumpAttackToken, true);
    }

    void AiSystem::tickStatusEffects(World& world, float dt)
    {
        for (Entity e : m_scratch)
        {
            if (Combat::StatusEffectComponent* st = world.get<Combat::StatusEffectComponent>(e))
                st->tick(dt);
        }
    }

    float AiSystem::duelPauseSeconds(World& world, Entity e, const EntityCombat& agentCombat) const
    {
        const float span = agentCombat.duelPauseMax - agentCombat.duelPauseMin;
        float pause = agentCombat.duelPauseMin + AI::aiClockPhase(m_time, 7.31, static_cast<double>(e.id()) * 0.618, 1.0) * (span > 0.0f ? span : 0.0f);
        if (const AI::MotiveComponent* duelMotive = world.get<AI::MotiveComponent>(e))
        {
            if (duelMotive->last.apply)
                pause *= duelMotive->last.attackPauseMul;
        }
        return pause;
    }

    // Points the sense members at `target`. A target that does not bring its own sense values keeps the local player's.
    void AiSystem::bindHunterTarget(HunterTick& t, const AiPlayerTarget* target)
    {
        t.player        = target ? target->e : Entity{};
        t.playerInWater = target && target->inWater;
        t.playerPos     = Vector3f{};
        t.playerForward = Vector3f{ 0.0f, 0.0f, 1.0f };
        t.playerAlive   = false;
        if (const TransformComponent* px = t.player.valid() ? t.world.get<TransformComponent>(t.player) : nullptr)
        {
            t.playerPos     = px->position;
            t.playerForward = AI::wolfPlanarForward(px->rotation.Rotate(Vector3f::Z_AXIS));
            const HealthComponent* php = t.world.get<HealthComponent>(t.player);
            t.playerAlive = php && php->health.alive();
        }
        const bool own   = !target || target->useSystemSense;
        m_playerExposure = own ? t.sysExposure : target->exposure;
        m_playerMotion   = own ? t.sysMotion : target->motion;
        m_playerDepth    = own ? t.sysDepth : target->depth;
        m_playerSwimming = own ? t.sysSwimming : target->swimming;
    }

    void AiSystem::prepareHunterTick(HunterTick& t)
    {
        World& world = t.world;

        t.sysExposure = m_playerExposure;
        t.sysMotion   = m_playerMotion;
        t.sysDepth    = m_playerDepth;
        t.sysSwimming = m_playerSwimming;
        t.candidates.resize(static_cast<size_t>(t.targetCount));
        for (int i = 0; i < t.targetCount; ++i)
        {
            AI::TargetCandidate& c = t.candidates[static_cast<size_t>(i)];
            const Entity         te = t.targets[i].e;
            c.id      = te.valid() ? te.id() : 0u;
            c.inWater = t.targets[i].inWater;
            if (const TransformComponent* txf = te.valid() ? world.get<TransformComponent>(te) : nullptr)
            {
                c.position = txf->position;
                const HealthComponent* thp = world.get<HealthComponent>(te);
                c.alive = thp && thp->health.alive();
            }
        }
        bindHunterTarget(t, t.targetCount > 0 ? &t.targets[0] : nullptr);

        WeaponWorldQuery& jumpQuery = t.jumpQuery;
        const Math::AABox3f* cubes = t.cubes;
        const int cubeCount = t.cubeCount;
        const Math::Sphere3f* spheres = t.spheres;
        const int sphereCount = t.sphereCount;
        jumpQuery.targetUser = this;
        jumpQuery.targetCount = [](void* user) -> int {
            return static_cast<int>(static_cast<AiSystem*>(user)->m_jumpTargets.size());
        };
        jumpQuery.targetAlive = [](void* user, int i) -> bool {
            auto* self = static_cast<AiSystem*>(user);
            return i >= 0 && i < static_cast<int>(self->m_jumpTargets.size()) && self->m_jumpTargets[static_cast<size_t>(i)].alive;
        };
        jumpQuery.targetCenter = [](void* user, int i) -> Vector3f {
            auto* self = static_cast<AiSystem*>(user);
            if (i < 0 || i >= static_cast<int>(self->m_jumpTargets.size()))
                return {};
            return self->m_jumpTargets[static_cast<size_t>(i)].center;
        };
        jumpQuery.targetEntityAt = [](void* user, int i) -> Entity {
            auto* self = static_cast<AiSystem*>(user);
            if (i < 0 || i >= static_cast<int>(self->m_jumpTargets.size()))
                return {};
            return self->m_jumpTargets[static_cast<size_t>(i)].e;
        };
        jumpQuery.targetCapsules = [](void* user, int i, int* outCount) -> const Combat::HitSegment* {
            if (outCount)
                *outCount = 0;
            auto* self = static_cast<AiSystem*>(user);
            if (i < 0 || i >= static_cast<int>(self->m_jumpTargets.size()))
                return nullptr;
            const JumpTargetScratch& target = self->m_jumpTargets[static_cast<size_t>(i)];
            if (!target.hasCapsules)
                return nullptr;
            if (outCount)
                *outCount = Combat::HitVolumesComponent::kSlotCount;
            return target.segments;
        };
        jumpQuery.solids      = cubes;
        jumpQuery.solidCount  = cubeCount;
        jumpQuery.spheres     = spheres;
        jumpQuery.sphereCount = sphereCount;

        ensureAttackPatterns();
        if (m_packAttackGap > 0.0f)
            m_packAttackGap = m_packAttackGap > t.dt ? m_packAttackGap - t.dt : 0.0f;
        t.hunters = m_scratch;
    }

    bool AiSystem::beginJumpTelegraph(HunterTick& t, View& v, Combat::JumpAttack& jumpAttack)
    {
        World& world = t.world;
        const Entity player = t.player;
        const Vector3f playerPos = t.playerPos;

        if (m_playerSwimming)
            return false;
        if (jumpAttack.phase() != Combat::JumpAttackPhase::Idle || jumpAttack.cooldownLeft() > 0.0f || packTokenBusy(world, v.e))
            return false;
        Combat::JumpAttackBegin req{};
        req.attacker          = v.e;
        req.position          = v.xf->position;
        req.lookFlat          = flattenDir(Vector3f{ playerPos.x - v.xf->position.x, 0.0f, playerPos.z - v.xf->position.z }, v.ai->forward);
        req.intendedTarget    = player;
        req.intendedTargetPos = playerPos;
        if (!jumpAttack.begin(req))
            return false;
        v.ai->forward     = req.lookFlat;
        v.path->path.points.clear();
        v.path->waypoint  = 0;
        m_jumpAttackToken = v.e;
        DE_LOG_INFO(LogCategory::AI, "Hunter: jump telegraph");
        DE_LOG_INFO(LogCategory::AI, "Hunter: jump token grant");
        if (m_hunterCueFn)
            m_hunterCueFn(m_hunterCueUser, v.e, "grunt");
        return true;
    }

    // Binds the guard's components and picks its target. False for a dead guard, which only falls.
    bool AiSystem::beginHunterStep(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        const Entity e = s.e;
        View& v = s.v;

        if (!bind(world, e, v) || !v.health->health.alive())
        {
            if (AiAgentComponent* deadAi = world.get<AiAgentComponent>(e))
                deadAi->planarVelocity = Vect3f::ZERO;
            if (v.xf && v.health && !v.health->health.alive() && !(v.ai && v.ai->carried))
                fallDeadAgent(world, v, t.dt, t.terrain, t.cubes, t.cubeCount, t.spheres, t.sphereCount);
            return false;
        }

        const int targetIndex = AI::pickHunterTarget(v.xf->position, v.ai->targetId, t.candidates.data(), t.targetCount);
        bindHunterTarget(t, targetIndex >= 0 ? &t.targets[targetIndex] : nullptr);
        v.ai->targetId = t.player.valid() ? t.player.id() : 0u;

        s.dt           = t.dt;
        s.planarOrigin = v.xf->position;
        if (v.ai->guardLeft > 0.0f)
            v.ai->guardLeft -= t.dt;
        if (v.ai->hitWindow > 0.0f)
            v.ai->hitWindow -= t.dt;

        JumpAttackComponent* jac = world.get<JumpAttackComponent>(e);
        s.jump  = jac ? &jac->jump : nullptr;
        s.poise = world.get<Combat::PoiseComponent>(e);
        s.stCc  = world.get<Combat::StatusEffectComponent>(e);
        return true;
    }

    // Ticks the leap, pounce and ground-pound states and lands the leaper. False when the landing killed the guard.
    bool AiSystem::tickJumpAttack(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        Terrain::TerrainGrid& terrain = t.terrain;
        const float dt = t.dt;
        const Math::AABox3f* cubes = t.cubes;
        const int cubeCount = t.cubeCount;
        const Math::Sphere3f* spheres = t.spheres;
        const int sphereCount = t.sphereCount;
        const Entity player = t.player;
        const bool playerInWater = t.playerInWater;
        const Vector3f playerPos = t.playerPos;
        const bool playerAlive = t.playerAlive;
        WeaponWorldQuery& jumpQuery = t.jumpQuery;
        const Entity e = s.e;
        View& v = s.v;
        Combat::JumpAttack* jump = s.jump;
        Combat::PoiseComponent* poise = s.poise;

        struct HeightCtx
        {
            Terrain::TerrainGrid* terrain = nullptr;
        };
        HeightCtx heightCtx{ &terrain };
        auto      heightAt = [](void* user, float x, float z) -> float {
            return static_cast<HeightCtx*>(user)->terrain->heightAtWorld(x, z);
        };

        if (jump)
        {
            jump->tick(dt);
            const bool rushing = v.ai->rushWindup > 0.0f || v.ai->rushLeft > 0.0f;
            if (jump->phase() == Combat::JumpAttackPhase::Idle && m_jumpAttackToken.valid() && m_jumpAttackToken.id() == e.id() && !rushing)
            {
                m_jumpAttackToken = {};
                DE_LOG_INFO(LogCategory::AI, "Hunter: jump token clear");
            }
            // Player in water: cancel before takeoff / connect / land / pound (hunted-loop escape).
            if (playerInWater && jump->busy())
                cancelJumpAndToken(world, e, false);

            const Vector3f before = v.xf->position;
            bool           landed   = false;
            bool           splashed = false;
            const bool     hasTarget = player.valid() && playerAlive;
            jump->tickAutonomous(v.xf->position, dt, heightAt, &heightCtx, m_waterY, hasTarget ? &playerPos : nullptr, hasTarget, landed, splashed);
            if (jump->phase() == Combat::JumpAttackPhase::Connected && !landed && !splashed && hasTarget)
                jump->applyConnectSnap(v.xf->position, playerPos, dt);
            sweepSolids(v.xf->position, before, cubes, cubeCount, spheres, sphereCount, v.ai->slideMinWallXZ);

            if (splashed)
            {
                walkableBackStep(v.xf->position, jump->velocity());
                v.xf->position.y = terrain.heightAtWorld(v.xf->position.x, v.xf->position.z) + jump->def().groundOffset;
                cancelJumpAndToken(world, e, false);
            }
            else if (landed)
            {
                const float impactY = jump->velocity().y;
                walkableBackStep(v.xf->position, jump->velocity());
                v.xf->position.y = terrain.heightAtWorld(v.xf->position.x, v.xf->position.z) + jump->def().groundOffset;
                jump->onLanded(v.xf->position);
                if (jump->phase() == Combat::JumpAttackPhase::Pound)
                {
                    collectJumpTargets(world);
                    Combat::DamageEvent poundEvents[8]{};
                    const int n = jump->tryPound(jumpQuery, v.xf->position, poundEvents, 8);
                    DE_LOG_INFO(LogCategory::AI, "Hunter: ground pound");
                    if (m_hunterCueFn)
                        m_hunterCueFn(m_hunterCueUser, e, "pound");
                    resolveJumpHits(world, poundEvents, n);
                }
                Combat::CombatSystem landing{};
                const EntityCombat& bodyCombat = entityCombatProfile(world, e);
                const Combat::ResolveResult fell = applyFallDamage(world, landing, e, impactY, bodyCombat, v.xf->position);
                if (fell.killed)
                {
                    noteHunterDown(world, e);
                    return false;
                }
            }
            else if (jump->phase() == Combat::JumpAttackPhase::Leap)
            {
                collectJumpTargets(world);
                Combat::DamageEvent connectEv{};
                if (jump->tryConnect(jumpQuery, v.xf->position, v.ai->forward, connectEv))
                {
                    DE_LOG_INFO(LogCategory::AI, "Hunter: pounce connect");
                    if (m_hunterCueFn)
                        m_hunterCueFn(m_hunterCueUser, e, "pounce");
                    resolveJumpHits(world, &connectEv, 1);
                }
            }

            if (jump->phase() == Combat::JumpAttackPhase::Telegraph)
                v.ai->forward = flattenDir(Vector3f{ playerPos.x - v.xf->position.x, 0.0f, playerPos.z - v.xf->position.z }, v.ai->forward);
        }
        if (poise)
            poise->hyperArmor = jump && jump->inAirCommit();
        return true;
    }

    // Hit volumes and stagger. An in-air commit skips the hit reaction.
    void AiSystem::tickHitReaction(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        Terrain::TerrainGrid& terrain = t.terrain;
        const float dt = t.dt;
        const Entity e = s.e;
        View& v = s.v;
        Combat::JumpAttack* jump = s.jump;

        if (Combat::HitVolumesComponent* volumes = world.get<Combat::HitVolumesComponent>(e))
            Combat::tickHitVolumes(*volumes, dt);
        if (!(jump && jump->inAirCommit()))
            integrateHitReaction(world, v, dt, terrain);
    }

    // Distance, standoff and line of sight to the bound target, and whether the guard hears it.
    void AiSystem::senseTarget(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        Terrain::TerrainGrid& terrain = t.terrain;
        const Math::AABox3f* cubes = t.cubes;
        const int cubeCount = t.cubeCount;
        const bool playerInWater = t.playerInWater;
        const Vector3f playerPos = t.playerPos;
        const bool playerAlive = t.playerAlive;
        const Entity e = s.e;
        View& v = s.v;
        float& dx = s.dx;
        float& dz = s.dz;
        float& distSq = s.distSq;
        bool& standoff = s.standoff;
        bool& guard = s.guard;
        SenseQuery& sight = s.sight;
        AI::SightQuery& q = s.q;
        bool& sees = s.sees;
        bool& walled = s.walled;
        bool& hears = s.hears;

        dx       = v.xf->position.x - playerPos.x;
        dz       = v.xf->position.z - playerPos.z;
        distSq   = dx * dx + dz * dz;
        const EntityCombat& agentCombat = entityCombatProfile(world, e);
        s.agentCombat = &agentCombat;
        const float standoffR = m_prey.standoff > 0.0f ? m_prey.standoff : agentCombat.duelStandoff;
        standoff = distSq <= standoffR * standoffR;
        guard      = m_awarenessOn && !entityIsWolf(world, e);
        const float sightScale = guard ? 1.0f : (m_prey.sightRangeScale > 0.0f ? m_prey.sightRangeScale : 1.0f);
        const NpcSenseScales scales = npcSenseScales(v.skill);
        sight = scaleNpcSight(authoredSight(v.sight), sightScale, scales.seeRange, scales.seeCone);

        q.eye       = Vector3f{ v.xf->position.x, v.xf->position.y + agentCombat.eyeHeight, v.xf->position.z };
        q.forward   = v.ai->forward;
        q.target    = Vector3f{ playerPos.x, playerPos.y + m_prey.targetHeight, playerPos.z };
        q.coneDeg   = sight.coneDeg;
        q.range     = guard ? m_aware.maxRange : sight.range;
        q.heightMap = m_walk.heightMap();
        if ((!q.heightMap || !q.heightMap->valid()) && terrain.coarse().valid())
            q.heightMap = &terrain.coarse();
        sees = !playerInWater && (standoff || (q.heightMap && q.heightMap->valid() && AI::sees(q)));
        if (!sees && !playerInWater && playerAlive)
        {
            Vector3f to{ playerPos.x - v.xf->position.x, 0.0f, playerPos.z - v.xf->position.z };
            Vector3f fwd = v.ai->forward;
            fwd.y        = 0.0f;
            const float dist = to.Magnitude();
            if (dist > 1.0e-3f && dist <= q.range && fwd.MagnitudeSqrd() > 1.0e-8f)
            {
                to *= (1.0f / dist);
                fwd.Normalize();
                const float halfRad = q.coneDeg * 0.5f * (3.14159265f / 180.0f);
                if (fwd.Dot(to) >= std::cos(halfRad))
                    sees = true;
            }
        }
        // Cube occlusion is a guard check. Wolves and hunters with awareness off keep open sight and full hearing.
        walled = false;
        if (guard)
            walled = sightBlocked(q.eye, q.target, cubes, cubeCount);
        if (sees && walled)
            sees = false;
        const float hearRadius = scaleHearRange(m_prey.hearRange, scales.hear) * (walled ? m_aware.wallScale : 1.0f);
        hears = !playerInWater && playerAlive && hearRadius > 0.0f && distSq <= hearRadius * hearRadius;
    }

    // Awareness meter, noise hearing, body spotting and the motive appraisal for a guard. Writes `sees` as the awareness state sees it.
    void AiSystem::tickGuardAwareness(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        const float dt = t.dt;
        const Math::AABox3f* cubes = t.cubes;
        const int cubeCount = t.cubeCount;
        const Entity player = t.player;
        const bool playerInWater = t.playerInWater;
        const Vector3f playerPos = t.playerPos;
        const bool playerAlive = t.playerAlive;
        const Entity e = s.e;
        View& v = s.v;
        const EntityCombat& agentCombat = *s.agentCombat;
        bool& guard = s.guard;
        AI::SightQuery& q = s.q;
        bool& sees = s.sees;
        bool& walled = s.walled;

        if (guard)
        {
            const Vector3f to{ playerPos.x - v.xf->position.x, 0.0f, playerPos.z - v.xf->position.z };
            const float    dist    = to.Magnitude();
            const float    facing  = dist > 1.0e-3f ? flattenDir(v.ai->forward, to).Dot(to * (1.0f / dist)) : 1.0f;
            const float    kRad    = 3.14159265f / 180.0f;
            const bool     focus   = facing >= std::cos(m_aware.focusHalfDeg * kRad);
            const bool     side    = !focus && facing >= std::cos(m_aware.sideHalfDeg * kRad) && dist <= m_aware.sideRange;
            const PatrolComponent* peer = playerInWater ? world.get<PatrolComponent>(e) : nullptr;
            bool                   peerSees = peer && peer->peering && playerAlive && AI::peerSpotsSwimmer(v.xf->position, v.ai->forward, playerPos, m_playerDepth);
            if (peerSees && swimmerBlocked(q, playerPos, m_waterLevel, cubes, cubeCount, m_conceal.data(), static_cast<int>(m_conceal.size())))
                peerSees = false;
            const bool present = playerAlive && (!playerInWater || peerSees);
            const bool     crouchedPrey = m_prey.targetHeight < 0.4f;

            float bodyShown = 0.0f;
            if (present && (focus || side) && dist <= m_aware.maxRange)
            {
                AI::SightQuery los = q;
                los.coneDeg        = 359.0f;
                const bool  crouched = m_prey.targetHeight < 0.4f;
                const float* heights = crouched ? m_aware.bodyCrouchHeight : m_aware.bodyStandHeight;
                for (int k = 0; k < 3; ++k)
                {
                    const Vector3f point{ playerPos.x, playerPos.y + heights[k], playerPos.z };
                    los.target = point;
                    if ((los.heightMap && los.heightMap->valid() && !AI::sees(los)) || sightBlocked(q.eye, point, cubes, cubeCount))
                        continue;
                    float shown = 1.0f;
                    if (!m_conceal.empty() && sightBlocked(q.eye, point, m_conceal.data(), static_cast<int>(m_conceal.size())))
                        shown = m_aware.concealShown;
                    bodyShown += m_aware.bodyWeight[k] * shown;
                }
            }
            if (peerSees)
                bodyShown = Math::Max(bodyShown, kPeerShown);

            struct Heard
            {
                float               impulse        = 0.0f;
                float               loudness       = 0.0f;
                float               distance       = 0.0f;
                float               effectiveRange = 0.0f;
                float               authoredRange  = 0.0f;
                Vector3f            pos{};
                Audio::StimulusKind kind       = Audio::StimulusKind::None;
                EntityID            source     = 0;
                bool                pointBlank = false;
            };
            Heard heard;
            for (const Noise& n : m_noises)
            {
                if (n.source != 0 && n.source == e.id())
                    continue;
                const bool  blocked = sightBlocked(q.eye, Vector3f{ n.pos.x, n.pos.y + 0.3f, n.pos.z }, cubes, cubeCount);
                const float range   = n.range * (blocked ? m_aware.wallScale : 1.0f);
                const float d       = Vector3f{ n.pos.x - v.xf->position.x, 0.0f, n.pos.z - v.xf->position.z }.Magnitude();
                if (range <= 0.0f || d >= range)
                    continue;
                if (guard && n.kind == Audio::StimulusKind::Weapon)
                {
                    Vector3f dir = n.aim;
                    const float aimLen = dir.Magnitude();
                    if (aimLen > 0.5f)
                    {
                        dir = dir * (1.0f / aimLen);
                        const Vector3f chest{ v.xf->position.x, v.xf->position.y + 1.2f, v.xf->position.z };
                        const Vector3f chestTo{ chest.x - n.pos.x, chest.y - n.pos.y, chest.z - n.pos.z };
                        const float along = chestTo.x * dir.x + chestTo.y * dir.y + chestTo.z * dir.z;
                        const Vector3f lat{ chestTo.x - dir.x * along, chestTo.y - dir.y * along, chestTo.z - dir.z * along };
                        // A miss that passes the body still counts. A shot down another lane does not.
                        if (along > 0.4f && along < n.range + 1.0f && lat.MagnitudeSqrd() < 2.25f * 2.25f)
                            requestGuardBark(*v.ai, GuardBark::Shot);
                    }
                }
                const float impulse = n.loudness * (m_aware.noiseBase + m_aware.noiseFalloff * (1.0f - d / range));
                if (impulse <= heard.impulse)
                    continue;
                heard.impulse        = impulse;
                heard.loudness       = n.loudness;
                heard.distance       = d;
                heard.effectiveRange = range;
                heard.authoredRange  = n.range;
                heard.pos            = n.pos;
                heard.kind           = n.kind;
                heard.source         = n.source;
                const bool alerts    = n.kind == Audio::StimulusKind::Weapon || n.kind == Audio::StimulusKind::Voice;
                heard.pointBlank     = alerts && n.loudness >= AI::kSoundAlertLoudness && d < m_aware.instantRange;
            }

            const bool ownedCue = v.ai->soundCueLoudness > 0.0f;
            bool       keepNotice = false;
            if (heard.impulse > 0.0f && ownedCue && v.ai->aware.heardOnly
                && (v.ai->aware.alertness == AI::Alertness::Suspicious || v.ai->aware.alertness == AI::Alertness::Investigating))
            {
                const bool better = heard.loudness > v.ai->soundCueLoudness || heard.distance < v.ai->soundCueDistance;
                if (v.ai->aware.alertness == AI::Alertness::Suspicious && better)
                {
                    const float next = AI::soundInvestigateDelaySeconds(heard.distance, heard.effectiveRange, heard.loudness);
                    if (v.ai->soundInvestigateDelay <= 0.0f || next < v.ai->soundInvestigateDelay)
                        v.ai->soundInvestigateDelay = next;
                    if (v.ai->soundInvestigateDelay < v.ai->aware.stateTime)
                        v.ai->aware.stateTime = 0.0f;
                    v.ai->soundCueLoudness = heard.loudness;
                    v.ai->soundCueDistance = heard.distance;
                }
                else if (!better)
                    keepNotice = true;
            }
            if (heard.impulse > 0.0f && v.ai->aware.alertness == AI::Alertness::Searching && ownedCue)
            {
                const bool better = heard.loudness > v.ai->soundCueLoudness || heard.distance < v.ai->soundCueDistance;
                if (!better)
                    keepNotice = true;
            }

            AI::AppraisalKind soundKind = AI::AppraisalKind::None;
            if (heard.kind == Audio::StimulusKind::Weapon)
                soundKind = AI::AppraisalKind::SoundWeapon;
            else if (heard.kind == Audio::StimulusKind::Impact)
                soundKind = AI::AppraisalKind::SoundImpact;
            else if (heard.kind == Audio::StimulusKind::Voice)
                soundKind = AI::AppraisalKind::SoundVoice;
            float soundIntensity = 0.0f;
            if (soundKind != AI::AppraisalKind::None && heard.impulse > 0.0f && heard.authoredRange > 0.0f)
            {
                const float closeness = Math::Clamp(1.0f - heard.distance / heard.authoredRange, 0.0f, 1.0f);
                soundIntensity        = Math::Clamp(heard.loudness / 4.0f, 0.0f, 1.0f) * closeness;
            }
            else
                soundKind = AI::AppraisalKind::None;
            tickMotive(world, v, dt, soundKind, soundIntensity, heard.source);
            AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(e);
            const bool applyOut = motive && motive->last.apply;

            AI::AwarenessInput in{};
            in.sees              = bodyShown >= 0.05f;
            in.primary           = focus;
            in.distance          = dist;
            in.bodyShown         = bodyShown;
            in.exposure          = Math::Clamp(bodyShown * m_playerExposure, 0.0f, 1.0f);
            in.motion            = m_playerMotion;
            in.nearby            = present && !crouchedPrey && dist < m_aware.proximityRange && std::fabs(playerPos.y - v.xf->position.y) < 1.5f && !walled;
            in.looking           = v.ai->boostLeft > 0.0f;
            in.noise             = heard.impulse;
            in.noisePos          = heard.pos;
            in.playerPos         = playerPos;
            in.noisePointBlank   = heard.pointBlank;
            in.holdAlertForSound = v.ai->hearingAlert && heard.pointBlank;
            in.keepNoticePos     = keepNotice;
            if (v.ai->aware.alertness == AI::Alertness::Suspicious && v.ai->aware.heardOnly && v.ai->soundInvestigateDelay > 0.0f)
            {
                in.soundDelay = v.ai->soundInvestigateDelay;
                if (applyOut && !heard.pointBlank)
                    in.soundDelay *= motive->last.soundDelayMul;
            }
            const AI::Alertness wasAlertness = v.ai->aware.alertness;
            const bool          tagged       = heard.kind == Audio::StimulusKind::Weapon || heard.kind == Audio::StimulusKind::Impact || heard.kind == Audio::StimulusKind::Voice;
            AI::AwarenessSettings aware = m_aware;
            if (applyOut)
            {
                aware.investigateSeconds *= motive->last.investigateTimeMul;
                aware.searchSeconds *= motive->last.searchTimeMul;
            }
            // Writing the copy back would change every guard.
            if (AI::stepAwareness(v.ai->aware, aware, in, dt))
            {
                // A sighting waits for the radio. A feel still calls at once. A point-blank sound does not.
                if (!v.ai->aware.seesNow && in.noisePointBlank)
                {
                    v.ai->hearingAlert          = true;
                    v.ai->soundInvestigateDelay = 0.0f;
                    v.ai->soundCueLoudness      = 0.0f;
                    v.ai->soundCueDistance      = 0.0f;
                    shareSuspicion(world, e, heard.pos, heard.authoredRange);
                    DE_LOG_INFO(LogCategory::AI, "Guard {}: point-blank alert at ({:.1f}, {:.1f}, {:.1f})", e.id(), heard.pos.x, heard.pos.y, heard.pos.z);
                }
                else if (!v.ai->aware.seesNow)
                    shoutAlert(world, e, v.xf->position, playerPos);
            }
            else if (wasAlertness == AI::Alertness::Calm && v.ai->aware.alertness != AI::Alertness::Calm)
            {
                if (v.ai->aware.heardOnly && heard.impulse > 0.0f)
                {
                    if (tagged)
                    {
                        v.ai->soundInvestigateDelay = AI::soundInvestigateDelaySeconds(heard.distance, heard.effectiveRange, heard.loudness);
                        v.ai->soundCueLoudness      = heard.loudness;
                        v.ai->soundCueDistance      = heard.distance;
                        DE_LOG_INFO(LogCategory::AI, "Guard {}: heard a noise at ({:.1f}, {:.1f}, {:.1f}), impulse {:.2f}, delay {:.2f}", e.id(), heard.pos.x, heard.pos.y, heard.pos.z, heard.impulse, v.ai->soundInvestigateDelay);
                    }
                    shareSuspicion(world, e, heard.pos, heard.authoredRange);
                }
                else
                    shareSuspicion(world, e, v.ai->aware.noticePos, 0.0f);
            }
            // A point-blank sound holds its own lose timer. Do not trace the player or stall on the catch.
            if (!v.ai->hearingAlert)
            {
                if (v.ai->aware.alertness == AI::Alertness::Alert && !v.ai->aware.seesNow && playerAlive)
                {
                    v.ai->lostFor += dt;
                    // Only the guard who spotted the player keeps a short live trace. A radioed mate holds the called point.
                    if (v.ai->spotCalled && v.ai->lostFor < m_aware.alertTrackSeconds)
                        v.ai->aware.noticePos = playerPos;
                    const float toLast = Vector3f{ v.ai->aware.noticePos.x - v.xf->position.x, 0.0f, v.ai->aware.noticePos.z - v.xf->position.z }.MagnitudeSqrd();
                    // Same 1 m arrival as walkTo. Reaching the spot, or passing alertCatchSeconds, lets the lose timer run.
                    if (toLast >= 1.0f && v.ai->lostFor < m_aware.alertCatchSeconds)
                        v.ai->aware.stateTime = 0.0f;
                }
                else
                    v.ai->lostFor = 0.0f;
            }
            if (v.ai->aware.alertness == AI::Alertness::Calm)
            {
                v.ai->checkedHides.clear();
                v.ai->soundInvestigateDelay = 0.0f;
                v.ai->soundCueLoudness      = 0.0f;
                v.ai->soundCueDistance      = 0.0f;
            }
            v.ai->lastAlivePos = v.xf->position;
            for (Entity other : m_scratch)
            {
                if (other.id() == e.id() || entityIsWolf(world, other))
                    continue;
                AiAgentComponent*         oai = world.get<AiAgentComponent>(other);
                const TransformComponent* oxf = oai ? world.get<TransformComponent>(other) : nullptr;
                const HealthComponent*    ohp = oai ? world.get<HealthComponent>(other) : nullptr;
                if (!oxf || !ohp)
                    continue;
                const Vector3f toBody{ oxf->position.x - v.xf->position.x, 0.0f, oxf->position.z - v.xf->position.z };
                const float    bodyDist = toBody.Magnitude();
                if (ohp->health.alive())
                {
                    const Combat::StatusEffectComponent* ost = world.get<Combat::StatusEffectComponent>(other);
                    const bool wounded = (ost && ost->has(Combat::StatusId::Bleed)) || ohp->health.ratio() <= 0.25f;
                    const bool faced   = bodyDist <= 3.0f || (bodyDist > 3.0f && flattenDir(v.ai->forward, toBody).Dot(toBody * (1.0f / bodyDist)) >= std::cos(m_aware.focusHalfDeg * kRad));
                    if (wounded && bodyDist <= m_aware.bodyRange && faced)
                    {
                        AI::SightQuery aq = q;
                        aq.coneDeg        = 359.0f;
                        aq.target         = oxf->position;
                        const bool seen   = aq.heightMap && aq.heightMap->valid() && AI::sees(aq);
                        const bool blocked = sightBlocked(q.eye, aq.target, cubes, cubeCount) || (!m_conceal.empty() && sightBlocked(q.eye, aq.target, m_conceal.data(), static_cast<int>(m_conceal.size())));
                        if (seen && !blocked && motive)
                            AI::noteHorror(motive->horror, motive->horrorLatch, other.id(), kHorrorLivingAlly);
                    }
                    continue;
                }
                if (v.ai->aware.alertness == AI::Alertness::Alert)
                    continue;
                if (oai->carried)
                    continue;
                if (bodyDist > m_aware.bodyRange)
                    continue;
                if (bodyDist > 3.0f && flattenDir(v.ai->forward, toBody).Dot(toBody * (1.0f / bodyDist)) < std::cos(m_aware.focusHalfDeg * kRad))
                    continue;
                AI::SightQuery bq = q;
                bq.coneDeg        = 359.0f;
                bq.target         = oxf->position;
                if ((bq.heightMap && bq.heightMap->valid() && !AI::sees(bq)) || sightBlocked(q.eye, bq.target, cubes, cubeCount))
                    continue;
                if (!m_conceal.empty() && sightBlocked(q.eye, bq.target, m_conceal.data(), static_cast<int>(m_conceal.size())))
                    continue;
                if (motive)
                {
                    const bool sameSquad = v.ai->squad != 0 && oai->squad == v.ai->squad;
                    float      add       = kHorrorCorpse;
                    if (sameSquad)
                        add += kHorrorSquadCorpse;
                    AI::noteHorror(motive->horror, motive->horrorLatch, other.id(), add);
                    // bodyFound marks the first finder. A later witness still records this corpse once.
                    bool haveBody = false;
                    for (const AI::Appraisal& slot : motive->ring)
                    {
                        if (slot.kind == AI::AppraisalKind::BodyFound && slot.source == other.id())
                        {
                            haveBody = true;
                            break;
                        }
                    }
                    if (!haveBody)
                        noteMotive(*motive, AI::AppraisalKind::BodyFound, sameSquad ? 1.0f : 0.35f, other.id(), sameSquad);
                }
                if (oai->bodyFound)
                    continue;
                oai->bodyFound = true;
                v.ai->aware.noticePos     = oxf->position;
                v.ai->aware.heardOnly     = false;
                v.ai->aware.alertness     = AI::Alertness::Searching;
                v.ai->aware.stateTime     = 0.0f;
                v.ai->aware.meter         = Math::Max(v.ai->aware.meter, 0.5f);
                v.ai->aware.wary          = true;
                DE_LOG_INFO(LogCategory::AI, "Guard: found a body");
                if (m_hunterCueFn)
                    m_hunterCueFn(m_hunterCueUser, e, "grunt");
                for (Entity mate : m_scratch)
                {
                    AiAgentComponent*         mai = mate.id() != e.id() ? world.get<AiAgentComponent>(mate) : nullptr;
                    const TransformComponent* mxf = mai ? world.get<TransformComponent>(mate) : nullptr;
                    const HealthComponent*    mhp = mai ? world.get<HealthComponent>(mate) : nullptr;
                    const bool squadMate = v.ai->squad != 0 && mai && mai->squad == v.ai->squad;
                    if (!mxf || !mhp || !mhp->health.alive() || entityIsWolf(world, mate) || (!squadMate && (mxf->position - v.xf->position).MagnitudeSqrd() > agentCombat.bodyAlert * agentCombat.bodyAlert))
                        continue;
                    AI::alertToInvestigate(mai->aware, oxf->position);
                    mai->aware.wary = true;
                }
                break;
            }
            sees = v.ai->aware.alertness == AI::Alertness::Alert && v.ai->aware.seesNow;
            if (motive)
            {
                if (sees != motive->sawPlayer)
                {
                    const EntityID source = player.valid() ? player.id() : 0u;
                    if (sees)
                        noteMotive(*motive, AI::AppraisalKind::SeePlayer, 1.0f, source, false);
                    else
                        noteMotive(*motive, AI::AppraisalKind::LosePlayer, 0.5f, source, false);
                }
                motive->sawPlayer = sees;
            }
        }
    }

    // Publishes the senses to the agent: passive flag, sense XP, last seen point and the spot radio.
    void AiSystem::applySenses(HunterTick& t, HunterStep& s)
    {
        const float dt = t.dt;
        const bool playerInWater = t.playerInWater;
        const Vector3f playerPos = t.playerPos;
        const bool playerAlive = t.playerAlive;
        const Entity e = s.e;
        View& v = s.v;
        bool& guard = s.guard;
        AI::SightQuery& q = s.q;
        bool& sees = s.sees;
        bool& hears = s.hears;

        v.ai->passive = guard && v.ai->aware.alertness != AI::Alertness::Alert;
        // Chase `sees` still includes standoff and the flat fallback. See XP does not.
        const bool geometricSees = playerAlive && !playerInWater && q.heightMap && q.heightMap->valid() && AI::sees(q);
        if (v.skill)
            noteNpcSenseXp(*v.skill, geometricSees, hears, dt);
        if (hears && !guard)
            sees = true;
        if (sees)
        {
            v.ai->lastSeen    = playerPos;
            v.ai->hasLastSeen = true;
        }
        if (guard && sees && !v.ai->spotCalled)
        {
            v.ai->spotCalled = true;
            queueSpotRadio(e, v.xf->position, v.ai->lastSeen);
        }
        if (guard && v.ai->aware.alertness != AI::Alertness::Alert)
        {
            v.ai->spotCalled   = false;
            v.ai->hearingAlert = false;
        }
    }

    // Lure search, flee and assist timers, and a non-guard joining an ally that sees the target.
    void AiSystem::tickSearchTimers(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        const float dt = t.dt;
        const Vector3f playerPos = t.playerPos;
        const Entity e = s.e;
        View& v = s.v;
        bool& guard = s.guard;
        bool& sees = s.sees;

        // Sight, including hearing that forces sight, drops the search before the brain ticks.
        // The 9 seconds include the walk. A timeout returns the leaf to patrol or wander.
        if (v.ai->lureSearch && sees)
            clearLureSearch(v, false);
        else if (v.ai->lureSearch)
        {
            v.ai->lureLeft -= dt;
            if (v.ai->lureLeft <= 0.0f)
            {
                const bool assistDone = v.brain->brain->leaf() == AI::Leaf::Assist;
                clearLureSearch(v, true);
                if (assistDone)
                    finishAssistNeeds(world, e);
            }
        }
        if (v.ai->fleeLeft > 0.0f)
        {
            v.ai->fleeLeft -= dt;
            if (v.ai->fleeLeft <= 0.0f)
            {
                v.ai->fleeLeft = 0.0f;
                v.brain->brain->onFleeDone();
            }
        }
        else if (v.ai->assistLeft > 0.0f)
        {
            v.ai->assistLeft -= dt;
            if (v.ai->assistLeft <= 0.0f)
            {
                v.ai->assistLeft = 0.0f;
                v.brain->brain->onAssistDone();
                finishAssistNeeds(world, e);
            }
        }

        if (!guard && v.brain->brain->leaf() != AI::Leaf::Flee && v.brain->brain->leaf() != AI::Leaf::Chase)
        {
            const float allyR2 = m_pack.assistAllyRadius * m_pack.assistAllyRadius;
            for (Entity other : m_scratch)
            {
                if (other.id() == e.id())
                    continue;
                View ov{};
                if (!bind(world, other, ov) || !ov.health->health.alive())
                    continue;
                if (guard && ov.ai->aware.alertness != AI::Alertness::Alert)
                    continue;
                const float adx = ov.xf->position.x - playerPos.x;
                const float adz = ov.xf->position.z - playerPos.z;
                if (adx * adx + adz * adz > allyR2)
                    continue;
                if (!hunterSeesPoint(world, v, ov.xf->position))
                    continue;
                beginAssist(v, playerPos);
                break;
            }
        }
    }

    // Motive gate on the brain, the brain tick, shout bookkeeping and the water reset.
    void AiSystem::tickBrain(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        const float dt = t.dt;
        const bool playerInWater = t.playerInWater;
        const Entity e = s.e;
        View& v = s.v;
        bool& guard = s.guard;
        bool& sees = s.sees;

        const AI::Leaf leafNow = v.brain->brain->leaf();
        bool fledGate = false;
        if (AI::MotiveComponent* gate = world.get<AI::MotiveComponent>(e))
        {
            if (gate->last.apply)
            {
                v.brain->brain->setMemoryScale(gate->last.memoryMul);
                if (guard && leafNow == AI::Leaf::Chase && gate->chaseHold > 0.0f)
                    gate->chaseHold = gate->chaseHold > dt ? gate->chaseHold - dt : 0.0f;
                const float enterNow = AI::motiveTables().tuning.fleeEnterNow;
                const bool chaseHeld = leafNow == AI::Leaf::Chase && gate->chaseHold > 0.0f && gate->last.fearScore < enterNow;
                if (guard && gate->last.hardFlee && !playerInWater && !(v.ai->fleeLeft > 0.0f) && !chaseHeld)
                {
                    beginFlee(world, v);
                    fledGate = true;
                    if (gate->shoutUnanswered)
                    {
                        const float agree = gate->traits.v[static_cast<int>(AI::TraitId::Agreeableness)];
                        const float consc = gate->traits.v[static_cast<int>(AI::TraitId::Conscientiousness)];
                        AI::noteShoutFled(gate->needs.squad, gate->needs.duty, agree, consc);
                        gate->shoutUnanswered = false;
                        gate->shoutAge        = 0.0f;
                    }
                }
            }
            else
                v.brain->brain->setMemoryScale(1.0f);
        }

        v.brain->brain->tick(dt, sees, playerInWater);
        if (guard)
        {
            if (AI::MotiveComponent* gate = world.get<AI::MotiveComponent>(e))
            {
                if (gate->last.apply && leafNow != AI::Leaf::Chase && v.brain->brain->leaf() == AI::Leaf::Chase)
                    gate->chaseHold = AI::motiveTables().tuning.chaseCommitSeconds;
                if (gate->last.apply && !fledGate && gate->shoutUnanswered)
                {
                    const AI::Leaf after     = v.brain->brain->leaf();
                    const bool     wasChase  = leafNow == AI::Leaf::Chase;
                    const bool     wasAssist = leafNow == AI::Leaf::Assist;
                    if (wasChase || wasAssist || (!wasChase && after == AI::Leaf::Chase) || (!wasAssist && after == AI::Leaf::Assist))
                    {
                        gate->shoutUnanswered = false;
                        gate->shoutAge        = 0.0f;
                    }
                    else
                    {
                        gate->shoutAge += dt;
                        if (gate->shoutAge >= AI::motiveTables().tuning.shoutAnswerSeconds)
                        {
                            gate->shoutUnanswered = false;
                            gate->shoutAge        = 0.0f;
                        }
                    }
                }
            }
        }
        if (playerInWater)
        {
            v.ai->assistLeft = 0.0f;
            v.ai->fleeLeft   = 0.0f;
        }
    }

    // A stunned or hard-CC guard drops its rush and stands. False while stunned.
    bool AiSystem::tickStun(HunterTick& t, HunterStep& s)
    {
        const Entity e = s.e;
        View& v = s.v;
        Combat::StatusEffectComponent* stCc = s.stCc;

        if (v.hit->hit.stunned() || (stCc && stCc->hasHardCc()))
        {
            if (v.ai->rushWindup > 0.0f || v.ai->rushLeft > 0.0f)
            {
                v.ai->rushWindup = 0.0f;
                v.ai->rushLeft   = 0.0f;
                v.ai->rushAttack = -1;
                if (m_jumpAttackToken.valid() && m_jumpAttackToken.id() == e.id())
                    m_jumpAttackToken = {};
            }
            s.stampPlanarVelocity();
            return false;
        }
        return true;
    }

    // Faces a standoff target, resolves the leaf and attack pattern, and runs the melee wind-up. False during the wind-up.
    bool AiSystem::tickMeleeWindup(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        const float dt = t.dt;
        const Math::AABox3f* cubes = t.cubes;
        const int cubeCount = t.cubeCount;
        const Math::Sphere3f* spheres = t.spheres;
        const int sphereCount = t.sphereCount;
        const Entity player = t.player;
        const Vector3f playerPos = t.playerPos;
        View& v = s.v;
        float& dx = s.dx;
        float& dz = s.dz;
        float& distSq = s.distSq;
        bool& standoff = s.standoff;
        bool& guard = s.guard;
        AI::Leaf& leaf = s.leaf;
        float& horiz = s.horiz;
        const AI::AttackPattern*& pattern = s.pattern;

        if (standoff && !guard)
        {
            Vector3f to{ -dx, 0.0f, -dz };
            if (to.MagnitudeSqrd() > 1.0e-6f)
            {
                to.Normalize();
                v.ai->forward = to;
            }
        }

        leaf = v.brain->brain->leaf();
        horiz = sqrtf(distSq);
        pattern = attackPatternFor(world, v.e);
        if (v.ai->meleeWindup > 0.0f)
        {
            v.ai->meleeWindup -= dt;
            Vector3f face{ playerPos.x - v.xf->position.x, 0.0f, playerPos.z - v.xf->position.z };
            if (face.MagnitudeSqrd() > kLookEps)
            {
                face.Normalize();
                v.ai->forward = face;
            }
            if (v.ai->meleeWindup <= 0.0f && pattern)
                releaseMelee(world, v, *pattern, player, playerPos, cubes, cubeCount, spheres, sphereCount);
            s.stampPlanarVelocity();
            return false;
        }
        return true;
    }

    // Attack clocks, pacing, and the duel token and lunge decision.
    void AiSystem::tickDuel(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        const float dt = t.dt;
        const bool playerAlive = t.playerAlive;
        const Entity e = s.e;
        View& v = s.v;
        Combat::JumpAttack* jump = s.jump;
        const EntityCombat& agentCombat = *s.agentCombat;
        bool& sees = s.sees;
        AI::Leaf& leaf = s.leaf;
        float& horiz = s.horiz;
        const AI::AttackPattern*& pattern = s.pattern;
        bool& pacing = s.pacing;
        bool& jumpBusy = s.jumpBusy;
        float& duelRing = s.duelRing;
        bool& duelist = s.duelist;
        bool& lunging = s.lunging;

        if (pattern)
        {
            v.ai->attackGap = v.ai->attackGap > dt ? v.ai->attackGap - dt : 0.0f;
            v.ai->attackPause = v.ai->attackPause > dt ? v.ai->attackPause - dt : 0.0f;
            v.ai->repositionLeft = v.ai->repositionLeft > dt ? v.ai->repositionLeft - dt : 0.0f;
        }
        pacing = pattern && !AI::attackClockReady(AI::AttackClock{ v.ai->attackGap, v.ai->attackPause, v.ai->repositionLeft, v.ai->attackChain, v.ai->lastAttack, v.ai->preferOtherAttack }, m_packAttackGap);
        jumpBusy = jump && jump->busy();

        const float duelEngage = agentCombat.duelEngage;
        duelRing   = agentCombat.duelRing;
        duelist = pattern && !entityIsWolf(world, e) && leaf == AI::Leaf::Chase && sees && playerAlive && horiz < duelEngage;
        if (duelist && !v.ai->inDuel)
            v.ai->circleLeft = duelPauseSeconds(world, e, agentCombat);
        v.ai->inDuel = duelist;
        if (v.ai->circleLeft > 0.0f)
            v.ai->circleLeft -= dt;
        if (m_duelToken.id() == e.id() && !duelist)
            m_duelToken = {};
        if (m_duelToken.valid())
        {
            const HealthComponent* holder = world.alive(m_duelToken) ? world.get<HealthComponent>(m_duelToken) : nullptr;
            if (!holder || !holder->health.alive())
                m_duelToken = {};
        }
        lunging = false;
        if (duelist && !pacing && v.ai->circleLeft <= 0.0f)
        {
            if (!m_duelToken.valid())
                m_duelToken = e;
            lunging = m_duelToken.id() == e.id();
        }
    }

    // Wolf approach, attack pick, rush and jump starts. False while a jump attack is busy.
    bool AiSystem::tickAttackChoice(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        const float dt = t.dt;
        const Vector3f playerPos = t.playerPos;
        const Vector3f playerForward = t.playerForward;
        const bool playerAlive = t.playerAlive;
        const Entity e = s.e;
        View& v = s.v;
        Combat::JumpAttack* jump = s.jump;
        const EntityCombat& agentCombat = *s.agentCombat;
        bool& standoff = s.standoff;
        bool& sees = s.sees;
        AI::Leaf& leaf = s.leaf;
        float& horiz = s.horiz;
        const AI::AttackPattern*& pattern = s.pattern;
        bool& pacing = s.pacing;
        bool& jumpBusy = s.jumpBusy;
        bool& duelist = s.duelist;
        bool& lunging = s.lunging;
        bool& wolfCircling = s.wolfCircling;

        updateWolfApproach(world, v, leaf, sees, playerAlive, standoff, playerPos, playerForward, horiz, dt);
        // BackOff and Flank hold the bite until the wolf has reached its side. A notice inside pounce range must not leap straight in.
        wolfCircling = v.ai->stalk == AI::WolfStalk::BackOff || v.ai->stalk == AI::WolfStalk::Flank;
        float jumpMin = 4.0f;
        float jumpMax = 9.0f;
        hunterJumpRanges(pattern, jumpMin, jumpMax);
        const bool wantJump = !m_playerSwimming && !pattern && !wolfCircling && (leaf == AI::Leaf::Chase || leaf == AI::Leaf::Assist) && sees && horiz >= jumpMin && horiz <= jumpMax;
        bool inRushBand = false;
        if (pattern)
        {
            for (const AI::AttackMove& move : pattern->attacks)
            {
                if (move.kind == AI::AttackKind::Rush && horiz >= move.minRange && horiz <= move.maxRange)
                    inRushBand = true;
            }
        }
        const bool closing = leaf == AI::Leaf::Chase || leaf == AI::Leaf::Assist;
        if (!inRushBand || !closing || !sees)
            v.ai->approachClose = false;
        if (pattern && !wolfCircling && closing && sees && !pacing && !jumpBusy && (!duelist || lunging))
        {
            const int attackIndex = AI::pickAttack(*pattern, horiz, v.ai->preferOtherAttack, v.ai->lastAttack);
            if (attackIndex >= 0)
            {
                const AI::AttackMove& move = pattern->attacks[static_cast<size_t>(attackIndex)];
                bool started = false;
                if (move.kind == AI::AttackKind::Jump)
                {
                    if (jump && beginJumpTelegraph(t, v, *jump))
                        started = true;
                }
                else if (move.kind == AI::AttackKind::Rush)
                {
                    if (!v.ai->approachClose && !packTokenBusy(world, e))
                    {
                        const uint32_t key = v.ai->approachSalt ^ (static_cast<uint32_t>(e.id()) * 0x9E3779B9u);
                        uint32_t       salt = v.ai->approachSalt * 1664525u + 1013904223u;
                        if (salt == 0u)
                            salt = 1u;
                        v.ai->approachSalt = salt;
                        if (AI::approachKeepsClosing(move.closeChance, AI::approachRoll(key)))
                            v.ai->approachClose = true;
                        else
                        {
                            v.ai->rushAttack    = attackIndex;
                            v.ai->rushWindup    = move.windup;
                            v.ai->rushLeft      = move.windup > 0.0f ? 0.0f : (move.rushSeconds > 0.0f ? move.rushSeconds : 0.05f);
                            v.ai->approachClose = false;
                            v.path->path.points.clear();
                            v.path->waypoint    = 0;
                            m_jumpAttackToken   = e;
                            started             = true;
                            DE_LOG_INFO(LogCategory::AI, "Hunter: rush");
                        }
                    }
                }
                else if (!packTokenBusy(world, e) || m_jumpAttackToken.id() == e.id())
                {
                    v.ai->meleeWindup = move.windup > 0.0f ? move.windup : 0.05f;
                    v.ai->meleeAttack = attackIndex;
                    v.path->path.points.clear();
                    v.path->waypoint = 0;
                    started = true;
                    if (m_hunterCueFn)
                        m_hunterCueFn(m_hunterCueUser, e, "grunt");
                }
                if (started)
                {
                    const int chainBefore = v.ai->attackChain;
                    commitAttack(*v.ai, *pattern, attackIndex, v.xf->position, playerPos);
                    if (const AI::MotiveComponent* attackMotive = world.get<AI::MotiveComponent>(e))
                    {
                        if (attackMotive->last.apply)
                        {
                            v.ai->attackGap *= attackMotive->last.attackGapMul;
                            const bool wrapped = v.ai->attackChain == 0 && chainBefore + 1 >= pattern->chainCount;
                            if (wrapped && pattern->afterChain != AI::AttackAfterChain::Reposition)
                                v.ai->attackPause *= attackMotive->last.attackPauseMul;
                        }
                    }
                    if (m_duelToken.id() == e.id())
                    {
                        m_duelToken      = {};
                        v.ai->circleLeft = duelPauseSeconds(world, e, agentCombat);
                        if (AI::aiClockPhase(m_time, 3.7, 0.0, 1.0) < 0.5f)
                            v.ai->circleDir = -v.ai->circleDir;
                    }
                }
            }
        }
        else if (wantJump)
        {
            if (!jump)
                DE_LOG_WARN(LogCategory::AI, "Hunter: jump attack wanted but JumpAttackComponent missing");
            else
                beginJumpTelegraph(t, v, *jump);
        }

        if (jump && jump->busy())
        {
            s.stampPlanarVelocity();
            return false;
        }
        return true;
    }

    // Ground contact and the walk, run and paced planar speeds.
    void AiSystem::computeMoveSpeeds(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        const float dt = t.dt;
        const Entity e = s.e;
        View& v = s.v;
        Combat::StatusEffectComponent* stCc = s.stCc;
        AI::Leaf& leaf = s.leaf;
        bool& lunging = s.lunging;
        Terrain::GroundContact& ground = s.ground;
        float& walk = s.walk;
        float& run = s.run;
        float& accel = s.accel;
        float& pace = s.pace;
        float& speed = s.speed;
        float& currentPlanar = s.currentPlanar;
        float& paced = s.paced;

        const bool  sprint = leaf == AI::Leaf::Assist || leaf == AI::Leaf::Flee || v.ai->assistLeft > 0.0f;
        ground = m_ground ? m_ground->at(m_groundHeight, m_groundSplat, v.xf->position.x, v.xf->position.z) : Terrain::GroundContact{};
        float runS = 1.0f;
        if (const SkillComponent* sk = world.get<SkillComponent>(e))
            runS = skillScalar(SkillId::Run, SkillScalar::RunScale, sk->level(SkillId::Run));
        // Per-type speeds come from entities/*.entity.movement.json. Pack speeds remain the fallback.
        walk   = v.ai->authoredMove ? v.ai->walkSpeed : m_pack.walkSpeed;
        run    = v.ai->authoredMove ? v.ai->runSpeed : m_pack.sprintSpeed;
        accel  = v.ai->authoredMove ? v.ai->acceleration : m_pack.acceleration;
        pace = (stCc ? stCc->moveSpeedScale() : 1.0f) * ground.moveSpeed * runS;
        if (const Combat::HitVolumesComponent* volumes = world.get<Combat::HitVolumesComponent>(e))
            pace = Combat::hitVolumesSpeedScale(volumes, pace);
        speed  = ((sprint || lunging) ? run : walk) * pace;
        currentPlanar = std::sqrt(v.ai->planarVelocity.x * v.ai->planarVelocity.x + v.ai->planarVelocity.z * v.ai->planarVelocity.z);
        paced = approachSpeed(currentPlanar, speed, accel, dt);
    }

    // Runs a rush wind-up or dash. False while rushing.
    bool AiSystem::tickRush(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        Terrain::TerrainGrid& terrain = t.terrain;
        const float dt = t.dt;
        const Math::AABox3f* cubes = t.cubes;
        const int cubeCount = t.cubeCount;
        const Math::Sphere3f* spheres = t.spheres;
        const int sphereCount = t.sphereCount;
        const Entity player = t.player;
        const bool playerInWater = t.playerInWater;
        const Vector3f playerPos = t.playerPos;
        const bool playerAlive = t.playerAlive;
        const Entity e = s.e;
        View& v = s.v;
        AI::Leaf& leaf = s.leaf;
        const AI::AttackPattern*& pattern = s.pattern;
        float& run = s.run;
        float& pace = s.pace;

        if (v.ai->rushWindup > 0.0f || v.ai->rushLeft > 0.0f)
        {
            const bool haveMove = pattern && v.ai->rushAttack >= 0 && v.ai->rushAttack < static_cast<int>(pattern->attacks.size());
            const AI::AttackMove* rushMove = haveMove ? &pattern->attacks[static_cast<size_t>(v.ai->rushAttack)] : nullptr;
            auto endRush = [&]() {
                v.ai->rushWindup = 0.0f;
                v.ai->rushLeft   = 0.0f;
                v.ai->rushAttack = -1;
                if (m_jumpAttackToken.valid() && m_jumpAttackToken.id() == e.id())
                    m_jumpAttackToken = {};
            };
            Vector3f face{ playerPos.x - v.xf->position.x, 0.0f, playerPos.z - v.xf->position.z };
            if (face.MagnitudeSqrd() > kLookEps)
            {
                face.Normalize();
                v.ai->forward = face;
            }
            const bool lost = !rushMove || !playerAlive || playerInWater || m_playerSwimming || leaf == AI::Leaf::Flee;
            if (lost)
                endRush();
            else if (v.ai->rushWindup > 0.0f)
            {
                v.ai->rushWindup -= dt;
                if (v.ai->rushWindup <= 0.0f)
                {
                    v.ai->rushWindup = 0.0f;
                    v.ai->rushLeft   = rushMove->rushSeconds > 0.0f ? rushMove->rushSeconds : 0.05f;
                }
            }
            else
            {
                v.ai->rushLeft -= dt;
                const float    rushSpeed = (rushMove->rushSpeed > 0.0f ? rushMove->rushSpeed : run) * pace;
                const Vector3f before    = v.xf->position;
                seekToward(world, v, dt, terrain, rushSpeed, playerPos.x, playerPos.z);
                sweepSolids(v.xf->position, before, cubes, cubeCount, spheres, sphereCount, v.ai->slideMinWallXZ);
                const float rdx  = playerPos.x - v.xf->position.x;
                const float rdz  = playerPos.z - v.xf->position.z;
                const float dist = std::sqrt(rdx * rdx + rdz * rdz);
                if (dist <= rushMove->contactRange)
                {
                    v.ai->meleeAttack = v.ai->rushAttack;
                    releaseMelee(world, v, *pattern, player, playerPos, cubes, cubeCount, spheres, sphereCount);
                    if (m_hunterCueFn)
                        m_hunterCueFn(m_hunterCueUser, e, "pounce");
                    endRush();
                }
                else if (v.ai->rushLeft <= 0.0f)
                    endRush();
            }
            s.stampPlanarVelocity();
            return false;
        }
        return true;
    }

    // Lure search walking, guard patrol movement and duel circling. False when one of them moved the guard.
    bool AiSystem::tickSpecialMoves(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        Terrain::TerrainGrid& terrain = t.terrain;
        const float dt = t.dt;
        const Vector3f playerPos = t.playerPos;
        View& v = s.v;
        bool& guard = s.guard;
        AI::Leaf& leaf = s.leaf;
        float& duelRing = s.duelRing;
        bool& duelist = s.duelist;
        bool& lunging = s.lunging;
        Terrain::GroundContact& ground = s.ground;
        float& walk = s.walk;
        float& accel = s.accel;
        float& pace = s.pace;
        float& speed = s.speed;
        float& currentPlanar = s.currentPlanar;

        if (v.ai->lureSearch)
        {
            const float lureSpeed = approachSpeed(currentPlanar, walk * pace, accel, dt);
            moveLureSearch(world, v, dt, terrain, lureSpeed);
            s.stampPlanarVelocity();
            return false;
        }
        if (guard && leaf != AI::Leaf::Chase && leaf != AI::Leaf::Assist && leaf != AI::Leaf::Flee)
        {
            guardMove(world, v, dt, terrain, speed, (ground.cue && ground.cue[0]) ? ground.cue : "step");
            s.stampPlanarVelocity();
            return false;
        }

        if (duelist && !lunging)
        {
            Vector3f away{ v.xf->position.x - playerPos.x, 0.0f, v.xf->position.z - playerPos.z };
            if (away.MagnitudeSqrd() < 1.0e-4f)
                away = -v.ai->forward;
            away.y = 0.0f;
            away.Normalize();
            const Vector3f side{ -away.z * v.ai->circleDir, 0.0f, away.x * v.ai->circleDir };
            const Vector3f dest = playerPos + away * duelRing + side * 2.0f;
            seekToward(world, v, dt, terrain, approachSpeed(currentPlanar, speed * 0.35f, accel, dt), dest.x, dest.z);
            v.ai->forward = flattenDir(Vector3f{ playerPos.x - v.xf->position.x, 0.0f, playerPos.z - v.xf->position.z }, v.ai->forward);
            v.path->path.points.clear();
            v.path->waypoint = 0;
            s.stampPlanarVelocity();
            return false;
        }
        return true;
    }

    // Picks the move goal for the current leaf and repaths when due. False for a standoff.
    bool AiSystem::chooseDestination(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        const float dt = t.dt;
        const Vector3f playerPos = t.playerPos;
        const Vector3f playerForward = t.playerForward;
        View& v = s.v;
        const EntityCombat& agentCombat = *s.agentCombat;
        bool& standoff = s.standoff;
        AI::Leaf& leaf = s.leaf;
        bool& wolfCircling = s.wolfCircling;
        float& aimX = s.aimX;
        float& aimZ = s.aimZ;

        aimX   = playerPos.x;
        aimZ   = playerPos.z;
        if (wolfCircling)
            wolfApproachDest(v, playerPos, playerForward, aimX, aimZ);

        if (leaf == AI::Leaf::Flee)
        {
            const bool arrived = v.path->path.points.empty() || v.path->waypoint >= static_cast<int>(v.path->path.points.size());
            if (arrived)
            {
                if (pickFleeDest(world, v, playerPos))
                    repath(world, v, v.ai->wanderDest.x, v.ai->wanderDest.z);
            }
            else if (m_time >= v.path->repathAt)
                repath(world, v, v.ai->wanderDest.x, v.ai->wanderDest.z);
        }
        else if ((leaf == AI::Leaf::Chase || leaf == AI::Leaf::Memory || leaf == AI::Leaf::Assist) && standoff)
        {
            s.stampPlanarVelocity();
            return false;
        }
        else if (leaf == AI::Leaf::Wander)
        {
            PatrolComponent* patrol = world.get<PatrolComponent>(v.e);
            const bool onPatrol = patrol && !patrol->points.empty();
            if (onPatrol)
            {
                const int count = static_cast<int>(patrol->points.size());
                if (patrol->next < 0 || patrol->next >= count)
                    patrol->next = 0;
                if (patrol->waitLeft > 0.0f)
                    patrol->waitLeft -= dt;
                else
                {
                    const Vector3f& goal = patrol->points[static_cast<size_t>(patrol->next)];
                    const float pdx = goal.x - v.xf->position.x;
                    const float pdz = goal.z - v.xf->position.z;
                    if (pdx * pdx + pdz * pdz < 1.0f)
                    {
                        patrol->waitLeft = agentCombat.patrolWait;
                        patrol->next = (patrol->next + 1) % count;
                    }
                    else
                    {
                        v.ai->wanderDest = Vector3f{ goal.x, 0.0f, goal.z };
                        const bool arrived = v.path->path.points.empty() || v.path->waypoint >= static_cast<int>(v.path->path.points.size());
                        if (arrived || m_time >= v.path->repathAt)
                            repath(world, v, goal.x, goal.z);
                    }
                }
            }
            else
            {
                const bool arrived = v.path->path.points.empty() || v.path->waypoint >= static_cast<int>(v.path->path.points.size());
                if (arrived)
                {
                    if (pickWanderDest(world, v))
                        repath(world, v, v.ai->wanderDest.x, v.ai->wanderDest.z);
                }
                else if (m_time >= v.path->repathAt)
                    repath(world, v, v.ai->wanderDest.x, v.ai->wanderDest.z);
            }
        }
        else if (leaf == AI::Leaf::Chase)
        {
            if (m_time >= v.path->repathAt)
                repath(world, v, aimX, aimZ);
        }
        else if (leaf == AI::Leaf::Assist)
        {
            if (m_time >= v.path->repathAt)
                repath(world, v, v.ai->helpPos.x, v.ai->helpPos.z);
        }
        return true;
    }

    // Follows the path, falls back to seeking, then updates facing, run XP, footsteps and planar velocity.
    void AiSystem::moveAndFace(HunterTick& t, HunterStep& s)
    {
        World& world = t.world;
        Terrain::TerrainGrid& terrain = t.terrain;
        const float dt = t.dt;
        const Vector3f playerPos = t.playerPos;
        const bool playerAlive = t.playerAlive;
        const Entity e = s.e;
        View& v = s.v;
        Combat::JumpAttack* jump = s.jump;
        AI::Leaf& leaf = s.leaf;
        bool& wolfCircling = s.wolfCircling;
        Terrain::GroundContact& ground = s.ground;
        float& paced = s.paced;
        float& aimX = s.aimX;
        float& aimZ = s.aimZ;

        const Vector3f before = v.xf->position;
        const bool     holding = v.ai->attackPause > 0.0f;
        if (v.ai->repositionLeft > 0.0f)
        {
            seekToward(world, v, dt, terrain, paced, v.ai->repositionDest.x, v.ai->repositionDest.z);
            const float rdx = v.ai->repositionDest.x - v.xf->position.x;
            const float rdz = v.ai->repositionDest.z - v.xf->position.z;
            if (rdx * rdx + rdz * rdz < 0.36f)
                v.ai->repositionLeft = 0.0f;
        }
        else if (!holding)
            follow(world, v, dt, terrain, paced);
        Vector3f move{ v.xf->position.x - before.x, 0.0f, v.xf->position.z - before.z };
        if (move.MagnitudeSqrd() < 1.0e-8f && !holding && v.ai->repositionLeft <= 0.0f)
        {
            if (leaf == AI::Leaf::Chase && playerAlive)
                seekToward(world, v, dt, terrain, paced, aimX, aimZ);
            else if (leaf == AI::Leaf::Assist)
                seekToward(world, v, dt, terrain, paced, v.ai->helpPos.x, v.ai->helpPos.z);
            else if (leaf == AI::Leaf::Memory && v.ai->hasLastSeen)
                seekToward(world, v, dt, terrain, paced, wolfCircling ? aimX : v.ai->lastSeen.x, wolfCircling ? aimZ : v.ai->lastSeen.z);
            else if (leaf == AI::Leaf::Wander && !m_walk.valid())
            {
                Vector3f toW{ v.ai->wanderDest.x - v.xf->position.x, 0.0f, v.ai->wanderDest.z - v.xf->position.z };
                if (toW.MagnitudeSqrd() < 1.0f)
                {
                    v.ai->wanderDest.x = v.xf->position.x + (((AI::aiClockTicks(m_time, 17.0) & 1u) != 0u) ? 8.0f : -8.0f);
                    v.ai->wanderDest.z = v.xf->position.z + (((AI::aiClockTicks(m_time, 13.0) & 1u) != 0u) ? 6.0f : -6.0f);
                }
                seekToward(world, v, dt, terrain, paced, v.ai->wanderDest.x, v.ai->wanderDest.z);
            }
            else if (leaf == AI::Leaf::Wander)
            {
                if (const PatrolComponent* patrol = world.get<PatrolComponent>(v.e); patrol && !patrol->points.empty() && patrol->waitLeft <= 0.0f)
                {
                    const int count = static_cast<int>(patrol->points.size());
                    const int index = (patrol->next >= 0 && patrol->next < count) ? patrol->next : 0;
                    const Vector3f& goal = patrol->points[static_cast<size_t>(index)];
                    seekToward(world, v, dt, terrain, paced, goal.x, goal.z);
                }
            }
            move = Vector3f{ v.xf->position.x - before.x, 0.0f, v.xf->position.z - before.z };
        }
        const float traveled = move.Magnitude();
        if (SkillComponent* sk = world.get<SkillComponent>(e))
        {
            const bool qualifyingMove = (leaf == AI::Leaf::Chase || leaf == AI::Leaf::Assist || leaf == AI::Leaf::Flee) && !(jump && jump->busy());
            noteNpcRunXp(*sk, qualifyingMove, traveled);
        }
        if (move.MagnitudeSqrd() > 1.0e-6f)
        {
            move.Normalize();
            Vector3f face = move;
            if (leaf == AI::Leaf::Chase || leaf == AI::Leaf::Assist || leaf == AI::Leaf::Memory)
            {
                Vector3f to = move;
                if (leaf == AI::Leaf::Assist)
                    to = Vector3f{ v.ai->helpPos.x - v.xf->position.x, 0.0f, v.ai->helpPos.z - v.xf->position.z };
                else if (leaf == AI::Leaf::Chase && playerAlive)
                    to = Vector3f{ playerPos.x - v.xf->position.x, 0.0f, playerPos.z - v.xf->position.z };
                else if (leaf == AI::Leaf::Memory && v.ai->hasLastSeen)
                    to = Vector3f{ v.ai->lastSeen.x - v.xf->position.x, 0.0f, v.ai->lastSeen.z - v.xf->position.z };
                face = flattenDir(to, move);
            }
            v.ai->forward = face;
        }
        const float stepSpeed = traveled / Math::Max(dt, 1.0e-4f);
        if (stepSpeed > 2.0f && m_hunterCueFn)
        {
            v.ai->footstepAcc += dt * stepSpeed * 0.35f;
            if (v.ai->footstepAcc >= 1.0f)
            {
                v.ai->footstepAcc = 0.0f;
                const char* cue = (ground.cue && ground.cue[0]) ? ground.cue : "step";
                m_hunterCueFn(m_hunterCueUser, e, cue);
            }
        }
        else
            v.ai->footstepAcc = 0.0f;
        s.stampPlanarVelocity();
    }

    void AiSystem::tickHunter(HunterTick& t, Entity e)
    {
        HunterStep s{};
        s.e = e;
        if (!beginHunterStep(t, s))
            return;
        if (!tickJumpAttack(t, s))
            return;
        tickHitReaction(t, s);
        senseTarget(t, s);
        tickGuardAwareness(t, s);
        applySenses(t, s);
        tickSearchTimers(t, s);
        tickBrain(t, s);
        if (!tickStun(t, s))
            return;
        if (!tickMeleeWindup(t, s))
            return;
        tickDuel(t, s);
        if (!tickAttackChoice(t, s))
            return;
        computeMoveSpeeds(t, s);
        if (!tickRush(t, s))
            return;
        if (!tickSpecialMoves(t, s))
            return;
        if (!chooseDestination(t, s))
            return;
        moveAndFace(t, s);
    }

    void AiSystem::finishHunterTick(HunterTick& t)
    {
        m_playerExposure = t.sysExposure;
        m_playerMotion   = t.sysMotion;
        m_playerDepth    = t.sysDepth;
        m_playerSwimming = t.sysSwimming;
        dispatchSpotRadios(t.world, t.dt);
        noticeMissing(t.world);
        m_noises.clear();
    }

    bool AiSystem::applyHunterDamage(World& world, Entity e, float amount)
    {
        bool       killed  = false;
        const bool damaged = damageEntity(world, e, amount, &killed);
        if (damaged || killed)
        {
            if (AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(e))
            {
                const HealthComponent* hp    = world.get<HealthComponent>(e);
                const float            maxHp = hp ? hp->health.maxHp() : 0.0f;
                if (maxHp > 0.0f)
                    noteMotive(*motive, AI::AppraisalKind::Damage, Math::Clamp(amount / maxHp, 0.15f, 1.0f), 0, false);
            }
        }
        if (killed)
            noteHunterDown(world, e);
        return damaged;
    }

    void AiSystem::noteHunterDown(World& world, Entity e)
    {
        if (AiAgentComponent* ai = world.get<AiAgentComponent>(e))
            ai->deadFor = 0.0f;
        if (PathAgentComponent* path = world.get<PathAgentComponent>(e))
        {
            path->path.points.clear();
            path->waypoint = 0;
        }
        if (HitReactionComponent* hit = world.get<HitReactionComponent>(e))
        {
            hit->hit.reset();
            if (Combat::HitVolumesComponent* volumes = world.get<Combat::HitVolumesComponent>(e))
                Combat::clearHitPartState(*volumes);
        }
        if (JumpAttackComponent* jac = world.get<JumpAttackComponent>(e))
        {
            if (jac->jump.busy())
                DE_LOG_INFO(LogCategory::AI, "Hunter: jump death-cancel");
        }
        cancelJumpAndToken(world, e, false);
        DE_LOG_INFO(LogCategory::AI, "Hunter down");
    }

    void AiSystem::addNoise(const Vector3f& pos, float range, float loudness, EntityID source, Audio::StimulusKind kind, const Vector3f& aim)
    {
        if (range <= 0.0f || loudness <= 0.0f)
            return;
        Noise n;
        n.pos      = pos;
        n.range    = range;
        n.loudness = loudness;
        n.source   = source;
        n.kind     = kind;
        n.aim      = aim;
        constexpr size_t kMaxNoises = 32;
        if (m_noises.size() < kMaxNoises)
        {
            m_noises.push_back(n);
            return;
        }
        size_t quiet = 0;
        for (size_t i = 1; i < m_noises.size(); ++i)
        {
            if (m_noises[i].loudness < m_noises[quiet].loudness)
                quiet = i;
        }
        if (loudness > m_noises[quiet].loudness)
        {
            m_noises[quiet] = n;
            return;
        }
        if (kind == Audio::StimulusKind::Weapon || kind == Audio::StimulusKind::Impact || kind == Audio::StimulusKind::Voice)
            DE_LOG_WARN(LogCategory::AI, "Noise: cap 32 dropped kind {} loudness {}", static_cast<unsigned>(kind), loudness);
    }

    void AiSystem::forceAlert(World& world, Entity e, const Vector3f& attackerPos)
    {
        AiAgentComponent*         ai = world.get<AiAgentComponent>(e);
        const TransformComponent* xf = world.get<TransformComponent>(e);
        if (!ai || !xf || entityIsWolf(world, e))
            return;
        const bool already = ai->aware.alertness == AI::Alertness::Alert;
        AI::forceAlert(ai->aware, attackerPos);
        if (!already)
            shoutAlert(world, e, xf->position, attackerPos);
    }

    bool AiSystem::teammates(uint32_t squadA, const Vector3f& a, uint32_t squadB, const Vector3f& b) const
    {
        if (squadA != 0 && squadA == squadB)
            return true;
        return withinAlertShare(a, b, m_aware.alertShareRadius);
    }

    void AiSystem::noticeMissing(World& world)
    {
        const EntityCombat& missing = combatProfileForId("core:hunter");
        for (Entity down : m_scratch)
        {
            AiAgentComponent*      dai = world.get<AiAgentComponent>(down);
            const HealthComponent* dhp = dai ? world.get<HealthComponent>(down) : nullptr;
            if (!dhp || dhp->health.alive() || dai->missingReported || dai->bodyFound || dai->deadFor < missing.missingSeconds || entityIsWolf(world, down))
                continue;
            Entity best{};
            float  bestD = missing.missingRange * missing.missingRange;
            for (Entity mate : m_scratch)
            {
                AiAgentComponent*         mai = mate.id() != down.id() ? world.get<AiAgentComponent>(mate) : nullptr;
                const TransformComponent* mxf = mai ? world.get<TransformComponent>(mate) : nullptr;
                const HealthComponent*    mhp = mai ? world.get<HealthComponent>(mate) : nullptr;
                if (!mxf || !mhp || !mhp->health.alive() || entityIsWolf(world, mate) || mai->aware.alertness == AI::Alertness::Alert)
                    continue;
                const bool  squadMate = dai->squad != 0 && mai->squad == dai->squad;
                const float d         = (mxf->position - dai->lastAlivePos).MagnitudeSqrd();
                if (squadMate)
                {
                    if (!best.valid() || world.get<AiAgentComponent>(best)->squad != dai->squad || d < bestD)
                    {
                        best  = mate;
                        bestD = d;
                    }
                }
                else if ((!best.valid() || world.get<AiAgentComponent>(best)->squad != dai->squad) && d < bestD)
                {
                    best  = mate;
                    bestD = d;
                }
            }
            if (!best.valid())
                continue;
            dai->missingReported = true;
            AiAgentComponent* mai = world.get<AiAgentComponent>(best);
            AI::alertToInvestigate(mai->aware, dai->lastAlivePos);
            mai->aware.wary    = true;
            mai->reportMissing = true;
            // Squad id 0 is not a squad. The pulse is the report, not horror.
            if (mai->squad != 0)
            {
                if (AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(best))
                    AI::noteSquadPulse(motive->needs.squad, kMissingSquadPulse);
            }
            DE_LOG_INFO(LogCategory::AI, "Guard {}: noticed guard {} is missing", best.id(), down.id());
        }
    }

    void AiSystem::shareSuspicion(World& world, Entity caller, const Vector3f& where, float range)
    {
        const AiAgentComponent* cai = world.get<AiAgentComponent>(caller);
        if (!cai || cai->squad == 0)
            return;
        for (Entity other : m_scratch)
        {
            AiAgentComponent*      oai = other.id() != caller.id() ? world.get<AiAgentComponent>(other) : nullptr;
            const HealthComponent* ohp = oai ? world.get<HealthComponent>(other) : nullptr;
            if (!ohp || !ohp->health.alive() || oai->squad != cai->squad || oai->aware.alertness != AI::Alertness::Calm)
                continue;
            if (range > 0.0f)
            {
                if (entityIsWolf(world, other))
                    continue;
                const TransformComponent* oxf = world.get<TransformComponent>(other);
                if (!oxf)
                    continue;
                const float dx = oxf->position.x - where.x;
                const float dz = oxf->position.z - where.z;
                if (dx * dx + dz * dz > range * range)
                    continue;
            }
            AI::alertToInvestigate(oai->aware, where);
        }
    }

    void AiSystem::queueSpotRadio(Entity caller, const Vector3f& callerPos, const Vector3f& where)
    {
        for (const RadioCall& call : m_radios)
        {
            if (call.caller.id() == caller.id())
                return;
        }
        if (m_radios.size() >= 16)
            return;
        m_radios.push_back(RadioCall{ caller, callerPos, where, kSquadRadioDelay });
    }

    void AiSystem::dispatchSpotRadios(World& world, float dt)
    {
        size_t i = 0;
        while (i < m_radios.size())
        {
            RadioCall& call = m_radios[i];
            call.left -= dt;
            if (call.left > 0.0f)
            {
                ++i;
                continue;
            }
            const RadioCall due = call;
            m_radios[i] = m_radios.back();
            m_radios.pop_back();
            if (world.alive(due.caller))
                shoutAlert(world, due.caller, due.callerPos, due.where);
        }
    }

    void AiSystem::shoutAlert(World& world, Entity caller, const Vector3f& callerPos, const Vector3f& playerPos)
    {
        int                     called = 0;
        const AiAgentComponent* cai    = world.get<AiAgentComponent>(caller);
        const uint32_t          squad  = cai ? cai->squad : 0u;
        for (Entity other : m_scratch)
        {
            AiAgentComponent*         oai = other.id() != caller.id() ? world.get<AiAgentComponent>(other) : nullptr;
            const TransformComponent* oxf = oai ? world.get<TransformComponent>(other) : nullptr;
            const HealthComponent*    ohp = oai ? world.get<HealthComponent>(other) : nullptr;
            if (!oxf || !ohp || !ohp->health.alive() || entityIsWolf(world, other) || !teammates(squad, callerPos, oai->squad, oxf->position))
                continue;
            // Already-Alert mates were not forced by this shout, and the caller is not flagged.
            if (oai->aware.alertness != AI::Alertness::Alert)
            {
                if (AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(other))
                {
                    if (!motive->shoutUnanswered)
                        motive->shoutAge = 0.0f;
                    motive->shoutUnanswered = true;
                }
                AI::forceAlert(oai->aware, playerPos);
                oai->aware.seesNow = false;
                ++called;
            }
        }
        if (called > 0)
            DE_LOG_INFO(LogCategory::AI, "Guard: shouted for help, {} guard(s) responding", called);
    }

    AiSystem::MeleeResponse AiSystem::respondToMelee(World& world, Entity e, const Vector3f& attackerPos)
    {
        AiAgentComponent*         ai = world.get<AiAgentComponent>(e);
        const TransformComponent* xf = world.get<TransformComponent>(e);
        if (!ai || !xf || entityIsWolf(world, e))
            return MeleeResponse::Stagger;

        auto counter = [&]() {
            ai->circleLeft = 0.0f;
            ai->attackGap  = Math::Min(ai->attackGap, 0.2f);
            if (!m_duelToken.valid())
                m_duelToken = e;
        };
        const Vector3f to     = flattenDir(Vector3f{ attackerPos.x - xf->position.x, 0.0f, attackerPos.z - xf->position.z }, ai->forward);
        const EntityCombat& combat = entityCombatProfile(world, e);
        const bool     facing = to.Dot(flattenDir(ai->forward, to)) > 0.5f;
        const float    roll   = AI::aiClockPhase(m_time, 5.13, static_cast<double>(e.id()) * 0.37, 1.0);
        const bool     leftArmDown = Combat::hitVolumesBlockHunterBlock(world.get<Combat::HitVolumesComponent>(e));
        if (!leftArmDown && facing && ai->meleeWindup <= 0.0f && (ai->guardLeft > 0.0f || roll < combat.blockChance))
        {
            ai->guardLeft = combat.guardMin;
            counter();
            return MeleeResponse::Blocked;
        }
        if (ai->meleeWindup > 0.0f && ai->meleeWindup < 0.25f)
            return MeleeResponse::Poise;

        if (ai->hitWindow <= 0.0f)
            ai->hitsTaken = 0;
        ai->hitsTaken += 1;
        ai->hitWindow = combat.guardWindow;
        if (ai->hitsTaken >= combat.poiseHits)
        {
            ai->hitsTaken = 0;
            ai->guardLeft = combat.guardMax;
            counter();
            return MeleeResponse::Poise;
        }
        interruptAttack(world, e, combat.guardRecover);
        return MeleeResponse::Stagger;
    }

    void AiSystem::interruptAttack(World& world, Entity e, float recover)
    {
        AiAgentComponent* ai = world.get<AiAgentComponent>(e);
        if (!ai)
            return;
        ai->meleeWindup    = 0.0f;
        ai->meleeAttack    = -1;
        ai->rushWindup     = 0.0f;
        ai->rushLeft       = 0.0f;
        ai->rushAttack     = -1;
        ai->approachClose  = false;
        ai->attackGap      = Math::Max(ai->attackGap, recover);
        if (m_jumpAttackToken.id() == e.id())
        {
            const JumpAttackComponent* jac = world.get<JumpAttackComponent>(e);
            if (!jac || !jac->jump.busy())
                m_jumpAttackToken = {};
        }
        if (m_duelToken.id() == e.id())
            m_duelToken = {};
    }

    void AiSystem::applyHunterHitReaction(World& world, Entity e, const Vector3f& hitDirection)
    {
        HealthComponent* hp = world.get<HealthComponent>(e);
        if (!hp || !hp->health.alive())
            return;
        if (const JumpAttackComponent* jac = world.get<JumpAttackComponent>(e))
        {
            if (jac->jump.inAirCommit())
                return;
        }
        if (HitReactionComponent* hit = world.get<HitReactionComponent>(e))
        {
            hit->hit.setSettings(m_hunterHit);
            hit->hit.apply(hitDirection);
        }
    }

    void AiSystem::onHunterAttacked(World& world, Entity victim, const Vector3f& playerPos)
    {
        const TransformComponent* srcXf = world.get<TransformComponent>(victim);
        if (!srcXf)
            return;
        const Vector3f src = srcXf->position;
        const float    r2  = m_pack.alertRange * m_pack.alertRange;
        collectHunters(world);
        for (Entity e : m_scratch)
        {
            if (e.id() == victim.id())
                continue;
            View v{};
            if (!bind(world, e, v) || !v.health->health.alive())
                continue;
            const float dx = v.xf->position.x - src.x;
            const float dz = v.xf->position.z - src.z;
            if (dx * dx + dz * dz > r2)
                continue;
            if (const AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(e))
            {
                if (motive->last.apply && !motive->last.assistNow)
                    continue;
            }
            beginAssist(v, playerPos);
            DE_LOG_INFO(LogCategory::AI, "Hunter alerted by attack");
        }
    }

    void AiSystem::onHunterKilled(World& world, Entity victim)
    {
        const TransformComponent* whereXf = world.get<TransformComponent>(victim);
        if (!whereXf)
            return;
        const Vector3f where = whereXf->position;
        collectHunters(world);
        for (Entity e : m_scratch)
        {
            if (e.id() == victim.id())
                continue;
            View v{};
            if (!bind(world, e, v) || !v.health->health.alive())
                continue;
            if (!hunterSeesPoint(world, v, where))
                continue;
            beginFlee(world, v);
            if (AI::MotiveComponent* motive = world.get<AI::MotiveComponent>(e))
            {
                AI::noteHorror(motive->horror, motive->horrorLatch, victim.id(), kHorrorKill);
                const AiAgentComponent* victimAi = world.get<AiAgentComponent>(victim);
                const bool              sameSquad = v.ai->squad != 0 && victimAi && victimAi->squad == v.ai->squad;
                noteMotive(*motive, AI::AppraisalKind::AllyDown, sameSquad ? 1.0f : 0.5f, victim.id(), sameSquad);
            }
            DE_LOG_INFO(LogCategory::AI, "Hunter fled after seeing a kill");
        }
    }

} // namespace Dark
