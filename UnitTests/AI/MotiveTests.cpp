#include <gtest/gtest.h>

#include "AI/Motive.h"
#include "Core/Log.h"

#include <string>
#include <vector>

using namespace Dark;
using namespace Dark::AI;

namespace
{
    float trait(const TraitVector& traits, TraitId id)
    {
        return traits.v[static_cast<int>(id)];
    }

    TraitVector traitsOf(float openness, float conscientiousness, float extraversion, float agreeableness, float neuroticism)
    {
        TraitVector traits;
        traits.v[static_cast<int>(TraitId::Openness)]          = openness;
        traits.v[static_cast<int>(TraitId::Conscientiousness)] = conscientiousness;
        traits.v[static_cast<int>(TraitId::Extraversion)]      = extraversion;
        traits.v[static_cast<int>(TraitId::Agreeableness)]     = agreeableness;
        traits.v[static_cast<int>(TraitId::Neuroticism)]       = neuroticism;
        return traits;
    }

    std::vector<std::string>* g_logs     = nullptr;
    LogCategory               g_category = LogCategory::Core;

    void captureLog(LogLevel, LogCategory category, const char* message)
    {
        g_category = category;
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

    bool logContains(const std::vector<std::string>& logs, const char* needle)
    {
        for (const std::string& line : logs)
        {
            if (line.find(needle) != std::string::npos)
                return true;
        }
        return false;
    }
} // namespace

TEST(Motive, AllZerosReproduceNeutralMultipliers)
{
    MotiveTuning tuning{};
    tuning.applyOutputs    = true;
    const MotiveOutput out = scoreMotive({}, {}, 0.0f, {}, nullptr, tuning);
    EXPECT_TRUE(out.apply);
    EXPECT_NEAR(out.soundDelayMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.investigateTimeMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.searchTimeMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.searchRadiusMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.patrolPaceMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.investigatePaceMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.memoryMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.attackPauseMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.attackGapMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.barkVolumeMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.cuePitchMul, 1.0f, 1.0e-5f);
    EXPECT_NEAR(out.fearScore, 0.0f, 1.0e-5f);
    EXPECT_EQ(out.pitchAdd, 0);
    EXPECT_EQ(out.rateAdd, 0);
    EXPECT_FALSE(out.hardFlee);
    EXPECT_TRUE(out.assistNow);
    EXPECT_FALSE(out.quietBark);
    EXPECT_FALSE(out.preferDuty);
    EXPECT_EQ(out.tags, 0u);
}

TEST(Motive, WorkedShotScoresGuardAAndGuardB)
{
    const float intensity = appraisalIntensity(4.0f, 8.0f, 48.0f);
    EXPECT_NEAR(intensity, 0.8333f, 1.0e-4f);

    MotiveTuning tuning{};
    tuning.applyOutputs = true;

    TraitVector traitsA = traitsOf(0.0f, -0.1f, 0.1f, -0.2f, 0.9f);
    NeedVector  needsA;
    needsA.hunger  = 0.72f;
    needsA.fatigue = 0.10f;
    needsA.safety  = 0.25f;
    needsA.duty    = 0.10f;
    MotiveBodySample bodyA;
    bodyA.hpLoss          = 0.60f;
    bodyA.bleed           = true;
    bodyA.timeSinceDamage = 100.0f;

    Appraisal ringA[kAppraisalSlots]{};
    noteAppraisal(ringA, traitsA, needsA, AppraisalKind::SoundWeapon, intensity, 9);
    const MotiveOutput outA = scoreMotive(traitsA, needsA, 0.70f, bodyA, ringA[0].color, tuning);
    EXPECT_NEAR(sampleInjury(bodyA), 0.57f, 1.0e-4f);
    EXPECT_NEAR(painLevelFromInjury(sampleInjury(bodyA)), 5.7f, 1.0e-3f);
    EXPECT_NEAR(needsA.safety, 0.575f, 1.0e-3f);
    EXPECT_NEAR(outA.soundDelayMul, 2.102f, 1.0e-3f);
    EXPECT_NEAR(outA.fearScore, 1.0f, 1.0e-4f);
    EXPECT_TRUE(outA.hardFlee);
    EXPECT_TRUE(outA.quietBark);
    EXPECT_TRUE(motiveHasTag(outA.tags, MotiveTag::Hurt));
    EXPECT_TRUE(motiveHasTag(outA.tags, MotiveTag::Bleeding));
    EXPECT_TRUE(motiveHasTag(outA.tags, MotiveTag::Hungry));
    EXPECT_TRUE(motiveHasTag(outA.tags, MotiveTag::Horror));
    EXPECT_TRUE(motiveHasTag(outA.tags, MotiveTag::Shaken));
    EXPECT_FALSE(motiveHasTag(outA.tags, MotiveTag::Sore));
    EXPECT_FALSE(motiveHasTag(outA.tags, MotiveTag::Crippled));
    EXPECT_FALSE(motiveHasTag(outA.tags, MotiveTag::Acute));

    TraitVector traitsB = traitsOf(0.2f, 0.85f, 0.55f, 0.45f, -0.4f);
    NeedVector  needsB;
    needsB.hunger  = 0.05f;
    needsB.fatigue = 0.05f;
    needsB.safety  = 0.05f;
    needsB.duty    = 0.15f;
    Appraisal ringB[kAppraisalSlots]{};
    noteAppraisal(ringB, traitsB, needsB, AppraisalKind::SoundWeapon, intensity, 9);
    const MotiveOutput outB = scoreMotive(traitsB, needsB, 0.0f, {}, ringB[0].color, tuning);
    EXPECT_NEAR(outB.soundDelayMul, 0.9675f, 1.0e-4f);
    EXPECT_NEAR(outB.fearScore, 0.0f, 1.0e-4f);
    EXPECT_FALSE(outB.hardFlee);
    EXPECT_TRUE(outB.assistNow);

    const MotiveOutput witnessed = scoreMotive(traitsB, needsB, 0.70f, {}, ringB[0].color, tuning);
    EXPECT_NEAR(witnessed.fearScore, 0.372f, 1.0e-3f);
    EXPECT_FALSE(witnessed.hardFlee);
}

TEST(Motive, InjuryBandsAndLimbs)
{
    MotiveBodySample bleeding;
    bleeding.hpLoss = 0.60f;
    bleeding.bleed  = true;
    EXPECT_NEAR(sampleInjury(bleeding), 0.57f, 1.0e-4f);
    EXPECT_NEAR(sampleInjuryPace(bleeding), 0.57f, 1.0e-4f);

    MotiveBodySample legs;
    legs.disabledLegs = 2;
    legs.headDisabled = true;
    EXPECT_NEAR(sampleInjury(legs), 0.24f, 1.0e-4f);
    EXPECT_NEAR(sampleInjuryPace(legs), 0.0f, 1.0e-4f);
    MotiveOutput paced = scoreMotive({}, {}, 0.0f, legs, nullptr, {});
    EXPECT_NEAR(paced.investigatePaceMul, 1.0f, 1.0e-4f);
    EXPECT_NEAR(paced.patrolPaceMul, 1.0f, 1.0e-4f);
    EXPECT_TRUE(motiveHasTag(paced.tags, MotiveTag::Limb));

    MotiveBodySample torso;
    torso.chestDisabled = true;
    torso.waistDisabled = true;
    EXPECT_NEAR(sampleInjury(torso), 0.0f, 1.0e-5f);
    MotiveOutput limb = scoreMotive({}, {}, 0.0f, torso, nullptr, {});
    EXPECT_TRUE(motiveHasTag(limb.tags, MotiveTag::Limb));
    EXPECT_FALSE(motiveHasTag(limb.tags, MotiveTag::Sore));

    MotiveBodySample crippling;
    crippling.hpLoss = 1.0f;
    crippling.bleed  = true;
    crippling.poison = true;
    crippling.ignite = true;
    const float pain = painLevelFromInjury(sampleInjury(crippling));
    EXPECT_GE(pain, 8.0f);
    MotiveOutput crippled = scoreMotive({}, {}, 0.0f, crippling, nullptr, {});
    EXPECT_TRUE(motiveHasTag(crippled.tags, MotiveTag::Crippled));
    EXPECT_FALSE(motiveHasTag(crippled.tags, MotiveTag::Hurt));
}

TEST(Motive, HorrorLatchKeepsTheGreaterAdd)
{
    float       horror = 0.0f;
    HorrorLatch latch[kHorrorLatchSlots]{};
    noteHorror(horror, latch, 7, 0.45f);
    EXPECT_NEAR(horror, 0.45f, 1.0e-5f);
    noteHorror(horror, latch, 7, 0.80f);
    EXPECT_NEAR(horror, 0.80f, 1.0e-5f);
    noteHorror(horror, latch, 7, 0.65f);
    EXPECT_NEAR(horror, 0.80f, 1.0e-5f);
    EXPECT_NEAR(latch[0].applied, 0.80f, 1.0e-5f);

    float       separate = 0.0f;
    HorrorLatch sources[kHorrorLatchSlots]{};
    noteHorror(separate, sources, 1, 0.20f);
    noteHorror(separate, sources, 2, 0.30f);
    EXPECT_NEAR(separate, 0.50f, 1.0e-5f);

    float       full = 0.0f;
    HorrorLatch ring[kHorrorLatchSlots]{};
    noteHorror(full, ring, 1, 0.10f);
    noteHorror(full, ring, 2, 0.10f);
    noteHorror(full, ring, 3, 0.10f);
    noteHorror(full, ring, 4, 0.10f);
    noteHorror(full, ring, 5, 0.10f);
    EXPECT_NEAR(full, 0.50f, 1.0e-5f);
    EXPECT_EQ(ring[0].source, 2u);
    EXPECT_EQ(ring[3].source, 5u);
}

TEST(Motive, DiscardedJsonLeavesThePreviousCatalog)
{
    MotiveTuning tuning{};
    tuning.fleeEnter = 0.33f;
    std::string error;
    EXPECT_FALSE(parseMotiveTuning("{", tuning, &error));
    EXPECT_NEAR(tuning.fleeEnter, 0.33f, 1.0e-6f);
    EXPECT_FALSE(error.empty());
    error.clear();
    EXPECT_FALSE(parseMotiveTuning("[]", tuning, &error));
    EXPECT_NEAR(tuning.fleeEnter, 0.33f, 1.0e-6f);
    EXPECT_FALSE(parseMotiveTuning("null", tuning, &error));
    EXPECT_NEAR(tuning.fleeEnter, 0.33f, 1.0e-6f);

    PersonalityCatalog catalog;
    ASSERT_TRUE(parsePersonalityCatalog(R"({
        "version": 1,
        "archetypes": { "guard": { "conscientiousness": 0.15 } }
    })",
                                        catalog, &error));
    EXPECT_FALSE(parsePersonalityCatalog("{", catalog, &error));
    EXPECT_EQ(catalog.count, 1);
    EXPECT_NEAR(trait(catalog.archetypes[0].traits, TraitId::Conscientiousness), 0.15f, 1.0e-5f);
}

