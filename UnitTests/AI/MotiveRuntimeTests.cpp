#include <gtest/gtest.h>

#include "AI/AiComponents.h"
#include "AI/AiSystem.h"
#include "AI/Awareness.h"
#include "AI/Motive.h"
#include "AI/MotiveSample.h"
#include "Assets/AssetManager.h"
#include "Audio/AudioSystem.h"
#include "Audio/SoundStimulus.h"
#include "Character/HealthComponent.h"
#include "Combat/CombatSystem.h"
#include "Combat/DamageEvent.h"
#include "Combat/DefenseComponent.h"
#include "Combat/HitPart.h"
#include "Combat/HitVolumes.h"
#include "Combat/PlayerMode.h"
#include "Combat/PoiseComponent.h"
#include "Combat/StatusEffectComponent.h"
#include "Combat/StatusId.h"
#include "Core/AssetPinTable.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/AABox3f.h"
#include "Math/MathHelper.h"
#include "Math/Vector3f.h"
#include "Play/PlaySession.h"
#include "Play/PlayerCombat.h"
#include "Terrain/HeightMap.h"
#include "Terrain/TerrainGrid.h"
#include "Weapons/Weapon.h"

#include <cmath>
#include <string>
#include <vector>

using namespace Dark;
using namespace Dark::Math;

namespace
{

    Terrain::HeightMap makeFlat(int samples, float y)
    {
        Terrain::HeightMap hm;
        EXPECT_TRUE(hm.create(static_cast<uint32_t>(samples), static_cast<uint32_t>(samples), 1.0f, 1.0f));
        hm.setOrigin(Vector3f{ 0.0f, 0.0f, 0.0f });
        for (int z = 0; z < samples; ++z)
        {
            for (int x = 0; x < samples; ++x)
                hm.setHeight(x, z, y);
        }
        return hm;
    }

    struct Yard
    {
        World                world;
        AssetManager         assets;
        AssetPinTable        pins;
        AiSystem             ai;
        Terrain::TerrainGrid terrain;

        bool setup(float bodyRange)
        {
            if (!terrain.createFromHeightMap(makeFlat(65, 0.0f), 64))
                return false;
            AI::WalkabilityDesc walk;
            walk.heightMap   = &terrain.coarse();
            walk.waterLevel  = -100.0f;
            walk.agentRadius = 0.8f;
            if (!ai.bake(walk))
                return false;
            AI::AwarenessSettings settings;
            settings.bodyRange = bodyRange;
            ai.setAwarenessSettings(settings);
            ai.setAwarenessEnabled(true);
            return ai.awarenessSettings().bodyRange == bodyRange;
        }

        Entity spawn(const Vector3f& pos, uint32_t squad, bool motive)
        {
            TransformComponent xf{};
            xf.position = pos;
            Entity e    = ai.spawnHunter(world, pins, assets, xf);
            if (!e.valid())
                return {};
            if (TransformComponent* live = world.get<TransformComponent>(e))
                live->position = pos;
            AiAgentComponent* agent = world.get<AiAgentComponent>(e);
            if (!agent)
                return {};
            agent->forward        = Vector3f{ 0.0f, 0.0f, 1.0f };
            agent->squad          = squad;
            agent->lastAlivePos   = pos;
            agent->bodyFound      = false;
            agent->aware          = {};
            agent->fleeLeft       = 0.0f;
            if (motive)
                ai.attachMotive(world, e);
            return e;
        }

        void tick(float dt, const AABox3f* cubes = nullptr, int cubeCount = 0)
        {
            ai.tickHunters(world, terrain, false, dt, Entity{}, cubes, cubeCount);
        }
    };

    void wound(World& world, Entity e)
    {
        HealthComponent* hp = world.get<HealthComponent>(e);
        ASSERT_NE(hp, nullptr);
        hp->health.restore(hp->health.maxHp() * 0.2f, 0.0f);
    }

    void kill(World& world, Entity e)
    {
        HealthComponent* hp = world.get<HealthComponent>(e);
        ASSERT_NE(hp, nullptr);
        hp->health.applyDamage(hp->health.maxHp() + 10.0f);
    }

    std::vector<std::string>* g_logs = nullptr;

    void captureLog(LogLevel, LogCategory, const char* message)
    {
        if (g_logs != nullptr && message != nullptr)
            g_logs->push_back(message);
    }

    class LogCapture
    {
    public:
        explicit LogCapture(std::vector<std::string>& out) :
            m_out(out)
        {
            m_out.clear();
            g_logs = &m_out;
            Log::setCapture(&captureLog);
        }

        ~LogCapture()
        {
            Log::setCapture(nullptr);
            g_logs = nullptr;
        }

        LogCapture(const LogCapture&)            = delete;
        LogCapture& operator=(const LogCapture&) = delete;

    private:
        std::vector<std::string>& m_out;
    };

    int countLog(const std::vector<std::string>& logs, const char* needle)
    {
        int n = 0;
        for (const std::string& line : logs)
        {
            if (line.find(needle) != std::string::npos)
                ++n;
        }
        return n;
    }

    AI::MotiveComponent* motiveOf(World& world, Entity e)
    {
        return world.get<AI::MotiveComponent>(e);
    }

    int countKind(const AI::MotiveComponent& motive, AI::AppraisalKind kind)
    {
        int n = 0;
        for (const AI::Appraisal& slot : motive.ring)
        {
            if (slot.kind == kind)
                ++n;
        }
        return n;
    }

    const AI::Appraisal* findKind(const AI::MotiveComponent& motive, AI::AppraisalKind kind)
    {
        for (const AI::Appraisal& slot : motive.ring)
        {
            if (slot.kind == kind)
                return &slot;
        }
        return nullptr;
    }

    void setWorkedTraits(AI::MotiveComponent& motive)
    {
        motive.traits = {};
        motive.traits.v[static_cast<int>(AI::TraitId::Conscientiousness)] = -0.1f;
        motive.traits.v[static_cast<int>(AI::TraitId::Neuroticism)]        = 0.9f;
    }

} // namespace

TEST(MotiveSample, ReadsCombatStateWithoutTicking)
{
    World  world;
    Entity e = world.createEntity();
    world.emplace<HealthComponent>(e);
    HealthComponent* health = world.get<HealthComponent>(e);
    health->health.restore(health->health.maxHp() * 0.5f, 4.0f);

    Combat::StatusEffectComponent& status = world.emplace<Combat::StatusEffectComponent>(e);
    EXPECT_GT(status.applyStatus(Combat::StatusId::Bleed, 5.0f, 1.0f), 0.0f);
    EXPECT_GT(status.applyStatus(Combat::StatusId::Poison, 5.0f, 1.0f), 0.0f);
    EXPECT_GT(status.applyStatus(Combat::StatusId::Ignite, 5.0f, 1.0f), 0.0f);
    EXPECT_GT(status.applyStatus(Combat::StatusId::Fear, 2.0f, 1.0f), 0.0f);
    EXPECT_GT(status.applyStatus(Combat::StatusId::Shock, 2.0f, 1.0f), 0.0f);
    EXPECT_GT(status.applyStatus(Combat::StatusId::Knockdown, 2.0f, 1.0f), 0.0f);
    const float bleedLeft = status.remaining(Combat::StatusId::Bleed);
    const float fearLeft  = status.remaining(Combat::StatusId::Fear);
    const float knockLeft = status.remaining(Combat::StatusId::Knockdown);

    Combat::PoiseComponent& poise = world.emplace<Combat::PoiseComponent>(e);
    poise.maxPoise                = 40.0f;
    poise.poise                   = 0.0f;
    poise.sinceDamage             = 1.25f;

    HitReactionComponent& hit = world.emplace<HitReactionComponent>(e);
    hit.hit.restore(0.4f, 1.0f, 0.2f, Vector3f{ 0.0f, 0.0f, 1.0f });

    Combat::HitVolumesComponent& volumes = world.emplace<Combat::HitVolumesComponent>(e);
    volumes.disableTimer[Combat::hitPartIndex(Combat::HitPart::RightLeg)] = 1.5f;
    volumes.disableTimer[Combat::hitPartIndex(Combat::HitPart::LeftArm)]  = 0.75f;
    volumes.disableTimer[Combat::hitPartIndex(Combat::HitPart::Head)]     = 0.4f;
    volumes.disableTimer[Combat::hitPartIndex(Combat::HitPart::Chest)]    = 2.0f;
    volumes.disableTimer[Combat::hitPartIndex(Combat::HitPart::Waist)]    = 0.3f;

    AI::MotiveBodySample sample{};
    sample.hpLoss = 9.0f;
    ASSERT_TRUE(AI::fillMotiveBodySample(world, e, sample));

    EXPECT_FLOAT_EQ(sample.hpLoss, 0.5f);
    EXPECT_FLOAT_EQ(sample.timeSinceDamage, 4.0f);
    EXPECT_TRUE(sample.bleed);
    EXPECT_TRUE(sample.poison);
    EXPECT_TRUE(sample.ignite);
    EXPECT_TRUE(sample.fearCc);
    EXPECT_TRUE(sample.shock);
    EXPECT_TRUE(sample.knockedDown);
    EXPECT_TRUE(sample.poiseBroken);
    EXPECT_TRUE(sample.hitStun);
    EXPECT_EQ(sample.disabledLegs, 1);
    EXPECT_EQ(sample.disabledArms, 1);
    EXPECT_TRUE(sample.headDisabled);
    EXPECT_TRUE(sample.chestDisabled);
    EXPECT_TRUE(sample.waistDisabled);

    EXPECT_FLOAT_EQ(status.remaining(Combat::StatusId::Bleed), bleedLeft);
    EXPECT_FLOAT_EQ(status.remaining(Combat::StatusId::Fear), fearLeft);
    EXPECT_FLOAT_EQ(status.remaining(Combat::StatusId::Knockdown), knockLeft);
    EXPECT_FLOAT_EQ(poise.poise, 0.0f);
    EXPECT_FLOAT_EQ(poise.sinceDamage, 1.25f);
    EXPECT_FLOAT_EQ(hit.hit.stunRemaining(), 0.4f);
    EXPECT_FLOAT_EQ(hit.hit.knockbackRemaining(), 1.0f);
    EXPECT_FLOAT_EQ(volumes.disableTimer[Combat::hitPartIndex(Combat::HitPart::Chest)], 2.0f);
    EXPECT_FLOAT_EQ(health->health.hp(), health->health.maxHp() * 0.5f);

    // The filled sample saturates injury. Chest is not a term, so a small pair stays equal.
    AI::MotiveBodySample withChest{};
    withChest.hpLoss        = 0.2f;
    withChest.chestDisabled = true;
    withChest.waistDisabled = true;
    AI::MotiveBodySample noChest = withChest;
    noChest.chestDisabled        = false;
    noChest.waistDisabled        = false;
    EXPECT_FLOAT_EQ(AI::sampleInjury(withChest), AI::sampleInjury(noChest));
    noChest.disabledLegs = 1;
    EXPECT_GT(AI::sampleInjury(noChest), AI::sampleInjury(withChest));
}

