#include <gtest/gtest.h>

#include "SaveTestWorld.h"

#include "AI/AiComponents.h"
#include "AI/AiSystem.h"
#include "AI/Motive.h"
#include "Assets/AssetManager.h"
#include "Core/AssetPinTable.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "ECS/World.h"

#include <string>
#include <vector>

using namespace Dark;

namespace
{

    struct MotiveHost
    {
        World           world;
        AssetManager    assets;
        AssetPinTable   pins;
        AiSystem        ai;
        Save::SaveSystem save;
        Entity          agent{};
        Entity          other{};

        MotiveHost()
        {
            agent = world.createEntity();
            world.emplace<TransformComponent>(agent);
            world.emplace<AiAgentComponent>(agent);
            other = world.createEntity();
            world.emplace<TransformComponent>(other);
            stampProceduralId(world, agent, "unit/motive", "hunter");
            stampProceduralId(world, other, "unit/motive-other");
            ai.attachMotive(world, agent);
        }
    };

    std::string capture(MotiveHost& host)
    {
        armSave(host.save, testHost());
        std::string json;
        EXPECT_EQ(host.save.capturePayload(host.world, json), Save::SaveResult::Ok);
        return json;
    }

    bool loadRoot(const std::string& json, nlohmann::ordered_json& root)
    {
        return parseSave(json, root);
    }

    void applyRoot(MotiveHost& host, nlohmann::ordered_json& root, Save::SaveResult expect = Save::SaveResult::Ok)
    {
        rehashPayload(root);
        EXPECT_EQ(host.save.applyPayloadText(host.world, root.dump()), expect);
    }

    bool eraseComponent(nlohmann::ordered_json& root, const char* key)
    {
        auto payload = root.find("payload");
        if (payload == root.end())
            return false;
        auto entities = payload->find("entities");
        if (entities == payload->end() || !entities->is_array())
            return false;
        for (auto& row : *entities)
        {
            auto comps = row.find("components");
            if (comps == row.end() || !comps->is_object() || !comps->contains(key))
                continue;
            comps->erase(key);
            return true;
        }
        return false;
    }

    AI::TraitVector guardTraits()
    {
        AI::PersonalityCatalog catalog;
        EXPECT_TRUE(AI::loadPersonalityCatalog(catalog));
        AI::TraitVector traits;
        EXPECT_TRUE(AI::traitsForArchetype(catalog, "guard", traits));
        return traits;
    }

    AI::TraitVector nervousTraits()
    {
        AI::PersonalityCatalog catalog;
        EXPECT_TRUE(AI::loadPersonalityCatalog(catalog));
        AI::TraitVector traits;
        EXPECT_TRUE(AI::traitsForArchetype(catalog, "guard_nervous", traits));
        return traits;
    }