TEST(Motive, TraitRangeDoesNotClamp)
{
    PersonalityCatalog catalog;
    std::string        error;
    ASSERT_TRUE(parsePersonalityCatalog(R"({
        "version": 1,
        "archetypes": { "guard": { "conscientiousness": 0.15, "openness": -1, "neuroticism": 1 } }
    })",
                                        catalog, &error));
    EXPECT_NEAR(trait(catalog.archetypes[0].traits, TraitId::Openness), -1.0f, 1.0e-5f);
    EXPECT_NEAR(trait(catalog.archetypes[0].traits, TraitId::Neuroticism), 1.0f, 1.0e-5f);
    EXPECT_NEAR(trait(catalog.archetypes[0].traits, TraitId::Extraversion), 0.0f, 1.0e-5f);

    EXPECT_FALSE(parsePersonalityCatalog(R"({
        "version": 1,
        "archetypes": { "guard": { "neuroticism": 1.2 } }
    })",
                                         catalog, &error));
    EXPECT_NEAR(trait(catalog.archetypes[0].traits, TraitId::Conscientiousness), 0.15f, 1.0e-5f);
    EXPECT_NEAR(trait(catalog.archetypes[0].traits, TraitId::Neuroticism), 1.0f, 1.0e-5f);
    EXPECT_FALSE(error.empty());

    error.clear();
    EXPECT_FALSE(parsePersonalityCatalog(R"({
        "version": 1,
        "archetypes": { "guard": { "neuroticism": "high" } }
    })",
                                         catalog, &error));
    EXPECT_NEAR(trait(catalog.archetypes[0].traits, TraitId::Neuroticism), 1.0f, 1.0e-5f);

    EXPECT_FALSE(parsePersonalityCatalog(R"({ "version": 2, "archetypes": { "guard": {} } })", catalog, &error));
    EXPECT_EQ(catalog.count, 1);
}

