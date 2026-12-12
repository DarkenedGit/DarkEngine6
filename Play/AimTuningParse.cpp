#include "Play/AimTuning.h"

#include "Core/Json.h"

#include "third_party/nlohmann/json.hpp"

#include <string>

namespace Dark
{
    namespace
    {
        using nlohmann::json;

        constexpr uint64_t kMaxJsonBytes = 64u * 1024u;

        void appendError(std::string* error, const std::string& message)
        {
            if (!error || message.empty())
                return;
            if (!error->empty())
                *error += "; ";
            *error += message;
        }

        const json* childObject(const json& obj, const char* key, std::string* error)
        {
            const auto it = obj.find(key);
            if (it == obj.end())
                return nullptr;
            if (!it->is_object())
            {
                appendError(error, std::string(key) + " is not an object");
                return nullptr;
            }
            return &(*it);
        }

        // Missing key keeps dest. A wrong type or a value outside [lo, hi] keeps dest and appends,
        // unless `saturate` pulls an out-of-range number onto the nearer end.
        void takeFloat(const json& obj, const char* key, float& dest, float lo, float hi, bool saturate, std::string* error)
        {
            if (!obj.contains(key))
                return;
            float       v = dest;
            std::string local;
            if (!jsonFloatOr(obj, key, v, dest, "AimTuning", &local))
            {
                appendError(error, local.empty() ? std::string(key) + " ignored" : local);
                return;
            }
            if (v < lo || v > hi)
            {
                if (!saturate)
                {
                    appendError(error, std::string(key) + " out of range");
                    return;
                }
                if (v < lo)
                    v = lo;
                if (v > hi)
                    v = hi;
            }
            dest = v;
        }

        void takeInt(const json& obj, const char* key, int& dest, int lo, int hi, std::string* error)
        {
            if (!obj.contains(key))
                return;
            int         v = dest;
            std::string local;
            if (!jsonIntOr(obj, key, v, dest, "AimTuning", &local))
            {
                appendError(error, local.empty() ? std::string(key) + " ignored" : local);
                return;
            }
            if (v < lo || v > hi)
            {
                appendError(error, std::string(key) + " out of range");
                return;
            }
            dest = v;
        }
    } // namespace

    bool parseAimTuning(std::string_view jsonText, AimTuning& out, std::string* error)
    {
        if (jsonText.empty() || jsonText.size() > kMaxJsonBytes)
        {
            appendError(error, "empty or oversized json");
            return false;
        }
        const json root = json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
        if (root.is_discarded() || !root.is_object())
        {
            appendError(error, "not a json object");
            return false;
        }

        AimTuning parsed = out;
        if (const json* recoil = childObject(root, "recoil", error))
        {
            takeFloat(*recoil, "climbFraction", parsed.recoil.climbFraction, 0.0f, 1.0f, true, error);
            takeFloat(*recoil, "recoveryHalfLifeSeconds", parsed.recoil.recoveryHalfLifeSeconds, 0.02f, 1.0f, false, error);
        }
        if (const json* view = childObject(root, "view", error))
            takeFloat(*view, "offsetFraction", parsed.view.offsetFraction, 0.0f, 1.0f, true, error);
        if (const json* sway = childObject(root, "sway", error))
        {
            takeFloat(*sway, "ampYawDeg", parsed.sway.ampYawDeg, 0.0f, 5.0f, false, error);
            takeFloat(*sway, "ampPitchDeg", parsed.sway.ampPitchDeg, 0.0f, 5.0f, false, error);
            takeFloat(*sway, "freqHz", parsed.sway.freqHz, 0.05f, 3.0f, false, error);
            takeInt(*sway, "octaves", parsed.sway.octaves, 1, 4, error);
            takeFloat(*sway, "breathHz", parsed.sway.breathHz, 0.05f, 3.0f, false, error);
            takeFloat(*sway, "breathAmpDeg", parsed.sway.breathAmpDeg, 0.0f, 5.0f, false, error);
            takeFloat(*sway, "adsScale", parsed.sway.adsScale, 0.0f, 2.0f, false, error);
        }
        if (const json* swing = childObject(root, "swing", error))
        {
            takeFloat(*swing, "yawDeg", parsed.swing.yawDeg, 0.0f, 8.0f, false, error);
            takeFloat(*swing, "pitchDeg", parsed.swing.pitchDeg, 0.0f, 5.0f, false, error);
            takeFloat(*swing, "yawSpeed", parsed.swing.yawSpeed, 0.0f, 4.0f, false, error);
            takeFloat(*swing, "adsScale", parsed.swing.adsScale, 0.0f, 2.0f, false, error);
        }
        if (const json* stance = childObject(root, "stance", error))
        {
            takeFloat(*stance, "still", parsed.stance.still, 0.0f, 3.0f, true, error);
            takeFloat(*stance, "walk", parsed.stance.walk, 0.0f, 3.0f, true, error);
            takeFloat(*stance, "run", parsed.stance.run, 0.0f, 3.0f, true, error);
            takeFloat(*stance, "crouch", parsed.stance.crouch, 0.0f, 3.0f, true, error);
            takeFloat(*stance, "air", parsed.stance.air, 0.0f, 3.0f, true, error);
        }
        if (const json* hold = childObject(root, "hold", error))
        {
            takeFloat(*hold, "seconds", parsed.hold.seconds, 0.5f, 20.0f, false, error);
            takeFloat(*hold, "swayScale", parsed.hold.swayScale, 0.0f, 3.0f, false, error);
            takeFloat(*hold, "exhaleSeconds", parsed.hold.exhaleSeconds, 0.1f, 5.0f, false, error);
            takeFloat(*hold, "exhaleScale", parsed.hold.exhaleScale, 0.0f, 3.0f, false, error);
            takeFloat(*hold, "regenPerSecond", parsed.hold.regenPerSecond, 0.0f, 2.0f, false, error);
            takeFloat(*hold, "minToStart", parsed.hold.minToStart, 0.0f, 1.0f, false, error);
        }
        out = parsed;
        return true;
    }

} // namespace Dark
