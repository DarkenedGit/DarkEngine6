#include "Weapons/WeaponTuning.h"

#include "Core/ContentRoots.h"
#include "Core/Json.h"
#include "Core/Log.h"
#include "Scene/EntityMaster.h"

#include "third_party/nlohmann/json.hpp"

#include <cmath>
#include <filesystem>
#include <string>

namespace Dark
{
    namespace
    {
        using nlohmann::json;

        constexpr uint64_t kMaxJsonBytes = 64u * 1024u;
        constexpr uint32_t kMaxTicks     = 1200; // one minute of host ticks

        // A missing key keeps `dest`. A present value that is not a finite number in (lo, hi] or
        // [lo, hi] is logged and keeps `dest`.
        void takeFloat(const json& obj, const char* key, float& dest, bool allowZero)
        {
            const auto it = obj.find(key);
            if (it == obj.end())
                return;
            float v = 0.0f;
            if (!jsonFloatOr(obj, key, v, dest, "WeaponTuning") || !std::isfinite(v) || (allowZero ? v < 0.0f : !(v > 0.0f)))
            {
                DE_LOG_WARN(LogCategory::Core, "WeaponTuning: ignoring '{}'", key);
                return;
            }
            dest = v;
        }

        void takeTicks(const json& obj, const char* key, uint32_t& dest)
        {
            const auto it = obj.find(key);
            if (it == obj.end())
                return;
            double v = 0.0;
            if (!jsonDoubleOr(obj, key, v, static_cast<double>(dest), "WeaponTuning") || !std::isfinite(v) || v < 0.0 || v > static_cast<double>(kMaxTicks) ||
                std::floor(v) != v)
            {
                DE_LOG_WARN(LogCategory::Core, "WeaponTuning: ignoring '{}'", key);
                return;
            }
            dest = static_cast<uint32_t>(v);
        }

        void takeWeapon(const json& item, WeaponTuning& out)
        {
            const auto id = item.find("id");
            if (id == item.end() || !id->is_string())
            {
                DE_LOG_WARN(LogCategory::Core, "WeaponTuning: weapon entry without a string id");
                return;
            }
            const std::string name = id->get<std::string>();
            if (name == "sword")
            {
                takeFloat(item, "damage", out.swordDamage, false);
                takeFloat(item, "range", out.swordRange, false);
                takeFloat(item, "reachSlack", out.swordReachSlack, true);
            }
            else if (name == "rifle")
            {
                takeFloat(item, "damage", out.rifleDamage, false);
                takeFloat(item, "range", out.rifleRange, false);
                takeFloat(item, "reachSlack", out.rifleReachSlack, true);
                takeTicks(item, "flightTicks", out.rifleFlightTicks);
            }
            else
                DE_LOG_WARN(LogCategory::Core, "WeaponTuning: unknown weapon id '{}'", name);
        }
    } // namespace

    bool parseWeaponTuning(std::string_view jsonText, WeaponTuning& out)
    {
        if (jsonText.empty() || jsonText.size() > kMaxJsonBytes)
        {
            DE_LOG_ERROR(LogCategory::Core, "WeaponTuning: empty or oversized json");
            return false;
        }
        const json root = json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
        if (root.is_discarded() || !root.is_object())
        {
            DE_LOG_ERROR(LogCategory::Core, "WeaponTuning: not a json object");
            return false;
        }

        WeaponTuning parsed = out;
        if (const auto host = root.find("hostAttack"); host != root.end())
        {
            if (!host->is_object())
                DE_LOG_WARN(LogCategory::Core, "WeaponTuning: ignoring 'hostAttack', not an object");
            else
            {
                takeFloat(*host, "damageTolerance", parsed.damageTolerance, true);
                takeTicks(*host, "weaponSwitchGraceTicks", parsed.weaponSwitchGraceTicks);
                takeTicks(*host, "sharedCooldownTicks", parsed.sharedCooldownTicks);
                takeTicks(*host, "chargedSpacingTicks", parsed.chargedSpacingTicks);
                takeFloat(*host, "chargedScale", parsed.chargedScale, false);
            }
        }
        if (const auto clamp = root.find("recoilClamp"); clamp != root.end())
        {
            float minScale = 0.0f;
            float maxScale = 0.0f;
            bool  both     = false;
            if (clamp->is_object())
            {
                const auto minIt = clamp->find("min");
                const auto maxIt = clamp->find("max");
                if (minIt != clamp->end() && maxIt != clamp->end() && minIt->is_number() && maxIt->is_number())
                {
                    const double minN = minIt->get<double>();
                    const double maxN = maxIt->get<double>();
                    if (std::isfinite(minN) && std::isfinite(maxN))
                    {
                        minScale = static_cast<float>(minN);
                        maxScale = static_cast<float>(maxN);
                        both     = true;
                    }
                }
            }
            if (!both || !(minScale > 0.0f) || minScale > maxScale || maxScale > 2.0f)
                DE_LOG_WARN(LogCategory::Core, "WeaponTuning: ignoring 'recoilClamp'");
            else
            {
                parsed.recoilScaleMin = minScale;
                parsed.recoilScaleMax = maxScale;
            }
        }
        if (const auto weapons = root.find("weapons"); weapons != root.end())
        {
            if (!weapons->is_array())
                DE_LOG_WARN(LogCategory::Core, "WeaponTuning: ignoring 'weapons', not an array");
            else
            {
                for (const json& item : *weapons)
                {
                    if (item.is_object())
                        takeWeapon(item, parsed);
                }
            }
        }
        out = parsed;
        return true;
    }

    bool loadWeaponTuning(WeaponTuning& out)
    {
        const std::filesystem::path path = resolveContentFile(kWeaponTuningPath);
        std::string                 text;
        if (path.empty() || readTextFileCapped(path, kMaxJsonBytes, text) != TextFileStatus::Ok)
        {
            DE_LOG_WARN(LogCategory::Core, "WeaponTuning: {} not found; using the built-in defaults", kWeaponTuningPath);
            return false;
        }
        return parseWeaponTuning(text, out);
    }

    const WeaponTuning& weaponTuning()
    {
        static const WeaponTuning tuning = [] {
            WeaponTuning t;
            loadWeaponTuning(t);
            return t;
        }();
        return tuning;
    }

} // namespace Dark
