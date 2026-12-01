#include "AI/Motive.h"

#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Math/MathHelper.h"

#include "third_party/nlohmann/json.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace Dark::AI
{
    namespace
    {
        using json = nlohmann::json;

        constexpr std::uintmax_t kMaxJsonBytes    = 64u * 1024u;
        constexpr float          kHungerEmptyAt   = 0.85f;
        constexpr float          kTraitBand       = 0.35f;
        constexpr float          kHungryAt        = 0.55f;
        constexpr float          kTiredAt         = 0.60f;
        constexpr float          kHorrorTagAt     = 0.50f;
        constexpr float          kAfraidSafety    = 0.55f;
        constexpr float          kAfraidScore     = 0.70f;
        constexpr float          kSquadTagAt      = 0.35f;
        constexpr float          kDutyTagAt       = 0.40f;
        constexpr float          kShakenScore     = 0.55f;
        constexpr float          kSteadyScore     = 0.40f;
        constexpr float          kPainDiscomfort  = 1.0f;
        constexpr float          kPainRestrictive = 4.0f;
        constexpr float          kPainCrippling   = 8.0f;
        constexpr float          kShoutFledSquad  = 0.15f;
        constexpr float          kShoutFledDuty   = 0.20f;

        float clampRange(float value, float lo, float hi)
        {
            return Math::Clamp(value, lo, hi);
        }

        float clamp01(float value)
        {
            return Math::Clamp(value, 0.0f, 1.0f);
        }

        float positive(float value)
        {
            return value > 0.0f ? value : 0.0f;
        }

        void setError(std::string* error, const std::string& message)
        {
            if (error != nullptr)
                *error = message;
        }

        bool fail(const char* message, std::string* error)
        {
            DE_LOG_ERROR(LogCategory::AI, "Motive: {}", message);
            setError(error, message);
            return false;
        }

        bool jsonToFloat(const json& value, float& out)
        {
            double number = 0.0;
            if (const auto* f = value.get_ptr<const json::number_float_t*>())
                number = *f;
            else if (const auto* i = value.get_ptr<const json::number_integer_t*>())
                number = static_cast<double>(*i);
            else if (const auto* u = value.get_ptr<const json::number_unsigned_t*>())
                number = static_cast<double>(*u);
            else
                return false;
            if (!std::isfinite(number))
                return false;
            out = static_cast<float>(number);
            return std::isfinite(out);
        }

        struct FloatField
        {
            const char* key;
            float MotiveTuning::* member;
            bool                  drift;
        };

        const FloatField kTuningFields[] = {
            { "fleeEnter", &MotiveTuning::fleeEnter, false },
            { "fleeEnterNow", &MotiveTuning::fleeEnterNow, false },
            { "assistFearBlock", &MotiveTuning::assistFearBlock, false },
            { "quietBark", &MotiveTuning::quietBark, false },
            { "quietExtraversion", &MotiveTuning::quietExtraversion, false },
            { "chaseCommitSeconds", &MotiveTuning::chaseCommitSeconds, false },
            { "appraisalSeconds", &MotiveTuning::appraisalSeconds, false },
            { "acuteSeconds", &MotiveTuning::acuteSeconds, false },
            { "shoutAnswerSeconds", &MotiveTuning::shoutAnswerSeconds, false },
            { "fatigueIdleMul", &MotiveTuning::fatigueIdleMul, false },
            { "hungerRisePerSec", &MotiveTuning::hungerRisePerSec, true },
            { "hungerRecoverCalmPerSec", &MotiveTuning::hungerRecoverCalmPerSec, true },
            { "fatigueExertPerSec", &MotiveTuning::fatigueExertPerSec, true },
            { "fatigueRecoverPerSec", &MotiveTuning::fatigueRecoverPerSec, true },
            { "safetyDecayCalm", &MotiveTuning::safetyDecayCalm, true },
            { "safetyDecayHot", &MotiveTuning::safetyDecayHot, true },
            { "horrorDecayPerSec", &MotiveTuning::horrorDecayPerSec, true },
            { "squadDecayPerSec", &MotiveTuning::squadDecayPerSec, true },
            { "dutyRisePerSec", &MotiveTuning::dutyRisePerSec, true },
            { "dutyRecoverPerSec", &MotiveTuning::dutyRecoverPerSec, true },
        };

        struct TraitKey
        {
            const char* key;
            TraitId     id;
        };

        const TraitKey kTraitKeys[] = {
            { "openness", TraitId::Openness },       { "conscientiousness", TraitId::Conscientiousness }, { "extraversion", TraitId::Extraversion }, { "agreeableness", TraitId::Agreeableness },
            { "neuroticism", TraitId::Neuroticism },
        };

        struct KindName
        {
            const char*   name;
            AppraisalKind kind;
        };

        const KindName kKindNames[] = {
            { "damage", AppraisalKind::Damage },           { "allyDown", AppraisalKind::AllyDown },       { "bodyFound", AppraisalKind::BodyFound },
            { "soundWeapon", AppraisalKind::SoundWeapon }, { "soundImpact", AppraisalKind::SoundImpact }, { "soundVoice", AppraisalKind::SoundVoice },
            { "seePlayer", AppraisalKind::SeePlayer },     { "losePlayer", AppraisalKind::LosePlayer },   { "dialogue", AppraisalKind::Dialogue },
        };

        struct AffectName
        {
            const char* name;
            AffectId    affect;
        };

        const AffectName kAffectNames[] = {
            { "fear", AffectId::Fear },
            { "anger", AffectId::Anger },
            { "affiliation", AffectId::Affiliation },
            { "duty", AffectId::Duty },
        };

        bool copyArchetypeId(std::string_view src, char (&dst)[kMotiveArchetypeName])
        {
            if (src.empty() || src.size() >= kMotiveArchetypeName)
                return false;
            for (std::size_t i = 0; i < src.size(); ++i)
                dst[i] = src[i];
            dst[src.size()] = '\0';
            return true;
        }

        const PersonalityArchetype* findArchetype(const PersonalityCatalog& catalog, std::string_view name)
        {
            for (int i = 0; i < catalog.count; ++i)
            {
                if (name == std::string_view(catalog.archetypes[i].id))
                    return &catalog.archetypes[i];
            }
            return nullptr;
        }

        bool readTraits(const json& object, TraitVector& traits, std::string* error)
        {
            for (const TraitKey& key : kTraitKeys)
            {
                const auto it = object.find(key.key);
                if (it == object.end())
                    continue;
                float value = 0.0f;
                if (!jsonToFloat(*it, value))
                {
                    DE_LOG_ERROR(LogCategory::AI, "Motive: trait '{}' is not a number", key.key);
                    setError(error, "trait is not a number");
                    return false;
                }
                if (value < -1.0f || value > 1.0f)
                {
                    DE_LOG_ERROR(LogCategory::AI, "Motive: trait '{}' is outside [-1, 1]", key.key);
                    setError(error, "trait outside [-1, 1]");
                    return false;
                }
                traits.v[static_cast<int>(key.id)] = value;
            }
            return true;
        }

        bool readColors(const json& root, MotiveTuning& tuning, std::string* error)
        {
            const auto colors = root.find("colors");
            if (colors == root.end())
                return true;
            if (!colors->is_object())
                return fail("colors is not an object", error);
            for (auto it = colors->begin(); it != colors->end(); ++it)
            {
                AppraisalKind kind  = AppraisalKind::None;
                bool          known = false;
                for (const KindName& name : kKindNames)
                {
                    if (it.key() == name.name)
                    {
                        kind  = name.kind;
                        known = true;
                        break;
                    }
                }
                if (!known)
                    continue;
                if (!it.value().is_object())
                    return fail("color row is not an object", error);
                for (const AffectName& affect : kAffectNames)
                {
                    const auto channel = it.value().find(affect.name);
                    if (channel == it.value().end())
                        continue;
                    float value = 0.0f;
                    if (!jsonToFloat(*channel, value))
                    {
                        DE_LOG_ERROR(LogCategory::AI, "Motive: color '{}' is not a number", affect.name);
                        setError(error, "color is not a number");
                        return false;
                    }
                    tuning.color[static_cast<int>(kind)][static_cast<int>(affect.affect)] = value;
                }
            }
            return true;
        }

        void sanitizeDrift(MotiveTuning& tuning)
        {
            for (const FloatField& field : kTuningFields)
            {
                if (!field.drift)
                    continue;
                float& rate = tuning.*(field.member);
                if (rate < 0.0f)
                {
                    DE_LOG_WARN(LogCategory::AI, "Motive: drift rate '{}' is negative, using 0", field.key);
                    rate = 0.0f;
                }
            }
        }

        bool readBoolField(const json& root, const char* key, bool& out, std::string* error)
        {
            const auto it = root.find(key);
            if (it == root.end())
                return true;
            if (const auto* value = it->get_ptr<const json::boolean_t*>())
            {
                out = *value;
                return true;
            }
            DE_LOG_ERROR(LogCategory::AI, "Motive: '{}' is not a bool", key);
            setError(error, "expected a bool");
            return false;
        }

        void warnOnce(bool& warned, const char* message)
        {
            if (warned)
                return;
            warned = true;
            DE_LOG_WARN(LogCategory::AI, "{}", message);
        }

        std::filesystem::path findContentFile(const std::vector<std::filesystem::path>& roots, const char* relative)
        {
            for (const std::filesystem::path& root : roots)
            {
                if (root.empty())
                    continue;
                const std::filesystem::path path = root / relative;
                std::error_code             ec;
                if (std::filesystem::is_regular_file(path, ec) && !ec)
                    return path;
            }
            return {};
        }

        bool readTextFile(const std::filesystem::path& path, std::string& text)
        {
            std::error_code ec;
            const auto      size = std::filesystem::file_size(path, ec);
            if (ec || size == 0 || size > kMaxJsonBytes)
            {
                DE_LOG_ERROR(LogCategory::AI, "Motive: unreadable '{}'", path.string());
                return false;
            }
            std::ifstream in(path, std::ios::binary);
            if (!in)
            {
                DE_LOG_ERROR(LogCategory::AI, "Motive: failed to open '{}'", path.string());
                return false;
            }
            std::ostringstream ss;
            ss << in.rdbuf();
            text = ss.str();
            return true;
        }

        bool parseRoot(std::string_view jsonText, json& root, std::string* error)
        {
            if (jsonText.empty() || jsonText.size() > kMaxJsonBytes)
                return fail("empty or oversized json", error);
            root = json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
            if (root.is_discarded() || !root.is_object())
                return fail("discarded or non-object json", error);
            const auto verIt = root.find("version");
            if (verIt == root.end())
                return true;
            float ver = 0.0f;
            if (!jsonToFloat(*verIt, ver) || ver != 1.0f)
                return fail("unsupported version", error);
            return true;
        }

        void addTag(uint32_t& tags, MotiveTag tag)
        {
            tags |= static_cast<uint32_t>(tag);
        }

        int pickAppraisalSlot(Appraisal ring[kAppraisalSlots])
        {
            for (int i = 0; i < kAppraisalSlots; ++i)
            {
                if (ring[i].kind == AppraisalKind::None)
                    return i;
            }
            int   slot   = 0;
            float oldest = ring[0].age;
            for (int i = 1; i < kAppraisalSlots; ++i)
            {
                if (ring[i].age > oldest)
                {
                    oldest = ring[i].age;
                    slot   = i;
                }
            }
            return slot;
        }

        void pushAppraisalNeeds(AppraisalKind kind, float intensity, const TraitVector& traits, NeedVector& needs, bool sameSquad)
        {
            const float N              = traits.v[static_cast<int>(TraitId::Neuroticism)];
            const float C              = traits.v[static_cast<int>(TraitId::Conscientiousness)];
            const float A              = traits.v[static_cast<int>(TraitId::Agreeableness)];
            const bool  weaponOrDamage = kind == AppraisalKind::SoundWeapon || kind == AppraisalKind::Damage;
            const bool  softSafety =
                kind == AppraisalKind::SoundImpact || kind == AppraisalKind::SoundVoice || kind == AppraisalKind::AllyDown || kind == AppraisalKind::BodyFound || kind == AppraisalKind::SeePlayer;
            if (weaponOrDamage)
                needs.safety += intensity * clampRange(0.22f + 0.18f * N - 0.08f * C, 0.05f, 0.60f);
            else if (softSafety)
                needs.safety += intensity * clampRange(0.10f + 0.10f * N, 0.0f, 0.30f);

            if (kind == AppraisalKind::AllyDown || kind == AppraisalKind::BodyFound)
            {
                if (sameSquad)
                    needs.squad += 0.40f * intensity * clampRange(1.0f + 0.25f * A, 0.50f, 1.40f);
                else
                    needs.squad += 0.10f * intensity;
            }

            if (kind == AppraisalKind::SoundWeapon || kind == AppraisalKind::AllyDown || kind == AppraisalKind::SeePlayer)
                needs.duty += intensity * clampRange(0.15f + 0.20f * C, 0.0f, 0.40f);

            needs.safety = clamp01(needs.safety);
            needs.squad  = clamp01(needs.squad);
            needs.duty   = clamp01(needs.duty);
        }

        float injurySum(const MotiveBodySample& sample, bool includeLimbs)
        {
            float sum = 0.70f * sample.hpLoss;
            if (sample.bleed)
                sum += 0.15f;
            if (sample.poison)
                sum += 0.10f;
            if (sample.ignite)
                sum += 0.10f;
            if (sample.poiseBroken)
                sum += 0.15f;
            if (sample.hitStun)
                sum += 0.10f;
            if (includeLimbs)
            {
                sum += 0.08f * static_cast<float>(sample.disabledLegs);
                sum += 0.05f * static_cast<float>(sample.disabledArms);
                if (sample.headDisabled)
                    sum += 0.08f;
            }
            return clamp01(sum);
        }
    } // namespace

    PersonalityCatalog fallbackPersonalityCatalog()
    {
        PersonalityCatalog catalog;
        catalog.count = 1;
        copyArchetypeId("guard", catalog.archetypes[0].id);
        return catalog;
    }

    bool parsePersonalityCatalog(std::string_view jsonText, PersonalityCatalog& out, std::string* error)
    {
        json root;
        if (!parseRoot(jsonText, root, error))
            return false;
        const auto archetypes = root.find("archetypes");
        if (archetypes == root.end() || !archetypes->is_object())
            return fail("archetypes is not an object", error);

        PersonalityCatalog next;
        for (auto it = archetypes->begin(); it != archetypes->end(); ++it)
        {
            if (next.count >= kMotiveArchetypeCap)
                return fail("too many archetypes", error);
            if (!it.value().is_object())
                return fail("archetype is not an object", error);
            PersonalityArchetype& row = next.archetypes[next.count];
            if (!copyArchetypeId(it.key(), row.id))
                return fail("archetype name is empty or too long", error);
            if (!readTraits(it.value(), row.traits, error))
                return false;
            ++next.count;
        }
        out = next;
        return true;
    }

    bool parseMotiveTuning(std::string_view jsonText, MotiveTuning& out, std::string* error)
    {
        json root;
        if (!parseRoot(jsonText, root, error))
            return false;

        MotiveTuning next = out;
        if (!readBoolField(root, "applyOutputs", next.applyOutputs, error))
            return false;
        if (!readBoolField(root, "hardFlee", next.hardFlee, error))
            return false;
        for (const FloatField& field : kTuningFields)
        {
            const auto it = root.find(field.key);
            if (it == root.end())
                continue;
            float value = 0.0f;
            if (!jsonToFloat(*it, value))
            {
                DE_LOG_ERROR(LogCategory::AI, "Motive: '{}' is not a number", field.key);
                setError(error, "tuning value is not a number");
                return false;
            }
            next.*(field.member) = value;
        }
        if (!readColors(root, next, error))
            return false;
        sanitizeDrift(next);
        out = next;
        return true;
    }

    namespace
    {
        enum class TableLoad
        {
            Loaded,
            Missing,
            Bad // unreadable or did not parse; already logged, inout unchanged
        };

        TableLoad loadTuningFrom(MotiveTuning& inout, const std::vector<std::filesystem::path>& roots)
        {
            const std::filesystem::path path = findContentFile(roots, "ai/motives.json");
            if (path.empty())
                return TableLoad::Missing;
            std::string text;
            if (!readTextFile(path, text))
                return TableLoad::Bad;
            std::string error;
            if (!parseMotiveTuning(text, inout, &error))
            {
                DE_LOG_ERROR(LogCategory::AI, "Motive: failed to parse '{}'", path.string());
                return TableLoad::Bad;
            }
            DE_LOG_INFO(LogCategory::AI, "Motive: loaded '{}'", path.string());
            return TableLoad::Loaded;
        }

        TableLoad loadPersonalitiesFrom(PersonalityCatalog& inout, const std::vector<std::filesystem::path>& roots)
        {
            const std::filesystem::path path = findContentFile(roots, "ai/personalities.json");
            if (path.empty())
                return TableLoad::Missing;
            std::string text;
            if (!readTextFile(path, text))
                return TableLoad::Bad;
            std::string error;
            if (!parsePersonalityCatalog(text, inout, &error))
            {
                DE_LOG_ERROR(LogCategory::AI, "Motive: failed to parse '{}'", path.string());
                return TableLoad::Bad;
            }
            DE_LOG_INFO(LogCategory::AI, "Motive: loaded '{}'", path.string());
            return TableLoad::Loaded;
        }
    } // namespace

    bool loadMotiveTuning(MotiveTuning& inout)
    {
        return loadMotiveTuning(inout, contentRootCandidates());
    }

    bool loadMotiveTuning(MotiveTuning& inout, const std::vector<std::filesystem::path>& roots)
    {
        const TableLoad result = loadTuningFrom(inout, roots);
        if (result == TableLoad::Missing)
        {
            static bool warned = false;
            warnOnce(warned, "Motive: motives.json missing, applyOutputs stays false");
        }
        return result == TableLoad::Loaded;
    }

    bool loadPersonalityCatalog(PersonalityCatalog& inout)
    {
        return loadPersonalityCatalog(inout, contentRootCandidates());
    }

    bool loadPersonalityCatalog(PersonalityCatalog& inout, const std::vector<std::filesystem::path>& roots)
    {
        const TableLoad result = loadPersonalitiesFrom(inout, roots);
        if (result == TableLoad::Missing)
        {
            static bool warned = false;
            warnOnce(warned, "Motive: personalities.json missing, using zero guard");
            if (inout.count == 0)
                inout = fallbackPersonalityCatalog();
        }
        return result == TableLoad::Loaded;
    }

    void loadMotiveTables(MotiveTables& tables, const std::vector<std::filesystem::path>& roots)
    {
        // Runs once at first use and once per content reload, so each miss is logged with what
        // the tables now hold instead of through the one-shot flags above.
        const TableLoad tuning = loadTuningFrom(tables.tuning, roots);
        if (tuning == TableLoad::Loaded)
            tables.tuningFromFile = true;
        else
        {
            DE_LOG_WARN(LogCategory::AI, "Motive: ai/motives.json {}, keeping {}", tuning == TableLoad::Missing ? "not found" : "not loaded",
                        tables.tuningFromFile ? "the last good tuning" : "the built-in defaults (applyOutputs false)");
        }

        const TableLoad people = loadPersonalitiesFrom(tables.personalities, roots);
        if (people == TableLoad::Loaded)
            tables.personalitiesFromFile = true;
        else if (tables.personalities.count == 0)
        {
            tables.personalities = fallbackPersonalityCatalog();
            DE_LOG_WARN(LogCategory::AI, "Motive: ai/personalities.json {}, using the zero guard", people == TableLoad::Missing ? "not found" : "not loaded");
        }
        else
        {
            DE_LOG_WARN(LogCategory::AI, "Motive: ai/personalities.json {}, keeping {}", people == TableLoad::Missing ? "not found" : "not loaded",
                        tables.personalitiesFromFile ? "the last good catalog" : "the zero guard");
        }
        tables.ready = true;
    }

    std::vector<std::filesystem::path> motiveReloadRoots(const std::filesystem::path& exeDir, const std::filesystem::path& cwd)
    {
        std::vector<std::filesystem::path> roots;
        roots.push_back(authoringContentRoot(exeDir, cwd));
        for (const std::filesystem::path& root : contentRootCandidates(exeDir, cwd))
            roots.push_back(root);
        return roots;
    }

    std::vector<std::filesystem::path> motiveReloadRoots()
    {
        std::vector<std::filesystem::path> roots;
        roots.push_back(authoringContentRoot());
        for (const std::filesystem::path& root : contentRootCandidates())
            roots.push_back(root);
        return roots;
    }

    MotiveTables& motiveTables()
    {
        static MotiveTables tables;
        if (!tables.ready)
            loadMotiveTables(tables, contentRootCandidates());
        return tables;
    }

    void reloadMotiveTables()
    {
        MotiveTables& tables = motiveTables();
        loadMotiveTables(tables, motiveReloadRoots());
    }

    bool traitsForArchetype(const PersonalityCatalog& catalog, std::string_view name, TraitVector& out)
    {
        if (const PersonalityArchetype* found = findArchetype(catalog, name))
        {
            out = found->traits;
            return true;
        }
        char              label[kMotiveArchetypeName]{};
        const std::size_t count = name.size() < (kMotiveArchetypeName - 1) ? name.size() : (kMotiveArchetypeName - 1);
        for (std::size_t i = 0; i < count; ++i)
            label[i] = name[i];
        DE_LOG_WARN(LogCategory::AI, "Motive: unknown archetype '{}', using guard", label);
        if (const PersonalityArchetype* guard = findArchetype(catalog, "guard"))
            out = guard->traits;
        else
            out = {};
        return false;
    }

    void driftMotiveState(NeedVector& needs, float& hungerEmptyFor, float& horror, const MotiveTuning& tuning, bool notCalm, bool combatExert, bool calmWander, bool alertSeen, float dt)
    {
        if (!(dt > 0.0f) || !std::isfinite(dt))
            return;

        if (notCalm)
            needs.hunger += tuning.hungerRisePerSec * dt;
        else
            needs.hunger -= tuning.hungerRecoverCalmPerSec * dt;
        needs.hunger = clamp01(needs.hunger);
        if (needs.hunger >= kHungerEmptyAt)
            hungerEmptyFor += dt;
        else
            hungerEmptyFor = 0.0f;
        if (hungerEmptyFor < 0.0f)
            hungerEmptyFor = 0.0f;

        if (combatExert)
            needs.fatigue += tuning.fatigueExertPerSec * dt;
        else if (calmWander)
            needs.fatigue -= tuning.fatigueRecoverPerSec * dt;
        needs.fatigue = clamp01(needs.fatigue);

        if (!alertSeen)
        {
            const float rate = notCalm ? tuning.safetyDecayHot : tuning.safetyDecayCalm;
            needs.safety -= rate * dt;
        }
        needs.safety = clamp01(needs.safety);

        horror -= tuning.horrorDecayPerSec * dt;
        horror = clamp01(horror);
    }

    void noteFed(float& hunger, float& hungerEmptyFor, float meal)
    {
        float take = meal;
        if (take < 0.0f)
            take = 0.0f;
        else if (take > 1.0f)
            take = 1.0f;
        hunger = clamp01(hunger - take);
        if (hunger < kHungerEmptyAt)
            hungerEmptyFor = 0.0f;
    }

    void noteHorror(float& horror, HorrorLatch latch[kHorrorLatchSlots], EntityID source, float add)
    {
        // Source 0 is an empty slot, not a witness.
        if (source == 0 || !(add > 0.0f) || !std::isfinite(add))
        {
            horror = clamp01(horror);
            return;
        }

        int slot  = -1;
        int empty = -1;
        for (int i = 0; i < kHorrorLatchSlots; ++i)
        {
            if (latch[i].source == source)
            {
                slot = i;
                break;
            }
            if (empty < 0 && latch[i].source == 0)
                empty = i;
        }

        float gain = add;
        if (slot >= 0)
        {
            gain = add - latch[slot].applied;
            if (gain < 0.0f)
                gain = 0.0f;
            if (add > latch[slot].applied)
                latch[slot].applied = add;
        }
        else if (empty >= 0)
        {
            slot                = empty;
            latch[slot].source  = source;
            latch[slot].applied = add;
        }
        else
        {
            for (int i = 0; i < kHorrorLatchSlots - 1; ++i)
                latch[i] = latch[i + 1];
            slot                = kHorrorLatchSlots - 1;
            latch[slot].source  = source;
            latch[slot].applied = add;
        }
        horror = clamp01(horror + gain);
    }

    void decaySquad(float& squad, bool calmAndNoDeadMate, bool assistJustFinished, float dt, const MotiveTuning& tuning)
    {
        if (assistJustFinished)
        {
            squad = 0.0f;
            return;
        }
        if (calmAndNoDeadMate && dt > 0.0f)
            squad -= tuning.squadDecayPerSec * dt;
        squad = clamp01(squad);
    }

    void driftDuty(float& duty, bool offPost, bool calmOnPatrol, bool assistJustFinished, float dt, const MotiveTuning& tuning)
    {
        if (offPost && dt > 0.0f)
            duty += tuning.dutyRisePerSec * dt;
        if (calmOnPatrol && dt > 0.0f)
            duty -= tuning.dutyRecoverPerSec * dt;
        // The calm recovery step is once on assist-done, not per second.
        if (assistJustFinished)
            duty -= tuning.dutyRecoverPerSec;
        duty = clamp01(duty);
    }

    void noteSquadPulse(float& squad, float amount)
    {
        squad = clamp01(squad + amount);
    }

    void noteShoutFled(float& squad, float& duty, float agreeableness, float conscientiousness)
    {
        if (!(agreeableness > 0.0f || conscientiousness > 0.0f))
            return;
        squad = clamp01(squad + kShoutFledSquad);
        duty  = clamp01(duty + kShoutFledDuty);
    }

    void noteAppraisal(Appraisal ring[kAppraisalSlots], const TraitVector& traits, NeedVector& needs, AppraisalKind kind, float intensity, EntityID source, bool sameSquad, const MotiveTuning& tuning)
    {
        if (kind == AppraisalKind::None || static_cast<uint8_t>(kind) >= static_cast<uint8_t>(AppraisalKind::Count))
            return;
        float weight = intensity;
        if (weight < 0.0f)
            weight = 0.0f;
        else if (weight > 1.0f)
            weight = 1.0f;

        const int  slotIndex = pickAppraisalSlot(ring);
        Appraisal& slot      = ring[slotIndex];
        slot                 = {};
        slot.kind            = kind;
        slot.intensity       = weight;
        slot.source          = source;
        // 0 is the unsaved default, so a noted slot stays ahead of a loaded one that shares its age.
        static uint32_t nextStamp = 0;
        if (++nextStamp == 0)
            ++nextStamp;
        slot.stamp = nextStamp;

        const float N                                        = traits.v[static_cast<int>(TraitId::Neuroticism)];
        const float C                                        = traits.v[static_cast<int>(TraitId::Conscientiousness)];
        const float E                                        = traits.v[static_cast<int>(TraitId::Extraversion)];
        const float A                                        = traits.v[static_cast<int>(TraitId::Agreeableness)];
        const float scale[static_cast<int>(AffectId::Count)] = {
            clampRange(1.0f + 0.50f * N - 0.25f * C, 0.25f, 1.75f),
            clampRange(1.0f - 0.40f * A + 0.20f * N, 0.25f, 1.75f),
            clampRange(1.0f + 0.45f * E + 0.35f * A, 0.25f, 1.75f),
            clampRange(1.0f + 0.55f * C, 0.25f, 1.75f),
        };
        const int kindIndex = static_cast<int>(kind);
        for (int affect = 0; affect < static_cast<int>(AffectId::Count); ++affect)
            slot.color[affect] = clamp01(tuning.color[kindIndex][affect] * scale[affect]);

        pushAppraisalNeeds(kind, weight, traits, needs, sameSquad);
    }

    float sampleInjury(const MotiveBodySample& sample)
    {
        return injurySum(sample, true);
    }

    float sampleInjuryPace(const MotiveBodySample& sample)
    {
        return injurySum(sample, false);
    }

    float painLevelFromInjury(float injury)
    {
        return injury * 10.0f;
    }

    MotiveOutput scoreMotive(const TraitVector& traits, const NeedVector& needs, float horror, const MotiveBodySample& body, const float color[4], const MotiveTuning& tuning)
    {
        const float O            = traits.v[static_cast<int>(TraitId::Openness)];
        const float C            = traits.v[static_cast<int>(TraitId::Conscientiousness)];
        const float E            = traits.v[static_cast<int>(TraitId::Extraversion)];
        const float A            = traits.v[static_cast<int>(TraitId::Agreeableness)];
        const float N            = traits.v[static_cast<int>(TraitId::Neuroticism)];
        const float dS           = needs.safety;
        const float dI           = sampleInjury(body);
        const float dIp          = sampleInjuryPace(body);
        const float dF           = needs.fatigue;
        const float dH           = needs.hunger;
        const float dQ           = needs.squad;
        const float dD           = needs.duty;
        const float dR           = horror;
        const float fear         = color != nullptr ? color[static_cast<int>(AffectId::Fear)] : 0.0f;
        const float horrorWeight = dR * clampRange(1.0f + 0.40f * N - 0.35f * C, 0.35f, 1.60f);
        const float fearScore    = clamp01(0.50f * dS + 0.30f * positive(N) + 0.20f * dI + 0.15f * fear + horrorWeight - 0.15f * positive(C));
        const float pain         = painLevelFromInjury(dI);

        MotiveOutput out;
        out.apply              = tuning.applyOutputs;
        out.soundDelayMul      = clampRange(1.0f + 0.80f * positive(N) * (0.40f + dS) - 0.25f * positive(O) + 0.30f * dI + 0.15f * dF + 0.20f * dH + 0.10f * dR, 0.45f, 2.40f);
        out.investigateTimeMul = clampRange(1.0f + 0.20f * positive(N) - 0.15f * positive(O) + 0.10f * dF + 0.10f * dH, 0.70f, 1.50f);
        out.searchTimeMul      = clampRange(1.0f - 0.25f * dS + 0.15f * positive(C), 0.65f, 1.25f);
        out.searchRadiusMul    = clampRange(1.0f + 0.20f * O - 0.30f * dS, 0.65f, 1.20f);
        out.patrolPaceMul      = clampRange(1.0f + 0.15f * C - 0.20f * dF - 0.05f * dH, 0.75f, 1.20f);
        out.investigatePaceMul = clampRange(1.0f + 0.10f * C - 0.15f * dF - 0.10f * dIp - 0.05f * dH, 0.70f, 1.15f);
        out.memoryMul          = clampRange(1.0f + 0.30f * positive(N) - 0.15f * positive(-N), 0.75f, 1.45f);
        out.attackPauseMul     = clampRange(1.0f + 0.35f * positive(N) * dS + 0.25f * dI + 0.15f * dF + 0.15f * dH - 0.20f * positive(C), 0.75f, 1.80f);
        out.attackGapMul       = clampRange(1.0f + 0.15f * positive(-A) - 0.10f * positive(A), 0.80f, 1.30f);
        out.hardFlee           = tuning.hardFlee && fearScore >= tuning.fleeEnter;
        out.assistNow          = !(fearScore >= tuning.assistFearBlock && A < 0.0f && C <= 0.0f);
        out.quietBark          = fearScore >= tuning.quietBark && E < tuning.quietExtraversion;
        out.preferDuty         = dD >= kDutyTagAt && C > 0.0f;
        out.fearScore          = fearScore;
        out.barkVolumeMul      = clampRange(1.0f + 0.15f * E - 0.10f * dF, 0.80f, 1.20f);
        out.cuePitchMul        = clampRange(1.0f + 0.08f * N + 0.05f * dI, 0.90f, 1.15f);

        const long rounded = std::lround(2.0f * N);
        int        pitch   = static_cast<int>(rounded);
        if (pitch > 2)
            pitch = 2;
        else if (pitch < -2)
            pitch = -2;
        out.pitchAdd = pitch;
        out.rateAdd  = (C > 0.5f ? 1 : 0) + (E > 0.5f ? 1 : 0) + (dF > 0.6f ? -1 : 0) + (fearScore > 0.7f ? 1 : 0);

        if (O >= kTraitBand)
            addTag(out.tags, MotiveTag::Open);
        if (O <= -kTraitBand)
            addTag(out.tags, MotiveTag::Closed);
        if (C >= kTraitBand || (dD >= kDutyTagAt && C > 0.0f))
            addTag(out.tags, MotiveTag::Duty);
        if (C <= -kTraitBand)
            addTag(out.tags, MotiveTag::Slack);
        if (E >= kTraitBand)
            addTag(out.tags, MotiveTag::Talkative);
        if (E <= -kTraitBand)
            addTag(out.tags, MotiveTag::Terse);
        if (A >= kTraitBand)
            addTag(out.tags, MotiveTag::Kind);
        if (A <= -kTraitBand)
            addTag(out.tags, MotiveTag::Harsh);
        if (N >= kTraitBand || fearScore >= kShakenScore)
            addTag(out.tags, MotiveTag::Shaken);
        if (N <= -kTraitBand && fearScore < kSteadyScore)
            addTag(out.tags, MotiveTag::Steady);
        if (pain >= kPainCrippling)
            addTag(out.tags, MotiveTag::Crippled);
        else if (pain >= kPainRestrictive)
            addTag(out.tags, MotiveTag::Hurt);
        else if (pain >= kPainDiscomfort)
            addTag(out.tags, MotiveTag::Sore);
        if (body.bleed)
            addTag(out.tags, MotiveTag::Bleeding);
        if (body.poison)
            addTag(out.tags, MotiveTag::Poisoned);
        if (body.ignite)
            addTag(out.tags, MotiveTag::Burning);
        if (body.disabledLegs > 0 || body.disabledArms > 0 || body.headDisabled || body.chestDisabled || body.waistDisabled)
            addTag(out.tags, MotiveTag::Limb);
        if (body.fearCc)
            addTag(out.tags, MotiveTag::Feared);
        if (body.shock)
            addTag(out.tags, MotiveTag::Shocked);
        if (dH >= kHungryAt)
            addTag(out.tags, MotiveTag::Hungry);
        if (dF >= kTiredAt)
            addTag(out.tags, MotiveTag::Tired);
        if (dR >= kHorrorTagAt)
            addTag(out.tags, MotiveTag::Horror);
        if (dS >= kAfraidSafety || fearScore >= kAfraidScore)
            addTag(out.tags, MotiveTag::Afraid);
        if (dQ >= kSquadTagAt)
            addTag(out.tags, MotiveTag::Squad);
        if (pain >= kPainDiscomfort && body.timeSinceDamage < tuning.acuteSeconds)
            addTag(out.tags, MotiveTag::Acute);
        return out;
    }

    const char* motiveTagName(MotiveTag tag)
    {
        switch (tag)
        {
        case MotiveTag::Open:      return "open";
        case MotiveTag::Closed:    return "closed";
        case MotiveTag::Duty:      return "duty";
        case MotiveTag::Slack:     return "slack";
        case MotiveTag::Talkative: return "talkative";
        case MotiveTag::Terse:     return "terse";
        case MotiveTag::Kind:      return "kind";
        case MotiveTag::Harsh:     return "harsh";
        case MotiveTag::Shaken:    return "shaken";
        case MotiveTag::Steady:    return "steady";
        case MotiveTag::Sore:      return "sore";
        case MotiveTag::Hurt:      return "hurt";
        case MotiveTag::Crippled:  return "crippled";
        case MotiveTag::Bleeding:  return "bleeding";
        case MotiveTag::Poisoned:  return "poisoned";
        case MotiveTag::Burning:   return "burning";
        case MotiveTag::Limb:      return "limb";
        case MotiveTag::Feared:    return "feared";
        case MotiveTag::Shocked:   return "shocked";
        case MotiveTag::Hungry:    return "hungry";
        case MotiveTag::Tired:     return "tired";
        case MotiveTag::Horror:    return "horror";
        case MotiveTag::Afraid:    return "afraid";
        case MotiveTag::Squad:     return "squad";
        case MotiveTag::Acute:     return "acute";
        }
        return "";
    }

    bool motiveTagFromName(std::string_view name, MotiveTag& out)
    {
        for (uint32_t bit = 0; bit <= 24; ++bit)
        {
            const auto tag = static_cast<MotiveTag>(1u << bit);
            const char* text = motiveTagName(tag);
            if (text[0] != '\0' && name == text)
            {
                out = tag;
                return true;
            }
        }
        // One warning per unknown spelling. A bad name must not fail the bark or graph file.
        static std::string seen[32];
        static int         seenCount = 0;
        for (int i = 0; i < seenCount; ++i)
        {
            if (seen[i] == name)
                return false;
        }
        if (seenCount < 32)
            seen[seenCount++] = std::string(name);
        DE_LOG_WARN(LogCategory::AI, "Motive: unknown tag \"{}\"", name);
        return false;
    }

} // namespace Dark::AI