TEST(MotiveSample, DeadOrMissingHealthZerosOut)
{
    World  world;
    Entity bare = world.createEntity();
    AI::MotiveBodySample sample{};
    sample.hpLoss = 3.0f;
    sample.bleed  = true;
    EXPECT_FALSE(AI::fillMotiveBodySample(world, bare, sample));
    EXPECT_FLOAT_EQ(sample.hpLoss, 0.0f);
    EXPECT_FALSE(sample.bleed);

    Entity dead = world.createEntity();
    world.emplace<HealthComponent>(dead);
    world.get<HealthComponent>(dead)->health.applyDamage(1000.0f);
    sample.hpLoss = 3.0f;
    EXPECT_FALSE(AI::fillMotiveBodySample(world, dead, sample));
    EXPECT_FLOAT_EQ(sample.hpLoss, 0.0f);
    EXPECT_FALSE(sample.poiseBroken);
}

TEST(MotiveSample, MissingOptionalComponentsAreNotErrors)
{
    World  world;
    Entity e = world.createEntity();
    world.emplace<HealthComponent>(e);
    world.emplace<Combat::PoiseComponent>(e);
    Combat::PoiseComponent* poise = world.get<Combat::PoiseComponent>(e);
    poise->maxPoise               = 0.0f;
    poise->poise                  = 0.0f;

    AI::MotiveBodySample sample{};
    ASSERT_TRUE(AI::fillMotiveBodySample(world, e, sample));
    EXPECT_FLOAT_EQ(sample.hpLoss, 0.0f);
    EXPECT_FALSE(sample.bleed);
    EXPECT_FALSE(sample.poison);
    EXPECT_FALSE(sample.ignite);
    EXPECT_FALSE(sample.fearCc);
    EXPECT_FALSE(sample.shock);
    EXPECT_FALSE(sample.knockedDown);
    EXPECT_FALSE(sample.poiseBroken);
    EXPECT_FALSE(sample.hitStun);
    EXPECT_EQ(sample.disabledLegs, 0);
    EXPECT_EQ(sample.disabledArms, 0);
    EXPECT_FALSE(sample.headDisabled);
    EXPECT_FALSE(sample.chestDisabled);
    EXPECT_FALSE(sample.waistDisabled);
}

TEST(MotiveAttach, SpawnAndAttachHunterLeaveItOff)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity hunter = yard.spawn(Vector3f{ 4.0f, 1.0f, 4.0f }, 0, false);
    ASSERT_TRUE(hunter.valid());
    EXPECT_FALSE(yard.world.has<AI::MotiveComponent>(hunter));

    EXPECT_TRUE(yard.ai.attachHunter(yard.world, hunter, yard.pins, yard.assets));
    EXPECT_FALSE(yard.world.has<AI::MotiveComponent>(hunter));

    yard.world.get<TagComponent>(hunter)->name = "Wolf";
    EXPECT_TRUE(yard.ai.attachHunter(yard.world, hunter, yard.pins, yard.assets));
    EXPECT_FALSE(yard.world.has<AI::MotiveComponent>(hunter));

    yard.tick(0.05f);
    EXPECT_FALSE(yard.world.has<AI::MotiveComponent>(hunter));
}

TEST(MotiveAttach, AttachIsIdempotentAndSkipsDestroyed)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity hunter = yard.spawn(Vector3f{ 4.0f, 1.0f, 4.0f }, 0, false);
    ASSERT_TRUE(hunter.valid());
    yard.ai.attachMotive(yard.world, hunter);
    ASSERT_TRUE(yard.world.has<AI::MotiveComponent>(hunter));
    AI::MotiveComponent* motive = motiveOf(yard.world, hunter);
    motive->needs.hunger        = 0.25f;
    yard.ai.attachMotive(yard.world, hunter);
    EXPECT_FLOAT_EQ(motiveOf(yard.world, hunter)->needs.hunger, 0.25f);

    Entity gone = yard.world.createEntity();
    yard.world.destroyEntity(gone);
    yard.ai.attachMotive(yard.world, gone);
    EXPECT_FALSE(yard.world.alive(gone));

    yard.ai.attachMotive(yard.world, Entity{});
    EXPECT_FALSE(yard.world.has<AI::MotiveComponent>(Entity{}));
}

TEST(MotiveHorror, LivingAllyInsideThreeMetresThenKill)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Vector3f guardPos{ 10.0f, 1.0f, 10.0f };
    const Entity   guard = yard.spawn(guardPos, 3, true);
    // Inside 3 m, so the focus cone is skipped. Off the exact back axis so cone 359 still sees.
    const Entity   ally  = yard.spawn(Vector3f{ 11.0f, 1.0f, 8.5f }, 3, true);
    ASSERT_TRUE(guard.valid());
    ASSERT_TRUE(ally.valid());
    wound(yard.world, ally);

    yard.tick(0.05f);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    EXPECT_FLOAT_EQ(motive->horror, 0.45f);
    EXPECT_FALSE(yard.world.get<AiAgentComponent>(ally)->bodyFound);
    EXPECT_EQ(yard.world.get<AiAgentComponent>(guard)->aware.alertness, AI::Alertness::Calm);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(guard)->fleeLeft, 0.0f);

    yard.world.get<TransformComponent>(guard)->position = guardPos;
    yard.world.get<TransformComponent>(ally)->position  = Vector3f{ 10.0f, 1.0f, 12.0f };
    yard.world.get<AiAgentComponent>(guard)->forward    = Vector3f{ 0.0f, 0.0f, 1.0f };
    kill(yard.world, ally);
    std::vector<std::string> logs;
    {
        LogCapture capture(logs);
        yard.ai.onHunterKilled(yard.world, ally);
    }
    EXPECT_NEAR(motive->horror, 0.80f, 1.0e-5f);
    const AI::Appraisal* down = findKind(*motive, AI::AppraisalKind::AllyDown);
    ASSERT_NE(down, nullptr);
    EXPECT_NEAR(down->intensity, 1.0f, 1.0e-4f);
    EXPECT_EQ(down->source, ally.id());
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(guard)->fleeLeft, yard.ai.packSettings().fleeSeconds);
    EXPECT_FALSE(yard.world.get<AiAgentComponent>(ally)->bodyFound);
    EXPECT_EQ(countLog(logs, "Hunter fled after seeing a kill"), 1);
}

TEST(MotiveHorror, CorpseSquadBonusDoesNotStack)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 4, true);
    const Entity body  = yard.spawn(Vector3f{ 10.0f, 1.0f, 12.0f }, 4, true);
    ASSERT_TRUE(guard.valid());
    kill(yard.world, body);
    yard.world.get<AiAgentComponent>(body)->deadFor = 1.0f;

    const float dt = 0.05f;
    yard.tick(dt);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    EXPECT_FLOAT_EQ(motive->horror, 0.80f);
    EXPECT_TRUE(yard.world.get<AiAgentComponent>(body)->bodyFound);
    EXPECT_EQ(yard.world.get<AiAgentComponent>(guard)->aware.alertness, AI::Alertness::Searching);

    yard.tick(dt);
    EXPECT_NEAR(motive->horror, 0.80f - 0.015f * dt, 1.0e-4f);
    EXPECT_TRUE(yard.world.get<AiAgentComponent>(body)->bodyFound);
}

TEST(MotiveHorror, OtherSquadAndZeroSquadStayAtCorpseBase)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 4, true);
    const Entity other = yard.spawn(Vector3f{ 10.0f, 1.0f, 12.0f }, 9, true);
    kill(yard.world, other);
    yard.tick(0.05f);
    EXPECT_FLOAT_EQ(motiveOf(yard.world, guard)->horror, 0.65f);

    Yard loose;
    ASSERT_TRUE(loose.setup(25.0f));
    const Entity lone = loose.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 0, true);
    const Entity body = loose.spawn(Vector3f{ 10.0f, 1.0f, 12.0f }, 0, true);
    kill(loose.world, body);
    loose.tick(0.05f);
    EXPECT_FLOAT_EQ(motiveOf(loose.world, lone)->horror, 0.65f);
}

TEST(MotiveHorror, FacingRangeAndBlockersStayQuiet)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 2, true);
    const Entity side  = yard.spawn(Vector3f{ 16.0f, 1.0f, 10.0f }, 2, true);
    wound(yard.world, side);
    yard.tick(0.05f);
    EXPECT_FLOAT_EQ(motiveOf(yard.world, guard)->horror, 0.0f);

    yard.world.get<TransformComponent>(side)->position = Vector3f{ 10.0f, 1.0f, 40.0f };
    yard.tick(0.05f);
    EXPECT_FLOAT_EQ(motiveOf(yard.world, guard)->horror, 0.0f);

    yard.world.get<TransformComponent>(side)->position = Vector3f{ 10.0f, 1.0f, 16.0f };
    yard.world.get<AiAgentComponent>(guard)->forward   = Vector3f{ 0.0f, 0.0f, 1.0f };
    yard.tick(0.05f);
    EXPECT_FLOAT_EQ(motiveOf(yard.world, guard)->horror, 0.45f);

    Yard blocked;
    ASSERT_TRUE(blocked.setup(25.0f));
    const Entity g2 = blocked.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 2, true);
    const Entity a2 = blocked.spawn(Vector3f{ 10.0f, 1.0f, 12.0f }, 2, true);
    wound(blocked.world, a2);
    const AABox3f wall{ Vector3f{ 9.2f, 0.2f, 10.4f }, Vector3f{ 10.8f, 2.5f, 11.2f } };
    blocked.tick(0.05f, &wall, 1);
    EXPECT_FLOAT_EQ(motiveOf(blocked.world, g2)->horror, 0.0f);

    blocked.ai.setConcealVolumes({ wall });
    blocked.tick(0.05f);
    EXPECT_FLOAT_EQ(motiveOf(blocked.world, g2)->horror, 0.0f);

    Yard wolf;
    ASSERT_TRUE(wolf.setup(25.0f));
    const Entity watcher = wolf.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 2, true);
    const Entity animal  = wolf.spawn(Vector3f{ 10.0f, 1.0f, 12.0f }, 2, false);
    wolf.world.get<TagComponent>(animal)->name = "Wolf";
    wound(wolf.world, animal);
    wolf.tick(0.05f);
    EXPECT_FLOAT_EQ(motiveOf(wolf.world, watcher)->horror, 0.0f);
}

