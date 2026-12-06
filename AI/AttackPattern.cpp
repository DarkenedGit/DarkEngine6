#include "AI/AttackPattern.h"
#include "Core/ContentRoots.h"
#include "Core/Json.h"
#include "Core/Log.h"

#include "third_party/nlohmann/json.hpp"

#include <cmath>

namespace Dark::AI
{
    namespace
    {
        using json = nlohmann::json;

        bool jsonToFloatRaw(const json& v, float& out)
        {
            if (const auto* f = v.get_ptr<const json::number_float_t*>())
            {
                out = static_cast<float>(*f);
                return true;
            }
            if (const auto* i = v.get_ptr<const json::number_integer_t*>())
            {
                out = static_cast<float>(*i);
                return true;
            }
            if (const auto* u = v.get_ptr<const json::number_unsigned_t*>())
            {
                out = static_cast<float>(*u);
                return true;
            }
            return false;
        }

        constexpr std::uintmax_t kMaxJsonBytes = 64u * 1024u;

        // path::string() throws on MSVC when a component is not representable in the active code page.
        std::string pathUtf8(const std::filesystem::path& path)
        {
            const std::u8string u8 = path.generic_u8string();
            return std::string(u8.begin(), u8.end());
        }
        constexpr float          kMaxChainCount = 64.0f;
        // Every duration, range and speed in a pattern must stay below this (seconds, metres, m/s).
        constexpr float kMaxPatternValue = 1.0e4f;

        // Numbers only, finite after narrowing to float.
        bool jsonToFloat(const json& v, float& out)
        {
            float f = 0.0f;
            if (!jsonToFloatRaw(v, f) || !std::isfinite(f))
                return false;
            out = f;
            return true;
        }

        bool inRange(float v)
        {
            return v >= 0.0f && v <= kMaxPatternValue; // false for NaN
        }

        bool readString(const json& obj, const char* key, std::string& out)
        {
            const auto it = obj.find(key);
            if (it == obj.end())
                return false;
            if (const auto* s = it->get_ptr<const json::string_t*>())
            {
                out = *s;
                return true;
            }
            return false;
        }

        // A number that does not fit a finite float reads as NaN, so the range checks reject it.
        bool readFloat(const json& obj, const char* key, float& out)
        {
            const auto it = obj.find(key);
            if (it == obj.end())
                return false;
            float f = 0.0f;
            if (!jsonToFloatRaw(*it, f))
                return false;
            out = std::isfinite(f) ? f : std::nanf("");
            return true;
        }

        AttackKind kindFrom(std::string_view text)
        {
            if (text == "jump" || text == "pounce")
                return AttackKind::Jump;
            if (text == "rush")
                return AttackKind::Rush;
            return AttackKind::Melee;
        }
    }

    bool parseAttackPattern(std::string_view jsonText, AttackPattern& out)
    {
        if (jsonText.empty() || jsonText.size() > kMaxJsonBytes)
        {
            DE_LOG_ERROR(LogCategory::AI, "AttackPattern: empty or oversized json");
            return false;
        }
        const json root = json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
        if (root.is_discarded() || !root.is_object())
        {
            DE_LOG_ERROR(LogCategory::AI, "AttackPattern: discarded or non-object json");
            return false;
        }
        const auto verIt = root.find("version");
        if (verIt != root.end())
        {
            float ver = 0.0f;
            if (!jsonToFloat(*verIt, ver) || ver != 1.0f)
            {
                DE_LOG_ERROR(LogCategory::AI, "AttackPattern: unsupported version");
                return false;
            }
        }

        AttackPattern parsed;
        readString(root, "id", parsed.id);
        readFloat(root, "gapSeconds", parsed.gapSeconds);
        readFloat(root, "pauseSeconds", parsed.pauseSeconds);
        readFloat(root, "repositionSeconds", parsed.repositionSeconds);
        readFloat(root, "repositionDistance", parsed.repositionDistance);
        readFloat(root, "packGapSeconds", parsed.packGapSeconds);
        float chain = static_cast<float>(parsed.chainCount);
        if (readFloat(root, "chainCount", chain))
        {
            if (!(chain >= 1.0f && chain <= kMaxChainCount))
            {
                DE_LOG_ERROR(LogCategory::AI, "AttackPattern: chainCount out of range for '{}'", parsed.id);
                return false;
            }
            parsed.chainCount = static_cast<int>(chain);
        }
        std::string after;
        if (readString(root, "afterChain", after) && after == "reposition")
            parsed.afterChain = AttackAfterChain::Reposition;

        if (!inRange(parsed.gapSeconds) || !inRange(parsed.pauseSeconds) || parsed.chainCount < 1 || !inRange(parsed.repositionDistance) || !inRange(parsed.repositionSeconds) || !inRange(parsed.packGapSeconds))
        {
            DE_LOG_ERROR(LogCategory::AI, "AttackPattern: bad cadence for '{}'", parsed.id);
            return false;
        }

        const auto moves = root.find("attacks");
        if (moves == root.end() || !moves->is_array() || moves->empty())
        {
            DE_LOG_ERROR(LogCategory::AI, "AttackPattern: missing attacks");
            return false;
        }
        for (const json& item : *moves)
        {
            if (!item.is_object())
                continue;
            AttackMove move;
            if (!readString(item, "id", move.id) || move.id.empty())
                continue;
            std::string kind;
            if (readString(item, "kind", kind))
                move.kind = kindFrom(kind);
            readFloat(item, "minRange", move.minRange);
            readFloat(item, "maxRange", move.maxRange);
            readFloat(item, "windup", move.windup);
            readFloat(item, "damage", move.damage);
            readFloat(item, "stunSeconds", move.stunSeconds);
            readFloat(item, "poise", move.poise);
            float close = move.closeChance;
            if (readFloat(item, "closeChance", close))
            {
                if (close > 1.0f && close <= 100.0f)
                    close *= 0.01f;
                move.closeChance = close;
            }
            readFloat(item, "contactRange", move.contactRange);
            readFloat(item, "knockback", move.knockback);
            readFloat(item, "knockbackSeconds", move.knockbackSeconds);
            readFloat(item, "rushSpeed", move.rushSpeed);
            readFloat(item, "rushSeconds", move.rushSeconds);
            if (move.maxRange < move.minRange || !inRange(move.minRange) || !inRange(move.maxRange) || !inRange(move.windup) || !inRange(move.damage) || !inRange(move.stunSeconds) || !(move.closeChance >= 0.0f && move.closeChance <= 1.0f) || !inRange(move.contactRange) || !inRange(move.knockback) || !inRange(move.knockbackSeconds) || !inRange(move.rushSpeed) || !inRange(move.rushSeconds) || !inRange(move.poise))
            {
                DE_LOG_ERROR(LogCategory::AI, "AttackPattern: bad move '{}'", move.id);
                return false;
            }
            parsed.attacks.push_back(std::move(move));
        }
        if (parsed.attacks.empty())
        {
            DE_LOG_ERROR(LogCategory::AI, "AttackPattern: no usable attacks");
            return false;
        }
        parsed.loaded = true;
        out = std::move(parsed);
        return true;
    }