    float traitAt(const AI::TraitVector& traits, AI::TraitId id)
    {
        return traits.v[static_cast<int>(id)];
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

TEST(MotiveSave, VersionsStayOne)
{
    EXPECT_EQ(AiAgentComponent::kSaveVersion, 1);
    EXPECT_EQ(BrainComponent::kSaveVersion, 1);
    EXPECT_EQ(AI::MotiveComponent::kSaveVersion, 1);

    MotiveHost host;
    nlohmann::ordered_json root;
    ASSERT_TRUE(loadRoot(capture(host), root));
    nlohmann::ordered_json* agent = nullptr;
    nlohmann::ordered_json* motive = nullptr;
    ASSERT_TRUE(componentJson(root, "AiAgent", agent));
    ASSERT_TRUE(componentJson(root, "Motive", motive));
    EXPECT_EQ((*agent)["v"], 1);
    EXPECT_EQ((*motive)["v"], 1);
    EXPECT_FALSE(motive->contains("injury"));
    EXPECT_FALSE(motive->contains("painLevel"));
    EXPECT_FALSE(motive->contains("rollSalt"));
    EXPECT_FALSE(motive->contains("chaseHold"));
    EXPECT_FALSE(motive->contains("shoutUnanswered"));
    EXPECT_FALSE(motive->contains("last"));
}

TEST(MotiveSave, OldBlobKeepsSpawnAttach)
{
    MotiveHost host;
    AI::MotiveComponent* motive = host.world.get<AI::MotiveComponent>(host.agent);
    ASSERT_NE(motive, nullptr);
    const AI::TraitVector guard = guardTraits();
    EXPECT_FLOAT_EQ(traitAt(motive->traits, AI::TraitId::Conscientiousness), traitAt(guard, AI::TraitId::Conscientiousness));
    EXPECT_FLOAT_EQ(traitAt(motive->traits, AI::TraitId::Agreeableness), traitAt(guard, AI::TraitId::Agreeableness));
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.0f);
    EXPECT_FLOAT_EQ(motive->needs.fatigue, 0.0f);

    nlohmann::ordered_json root;
    ASSERT_TRUE(loadRoot(capture(host), root));
    ASSERT_TRUE(eraseComponent(root, "Motive"));
    applyRoot(host, root);

    ASSERT_TRUE(host.world.has<AI::MotiveComponent>(host.agent));
    motive = host.world.get<AI::MotiveComponent>(host.agent);
    EXPECT_FLOAT_EQ(traitAt(motive->traits, AI::TraitId::Conscientiousness), traitAt(guard, AI::TraitId::Conscientiousness));
    EXPECT_FLOAT_EQ(traitAt(motive->traits, AI::TraitId::Agreeableness), traitAt(guard, AI::TraitId::Agreeableness));
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.0f);
    EXPECT_FLOAT_EQ(motive->needs.fatigue, 0.0f);
    EXPECT_FLOAT_EQ(motive->needs.injury, 0.0f);
}

TEST(MotiveSave, OutOfRangeLeavesTheComponentUntouched)
{
    MotiveHost host;
    AI::MotiveComponent* motive = host.world.get<AI::MotiveComponent>(host.agent);
    motive->needs.hunger        = 0.25f;
    motive->needs.fatigue       = 0.5f;
    motive->horror              = 0.125f;

    nlohmann::ordered_json root;
    ASSERT_TRUE(loadRoot(capture(host), root));
    nlohmann::ordered_json* blob = nullptr;
    ASSERT_TRUE(componentJson(root, "Motive", blob));
    (*blob)["hunger"]  = 1.5;
    (*blob)["fatigue"] = 0.75;
    (*blob)["horror"]  = 0.5;
    applyRoot(host, root, Save::SaveResult::ComponentInvalid);

    motive = host.world.get<AI::MotiveComponent>(host.agent);
    ASSERT_NE(motive, nullptr);
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.25f);
    EXPECT_FLOAT_EQ(motive->needs.fatigue, 0.5f);
    EXPECT_FLOAT_EQ(motive->horror, 0.125f);
}

TEST(MotiveSave, MissingKeyKeepsTheLiveNeed)
{
    MotiveHost host;
    AI::MotiveComponent* motive = host.world.get<AI::MotiveComponent>(host.agent);
    motive->needs.hunger        = 0.25f;
    motive->needs.fatigue       = 0.125f;

    nlohmann::ordered_json root;
    ASSERT_TRUE(loadRoot(capture(host), root));
    nlohmann::ordered_json* blob = nullptr;
    ASSERT_TRUE(componentJson(root, "Motive", blob));
    blob->erase("hunger");
    (*blob)["fatigue"] = 0.5;
    applyRoot(host, root);

    motive = host.world.get<AI::MotiveComponent>(host.agent);
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.25f);
    EXPECT_FLOAT_EQ(motive->needs.fatigue, 0.5f);
}