TEST(MotiveHorror, FearShockForceAlertAndNoticeDoNotWriteHorror)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 0, true);
    Combat::StatusEffectComponent* status = yard.world.get<Combat::StatusEffectComponent>(guard);
    ASSERT_NE(status, nullptr);
    EXPECT_GT(status->applyStatus(Combat::StatusId::Fear, 2.0f, 1.0f), 0.0f);
    EXPECT_GT(status->applyStatus(Combat::StatusId::Shock, 2.0f, 1.0f), 0.0f);
    yard.tick(0.05f);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    EXPECT_FLOAT_EQ(motive->horror, 0.0f);
    EXPECT_TRUE(AI::motiveHasTag(motive->last.tags, AI::MotiveTag::Feared));
    EXPECT_TRUE(AI::motiveHasTag(motive->last.tags, AI::MotiveTag::Shocked));

    yard.ai.forceAlert(yard.world, guard, Vector3f{ 12.0f, 1.0f, 10.0f });
    EXPECT_FLOAT_EQ(motive->horror, 0.0f);
    yard.tick(0.05f);
    EXPECT_FLOAT_EQ(motive->horror, 0.0f);

    Yard missing;
    ASSERT_TRUE(missing.setup(1.0f));
    const Entity mate = missing.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 0, true);
    const Entity down = missing.spawn(Vector3f{ 10.0f, 1.0f, 20.0f }, 0, true);
    kill(missing.world, down);
    missing.world.get<AiAgentComponent>(down)->deadFor = 30.0f;
    missing.tick(0.05f);
    EXPECT_TRUE(missing.world.get<AiAgentComponent>(down)->missingReported);
    EXPECT_FALSE(missing.world.get<AiAgentComponent>(down)->bodyFound);
    EXPECT_FLOAT_EQ(motiveOf(missing.world, mate)->horror, 0.0f);
    EXPECT_FLOAT_EQ(motiveOf(missing.world, mate)->needs.squad, 0.0f);
}

TEST(MotiveRevive, ClearsHorrorAndDoesNotResampleWhileAwarenessIsOff)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 6.0f, 1.0f, 6.0f }, 0, true);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    motive->needs.hunger     = 0.25f;
    motive->needs.fatigue    = 0.5f;
    motive->needs.injury     = 0.75f;
    motive->hungerEmptyFor   = 4.0f;
    motive->horror           = 0.8f;
    motive->horrorLatch[0].source  = 9;
    motive->horrorLatch[0].applied = 0.8f;

    yard.ai.setAwarenessEnabled(false);
    kill(yard.world, guard);
    yard.world.get<AiAgentComponent>(guard)->deadFor = 30.0f;
    yard.tick(0.05f);

    EXPECT_TRUE(yard.world.get<HealthComponent>(guard)->health.alive());
    EXPECT_FLOAT_EQ(motive->horror, 0.0f);
    EXPECT_EQ(motive->horrorLatch[0].source, 0u);
    EXPECT_FLOAT_EQ(motive->horrorLatch[0].applied, 0.0f);
    EXPECT_FLOAT_EQ(motive->needs.injury, 0.0f);
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.25f);
    EXPECT_FLOAT_EQ(motive->needs.fatigue, 0.5f);
    EXPECT_FLOAT_EQ(motive->hungerEmptyFor, 4.0f);

    HealthComponent* hp = yard.world.get<HealthComponent>(guard);
    hp->health.restore(hp->health.maxHp() * 0.2f, 0.0f);
    motive->needs.injury = 0.0f;
    yard.tick(0.05f);
    EXPECT_FLOAT_EQ(motive->needs.injury, 0.0f);
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.25f);
    EXPECT_FLOAT_EQ(motive->horror, 0.0f);
}

TEST(MotiveDrift, StoresLastWithoutChangingGuard)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 6.0f, 1.0f, 6.0f }, 0, true);
    AiAgentComponent* agent = yard.world.get<AiAgentComponent>(guard);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(agent, nullptr);
    ASSERT_NE(motive, nullptr);

    motive->horror                 = 0.9f;
    motive->needs.hunger           = 0.5f;
    motive->needs.injury           = 0.8f;
    motive->rollSalt               = 9;
    motive->chaseHold              = 1.25f;
    motive->shoutUnanswered        = false;
    motive->ring[0].kind           = AI::AppraisalKind::Damage;
    motive->ring[0].age            = 7.5f;
    motive->ring[0].intensity      = 0.5f;
    agent->aware.alertness         = AI::Alertness::Calm;
    agent->aware.meter             = 0.0f;
    agent->soundInvestigateDelay   = 0.0f;
    agent->fleeLeft                = 0.0f;
    const AI::Leaf leafBefore      = yard.world.get<BrainComponent>(guard)->brain->leaf();

    const float dt = 1.0f;
    yard.tick(dt);

    EXPECT_TRUE(motive->last.hardFlee);
    EXPECT_TRUE(motive->last.apply);
    EXPECT_LT(motive->horror, 0.9f);
    EXPECT_NEAR(motive->needs.hunger, 0.5f - 0.000008f * dt, 1.0e-6f);
    EXPECT_FLOAT_EQ(motive->needs.injury, 0.0f);
    EXPECT_EQ(motive->ring[0].kind, AI::AppraisalKind::None);
    EXPECT_EQ(motive->rollSalt, 9u);
    EXPECT_FLOAT_EQ(motive->chaseHold, 1.25f);
    EXPECT_FALSE(motive->shoutUnanswered);
    EXPECT_EQ(agent->aware.alertness, AI::Alertness::Calm);
    EXPECT_FLOAT_EQ(agent->aware.meter, 0.0f);
    EXPECT_FLOAT_EQ(agent->soundInvestigateDelay, 0.0f);
    EXPECT_FLOAT_EQ(agent->fleeLeft, 4.0f);
    EXPECT_EQ(yard.world.get<BrainComponent>(guard)->brain->leaf(), AI::Leaf::Flee);
    EXPECT_NE(leafBefore, AI::Leaf::Flee);

    motive->horror = 0.4f;
    yard.world.get<TagComponent>(guard)->name = "Wolf";
    yard.tick(dt);
    EXPECT_FLOAT_EQ(motive->horror, 0.4f);

    yard.world.get<TagComponent>(guard)->name = "Hunter";
    yard.ai.setAwarenessEnabled(false);
    motive->horror       = 0.4f;
    motive->needs.hunger = 0.5f;
    yard.tick(dt);
    EXPECT_FLOAT_EQ(motive->horror, 0.4f);
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.5f);
}

TEST(MotiveHorror, AlertGuardNotesAWoundedAlly)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 3, true);
    const Entity ally  = yard.spawn(Vector3f{ 10.0f, 1.0f, 12.0f }, 3, true);
    ASSERT_TRUE(guard.valid());
    wound(yard.world, ally);
    yard.ai.forceAlert(yard.world, guard, Vector3f{ 12.0f, 1.0f, 10.0f });
    AiAgentComponent* agent = yard.world.get<AiAgentComponent>(guard);
    ASSERT_EQ(agent->aware.alertness, AI::Alertness::Alert);

    yard.tick(0.05f);

    EXPECT_FLOAT_EQ(motiveOf(yard.world, guard)->horror, 0.45f);
    EXPECT_FALSE(yard.world.get<AiAgentComponent>(ally)->bodyFound);
    EXPECT_EQ(agent->aware.alertness, AI::Alertness::Alert);
    EXPECT_FLOAT_EQ(agent->aware.meter, 0.0f);
    EXPECT_FLOAT_EQ(agent->soundInvestigateDelay, 0.0f);
    EXPECT_FLOAT_EQ(agent->fleeLeft, 0.0f);
}

TEST(MotiveHorror, SecondWitnessLatchesTheSameCorpse)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity first  = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 4, true);
    const Entity body   = yard.spawn(Vector3f{ 10.0f, 1.0f, 12.0f }, 9, true);
    const Entity second = yard.spawn(Vector3f{ 10.0f, 1.0f, 30.0f }, 2, true);
    ASSERT_TRUE(first.valid());
    ASSERT_TRUE(second.valid());
    yard.world.get<AiAgentComponent>(second)->forward = Vector3f{ 0.0f, 0.0f, -1.0f };
    kill(yard.world, body);

    std::vector<std::string> logs;
    {
        LogCapture capture(logs);
        yard.tick(0.05f);
    }

    EXPECT_FLOAT_EQ(motiveOf(yard.world, first)->horror, 0.65f);
    EXPECT_FLOAT_EQ(motiveOf(yard.world, second)->horror, 0.65f);
    EXPECT_EQ(countKind(*motiveOf(yard.world, first), AI::AppraisalKind::BodyFound), 1);
    const AI::Appraisal* laterBody = findKind(*motiveOf(yard.world, second), AI::AppraisalKind::BodyFound);
    ASSERT_NE(laterBody, nullptr);
    EXPECT_EQ(laterBody->source, body.id());
    EXPECT_NEAR(laterBody->intensity, 0.35f, 1.0e-4f);
    EXPECT_TRUE(yard.world.get<AiAgentComponent>(body)->bodyFound);
    EXPECT_EQ(countLog(logs, "Guard: found a body"), 1);

    const AI::Alertness a = yard.world.get<AiAgentComponent>(first)->aware.alertness;
    const AI::Alertness b = yard.world.get<AiAgentComponent>(second)->aware.alertness;
    EXPECT_TRUE((a == AI::Alertness::Searching) != (b == AI::Alertness::Searching));
    AiAgentComponent* calm = a == AI::Alertness::Searching ? yard.world.get<AiAgentComponent>(second) : yard.world.get<AiAgentComponent>(first);
    EXPECT_EQ(calm->aware.alertness, AI::Alertness::Calm);
    EXPECT_FLOAT_EQ(calm->aware.meter, 0.0f);
    EXPECT_FLOAT_EQ(calm->soundInvestigateDelay, 0.0f);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(first)->fleeLeft, 0.0f);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(second)->fleeLeft, 0.0f);
}