TEST(Motive, UnknownArchetypeFallsBackToGuard)
{
    PersonalityCatalog catalog;
    std::string        error;
    ASSERT_TRUE(parsePersonalityCatalog(R"({
        "version": 1,
        "archetypes": { "guard": { "conscientiousness": 0.15 } }
    })",
                                        catalog, &error));

    std::vector<std::string> logs;
    TraitVector              resolved;
    {
        LogCapture capture(logs);
        EXPECT_FALSE(traitsForArchetype(catalog, "citizen", resolved));
    }
    EXPECT_NEAR(trait(resolved, TraitId::Conscientiousness), 0.15f, 1.0e-5f);
    EXPECT_EQ(g_category, LogCategory::AI);
    EXPECT_TRUE(logContains(logs, "citizen"));

    PersonalityCatalog empty;
    TraitVector        zeros;
    EXPECT_FALSE(traitsForArchetype(empty, "citizen", zeros));
    EXPECT_NEAR(trait(zeros, TraitId::Conscientiousness), 0.0f, 1.0e-5f);

    const PersonalityCatalog fallback = fallbackPersonalityCatalog();
    TraitVector              guard;
    EXPECT_TRUE(traitsForArchetype(fallback, "guard", guard));
    EXPECT_NEAR(trait(guard, TraitId::Openness), 0.0f, 1.0e-5f);
    EXPECT_NEAR(trait(guard, TraitId::Conscientiousness), 0.0f, 1.0e-5f);
    EXPECT_NEAR(trait(guard, TraitId::Extraversion), 0.0f, 1.0e-5f);
    EXPECT_NEAR(trait(guard, TraitId::Agreeableness), 0.0f, 1.0e-5f);
    EXPECT_NEAR(trait(guard, TraitId::Neuroticism), 0.0f, 1.0e-5f);
}