TEST(MotiveSave, GetOrEmplaceCreatesAndIllegalInsertIsRemoved)
{
    MotiveHost host;
    host.world.get<AI::MotiveComponent>(host.agent)->needs.hunger  = 0.25f;
    host.world.get<AI::MotiveComponent>(host.agent)->needs.fatigue = 0.5f;
    nlohmann::ordered_json good;
    ASSERT_TRUE(loadRoot(capture(host), good));

    host.world.remove<AI::MotiveComponent>(host.agent);
    EXPECT_FALSE(host.world.has<AI::MotiveComponent>(host.agent));
    applyRoot(host, good);
    ASSERT_TRUE(host.world.has<AI::MotiveComponent>(host.agent));
    const AI::TraitVector guard = guardTraits();
    AI::MotiveComponent* motive = host.world.get<AI::MotiveComponent>(host.agent);
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.25f);
    EXPECT_FLOAT_EQ(motive->needs.fatigue, 0.5f);
    EXPECT_FLOAT_EQ(traitAt(motive->traits, AI::TraitId::Conscientiousness), traitAt(guard, AI::TraitId::Conscientiousness));

    nlohmann::ordered_json bad = good;
    nlohmann::ordered_json* blob = nullptr;
    ASSERT_TRUE(componentJson(bad, "Motive", blob));
    (*blob)["hunger"] = 1.5;
    host.world.remove<AI::MotiveComponent>(host.agent);
    applyRoot(host, bad, Save::SaveResult::ComponentInvalid);
    EXPECT_FALSE(host.world.has<AI::MotiveComponent>(host.agent));
}

TEST(MotiveSave, RoundTripResolvesOverride)
{
    MotiveHost host;
    AI::MotiveComponent* motive = host.world.get<AI::MotiveComponent>(host.agent);
    const int neuroticism       = static_cast<int>(AI::TraitId::Neuroticism);
    motive->archetype           = "guard_nervous";
    motive->traitOverrideMask   = static_cast<uint8_t>(1u << neuroticism);
    motive->traitOverride.v[neuroticism] = -0.5f;
    motive->needs.hunger        = 0.25f;
    motive->needs.fatigue       = 0.5f;
    motive->needs.safety        = 0.25f;
    motive->needs.squad         = 0.5f;
    motive->needs.duty          = 0.125f;
    motive->needs.injury        = 0.5f;
    motive->hungerEmptyFor      = 3.0f;
    motive->horror              = 0.75f;
    motive->rollSalt            = 9;
    motive->chaseHold           = 2.0f;
    motive->shoutUnanswered     = true;
    motive->horrorLatch[1].source  = host.other.id();
    motive->horrorLatch[1].applied = 0.25f;
    motive->ring[1].kind        = AI::AppraisalKind::BodyFound;
    motive->ring[1].intensity   = 0.5f;
    motive->ring[1].age         = 1.5f;
    motive->ring[1].source      = host.other.id();
    motive->ring[1].color[static_cast<int>(AI::AffectId::Fear)] = 0.25f;

    const std::string json = capture(host);
    nlohmann::ordered_json root;
    ASSERT_TRUE(loadRoot(json, root));
    nlohmann::ordered_json* blob = nullptr;
    ASSERT_TRUE(componentJson(root, "Motive", blob));
    EXPECT_FALSE(blob->contains("injury"));
    EXPECT_FALSE(blob->contains("rollSalt"));
    EXPECT_FALSE(blob->contains("last"));

    motive->archetype         = "guard";
    motive->traitOverrideMask = 0;
    motive->traits            = {};
    motive->needs             = {};
    motive->hungerEmptyFor    = 0.0f;
    motive->horror            = 0.0f;
    motive->horrorLatch[1]    = {};
    motive->ring[1]           = {};
    motive->rollSalt          = 4;
    motive->chaseHold         = 1.5f;
    motive->shoutUnanswered   = false;
    motive->needs.injury      = 0.125f;
    applyRoot(host, root);

    motive = host.world.get<AI::MotiveComponent>(host.agent);
    const AI::TraitVector nervous = nervousTraits();
    EXPECT_EQ(motive->archetype, "guard_nervous");
    EXPECT_FLOAT_EQ(traitAt(motive->traits, AI::TraitId::Openness), traitAt(nervous, AI::TraitId::Openness));
    EXPECT_FLOAT_EQ(traitAt(motive->traits, AI::TraitId::Neuroticism), -0.5f);
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.25f);
    EXPECT_FLOAT_EQ(motive->needs.fatigue, 0.5f);
    EXPECT_FLOAT_EQ(motive->needs.safety, 0.25f);
    EXPECT_FLOAT_EQ(motive->needs.squad, 0.5f);
    EXPECT_FLOAT_EQ(motive->needs.duty, 0.125f);
    EXPECT_FLOAT_EQ(motive->hungerEmptyFor, 3.0f);
    EXPECT_FLOAT_EQ(motive->horror, 0.75f);
    EXPECT_EQ(motive->horrorLatch[1].source, host.other.id());
    EXPECT_FLOAT_EQ(motive->horrorLatch[1].applied, 0.25f);
    EXPECT_EQ(motive->ring[1].kind, AI::AppraisalKind::BodyFound);
    EXPECT_FLOAT_EQ(motive->ring[1].intensity, 0.5f);
    EXPECT_FLOAT_EQ(motive->ring[1].age, 1.5f);
    EXPECT_EQ(motive->ring[1].source, host.other.id());
    EXPECT_FLOAT_EQ(motive->ring[1].color[static_cast<int>(AI::AffectId::Fear)], 0.25f);
    EXPECT_EQ(motive->rollSalt, 4u);
    EXPECT_FLOAT_EQ(motive->chaseHold, 1.5f);
    EXPECT_FALSE(motive->shoutUnanswered);
    EXPECT_FLOAT_EQ(motive->needs.injury, 0.125f);
}