TEST(MotiveDrift, LureTimeoutClearsSquadAndStepsDuty)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 0, true);
    BrainComponent* brain = yard.world.get<BrainComponent>(guard);
    ASSERT_NE(brain, nullptr);
    ASSERT_NE(brain->brain, nullptr);
    brain->brain->onAssist();
    ASSERT_EQ(brain->brain->leaf(), AI::Leaf::Assist);

    AiAgentComponent* agent = yard.world.get<AiAgentComponent>(guard);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(agent, nullptr);
    ASSERT_NE(motive, nullptr);
    agent->assistLeft            = 5.0f;
    agent->lureSearch            = true;
    agent->lureLeft              = 0.02f;
    agent->aware.alertness       = AI::Alertness::Calm;
    agent->aware.meter           = 0.0f;
    agent->soundInvestigateDelay = 0.0f;
    agent->fleeLeft              = 0.0f;
    motive->needs.squad          = 0.5f;
    motive->needs.duty           = 0.5f;

    yard.tick(0.05f);

    EXPECT_FALSE(agent->lureSearch);
    EXPECT_FLOAT_EQ(agent->assistLeft, 0.0f);
    EXPECT_NE(brain->brain->leaf(), AI::Leaf::Assist);
    EXPECT_FLOAT_EQ(motive->needs.squad, 0.0f);
    EXPECT_NEAR(motive->needs.duty, 0.5f - 0.04f, 1.0e-5f);
    EXPECT_EQ(agent->aware.alertness, AI::Alertness::Calm);
    EXPECT_FLOAT_EQ(agent->aware.meter, 0.0f);
    EXPECT_FLOAT_EQ(agent->soundInvestigateDelay, 0.0f);
    EXPECT_FLOAT_EQ(agent->fleeLeft, 0.0f);
}

TEST(MotiveAppraisal, WeaponNoisePushesSafetyBeforeTheScore)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Vector3f guardPos{ 10.0f, 1.0f, 10.0f };
    const Entity   guard = yard.spawn(guardPos, 1, true);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    setWorkedTraits(*motive);
    motive->needs         = {};
    motive->needs.safety  = 0.25f;
    motive->horror        = 0.0f;

    yard.ai.addNoise(Vector3f{ 10.0f, 1.0f, 18.0f }, 48.0f, 4.0f, 0, Audio::StimulusKind::Weapon);
    yard.tick(0.0f);

    const AI::Appraisal* shot = findKind(*motive, AI::AppraisalKind::SoundWeapon);
    ASSERT_NE(shot, nullptr);
    EXPECT_NEAR(shot->intensity, 1.0f - 8.0f / 48.0f, 1.0e-3f);
    EXPECT_EQ(countKind(*motive, AI::AppraisalKind::SoundWeapon), 1);
    EXPECT_EQ(countKind(*motive, AI::AppraisalKind::None) + 1, AI::kAppraisalSlots);
    EXPECT_NEAR(motive->needs.safety, 0.575f, 1.0e-3f);
    EXPECT_NEAR(motive->last.soundDelayMul, 1.702f, 1.0e-3f);

    AiAgentComponent* agent = yard.world.get<AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_EQ(agent->pendingBark, GuardBark::None);
    EXPECT_EQ(agent->aware.alertness, AI::Alertness::Suspicious);
    EXPECT_NEAR(agent->soundInvestigateDelay, AI::soundInvestigateDelaySeconds(8.0f, 48.0f, 4.0f), 1.0e-3f);
    EXPECT_FLOAT_EQ(agent->fleeLeft, 0.0f);
    EXPECT_NE(yard.world.get<BrainComponent>(guard)->brain->leaf(), AI::Leaf::Flee);
}

TEST(MotiveAppraisal, FootstepDoesNotWriteOrPushSafety)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    setWorkedTraits(*motive);
    motive->needs        = {};
    motive->needs.safety = 0.25f;

    yard.ai.addNoise(Vector3f{ 10.0f, 1.0f, 18.0f }, 48.0f, 4.0f, 0, Audio::StimulusKind::Footstep);
    yard.tick(0.0f);

    EXPECT_EQ(findKind(*motive, AI::AppraisalKind::SoundWeapon), nullptr);
    EXPECT_EQ(findKind(*motive, AI::AppraisalKind::SoundImpact), nullptr);
    EXPECT_EQ(findKind(*motive, AI::AppraisalKind::SoundVoice), nullptr);
    EXPECT_FLOAT_EQ(motive->needs.safety, 0.25f);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(guard)->fleeLeft, 0.0f);
}

TEST(MotiveAppraisal, PointBlankStillAlertsAndWritesWeapon)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    setWorkedTraits(*motive);

    yard.ai.addNoise(Vector3f{ 10.0f, 1.0f, 12.0f }, 48.0f, 4.0f, 0, Audio::StimulusKind::Weapon);
    yard.tick(0.0f);

    const AI::Appraisal* shot = findKind(*motive, AI::AppraisalKind::SoundWeapon);
    ASSERT_NE(shot, nullptr);
    EXPECT_NEAR(shot->intensity, 1.0f - 2.0f / 48.0f, 1.0e-3f);
    AiAgentComponent* agent = yard.world.get<AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);
    EXPECT_EQ(agent->aware.alertness, AI::Alertness::Alert);
    EXPECT_EQ(agent->pendingBark, GuardBark::None);
    EXPECT_TRUE(agent->hearingAlert);
    EXPECT_FLOAT_EQ(agent->soundInvestigateDelay, 0.0f);
    EXPECT_FLOAT_EQ(agent->fleeLeft, 0.0f);
    EXPECT_NE(yard.world.get<BrainComponent>(guard)->brain->leaf(), AI::Leaf::Flee);
}

TEST(MotiveAppraisal, AimedWeaponNearAGuardRequestsAShotBark)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Vector3f guardPos{ 10.0f, 1.0f, 10.0f };
    const Entity   guard = yard.spawn(guardPos, 1, true);
    AiAgentComponent* agent = yard.world.get<AiAgentComponent>(guard);
    ASSERT_NE(agent, nullptr);

    const Vector3f atHim{ 0.0f, 0.0f, -1.0f };
    yard.ai.addNoise(Vector3f{ 10.0f, 1.0f, 18.0f }, 48.0f, 4.0f, 0, Audio::StimulusKind::Weapon, atHim);
    yard.tick(0.0f);
    EXPECT_EQ(agent->pendingBark, GuardBark::Shot);
    EXPECT_FALSE(agent->barkArmed);

    agent->pendingBark = GuardBark::None;
    yard.ai.addNoise(Vector3f{ 10.0f, 1.0f, 18.0f }, 48.0f, 4.0f, 0, Audio::StimulusKind::Weapon, Vector3f{ 0.0f, 0.0f, 1.0f });
    yard.tick(0.0f);
    EXPECT_EQ(agent->pendingBark, GuardBark::None);

    yard.ai.addNoise(Vector3f{ 30.0f, 1.0f, 10.0f }, 48.0f, 4.0f, 0, Audio::StimulusKind::Weapon, atHim);
    yard.tick(0.0f);
    EXPECT_EQ(agent->pendingBark, GuardBark::None);

    yard.ai.addNoise(Vector3f{ 10.0f, 1.0f, 18.0f }, 48.0f, 4.0f, guard.id(), Audio::StimulusKind::Weapon, atHim);
    yard.tick(0.0f);
    EXPECT_EQ(agent->pendingBark, GuardBark::None);

    yard.ai.setAwarenessEnabled(false);
    yard.ai.addNoise(Vector3f{ 10.0f, 1.0f, 18.0f }, 48.0f, 4.0f, 0, Audio::StimulusKind::Weapon, atHim);
    yard.tick(0.0f);
    EXPECT_EQ(agent->pendingBark, GuardBark::None);
}

TEST(MotiveAppraisal, BlockedMeleeWritesNoDamageAndAShotDoes)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity hunter = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    AiAgentComponent* agent = yard.world.get<AiAgentComponent>(hunter);
    ASSERT_NE(agent, nullptr);
    agent->forward   = Vector3f{ 0.0f, 0.0f, 1.0f };
    agent->guardLeft = 1.0f;

    const Entity player = yard.world.createEntity();
    TransformComponent pxf{};
    pxf.position = Vector3f{ 10.0f, 1.0f, 14.0f };
    yard.world.emplace<TransformComponent>(player, pxf);
    // Untagged entities resolve as hunters, and a same team filters the shot.
    yard.world.emplace<TagComponent>(player).name = "Player";

    AssetManager       assets;
    Audio::AudioSystem audio;
    PlayHost           host;
    host.world  = &yard.world;
    host.assets = &assets;
    host.audio  = &audio;
    host.ai     = &yard.ai;
    host.player = player;
    PlayRuntime          runtime;
    Combat::CombatSystem combat;

    const float before = yard.world.get<HealthComponent>(hunter)->health.hp();
    WeaponHit   blocked;
    blocked.hitTarget    = true;
    blocked.targetEntity = hunter;
    blocked.damage       = 30.0f;
    blocked.weapon       = WeaponKind::Melee;
    blocked.point        = Vector3f{ 10.0f, 1.0f, 11.0f };
    blocked.direction    = Vector3f{ 0.0f, 0.0f, -1.0f };
    onPlayerWeaponHit(host, runtime, combat, blocked);

    AI::MotiveComponent* motive = motiveOf(yard.world, hunter);
    ASSERT_NE(motive, nullptr);
    EXPECT_FLOAT_EQ(yard.world.get<HealthComponent>(hunter)->health.hp(), before);
    EXPECT_EQ(countKind(*motive, AI::AppraisalKind::Damage), 0);
    EXPECT_EQ(agent->aware.alertness, AI::Alertness::Alert);

    const Entity shot = yard.spawn(Vector3f{ 20.0f, 1.0f, 10.0f }, 1, true);
    WeaponHit landed;
    landed.hitTarget    = true;
    landed.targetEntity = shot;
    landed.damage       = 25.0f;
    landed.weapon       = WeaponKind::Projectile;
    landed.point        = Vector3f{ 20.0f, 1.0f, 11.0f };
    landed.direction    = Vector3f{ 0.0f, 0.0f, -1.0f };
    const float shotBefore = yard.world.get<HealthComponent>(shot)->health.maxHp();
    onPlayerWeaponHit(host, runtime, combat, landed);

    AI::MotiveComponent* shotMotive = motiveOf(yard.world, shot);
    ASSERT_NE(shotMotive, nullptr);
    const float dealt = shotBefore - yard.world.get<HealthComponent>(shot)->health.hp();
    EXPECT_GT(dealt, 0.0f);
    EXPECT_LT(dealt, shotBefore);
    const AI::Appraisal* damage = findKind(*shotMotive, AI::AppraisalKind::Damage);
    ASSERT_NE(damage, nullptr);
    EXPECT_EQ(countKind(*shotMotive, AI::AppraisalKind::Damage), 1);
    EXPECT_NEAR(damage->intensity, Math::Clamp(dealt / shotBefore, 0.15f, 1.0f), 1.0e-4f);
    EXPECT_EQ(damage->source, player.id());
}