TEST(Motive, SlowHungerDrift)
{
    MotiveTuning tuning{};
    EXPECT_FALSE(tuning.applyOutputs);
    EXPECT_NEAR(tuning.hungerRisePerSec, 0.00004f, 0.0f);
    EXPECT_NEAR(tuning.hungerRecoverCalmPerSec, 0.000008f, 0.0f);

    NeedVector needs;
    float      empty  = 0.0f;
    float      horror = 0.0f;
    driftMotiveState(needs, empty, horror, tuning, true, false, false, false, 13750.0f);
    EXPECT_NEAR(needs.hunger, 0.55f, 1.0e-4f);
    MotiveOutput hungry = scoreMotive({}, needs, 0.0f, {}, nullptr, tuning);
    EXPECT_TRUE(motiveHasTag(hungry.tags, MotiveTag::Hungry));

    needs = {};
    empty = 0.0f;
    driftMotiveState(needs, empty, horror, tuning, true, false, false, false, 900.0f);
    EXPECT_NEAR(needs.hunger, 0.036f, 1.0e-4f);
    MotiveOutput yard = scoreMotive({}, needs, 0.0f, {}, nullptr, tuning);
    EXPECT_FALSE(motiveHasTag(yard.tags, MotiveTag::Hungry));

    needs.hunger  = 0.55f;
    needs.fatigue = 0.50f;
    needs.safety  = 1.0f;
    horror        = 1.0f;
    driftMotiveState(needs, empty, horror, tuning, true, true, false, true, 1.0f);
    EXPECT_NEAR(needs.fatigue, 0.52f, 1.0e-4f);
    EXPECT_NEAR(needs.safety, 1.0f, 1.0e-5f);
    EXPECT_NEAR(horror, 0.985f, 1.0e-4f);
}

