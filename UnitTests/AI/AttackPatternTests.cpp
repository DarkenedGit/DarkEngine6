#include <gtest/gtest.h>

#include "AI/AttackPattern.h"
#include "Core/Log.h"
#include "TestContentFile.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Dark::AI;


namespace
{
    std::vector<std::string>* g_logs = nullptr;

    void captureLog(Dark::LogLevel, Dark::LogCategory, const char* message)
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
            Dark::Log::setCapture(&captureLog);
        }

        ~LogCapture()
        {
            Dark::Log::setCapture(nullptr);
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

TEST(AttackPattern, ChainThenPause)
{
    const char* text = R"({
        "version": 1,
        "id": "hunter",
        "gapSeconds": 1.0,
        "chainCount": 2,
        "afterChain": "pause",
        "pauseSeconds": 2.5,
        "packGapSeconds": 0.4,
        "attacks": [
            { "id": "swipe", "kind": "melee", "minRange": 0, "maxRange": 2.4, "windup": 0.4, "damage": 12, "stunSeconds": 0.28 },
            { "id": "pounce", "kind": "jump", "minRange": 4, "maxRange": 9, "windup": 0.4 }
        ]
    })";
    AttackPattern pattern;
    ASSERT_TRUE(parseAttackPattern(text, pattern));
    EXPECT_EQ(pickAttack(pattern, 6.0f, false, -1), 1);
    EXPECT_EQ(pickAttack(pattern, 1.5f, false, -1), 0);
    EXPECT_EQ(pickAttack(pattern, 3.0f, false, -1), -1);

    AttackClock clock;
    float pack = 0.0f;
    EXPECT_TRUE(attackClockReady(clock, pack));
    noteAttackStarted(pattern, clock, pack);
    EXPECT_EQ(clock.chain, 1);
    EXPECT_FLOAT_EQ(clock.gap, 1.0f);
    EXPECT_FLOAT_EQ(pack, 0.4f);
    EXPECT_FALSE(attackClockReady(clock, pack));

    tickAttackClock(clock, 1.0f);
    pack = 0.0f;
    EXPECT_TRUE(attackClockReady(clock, pack));
    noteAttackStarted(pattern, clock, pack);
    EXPECT_EQ(clock.chain, 0);
    EXPECT_FLOAT_EQ(clock.pause, 2.5f);
    EXPECT_FALSE(attackClockReady(clock, 0.0f));
    tickAttackClock(clock, 2.5f);
    EXPECT_TRUE(attackClockReady(clock, 0.0f));
}

TEST(AttackPattern, ChainThenRepositionPrefersOtherMove)
{
    const char* text = R"({
        "version": 1,
        "id": "wolf",
        "gapSeconds": 0.5,
        "chainCount": 1,
        "afterChain": "reposition",
        "repositionSeconds": 1.3,
        "repositionDistance": 4.5,
        "attacks": [
            { "id": "bite", "kind": "melee", "minRange": 0, "maxRange": 8, "windup": 0.2 },
            { "id": "pounce", "kind": "jump", "minRange": 0, "maxRange": 8, "windup": 0.2 }
        ]
    })";
    AttackPattern pattern;
    ASSERT_TRUE(parseAttackPattern(text, pattern));
    AttackClock clock;
    float pack = 0.0f;
    clock.lastAttack = 0;
    noteAttackStarted(pattern, clock, pack);
    EXPECT_GT(clock.reposition, 0.0f);
    EXPECT_TRUE(clock.preferOther);
    EXPECT_EQ(pickAttack(pattern, 2.0f, clock.preferOther, 0), 1);
}

namespace
{
    AttackPattern loadCheckedInPattern(const char* relative)
    {
        AttackPattern pattern = loadAttackPattern(relative);
        if (pattern.loaded)
            return pattern;
        const std::filesystem::path path = Dark::Test::findCheckedInContent(relative);
        if (path.empty())
            return pattern;
        loadAttackPatternFile(path, pattern);
        return pattern;
    }
} // namespace

TEST(AttackPattern, ContentFiles)
{
    const AttackPattern hunter = loadCheckedInPattern("ai/hunter.attacks.json");
    const AttackPattern wolf   = loadCheckedInPattern("ai/wolf.attacks.json");
    ASSERT_TRUE(hunter.loaded);
    ASSERT_TRUE(wolf.loaded);
    EXPECT_EQ(hunter.afterChain, AttackAfterChain::Pause);
    EXPECT_EQ(wolf.afterChain, AttackAfterChain::Reposition);
    EXPECT_EQ(hunter.chainCount, 2);
    EXPECT_EQ(wolf.chainCount, 2);
    EXPECT_EQ(hunter.attacks.size(), 2u);
    EXPECT_EQ(wolf.attacks[0].id, "bite");
    EXPECT_EQ(hunter.attacks[1].kind, AttackKind::Rush);
    EXPECT_FLOAT_EQ(hunter.attacks[1].closeChance, 0.5f);
    EXPECT_EQ(wolf.attacks[1].kind, AttackKind::Jump);
}