TEST(MotiveAppraisal, BlockedJumpChipWritesNoDamage)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity hunter = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    Combat::DefenseComponent* defense = yard.world.get<Combat::DefenseComponent>(hunter);
    ASSERT_NE(defense, nullptr);
    defense->blocking     = true;
    defense->facingYawRad = 0.0f;

    const Entity player = yard.world.createEntity();
    yard.world.emplace<TransformComponent>(player);

    AssetManager       assets;
    Audio::AudioSystem audio;
    PlayHost           host;
    host.world  = &yard.world;
    host.assets = &assets;
    host.audio  = &audio;
    host.ai     = &yard.ai;
    host.player = player;
    PlayRuntime          runtime;
    Combat::CombatSystem combat;

    Combat::DamageEvent ev{};
    ev.source     = player;
    ev.target     = hunter;
    ev.amount     = 40.0f;
    ev.hitDir     = Vector3f{ 0.0f, 0.0f, -1.0f };
    ev.teamSource = 1;
    ev.flags      = Combat::DamageFlags::CanBlock;

    const float before = yard.world.get<HealthComponent>(hunter)->health.hp();
    resolvePlayerJumpHits(host, runtime, combat, &ev, 1);

    EXPECT_LT(yard.world.get<HealthComponent>(hunter)->health.hp(), before);
    EXPECT_EQ(countKind(*motiveOf(yard.world, hunter), AI::AppraisalKind::Damage), 0);
}

TEST(MotiveAppraisal, ScriptedDamageUsesTheAmountAndTakedownSaturates)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    const float maxHp = yard.world.get<HealthComponent>(guard)->health.maxHp();

    EXPECT_TRUE(yard.ai.applyHunterDamage(yard.world, guard, 20.0f));
    const AI::Appraisal* chip = findKind(*motive, AI::AppraisalKind::Damage);
    ASSERT_NE(chip, nullptr);
    EXPECT_NEAR(chip->intensity, Math::Clamp(20.0f / maxHp, 0.15f, 1.0f), 1.0e-4f);
    EXPECT_EQ(chip->source, 0u);

    EXPECT_TRUE(yard.ai.applyHunterDamage(yard.world, guard, 1.0e6f));
    EXPECT_EQ(countKind(*motive, AI::AppraisalKind::Damage), 2);
    int saturated = 0;
    for (const AI::Appraisal& slot : motive->ring)
    {
        if (slot.kind == AI::AppraisalKind::Damage && slot.intensity > 0.99f)
            ++saturated;
    }
    EXPECT_EQ(saturated, 1);
    EXPECT_FALSE(yard.world.get<HealthComponent>(guard)->health.alive());
    EXPECT_FALSE(yard.ai.applyHunterDamage(yard.world, guard, 50.0f));
    EXPECT_EQ(countKind(*motive, AI::AppraisalKind::Damage), 2);

    const Entity god = yard.spawn(Vector3f{ 30.0f, 1.0f, 10.0f }, 1, true);
    Combat::PlayerModeComponent& mode = yard.world.emplace<Combat::PlayerModeComponent>(god);
    mode.godMode = true;
    const float godHp = yard.world.get<HealthComponent>(god)->health.hp();
    EXPECT_FALSE(yard.ai.applyHunterDamage(yard.world, god, 25.0f));
    EXPECT_FLOAT_EQ(yard.world.get<HealthComponent>(god)->health.hp(), godHp);
    EXPECT_EQ(countKind(*motiveOf(yard.world, god), AI::AppraisalKind::Damage), 0);
}

TEST(MotiveAppraisal, ShoutFlagsMatesItForcesAndDoesNotPushSquad)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity caller  = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 5, true);
    const Entity mate    = yard.spawn(Vector3f{ 14.0f, 1.0f, 10.0f }, 5, true);
    const Entity holding = yard.spawn(Vector3f{ 18.0f, 1.0f, 10.0f }, 5, true);
    yard.world.get<AiAgentComponent>(holding)->aware.alertness = AI::Alertness::Alert;
    yard.tick(0.05f);

    AI::MotiveComponent* callerMotive = motiveOf(yard.world, caller);
    AI::MotiveComponent* mateMotive   = motiveOf(yard.world, mate);
    ASSERT_NE(callerMotive, nullptr);
    ASSERT_NE(mateMotive, nullptr);
    const float callerSquad = callerMotive->needs.squad;
    const float mateSquad   = mateMotive->needs.squad;
    const float mateDuty    = mateMotive->needs.duty;
    EXPECT_FALSE(callerMotive->shoutUnanswered);
    EXPECT_FALSE(mateMotive->shoutUnanswered);

    yard.ai.forceAlert(yard.world, caller, Vector3f{ 10.0f, 1.0f, 20.0f });

    EXPECT_FALSE(callerMotive->shoutUnanswered);
    EXPECT_TRUE(mateMotive->shoutUnanswered);
    EXPECT_FALSE(motiveOf(yard.world, holding)->shoutUnanswered);
    EXPECT_EQ(yard.world.get<AiAgentComponent>(mate)->aware.alertness, AI::Alertness::Alert);
    EXPECT_FLOAT_EQ(callerMotive->needs.squad, callerSquad);
    EXPECT_FLOAT_EQ(mateMotive->needs.squad, mateSquad);
    EXPECT_FLOAT_EQ(mateMotive->needs.duty, mateDuty);
}

TEST(MotiveAppraisal, NoticeMissingPulsesSquadAndLeavesZeroAlone)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(1.0f));
    const Entity mate = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 6, true);
    const Entity down = yard.spawn(Vector3f{ 10.0f, 1.0f, 20.0f }, 6, true);
    kill(yard.world, down);
    yard.world.get<AiAgentComponent>(down)->deadFor = 30.0f;
    yard.tick(0.05f);

    AI::MotiveComponent* motive = motiveOf(yard.world, mate);
    ASSERT_NE(motive, nullptr);
    EXPECT_TRUE(yard.world.get<AiAgentComponent>(mate)->reportMissing);
    EXPECT_NEAR(motive->needs.squad, 0.10f, 1.0e-4f);
    EXPECT_FLOAT_EQ(motive->horror, 0.0f);
    EXPECT_EQ(countKind(*motive, AI::AppraisalKind::BodyFound), 0);
}

TEST(MotiveAppraisal, BodyFoundSetsTheRingAndDoesNotRelatchHorror)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 4, true);
    const Entity body  = yard.spawn(Vector3f{ 10.0f, 1.0f, 12.0f }, 4, true);
    const Entity later = yard.spawn(Vector3f{ 10.0f, 1.0f, 50.0f }, 4, true);
    yard.world.get<AiAgentComponent>(later)->forward = Vector3f{ 0.0f, 0.0f, -1.0f };
    kill(yard.world, body);
    yard.world.get<AiAgentComponent>(body)->deadFor = 1.0f;

    yard.tick(0.05f);

    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    EXPECT_FLOAT_EQ(motive->horror, 0.80f);
    bool latched = false;
    for (const AI::HorrorLatch& latch : motive->horrorLatch)
    {
        if (latch.source == body.id() && latch.applied > 0.79f)
            latched = true;
    }
    EXPECT_TRUE(latched);
    const AI::Appraisal* found = findKind(*motive, AI::AppraisalKind::BodyFound);
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(countKind(*motive, AI::AppraisalKind::BodyFound), 1);
    EXPECT_NEAR(found->intensity, 1.0f, 1.0e-4f);
    EXPECT_EQ(found->source, body.id());
    EXPECT_FLOAT_EQ(motiveOf(yard.world, later)->horror, 0.0f);
    EXPECT_EQ(countKind(*motiveOf(yard.world, later), AI::AppraisalKind::BodyFound), 0);

    const float dt = 0.05f;
    yard.tick(dt);
    EXPECT_NEAR(motive->horror, 0.80f - 0.015f * dt, 1.0e-4f);
    EXPECT_EQ(countKind(*motive, AI::AppraisalKind::BodyFound), 1);

    yard.world.get<TransformComponent>(later)->position = Vector3f{ 10.0f, 1.0f, 14.0f };
    yard.world.get<AiAgentComponent>(later)->forward    = Vector3f{ 0.0f, 0.0f, -1.0f };
    const float guardHorror = motive->horror;
    std::vector<std::string> logs;
    {
        LogCapture capture(logs);
        yard.tick(dt);
    }
    EXPECT_EQ(countLog(logs, "Guard: found a body"), 0);
    EXPECT_EQ(countKind(*motive, AI::AppraisalKind::BodyFound), 1);
    EXPECT_NEAR(motive->horror, guardHorror - 0.015f * dt, 1.0e-4f);
    AI::MotiveComponent* witness = motiveOf(yard.world, later);
    ASSERT_NE(witness, nullptr);
    EXPECT_FLOAT_EQ(witness->horror, 0.80f);
    const AI::Appraisal* witnessBody = findKind(*witness, AI::AppraisalKind::BodyFound);
    ASSERT_NE(witnessBody, nullptr);
    EXPECT_EQ(countKind(*witness, AI::AppraisalKind::BodyFound), 1);
    EXPECT_NEAR(witnessBody->intensity, 1.0f, 1.0e-4f);
    EXPECT_EQ(witnessBody->source, body.id());
}