TEST(Motive, NegativeDriftRateSanitizes)
{
    MotiveTuning tuning{};
    tuning.fleeEnter = 0.33f;
    std::string error;
    ASSERT_TRUE(parseMotiveTuning(R"({
        "hungerRisePerSec": -0.5,
        "hardFlee": false
    })",
                                  tuning, &error));
    EXPECT_NEAR(tuning.hungerRisePerSec, 0.0f, 1.0e-6f);
    EXPECT_NEAR(tuning.fleeEnter, 0.33f, 1.0e-5f);
    EXPECT_FALSE(tuning.hardFlee);
    EXPECT_FALSE(tuning.applyOutputs);
}

TEST(Motive, ShippedContentMatchesTheInCodeDefaults)
{
    MotiveTuning tuning{};
    tuning.applyOutputs                                                                          = true;
    tuning.hardFlee                                                                              = false;
    tuning.hungerRisePerSec                                                                      = 1.0f;
    tuning.hungerRecoverCalmPerSec                                                               = 1.0f;
    tuning.fatigueIdleMul                                                                        = 0.0f;
    tuning.fleeEnter                                                                             = 0.1f;
    tuning.color[static_cast<int>(AppraisalKind::SoundWeapon)][static_cast<int>(AffectId::Fear)] = -1.0f;
    ASSERT_TRUE(loadMotiveTuning(tuning));
    EXPECT_FALSE(tuning.applyOutputs);
    EXPECT_TRUE(tuning.hardFlee);
    EXPECT_NEAR(tuning.hungerRisePerSec, 0.00004f, 1.0e-8f);
    EXPECT_NEAR(tuning.hungerRecoverCalmPerSec, 0.000008f, 1.0e-9f);
    EXPECT_NEAR(tuning.fatigueIdleMul, 0.40f, 1.0e-5f);
    EXPECT_NEAR(tuning.fleeEnter, 0.75f, 1.0e-5f);
    EXPECT_NEAR(tuning.fleeEnterNow, 0.90f, 1.0e-5f);
    EXPECT_NEAR(tuning.assistFearBlock, 0.60f, 1.0e-5f);
    EXPECT_NEAR(tuning.quietBark, 0.70f, 1.0e-5f);
    EXPECT_NEAR(tuning.quietExtraversion, 0.25f, 1.0e-5f);
    EXPECT_NEAR(tuning.color[static_cast<int>(AppraisalKind::SoundWeapon)][static_cast<int>(AffectId::Fear)], 0.70f, 1.0e-5f);

    PersonalityCatalog catalog;
    ASSERT_TRUE(loadPersonalityCatalog(catalog));
    TraitVector guard;
    TraitVector nervous;
    TraitVector baton;
    ASSERT_TRUE(traitsForArchetype(catalog, "guard", guard));
    ASSERT_TRUE(traitsForArchetype(catalog, "guard_nervous", nervous));
    ASSERT_TRUE(traitsForArchetype(catalog, "guard_baton", baton));
    EXPECT_NEAR(trait(guard, TraitId::Openness), 0.0f, 1.0e-5f);
    EXPECT_NEAR(trait(guard, TraitId::Conscientiousness), 0.15f, 1.0e-5f);
    EXPECT_NEAR(trait(guard, TraitId::Extraversion), 0.0f, 1.0e-5f);
    EXPECT_NEAR(trait(guard, TraitId::Agreeableness), 0.1f, 1.0e-5f);
    EXPECT_NEAR(trait(guard, TraitId::Neuroticism), 0.0f, 1.0e-5f);
    EXPECT_NEAR(trait(nervous, TraitId::Openness), 0.1f, 1.0e-5f);
    EXPECT_NEAR(trait(nervous, TraitId::Conscientiousness), -0.1f, 1.0e-5f);
    EXPECT_NEAR(trait(nervous, TraitId::Extraversion), -0.2f, 1.0e-5f);
    EXPECT_NEAR(trait(nervous, TraitId::Agreeableness), 0.0f, 1.0e-5f);
    EXPECT_NEAR(trait(nervous, TraitId::Neuroticism), 0.85f, 1.0e-5f);
    EXPECT_NEAR(trait(baton, TraitId::Openness), -0.1f, 1.0e-5f);
    EXPECT_NEAR(trait(baton, TraitId::Conscientiousness), 0.85f, 1.0e-5f);
    EXPECT_NEAR(trait(baton, TraitId::Extraversion), 0.35f, 1.0e-5f);
    EXPECT_NEAR(trait(baton, TraitId::Agreeableness), 0.2f, 1.0e-5f);
    EXPECT_NEAR(trait(baton, TraitId::Neuroticism), -0.45f, 1.0e-5f);
}