TEST(AttackPattern, CloseChanceIsAFractionOrAPercent)
{
    const char* text = R"({
        "version": 1,
        "id": "hunter",
        "attacks": [
            { "id": "rush", "kind": "rush", "minRange": 2, "maxRange": 4, "closeChance": 70, "knockback": 2.4 }
        ]
    })";
    AttackPattern pattern;
    ASSERT_TRUE(parseAttackPattern(text, pattern));
    EXPECT_FLOAT_EQ(pattern.attacks[0].closeChance, 0.70f);
    EXPECT_FALSE(approachKeepsClosing(0.0f, 0.2f));
    EXPECT_TRUE(approachKeepsClosing(1.0f, 0.2f));
    EXPECT_TRUE(approachKeepsClosing(0.5f, 0.49f));
    EXPECT_FALSE(approachKeepsClosing(0.5f, 0.50f));

    const char* bad = R"({
        "version": 1,
        "id": "hunter",
        "attacks": [
            { "id": "rush", "kind": "rush", "minRange": 2, "maxRange": 4, "closeChance": 150 }
        ]
    })";
    AttackPattern rejected;
    EXPECT_FALSE(parseAttackPattern(bad, rejected));
}

namespace
{
    std::string patternWith(const std::string& rootExtra, const std::string& moveExtra)
    {
        return std::string(R"({ "version": 1, "id": "p", )") + rootExtra +
               R"( "attacks": [ { "id": "swipe", "kind": "melee", "minRange": 0, "maxRange": 2 )" + moveExtra + " } ] }";
    }
} // namespace

TEST(AttackPattern, HugeChainCountIsRejected)
{
    AttackPattern pattern;
    EXPECT_FALSE(parseAttackPattern(patternWith(R"("chainCount": 1e30,)", ""), pattern));
    EXPECT_FALSE(parseAttackPattern(patternWith(R"("chainCount": 65,)", ""), pattern));
    EXPECT_TRUE(parseAttackPattern(patternWith(R"("chainCount": 64,)", ""), pattern));
    EXPECT_EQ(pattern.chainCount, 64);
}

TEST(AttackPattern, NonFiniteOrHugeNumbersAreRejected)
{
    AttackPattern pattern;
    EXPECT_FALSE(parseAttackPattern(patternWith(R"("gapSeconds": 1e300,)", ""), pattern));
    EXPECT_FALSE(parseAttackPattern(patternWith("", R"(, "windup": 1e300)"), pattern));
    EXPECT_FALSE(parseAttackPattern(patternWith("", R"(, "maxRange": 1e39)"), pattern));
    EXPECT_FALSE(parseAttackPattern(patternWith("", R"(, "damage": 1e9)"), pattern));
    EXPECT_FALSE(parseAttackPattern(R"({ "version": 1e30, "attacks": [ { "id": "a", "maxRange": 1 } ] })", pattern));
    EXPECT_FALSE(parseAttackPattern(R"({ "version": 1.5, "attacks": [ { "id": "a", "maxRange": 1 } ] })", pattern));
    EXPECT_TRUE(parseAttackPattern(patternWith(R"("gapSeconds": 0.5,)", R"(, "windup": 0.3, "damage": 20)"), pattern));
}

// A pattern file is read through one capped reader: a missing file and a file past 64 KiB fail.
TEST(AttackPattern, LoadFileReadsAFileAndRejectsMissingAndOversizeFiles)
{
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "darkengine-pattern-cap";
    std::filesystem::remove_all(dir, ec);
    ASSERT_TRUE(std::filesystem::create_directories(dir, ec));

    auto write = [&](const char* name, const std::string& text) {
        const std::filesystem::path path = dir / name;
        std::ofstream               f(path, std::ios::binary);
        f << text;
        EXPECT_TRUE(f.good());
        f.close();
        EXPECT_TRUE(f.good());
        return path;
    };
    AttackPattern pattern;
    EXPECT_TRUE(loadAttackPatternFile(write("ok.json", patternWith("", "")), pattern));
    EXPECT_EQ(pattern.id, "p");
    EXPECT_FALSE(loadAttackPatternFile(dir / "missing.json", pattern));

    std::vector<std::string> logs;
    LogCapture               capture(logs);
    EXPECT_FALSE(loadAttackPatternFile(write("big.json", patternWith("", "") + std::string(64u * 1024u, ' ')), pattern));
    EXPECT_TRUE(logContains(logs, "unreadable or too large"));
    std::filesystem::remove_all(dir, ec);
}