TEST(MotiveAppraisal, SameFrameLaterNoteWinsTheColorTie)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    ASSERT_NE(motive, nullptr);
    motive->traits = {};
    motive->needs  = {};
    motive->horror = 0.0f;

    const AI::MotiveTuning& tuning = AI::motiveTables().tuning;
    AI::noteAppraisal(motive->ring, motive->traits, motive->needs, AI::AppraisalKind::SoundWeapon, 1.0f, 7, false, tuning);
    AI::noteAppraisal(motive->ring, motive->traits, motive->needs, AI::AppraisalKind::Dialogue, 0.3f, 7, false, tuning);
    AI::noteAppraisal(motive->ring, motive->traits, motive->needs, AI::AppraisalKind::LosePlayer, 0.5f, 7, false, tuning);
    // A full ring can drop the later note into an earlier slot. Park it between the other two.
    AI::Appraisal weapon   = motive->ring[0];
    AI::Appraisal talk     = motive->ring[1];
    AI::Appraisal lose     = motive->ring[2];
    motive->ring[0]        = weapon;
    motive->ring[1]        = lose;
    motive->ring[2]        = talk;
    motive->needs          = {};

    yard.tick(0.0f);

    const AI::Appraisal* earlier = findKind(*motive, AI::AppraisalKind::SoundWeapon);
    const AI::Appraisal* later   = findKind(*motive, AI::AppraisalKind::LosePlayer);
    const AI::Appraisal* last    = findKind(*motive, AI::AppraisalKind::Dialogue);
    ASSERT_NE(earlier, nullptr);
    ASSERT_NE(later, nullptr);
    ASSERT_NE(last, nullptr);
    EXPECT_FLOAT_EQ(earlier->age, later->age);
    EXPECT_FLOAT_EQ(later->age, last->age);
    EXPECT_GT(later->stamp, earlier->stamp);
    EXPECT_GT(later->stamp, last->stamp);
    const int fear = static_cast<int>(AI::AffectId::Fear);
    EXPECT_GT(earlier->color[fear], later->color[fear]);
    EXPECT_GT(later->color[fear], last->color[fear]);
    EXPECT_NEAR(motive->last.fearScore, 0.15f * later->color[fear], 1.0e-4f);
    EXPECT_FLOAT_EQ(motive->needs.safety, 0.0f);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(guard)->fleeLeft, 0.0f);
}

namespace
{

    struct ApplyFlag
    {
        bool saved;

        explicit ApplyFlag(bool next) :
            saved(AI::motiveTables().tuning.applyOutputs)
        {
            AI::motiveTables().tuning.applyOutputs = next;
        }

        ~ApplyFlag()
        {
            AI::motiveTables().tuning.applyOutputs = saved;
        }

        ApplyFlag(const ApplyFlag&)            = delete;
        ApplyFlag& operator=(const ApplyFlag&) = delete;
    };

    float patrolFrac(EntityID id)
    {
        const float x = std::sin(static_cast<float>(id) * 12.9898f + 78.233f) * 43758.5453f;
        return 0.32f + 0.08f * (x - std::floor(x));
    }

    float xzMoved(const Vector3f& from, const Vector3f& to)
    {
        const float dx = to.x - from.x;
        const float dz = to.z - from.z;
        return std::sqrt(dx * dx + dz * dz);
    }

    void zeroTraits(AI::MotiveComponent& motive)
    {
        motive.traits = {};
    }

    void standPatrol(World& world, Entity e, const Vector3f& pos)
    {
        AiAgentComponent* agent = world.get<AiAgentComponent>(e);
        ASSERT_NE(agent, nullptr);
        agent->authoredMove  = true;
        agent->walkSpeed     = 4.0f;
        agent->acceleration  = 0.0f;
        agent->aware         = {};
        agent->fleeLeft      = 0.0f;
        agent->planarVelocity = {};
        const Vector3f goal{ pos.x, pos.y, pos.z + 40.0f };
        PatrolComponent patrol;
        patrol.points.push_back(goal);
        world.emplace<PatrolComponent>(e, std::move(patrol));
        PathAgentComponent* path = world.get<PathAgentComponent>(e);
        ASSERT_NE(path, nullptr);
        path->path.points.clear();
        path->path.points.push_back(goal);
        path->waypoint  = 0;
        path->repathAt  = 1000.0f;
        agent->wanderDest = Vector3f{ goal.x, 0.0f, goal.z };
    }

    int g_cueCount = 0;

    void countCue(void*, Entity, const char*)
    {
        ++g_cueCount;
    }

} // namespace

TEST(MotiveApply, TwoProfilesLeaveAwarenessSettingsAlone)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const AI::AwarenessSettings before = yard.ai.awarenessSettings();
    const Entity nervous = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    const Entity steady  = yard.spawn(Vector3f{ 40.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* nervousMotive = motiveOf(yard.world, nervous);
    AI::MotiveComponent* steadyMotive  = motiveOf(yard.world, steady);
    ASSERT_NE(nervousMotive, nullptr);
    ASSERT_NE(steadyMotive, nullptr);
    zeroTraits(*nervousMotive);
    zeroTraits(*steadyMotive);
    nervousMotive->traits.v[static_cast<int>(AI::TraitId::Neuroticism)] = 0.85f;
    AiAgentComponent* nervousAgent = yard.world.get<AiAgentComponent>(nervous);
    AiAgentComponent* steadyAgent  = yard.world.get<AiAgentComponent>(steady);
    ASSERT_NE(nervousAgent, nullptr);
    ASSERT_NE(steadyAgent, nullptr);
    nervousAgent->aware.alertness = AI::Alertness::Investigating;
    steadyAgent->aware.alertness  = AI::Alertness::Investigating;
    nervousAgent->aware.stateTime = 9.5f;
    steadyAgent->aware.stateTime  = 9.5f;
    nervousAgent->aware.noticePos = Vector3f{ 10.0f, 1.0f, 10.0f };
    steadyAgent->aware.noticePos  = Vector3f{ 40.0f, 1.0f, 10.0f };

    yard.tick(0.6f);

    const AI::AwarenessSettings after = yard.ai.awarenessSettings();
    EXPECT_FLOAT_EQ(after.investigateSeconds, before.investigateSeconds);
    EXPECT_FLOAT_EQ(after.searchSeconds, before.searchSeconds);
    EXPECT_FLOAT_EQ(after.instantRange, before.instantRange);
    EXPECT_FLOAT_EQ(after.fillNear, before.fillNear);
    EXPECT_FLOAT_EQ(after.bodyRange, before.bodyRange);
    EXPECT_NEAR(nervousMotive->last.investigateTimeMul, 1.17f, 1.0e-3f);
    EXPECT_NEAR(steadyMotive->last.investigateTimeMul, 1.0f, 1.0e-3f);
    EXPECT_EQ(nervousAgent->aware.alertness, AI::Alertness::Investigating);
    EXPECT_EQ(steadyAgent->aware.alertness, AI::Alertness::Calm);
    EXPECT_NE(yard.world.get<BrainComponent>(nervous)->brain->leaf(), AI::Leaf::Flee);
}

TEST(MotiveApply, SoundDelayScalesPerGuardAndPointBlankDoesNot)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity nervous = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    const Entity steady  = yard.spawn(Vector3f{ 40.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* nervousMotive = motiveOf(yard.world, nervous);
    AI::MotiveComponent* steadyMotive  = motiveOf(yard.world, steady);
    ASSERT_NE(nervousMotive, nullptr);
    ASSERT_NE(steadyMotive, nullptr);
    zeroTraits(*nervousMotive);
    zeroTraits(*steadyMotive);
    nervousMotive->traits.v[static_cast<int>(AI::TraitId::Neuroticism)] = 0.85f;
    nervousMotive->traits.v[static_cast<int>(AI::TraitId::Openness)]     = 0.1f;

    auto armWait = [](AiAgentComponent* agent) {
        agent->aware.alertness       = AI::Alertness::Suspicious;
        agent->aware.heardOnly       = true;
        agent->aware.stateTime       = 0.95f;
        agent->soundInvestigateDelay = 1.0f;
    };
    AiAgentComponent* nervousAgent = yard.world.get<AiAgentComponent>(nervous);
    AiAgentComponent* steadyAgent  = yard.world.get<AiAgentComponent>(steady);
    ASSERT_NE(nervousAgent, nullptr);
    ASSERT_NE(steadyAgent, nullptr);
    armWait(nervousAgent);
    armWait(steadyAgent);

    yard.tick(0.2f);

    EXPECT_EQ(nervousAgent->aware.alertness, AI::Alertness::Suspicious);
    EXPECT_EQ(steadyAgent->aware.alertness, AI::Alertness::Investigating);
    EXPECT_NEAR(nervousAgent->soundInvestigateDelay, 1.0f, 1.0e-4f);

    armWait(nervousAgent);
    yard.ai.addNoise(Vector3f{ 10.0f, 1.0f, 12.0f }, 48.0f, 4.0f, 0, Audio::StimulusKind::Weapon);
    yard.tick(0.0f);
    EXPECT_EQ(nervousAgent->aware.alertness, AI::Alertness::Alert);
    EXPECT_FLOAT_EQ(nervousAgent->soundInvestigateDelay, 0.0f);
    EXPECT_FLOAT_EQ(nervousAgent->fleeLeft, 0.0f);
}

TEST(MotiveApply, LoseUsesMemorySecTimesScale)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    BrainComponent* brain = yard.world.get<BrainComponent>(guard);
    ASSERT_NE(motive, nullptr);
    ASSERT_NE(brain, nullptr);
    ASSERT_NE(brain->brain, nullptr);
    zeroTraits(*motive);
    motive->traits.v[static_cast<int>(AI::TraitId::Neuroticism)] = 0.9f;
    brain->brain->tick(0.0f, true, false);
    ASSERT_EQ(brain->brain->leaf(), AI::Leaf::Chase);

    yard.tick(0.0f);

    EXPECT_NEAR(motive->last.memoryMul, 1.27f, 1.0e-3f);
    EXPECT_EQ(brain->brain->leaf(), AI::Leaf::Memory);
    const float sec = brain->brain->graph().paramFloat("memorySec", 0.0f);
    EXPECT_NEAR(sec, AI::Brain::kMemorySec, 1.0e-4f);
    EXPECT_NEAR(brain->brain->memoryLeft(), sec * 1.27f, 1.0e-3f);
}

TEST(MotiveApply, PatrolIgnoresInjuryAndLegDoesNotStackOnHitVolumes)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Vector3f healthyPos{ 8.0f, 1.0f, 10.0f };
    const Vector3f injuredPos{ 20.0f, 1.0f, 10.0f };
    const Vector3f legPos{ 32.0f, 1.0f, 10.0f };
    const Vector3f chestPos{ 44.0f, 1.0f, 10.0f };
    const Vector3f dutyPos{ 56.0f, 1.0f, 10.0f };
    const Entity healthy = yard.spawn(healthyPos, 1, true);
    const Entity injured = yard.spawn(injuredPos, 1, true);
    const Entity leg     = yard.spawn(legPos, 1, true);
    const Entity chest   = yard.spawn(chestPos, 1, true);
    const Entity duty    = yard.spawn(dutyPos, 1, true);
    ASSERT_TRUE(healthy.valid());

    for (Entity e : { healthy, injured, leg, chest, duty })
    {
        AI::MotiveComponent* motive = motiveOf(yard.world, e);
        ASSERT_NE(motive, nullptr);
        zeroTraits(*motive);
        standPatrol(yard.world, e, yard.world.get<TransformComponent>(e)->position);
    }
    HealthComponent* hurt = yard.world.get<HealthComponent>(injured);
    HealthComponent* dutyHp = yard.world.get<HealthComponent>(duty);
    ASSERT_NE(hurt, nullptr);
    ASSERT_NE(dutyHp, nullptr);
    hurt->health.restore(hurt->health.maxHp() * 0.4f, 0.0f);
    dutyHp->health.restore(dutyHp->health.maxHp() * 0.4f, 0.0f);
    motiveOf(yard.world, duty)->traits.v[static_cast<int>(AI::TraitId::Conscientiousness)] = 0.85f;
    Combat::HitVolumesComponent* legVolumes   = yard.world.get<Combat::HitVolumesComponent>(leg);
    Combat::HitVolumesComponent* chestVolumes = yard.world.get<Combat::HitVolumesComponent>(chest);
    ASSERT_NE(legVolumes, nullptr);
    ASSERT_NE(chestVolumes, nullptr);
    legVolumes->disableTimer[Combat::hitPartIndex(Combat::HitPart::RightLeg)] = 10.0f;
    chestVolumes->disableTimer[Combat::hitPartIndex(Combat::HitPart::Chest)]  = 10.0f;

    const Vector3f healthyFrom = yard.world.get<TransformComponent>(healthy)->position;
    const Vector3f injuredFrom = yard.world.get<TransformComponent>(injured)->position;
    const Vector3f legFrom     = yard.world.get<TransformComponent>(leg)->position;
    const Vector3f chestFrom   = yard.world.get<TransformComponent>(chest)->position;
    const Vector3f dutyFrom    = yard.world.get<TransformComponent>(duty)->position;
    yard.tick(0.2f);

    const float healthyMoved = xzMoved(healthyFrom, yard.world.get<TransformComponent>(healthy)->position);
    ASSERT_GT(healthyMoved, 0.05f);
    const float injuredRatio = xzMoved(injuredFrom, yard.world.get<TransformComponent>(injured)->position) / healthyMoved;
    const float legRatio     = xzMoved(legFrom, yard.world.get<TransformComponent>(leg)->position) / healthyMoved;
    const float chestRatio   = xzMoved(chestFrom, yard.world.get<TransformComponent>(chest)->position) / healthyMoved;
    const float dutyRatio    = xzMoved(dutyFrom, yard.world.get<TransformComponent>(duty)->position) / healthyMoved;
    const float healthyFrac  = patrolFrac(healthy.id());
    EXPECT_NEAR(injuredRatio, patrolFrac(injured.id()) / healthyFrac, 0.01f);
    EXPECT_NEAR(legRatio, 0.65f * patrolFrac(leg.id()) / healthyFrac, 0.01f);
    EXPECT_NEAR(chestRatio, patrolFrac(chest.id()) / healthyFrac, 0.01f);
    EXPECT_NEAR(dutyRatio, 1.1275f * patrolFrac(duty.id()) / healthyFrac, 0.01f);
    EXPECT_TRUE(AI::motiveHasTag(motiveOf(yard.world, leg)->last.tags, AI::MotiveTag::Limb));
    EXPECT_TRUE(AI::motiveHasTag(motiveOf(yard.world, chest)->last.tags, AI::MotiveTag::Limb));
    EXPECT_FALSE(AI::motiveHasTag(motiveOf(yard.world, healthy)->last.tags, AI::MotiveTag::Limb));
    EXPECT_EQ(yard.world.get<BrainComponent>(injured)->brain->leaf(), AI::Leaf::Wander);
}

