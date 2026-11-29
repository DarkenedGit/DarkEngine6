#include <gtest/gtest.h>

#include "AI/AiComponents.h"
#include "AI/AiSystem.h"
#include "AI/Awareness.h"
#include "AI/Motive.h"
#include "AI/MotiveSample.h"
#include "Assets/AssetManager.h"
#include "Character/HealthComponent.h"
#include "Combat/HitPart.h"
#include "Combat/HitVolumes.h"
#include "Combat/PoiseComponent.h"
#include "Combat/StatusEffectComponent.h"
#include "Combat/StatusId.h"
#include "Core/AssetPinTable.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/AABox3f.h"
#include "Math/Vector3f.h"
#include "Terrain/HeightMap.h"
#include "Terrain/TerrainGrid.h"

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
    EXPECT_FALSE(motive->last.apply);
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
    EXPECT_FLOAT_EQ(agent->fleeLeft, 0.0f);
    EXPECT_EQ(yard.world.get<BrainComponent>(guard)->brain->leaf(), leafBefore);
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
