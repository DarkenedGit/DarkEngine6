#pragma once

// Pure motive data and scoring. Does not include Combat, Character, Play, or Audio.

#include "ECS/Entity.h"
#include "ECS/Persist.h"
#include "Math/MathHelper.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Dark::AI
{
    enum class TraitId : uint8_t
    {
        Openness = 0,
        Conscientiousness,
        Extraversion,
        Agreeableness,
        Neuroticism,
        Count
    };

    enum class NeedId : uint8_t
    {
        Injury = 0,
        Hunger,
        Fatigue,
        Safety,
        Squad,
        Duty,
        Count
    };

    enum class AppraisalKind : uint8_t
    {
        None = 0,
        Damage,
        AllyDown,
        BodyFound,
        SoundWeapon,
        SoundImpact,
        SoundVoice,
        SeePlayer,
        LosePlayer,
        Dialogue,
        Count
    };

    enum class AffectId : uint8_t
    {
        Fear = 0,
        Anger,
        Affiliation,
        Duty,
        Count
    };

    enum class MotiveTag : uint32_t
    {
        Open      = 1u << 0,
        Closed    = 1u << 1,
        Duty      = 1u << 2,
        Slack     = 1u << 3,
        Talkative = 1u << 4,
        Terse     = 1u << 5,
        Kind      = 1u << 6,
        Harsh     = 1u << 7,
        Shaken    = 1u << 8,
        Steady    = 1u << 9,
        Sore      = 1u << 10,
        Hurt      = 1u << 11,
        Crippled  = 1u << 12,
        Bleeding  = 1u << 13,
        Poisoned  = 1u << 14,
        Burning   = 1u << 15,
        Limb      = 1u << 16,
        Feared    = 1u << 17,
        Shocked   = 1u << 18,
        Hungry    = 1u << 19,
        Tired     = 1u << 20,
        Horror    = 1u << 21,
        Afraid    = 1u << 22,
        Squad     = 1u << 23,
        Acute     = 1u << 24,
    };

    inline bool motiveHasTag(uint32_t tags, MotiveTag tag)
    {
        return (tags & static_cast<uint32_t>(tag)) != 0u;
    }

    const char* motiveTagName(MotiveTag tag);
    // Unknown names warn once and return false. out is unchanged.
    bool motiveTagFromName(std::string_view name, MotiveTag& out);

    // SAPI pitch and rate. The entity hash is the base. Consumers add the motive offset only when apply is set.
    inline int offsetSapi(int hashed, int add)
    {
        return Math::Clamp(hashed + add, -10, 10);
    }

    inline constexpr int kAppraisalSlots = 4;
    // Four witnesses. A fifth distinct source drops the oldest.
    inline constexpr int kHorrorLatchSlots = 4;
    // Fixed table. A larger personalities file fails the parse instead of dropping names.
    inline constexpr int         kMotiveArchetypeCap  = 16;
    inline constexpr std::size_t kMotiveArchetypeName = 32;
    // Bark pools and dialogue banks. A longer list drops the tail while a motive mask is set.
    // Reaction pools keep two lines for every tag so a single-tag guard can follow up.
    inline constexpr int kMotiveSpeechCandidates = 64;

    struct TraitVector
    {
        float v[static_cast<int>(TraitId::Count)]{};
    };

    struct NeedVector
    {
        float injury  = 0.0f;
        float hunger  = 0.0f;
        float fatigue = 0.0f;
        float safety  = 0.0f;
        float squad   = 0.0f;
        float duty    = 0.0f;
    };

    // Filled by the caller. Scoring does not read Health, status, or hit volumes.
    struct MotiveBodySample
    {
        float hpLoss          = 0.0f;
        float timeSinceDamage = 0.0f;
        bool  bleed           = false;
        bool  poison          = false;
        bool  ignite          = false;
        bool  poiseBroken     = false;
        bool  hitStun         = false;
        int   disabledLegs    = 0;
        int   disabledArms    = 0;
        bool  headDisabled    = false;
        bool  chestDisabled   = false;
        bool  waistDisabled   = false;
        bool  fearCc          = false;
        bool  shock           = false;
        bool  knockedDown     = false;
    };

    struct Appraisal
    {
        AppraisalKind kind      = AppraisalKind::None;
        float         intensity = 0.0f;
        float         age       = 0.0f;
        EntityID      source    = 0;
        // Unsaved note order. Same-age slots break the color tie by the greater stamp.
        uint32_t      stamp = 0;
        float         color[static_cast<int>(AffectId::Count)]{};
    };

    struct MotiveTuning
    {
        bool applyOutputs = false;
        bool hardFlee     = true;

        float fleeEnter          = 0.75f;
        float fleeEnterNow       = 0.90f;
        float assistFearBlock    = 0.60f;
        float quietBark          = 0.70f;
        float quietExtraversion  = 0.25f;
        float chaseCommitSeconds = 1.0f;
        float appraisalSeconds   = 8.0f;
        float acuteSeconds       = 30.0f;
        float shoutAnswerSeconds = 8.0f;
        float fatigueIdleMul     = 0.40f;

        float hungerRisePerSec        = 0.00004f;
        float hungerRecoverCalmPerSec = 0.000008f;
        float fatigueExertPerSec      = 0.02f;
        float fatigueRecoverPerSec    = 0.015f;
        float safetyDecayCalm         = 0.08f;
        float safetyDecayHot          = 0.03f;
        float horrorDecayPerSec       = 0.015f;
        float squadDecayPerSec        = 0.05f;
        float dutyRisePerSec          = 0.01f;
        float dutyRecoverPerSec       = 0.04f;

        // Base color by AppraisalKind, then AffectId. None stays zero. noteAppraisal reads this.
        float color[static_cast<int>(AppraisalKind::Count)][static_cast<int>(AffectId::Count)]{
            {},
            { 0.45f, 0.70f, 0.10f, 0.15f },
            { 0.55f, 0.25f, 0.70f, 0.50f },
            { 0.55f, 0.25f, 0.70f, 0.50f },
            { 0.70f, 0.15f, 0.05f, 0.40f },
            { 0.35f, 0.20f, 0.05f, 0.25f },
            { 0.25f, 0.05f, 0.30f, 0.20f },
            { 0.30f, 0.20f, 0.00f, 0.35f },
            { 0.20f, 0.05f, 0.00f, 0.15f },
            { 0.00f, 0.00f, 0.20f, 0.10f },
        };
    };

    struct MotiveOutput
    {
        bool apply = false;

        float soundDelayMul      = 1.0f;
        float investigateTimeMul = 1.0f;
        float searchTimeMul      = 1.0f;
        float searchRadiusMul    = 1.0f;
        float patrolPaceMul      = 1.0f;
        float investigatePaceMul = 1.0f;
        float memoryMul          = 1.0f;
        float attackPauseMul     = 1.0f;
        float attackGapMul       = 1.0f;

        bool hardFlee   = false;
        bool assistNow  = true;
        bool quietBark  = false;
        bool preferDuty = false;

        int   pitchAdd      = 0;
        int   rateAdd       = 0;
        float barkVolumeMul = 1.0f;
        float cuePitchMul   = 1.0f;
        float fearScore     = 0.0f;

        uint32_t tags = 0;
    };

    struct HorrorLatch
    {
        EntityID source  = 0;
        float    applied = 0.0f;
    };

    struct MotiveComponent
    {
        static constexpr const char* kTypeName    = "Motive";
        static constexpr uint16_t    kSaveVersion = 1;
        static const PersistFns      kPersist;

        std::string  archetype{ "guard" };
        uint8_t      traitOverrideMask = 0;
        TraitVector  traitOverride{};
        TraitVector  traits{};
        NeedVector   needs{};
        float        hungerEmptyFor = 0.0f;
        float        horror         = 0.0f;
        HorrorLatch  horrorLatch[kHorrorLatchSlots]{};
        Appraisal    ring[kAppraisalSlots]{};
        uint32_t     rollSalt        = 1;
        float        chaseHold       = 0.0f;
        // Sees bool after this tick's awareness step. See and Lose note only when it changes.
        bool         sawPlayer       = false;
        bool         shoutUnanswered = false;
        // Unsaved. shoutUnanswered is not in the Motive blob, so its age is not either.
        float        shoutAge        = 0.0f;
        MotiveOutput last{};
    };

    inline float appliedCuePitch(const MotiveComponent* motive)
    {
        if (!motive || !motive->last.apply)
            return 1.0f;
        return motive->last.cuePitchMul;
    }

    struct PersonalityArchetype
    {
        char        id[kMotiveArchetypeName]{};
        TraitVector traits{};
    };

    struct PersonalityCatalog
    {
        PersonalityArchetype archetypes[kMotiveArchetypeCap]{};
        int                  count = 0;
    };

    // Hunter tick and notes taken outside it share this load. It is attempted once: a missing or bad
    // file keeps the defaults (or the last good tables) and ready is still set, so a content error
    // costs one read and one log, not one per guard per tick. Only reloadMotiveTables() retries.
    struct MotiveTables
    {
        bool               ready                 = false;
        bool               tuningFromFile        = false; // a file has loaded at least once
        bool               personalitiesFromFile = false;
        MotiveTuning       tuning{};
        PersonalityCatalog personalities{};
    };

    PersonalityCatalog fallbackPersonalityCatalog();

    // False on a missing or bad file. A bad file does not replace inout.
    // A missing personalities file installs the zero guard when the catalog is still empty.
    bool loadMotiveTuning(MotiveTuning& inout);
    bool loadPersonalityCatalog(PersonalityCatalog& inout);
    // Search roots in order; the overloads above use contentRootCandidates().
    bool loadMotiveTuning(MotiveTuning& inout, const std::vector<std::filesystem::path>& roots);
    bool loadPersonalityCatalog(PersonalityCatalog& inout, const std::vector<std::filesystem::path>& roots);
    // Sets ready whatever the result. Values from a bad or missing file are not replaced, and an
    // empty catalog gets fallbackPersonalityCatalog().
    void loadMotiveTables(MotiveTables& tables, const std::vector<std::filesystem::path>& roots);
    MotiveTables& motiveTables();
    // Content hot reload: re-reads both files over the current tables from motiveReloadRoots().
    void reloadMotiveTables();
    // authoringContentRoot() first, then contentRootCandidates(). The Editor's content poll watches
    // the authoring tree; the exe-adjacent copy only changes on a build.
    std::vector<std::filesystem::path> motiveReloadRoots();
    std::vector<std::filesystem::path> motiveReloadRoots(const std::filesystem::path& exeDir, const std::filesystem::path& cwd);
    bool parseMotiveTuning(std::string_view json, MotiveTuning& out, std::string* error);
    bool parsePersonalityCatalog(std::string_view json, PersonalityCatalog& out, std::string* error);

    // False when name is absent. Then out is guard, or zeros when guard is absent.
    bool traitsForArchetype(const PersonalityCatalog& catalog, std::string_view name, TraitVector& out);

    void driftMotiveState(NeedVector& needs, float& hungerEmptyFor, float& horror, const MotiveTuning& tuning, bool notCalm, bool combatExert, bool calmWander, bool alertSeen, float dt);

    void noteFed(float& hunger, float& hungerEmptyFor, float meal);

    void noteHorror(float& horror, HorrorLatch latch[kHorrorLatchSlots], EntityID source, float add);

    void decaySquad(float& squad, bool calmAndNoDeadMate, bool assistJustFinished, float dt, const MotiveTuning& tuning);
    void driftDuty(float& duty, bool offPost, bool calmOnPatrol, bool assistJustFinished, float dt, const MotiveTuning& tuning);
    void noteSquadPulse(float& squad, float amount);
    void noteShoutFled(float& squad, float& duty, float agreeableness, float conscientiousness);

    // Pushes needs once. scoreMotive reads that result and does not push again.
    void noteAppraisal(Appraisal ring[kAppraisalSlots], const TraitVector& traits, NeedVector& needs, AppraisalKind kind, float intensity, EntityID source, bool sameSquad = false,
                       const MotiveTuning& tuning = MotiveTuning{});

    float sampleInjury(const MotiveBodySample& sample);
    float sampleInjuryPace(const MotiveBodySample& sample);
    float painLevelFromInjury(float injury);

    // hardFlee is only the fear threshold. Injury comes from the sample, not needs.injury.
    MotiveOutput scoreMotive(const TraitVector& traits, const NeedVector& needs, float horror, const MotiveBodySample& body, const float color[4], const MotiveTuning& tuning);

} // namespace Dark::AI