TEST(MotiveApply, FearGateFleesOutsideChaseAndRespectsTheHold)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    g_cueCount = 0;
    yard.ai.setHunterCue(&countCue, nullptr);

    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 2, true);
    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    BrainComponent* brain = yard.world.get<BrainComponent>(guard);
    ASSERT_NE(motive, nullptr);
    ASSERT_NE(brain, nullptr);
    zeroTraits(*motive);
    motive->traits.v[static_cast<int>(AI::TraitId::Agreeableness)] = 0.4f;
    motive->horror = 0.80f;
    motive->shoutUnanswered = true;
    motive->needs.squad = 0.0f;
    motive->needs.duty  = 0.0f;

    yard.tick(0.0f);

    EXPECT_GE(motive->last.fearScore, 0.75f);
    EXPECT_EQ(brain->brain->leaf(), AI::Leaf::Flee);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(guard)->fleeLeft, 4.0f);
    EXPECT_EQ(yard.world.get<AiAgentComponent>(guard)->aware.alertness, AI::Alertness::Calm);
    EXPECT_NEAR(motive->needs.squad, 0.15f, 1.0e-4f);
    EXPECT_NEAR(motive->needs.duty, 0.20f, 1.0e-4f);
    EXPECT_FALSE(motive->shoutUnanswered);
    EXPECT_EQ(g_cueCount, 0);

    const float squad = motive->needs.squad;
    const float duty  = motive->needs.duty;
    yard.tick(0.0f);
    EXPECT_FLOAT_EQ(motive->needs.squad, squad);
    EXPECT_FLOAT_EQ(motive->needs.duty, duty);
    EXPECT_EQ(g_cueCount, 0);

    const Entity held = yard.spawn(Vector3f{ 30.0f, 1.0f, 10.0f }, 2, true);
    AI::MotiveComponent* heldMotive = motiveOf(yard.world, held);
    BrainComponent* heldBrain = yard.world.get<BrainComponent>(held);
    ASSERT_NE(heldMotive, nullptr);
    ASSERT_NE(heldBrain, nullptr);
    zeroTraits(*heldMotive);
    heldMotive->horror = 0.80f;
    heldBrain->brain->tick(0.0f, true, false);
    ASSERT_EQ(heldBrain->brain->leaf(), AI::Leaf::Chase);
    heldMotive->chaseHold = 1.0f;
    yard.tick(0.0f);
    EXPECT_GE(heldMotive->last.fearScore, 0.75f);
    EXPECT_LT(heldMotive->last.fearScore, 0.90f);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(held)->fleeLeft, 0.0f);
    EXPECT_NE(heldBrain->brain->leaf(), AI::Leaf::Flee);

    const Entity now = yard.spawn(Vector3f{ 50.0f, 1.0f, 10.0f }, 2, true);
    AI::MotiveComponent* nowMotive = motiveOf(yard.world, now);
    BrainComponent* nowBrain = yard.world.get<BrainComponent>(now);
    ASSERT_NE(nowMotive, nullptr);
    ASSERT_NE(nowBrain, nullptr);
    zeroTraits(*nowMotive);
    nowMotive->horror = 0.90f;
    nowBrain->brain->tick(0.0f, true, false);
    ASSERT_EQ(nowBrain->brain->leaf(), AI::Leaf::Chase);
    nowMotive->chaseHold = 1.0f;
    yard.tick(0.0f);
    EXPECT_GE(nowMotive->last.fearScore, 0.90f);
    EXPECT_EQ(nowBrain->brain->leaf(), AI::Leaf::Flee);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(now)->fleeLeft, 4.0f);
    EXPECT_EQ(g_cueCount, 0);
    yard.ai.setHunterCue(nullptr, nullptr);
}

TEST(MotiveApply, KillStillFleesACalmWitness)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity witness = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 3, true);
    const Entity victim  = yard.spawn(Vector3f{ 10.0f, 1.0f, 12.0f }, 3, true);
    AI::MotiveComponent* motive = motiveOf(yard.world, witness);
    ASSERT_NE(motive, nullptr);
    zeroTraits(*motive);
    motive->horror = 0.0f;
    yard.tick(0.0f);
    EXPECT_LT(motive->last.fearScore, 0.75f);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(witness)->fleeLeft, 0.0f);

    kill(yard.world, victim);
    yard.ai.onHunterKilled(yard.world, victim);
    EXPECT_EQ(yard.world.get<BrainComponent>(witness)->brain->leaf(), AI::Leaf::Flee);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(witness)->fleeLeft, 4.0f);
    EXPECT_LT(motive->last.fearScore, 0.75f);
}