TEST(MotiveSave, UnknownKindDropsThatSlot)
{
    MotiveHost host;
    AI::MotiveComponent* motive = host.world.get<AI::MotiveComponent>(host.agent);
    motive->ring[0].kind        = AI::AppraisalKind::Damage;
    motive->ring[0].intensity   = 0.25f;
    motive->ring[1].kind        = AI::AppraisalKind::BodyFound;
    motive->ring[1].intensity   = 0.5f;
    motive->ring[1].age         = 1.0f;

    nlohmann::ordered_json root;
    ASSERT_TRUE(loadRoot(capture(host), root));
    nlohmann::ordered_json* blob = nullptr;
    ASSERT_TRUE(componentJson(root, "Motive", blob));
    (*blob)["ring"][0]["kind"] = "nope";

    motive->ring[0].kind      = AI::AppraisalKind::Dialogue;
    motive->ring[0].intensity = 0.75f;
    motive->ring[1]           = {};

    std::vector<std::string> logs;
    {
        LogCapture captureLogs(logs);
        applyRoot(host, root);
    }
    motive = host.world.get<AI::MotiveComponent>(host.agent);
    EXPECT_EQ(motive->ring[0].kind, AI::AppraisalKind::None);
    EXPECT_FLOAT_EQ(motive->ring[0].intensity, 0.0f);
    EXPECT_EQ(motive->ring[1].kind, AI::AppraisalKind::BodyFound);
    EXPECT_FLOAT_EQ(motive->ring[1].intensity, 0.5f);
    EXPECT_TRUE(logContains(logs, "Save: unknown appraisal kind 'nope'"));
}

TEST(MotiveSave, DanglingRefClearsAndLogs)
{
    MotiveHost host;
    host.world.get<AI::MotiveComponent>(host.agent)->needs.hunger = 0.25f;
    nlohmann::ordered_json root;
    ASSERT_TRUE(loadRoot(capture(host), root));
    nlohmann::ordered_json* blob = nullptr;
    ASSERT_TRUE(componentJson(root, "Motive", blob));
    (*blob)["horrorLatch"][0]["source"] = "ffffffffffffffff";
    (*blob)["hunger"]                    = 0.5;

    std::vector<std::string> logs;
    {
        LogCapture captureLogs(logs);
        applyRoot(host, root);
    }
    AI::MotiveComponent* motive = host.world.get<AI::MotiveComponent>(host.agent);
    ASSERT_NE(motive, nullptr);
    EXPECT_EQ(motive->horrorLatch[0].source, 0u);
    EXPECT_FLOAT_EQ(motive->needs.hunger, 0.5f);
    EXPECT_TRUE(logContains(logs, "Save: Motive has 1 unresolved refs"));
}