TEST(Motive, SquadDutyAndFedHooks)
{
    Appraisal  ring[kAppraisalSlots]{};
    NeedVector same;
    noteAppraisal(ring, {}, same, AppraisalKind::BodyFound, 1.0f, 3, true);
    EXPECT_NEAR(same.squad, 0.40f, 1.0e-4f);
    EXPECT_NEAR(same.safety, 0.10f, 1.0e-4f);
    EXPECT_NEAR(same.duty, 0.0f, 1.0e-5f);

    NeedVector other;
    noteAppraisal(ring, {}, other, AppraisalKind::BodyFound, 1.0f, 4, false);
    EXPECT_NEAR(other.squad, 0.10f, 1.0e-4f);

    float squad = 0.0f;
    float duty  = 0.0f;
    noteShoutFled(squad, duty, 0.0f, 0.0f);
    EXPECT_NEAR(squad, 0.0f, 1.0e-5f);
    noteShoutFled(squad, duty, -0.2f, 0.1f);
    EXPECT_NEAR(squad, 0.15f, 1.0e-5f);
    EXPECT_NEAR(duty, 0.20f, 1.0e-5f);

    noteSquadPulse(squad, 0.10f);
    EXPECT_NEAR(squad, 0.25f, 1.0e-5f);

    MotiveTuning tuning{};
    decaySquad(squad, true, false, 1.0f, tuning);
    EXPECT_NEAR(squad, 0.20f, 1.0e-4f);
    decaySquad(squad, false, true, 1.0f, tuning);
    EXPECT_NEAR(squad, 0.0f, 1.0e-5f);

    driftDuty(duty, true, false, false, 1.0f, tuning);
    EXPECT_NEAR(duty, 0.21f, 1.0e-4f);
    driftDuty(duty, false, false, true, 0.0f, tuning);
    EXPECT_NEAR(duty, 0.17f, 1.0e-4f);

    float hunger = 0.40f;
    float empty  = 12.0f;
    noteFed(hunger, empty, 0.10f);
    EXPECT_NEAR(hunger, 0.30f, 1.0e-5f);
    EXPECT_NEAR(empty, 0.0f, 1.0e-5f);
}