TEST(MotiveApply, AssistNowFalseSkipsBeginAssist)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity victim = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    const Entity skip   = yard.spawn(Vector3f{ 13.0f, 1.0f, 10.0f }, 1, true);
    const Entity go     = yard.spawn(Vector3f{ 16.0f, 1.0f, 10.0f }, 1, true);
    const Entity plain  = yard.spawn(Vector3f{ 19.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* skipMotive  = motiveOf(yard.world, skip);
    AI::MotiveComponent* goMotive    = motiveOf(yard.world, go);
    AI::MotiveComponent* plainMotive = motiveOf(yard.world, plain);
    ASSERT_NE(skipMotive, nullptr);
    ASSERT_NE(goMotive, nullptr);
    ASSERT_NE(plainMotive, nullptr);
    skipMotive->last.apply     = true;
    skipMotive->last.assistNow = false;
    goMotive->last.apply       = true;
    goMotive->last.assistNow   = true;
    plainMotive->last.apply     = false;
    plainMotive->last.assistNow = false;

    yard.ai.onHunterAttacked(yard.world, victim, Vector3f{ 10.0f, 1.0f, 4.0f });

    EXPECT_NE(yard.world.get<BrainComponent>(skip)->brain->leaf(), AI::Leaf::Assist);
    EXPECT_FLOAT_EQ(yard.world.get<AiAgentComponent>(skip)->assistLeft, 0.0f);
    EXPECT_EQ(yard.world.get<BrainComponent>(go)->brain->leaf(), AI::Leaf::Assist);
    EXPECT_GT(yard.world.get<AiAgentComponent>(go)->assistLeft, 0.0f);
    EXPECT_EQ(yard.world.get<BrainComponent>(plain)->brain->leaf(), AI::Leaf::Assist);
    EXPECT_GT(yard.world.get<AiAgentComponent>(plain)->assistLeft, 0.0f);
}

TEST(MotiveApply, ApplyOffLeavesDelayPaceAndFlee)
{
    ApplyFlag off(false);
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity scared = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    const Entity fast   = yard.spawn(Vector3f{ 40.0f, 1.0f, 10.0f }, 1, true);
    const Entity plain  = yard.spawn(Vector3f{ 60.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* scaredMotive = motiveOf(yard.world, scared);
    AI::MotiveComponent* fastMotive   = motiveOf(yard.world, fast);
    AI::MotiveComponent* plainMotive  = motiveOf(yard.world, plain);
    ASSERT_NE(scaredMotive, nullptr);
    ASSERT_NE(fastMotive, nullptr);
    ASSERT_NE(plainMotive, nullptr);
    zeroTraits(*scaredMotive);
    zeroTraits(*fastMotive);
    zeroTraits(*plainMotive);
    scaredMotive->traits.v[static_cast<int>(AI::TraitId::Neuroticism)] = 0.85f;
    scaredMotive->horror = 1.0f;
    fastMotive->traits.v[static_cast<int>(AI::TraitId::Conscientiousness)] = 0.85f;
    AiAgentComponent* scaredAgent = yard.world.get<AiAgentComponent>(scared);
    ASSERT_NE(scaredAgent, nullptr);
    scaredAgent->aware.alertness       = AI::Alertness::Suspicious;
    scaredAgent->aware.heardOnly       = true;
    scaredAgent->aware.stateTime       = 0.95f;
    scaredAgent->soundInvestigateDelay = 1.0f;
    standPatrol(yard.world, fast, yard.world.get<TransformComponent>(fast)->position);
    standPatrol(yard.world, plain, yard.world.get<TransformComponent>(plain)->position);
    const Vector3f fastFrom  = yard.world.get<TransformComponent>(fast)->position;
    const Vector3f plainFrom = yard.world.get<TransformComponent>(plain)->position;

    yard.tick(0.2f);

    EXPECT_FALSE(scaredMotive->last.apply);
    EXPECT_GE(scaredMotive->last.fearScore, 0.75f);
    EXPECT_FLOAT_EQ(scaredAgent->fleeLeft, 0.0f);
    EXPECT_NE(yard.world.get<BrainComponent>(scared)->brain->leaf(), AI::Leaf::Flee);
    EXPECT_EQ(scaredAgent->aware.alertness, AI::Alertness::Investigating);
    const float plainMoved = xzMoved(plainFrom, yard.world.get<TransformComponent>(plain)->position);
    ASSERT_GT(plainMoved, 0.05f);
    const float fastRatio = xzMoved(fastFrom, yard.world.get<TransformComponent>(fast)->position) / plainMoved;
    EXPECT_NEAR(fastRatio, patrolFrac(fast.id()) / patrolFrac(plain.id()), 0.01f);
}

TEST(MotiveApply, SearchRadiusUsesTheSquaredMul)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity open = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    const Entity shut = yard.spawn(Vector3f{ 50.0f, 1.0f, 10.0f }, 1, true);
    AI::MotiveComponent* openMotive = motiveOf(yard.world, open);
    AI::MotiveComponent* shutMotive = motiveOf(yard.world, shut);
    ASSERT_NE(openMotive, nullptr);
    ASSERT_NE(shutMotive, nullptr);
    zeroTraits(*openMotive);
    zeroTraits(*shutMotive);
    openMotive->traits.v[static_cast<int>(AI::TraitId::Openness)] = 1.0f;

    auto armSearch = [](AiAgentComponent* agent, const Vector3f& pos) {
        agent->aware.alertness = AI::Alertness::Searching;
        agent->aware.noticePos = pos;
        agent->lookLeft        = 0.0f;
        agent->searchDest      = pos;
    };
    AiAgentComponent* openAgent = yard.world.get<AiAgentComponent>(open);
    AiAgentComponent* shutAgent = yard.world.get<AiAgentComponent>(shut);
    ASSERT_NE(openAgent, nullptr);
    ASSERT_NE(shutAgent, nullptr);
    const Vector3f openPos = yard.world.get<TransformComponent>(open)->position;
    const Vector3f shutPos = yard.world.get<TransformComponent>(shut)->position;
    armSearch(openAgent, openPos);
    armSearch(shutAgent, shutPos);
    const Vector3f openHide{ openPos.x, openPos.y, openPos.z + 13.0f };
    const Vector3f shutHide{ shutPos.x, shutPos.y, shutPos.z + 13.0f };
    yard.ai.setHideSpots({ openHide, shutHide });

    yard.tick(0.0f);

    EXPECT_NEAR(openMotive->last.searchRadiusMul, 1.20f, 1.0e-3f);
    EXPECT_NEAR(shutMotive->last.searchRadiusMul, 1.0f, 1.0e-3f);
    EXPECT_NEAR(openAgent->searchDest.x, openHide.x, 1.0e-3f);
    EXPECT_NEAR(openAgent->searchDest.z, openHide.z, 1.0e-3f);
    EXPECT_GT(std::fabs(shutAgent->searchDest.z - shutHide.z), 1.0f);
}

TEST(MotiveApply, ShoutClearsOnChaseAssistOrAnswerSeconds)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));

    const Entity chasing = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 2, true);
    AI::MotiveComponent* chaseMotive = motiveOf(yard.world, chasing);
    BrainComponent* chaseBrain = yard.world.get<BrainComponent>(chasing);
    ASSERT_NE(chaseMotive, nullptr);
    ASSERT_NE(chaseBrain, nullptr);
    zeroTraits(*chaseMotive);
    chaseMotive->needs.squad = 0.0f;
    chaseMotive->needs.duty  = 0.0f;
    chaseBrain->brain->tick(0.0f, true, false);
    ASSERT_EQ(chaseBrain->brain->leaf(), AI::Leaf::Chase);
    chaseMotive->shoutUnanswered = true;
    chaseMotive->shoutAge        = 1.0f;
    yard.tick(0.0f);
    EXPECT_FALSE(chaseMotive->shoutUnanswered);
    EXPECT_FLOAT_EQ(chaseMotive->shoutAge, 0.0f);
    EXPECT_FLOAT_EQ(chaseMotive->needs.squad, 0.0f);
    EXPECT_FLOAT_EQ(chaseMotive->needs.duty, 0.0f);

    const Entity assisting = yard.spawn(Vector3f{ 24.0f, 1.0f, 10.0f }, 2, true);
    AI::MotiveComponent* assistMotive = motiveOf(yard.world, assisting);
    BrainComponent* assistBrain = yard.world.get<BrainComponent>(assisting);
    ASSERT_NE(assistMotive, nullptr);
    ASSERT_NE(assistBrain, nullptr);
    zeroTraits(*assistMotive);
    assistBrain->brain->onAssist();
    ASSERT_EQ(assistBrain->brain->leaf(), AI::Leaf::Assist);
    assistMotive->shoutUnanswered = true;
    assistMotive->shoutAge        = 1.0f;
    yard.tick(0.0f);
    EXPECT_FALSE(assistMotive->shoutUnanswered);
    EXPECT_FLOAT_EQ(assistMotive->shoutAge, 0.0f);
    EXPECT_FLOAT_EQ(assistMotive->needs.squad, 0.0f);
    EXPECT_FLOAT_EQ(assistMotive->needs.duty, 0.0f);

    const Entity waiting = yard.spawn(Vector3f{ 40.0f, 1.0f, 10.0f }, 2, true);
    AI::MotiveComponent* waitMotive = motiveOf(yard.world, waiting);
    ASSERT_NE(waitMotive, nullptr);
    zeroTraits(*waitMotive);
    waitMotive->shoutUnanswered = true;
    waitMotive->shoutAge        = 1.0f;
    yard.tick(0.2f);
    EXPECT_TRUE(waitMotive->shoutUnanswered);
    EXPECT_NEAR(waitMotive->shoutAge, 1.2f, 1.0e-4f);
    EXPECT_FLOAT_EQ(waitMotive->needs.squad, 0.0f);
    EXPECT_FLOAT_EQ(waitMotive->needs.duty, 0.0f);

    waitMotive->shoutAge = 8.0f;
    yard.tick(0.0f);
    EXPECT_FALSE(waitMotive->shoutUnanswered);
    EXPECT_FLOAT_EQ(waitMotive->shoutAge, 0.0f);
    EXPECT_FLOAT_EQ(waitMotive->needs.squad, 0.0f);
    EXPECT_FLOAT_EQ(waitMotive->needs.duty, 0.0f);

    ApplyFlag off(false);
    const Entity plain = yard.spawn(Vector3f{ 52.0f, 1.0f, 10.0f }, 2, true);
    AI::MotiveComponent* plainMotive = motiveOf(yard.world, plain);
    ASSERT_NE(plainMotive, nullptr);
    zeroTraits(*plainMotive);
    plainMotive->shoutUnanswered = true;
    plainMotive->shoutAge        = 8.0f;
    yard.tick(0.0f);
    EXPECT_FALSE(plainMotive->last.apply);
    EXPECT_TRUE(plainMotive->shoutUnanswered);
    EXPECT_FLOAT_EQ(plainMotive->shoutAge, 8.0f);
}

TEST(MotiveApply, DuelCircleUsesAttackPauseMul)
{
    Yard yard;
    ASSERT_TRUE(yard.setup(25.0f));
    const Entity guard = yard.spawn(Vector3f{ 10.0f, 1.0f, 10.0f }, 1, true);
    const Entity player = yard.world.createEntity();
    TransformComponent pxf{};
    pxf.position = Vector3f{ 10.0f, 1.0f, 12.0f };
    yard.world.emplace<TransformComponent>(player, pxf);
    yard.world.emplace<HealthComponent>(player);

    AI::MotiveComponent* motive = motiveOf(yard.world, guard);
    AiAgentComponent* agent = yard.world.get<AiAgentComponent>(guard);
    BrainComponent* brain = yard.world.get<BrainComponent>(guard);
    ASSERT_NE(motive, nullptr);
    ASSERT_NE(agent, nullptr);
    ASSERT_NE(brain, nullptr);
    zeroTraits(*motive);
    motive->traits.v[static_cast<int>(AI::TraitId::Agreeableness)] = -1.0f;
    motive->needs.fatigue = 1.0f;
    motive->needs.hunger  = 1.0f;
    agent->aware.alertness = AI::Alertness::Alert;
    agent->aware.seesNow   = true;
    agent->inDuel          = false;
    agent->forward         = Vector3f{ 0.0f, 0.0f, 1.0f };

    const float dt = 0.05f;
    yard.ai.tickHunters(yard.world, yard.terrain, false, dt, player);

    EXPECT_NEAR(motive->last.attackPauseMul, 1.30f, 1.0e-3f);
    EXPECT_NEAR(motive->last.attackGapMul, 1.15f, 1.0e-3f);
    EXPECT_EQ(brain->brain->leaf(), AI::Leaf::Chase);
    const float span = 1.5f;
    const float frac = std::fmod(static_cast<float>(guard.id()) * 0.618f + dt * 7.31f, 1.0f);
    const float base = 1.5f + frac * span;
    EXPECT_NEAR(agent->circleLeft, base * motive->last.attackPauseMul - dt, 1.0e-3f);
    EXPECT_GT(std::fabs(agent->circleLeft - (base * motive->last.attackGapMul - dt)), 0.05f);
}