    bool loadAttackPatternFile(const std::filesystem::path& path, AttackPattern& out)
    {
        std::string text;
        switch (readTextFileCapped(path, kMaxJsonBytes, text))
        {
        case TextFileStatus::Ok:
            return parseAttackPattern(text, out);
        case TextFileStatus::NotAFile:
            return false;
        case TextFileStatus::TooLarge:
        case TextFileStatus::ReadFailed:
            break;
        }
        DE_LOG_ERROR(LogCategory::AI, "AttackPattern: unreadable or too large '{}'", pathUtf8(path));
        return false;
    }

    AttackPattern loadAttackPattern(std::string_view virtualPath)
    {
        AttackPattern pattern;
        if (virtualPath.empty())
            return pattern;
        const std::filesystem::path rel{ std::string(virtualPath) };
        for (const std::filesystem::path& root : contentRootCandidates())
        {
            if (root.empty())
                continue;
            const std::filesystem::path path = root / rel;
            if (loadAttackPatternFile(path, pattern))
            {
                DE_LOG_INFO(LogCategory::AI, "AttackPattern: loaded '{}'", path.string());
                return pattern;
            }
        }
        return {};
    }

    void tickAttackClock(AttackClock& clock, float dt)
    {
        if (dt < 0.0f)
            dt = 0.0f;
        if (clock.gap > 0.0f)
            clock.gap = clock.gap > dt ? clock.gap - dt : 0.0f;
        if (clock.pause > 0.0f)
            clock.pause = clock.pause > dt ? clock.pause - dt : 0.0f;
        if (clock.reposition > 0.0f)
            clock.reposition = clock.reposition > dt ? clock.reposition - dt : 0.0f;
    }

    bool attackClockReady(const AttackClock& clock, float packGap)
    {
        return clock.gap <= 0.0f && clock.pause <= 0.0f && clock.reposition <= 0.0f && packGap <= 0.0f;
    }

    void noteAttackStarted(const AttackPattern& pattern, AttackClock& clock, float& packGap)
    {
        clock.chain += 1;
        clock.gap = pattern.gapSeconds;
        if (pattern.packGapSeconds > packGap)
            packGap = pattern.packGapSeconds;
        clock.preferOther = false;
        if (clock.chain >= pattern.chainCount)
        {
            clock.chain = 0;
            if (pattern.afterChain == AttackAfterChain::Reposition)
            {
                clock.reposition  = pattern.repositionSeconds;
                clock.preferOther = true;
            }
            else
                clock.pause = pattern.pauseSeconds;
        }
    }

    int pickAttack(const AttackPattern& pattern, float distance, bool preferOther, int lastAttack)
    {
        int fallback = -1;
        int other    = -1;
        for (int i = 0; i < static_cast<int>(pattern.attacks.size()); ++i)
        {
            const AttackMove& move = pattern.attacks[static_cast<size_t>(i)];
            if (distance < move.minRange || distance > move.maxRange)
                continue;
            if (fallback < 0)
                fallback = i;
            if (i != lastAttack && other < 0)
                other = i;
        }
        if (preferOther && other >= 0)
            return other;
        return fallback;
    }
}
