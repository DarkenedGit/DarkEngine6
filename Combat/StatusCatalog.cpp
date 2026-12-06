#include "Combat/StatusDef.h"

#include "Core/Json.h"
#include "Core/Log.h"
#include "Scene/EntityMaster.h"

#include "third_party/nlohmann/json.hpp"

#include <string>

namespace Dark::Combat
{
    namespace
    {
        constexpr StatusDef kStatusCatalog[] = {
            {
                .id                   = StatusId::Stun,
                .name                 = "Stun",
                .damageType           = DamageType::Shock,
                .stack                = StatusStackRule::RefreshLonger,
                .maxStacks            = 1,
                .hardCc               = true,
                .ccCategory           = CcCategory::Stun,
                .defaultDuration      = 1.2f,
                .defaultMagnitude     = 1.f,
                .tickDamage           = 0.f,
                .tickInterval         = 1.f,
                .tickScalesWithStacks = false,
                .particle             = StatusParticlePreset::StunStars,
                .particleLoop         = true,
                .applyCue             = "status",
                .loopCue              = "",
                .expireCue            = "",
                .audioPriority        = 0,
                .animBool             = "stunned",
                .animTrigger          = "",
            },
            {
                .id                   = StatusId::Root,
                .name                 = "Root",
                .damageType           = DamageType::Shock,
                .stack                = StatusStackRule::RefreshLonger,
                .maxStacks            = 1,
                .hardCc               = false,
                .ccCategory           = CcCategory::Root,
                .defaultDuration      = 0.8f,
                .defaultMagnitude     = 1.f,
                .tickDamage           = 0.f,
                .tickInterval         = 1.f,
                .tickScalesWithStacks = false,
                .particle             = StatusParticlePreset::None,
                .particleLoop         = true,
                .applyCue             = "",
                .loopCue              = "",
                .expireCue            = "",
                .audioPriority        = 0,
                .animBool             = "",
                .animTrigger          = "",
            },
            {
                .id                   = StatusId::Fear,
                .name                 = "Fear",
                .damageType           = DamageType::Shock,
                .stack                = StatusStackRule::RefreshLonger,
                .maxStacks            = 1,
                .hardCc               = false,
                .ccCategory           = CcCategory::Fear,
                .defaultDuration      = 1.0f,
                .defaultMagnitude     = 1.f,
                .tickDamage           = 0.f,
                .tickInterval         = 1.f,
                .tickScalesWithStacks = false,
                .particle             = StatusParticlePreset::None,
                .particleLoop         = true,
                .applyCue             = "",
                .loopCue              = "",
                .expireCue            = "",
                .audioPriority        = 0,
                .animBool             = "",
                .animTrigger          = "",
            },
            {
                .id                   = StatusId::Knockdown,
                .name                 = "Knockdown",
                .damageType           = DamageType::Crush,
                .stack                = StatusStackRule::RefreshLonger,
                .maxStacks            = 1,
                .hardCc               = true,
                .ccCategory           = CcCategory::Knockdown,
                .defaultDuration      = 1.4f,
                .defaultMagnitude     = 1.f,
                .tickDamage           = 0.f,
                .tickInterval         = 1.f,
                .tickScalesWithStacks = false,
                .particle             = StatusParticlePreset::None,
                .particleLoop         = true,
                .applyCue             = "",
                .loopCue              = "",
                .expireCue            = "",
                .audioPriority        = 0,
                .animBool             = "",
                .animTrigger          = "",
            },
            {
                .id                   = StatusId::Poison,
                .name                 = "Poison",
                .damageType           = DamageType::Poison,
                .stack                = StatusStackRule::RefreshDurationMaxMag,
                .maxStacks            = 1,
                .hardCc               = false,
                .ccCategory           = CcCategory::Count,
                .defaultDuration      = 8.f,
                .defaultMagnitude     = 1.f,
                .tickDamage           = 4.f,
                .tickInterval         = 1.f,
                .tickScalesWithStacks = false,
                .particle             = StatusParticlePreset::PoisonCloud,
                .particleLoop         = true,
                .applyCue             = "status",
                .loopCue              = "",
                .expireCue            = "",
                .audioPriority        = 0,
                .animBool             = "poisoned",
                .animTrigger          = "",
            },
            {
                .id                   = StatusId::Bleed,
                .name                 = "Bleed",
                .damageType           = DamageType::Laceration,
                .stack                = StatusStackRule::RefreshDurationMaxMag,
                .maxStacks            = 1,
                .hardCc               = false,
                .ccCategory           = CcCategory::Count,
                .defaultDuration      = 6.f,
                .defaultMagnitude     = 1.f,
                .tickDamage           = 2.f,
                .tickInterval         = 1.f,
                .tickScalesWithStacks = false,
                .particle             = StatusParticlePreset::BleedDrip,
                .particleLoop         = true,
                .applyCue             = "status",
                .loopCue              = "",
                .expireCue            = "",
                .audioPriority        = 0,
                .animBool             = "bleeding",
                .animTrigger          = "",
            },
            {
                .id                   = StatusId::Ignite,
                .name                 = "Ignite",
                .damageType           = DamageType::Burning,
                .stack                = StatusStackRule::RefreshDurationMaxMag,
                .maxStacks            = 1,
                .hardCc               = false,
                .ccCategory           = CcCategory::Count,
                .defaultDuration      = 6.f,
                .defaultMagnitude     = 1.f,
                .tickDamage           = 2.f,
                .tickInterval         = 1.f,
                .tickScalesWithStacks = false,
                .particle             = StatusParticlePreset::IgniteFlames,
                .particleLoop         = true,
                .applyCue             = "status",
                .loopCue              = "",
                .expireCue            = "",
                .audioPriority        = 0,
                .animBool             = "ignited",
                .animTrigger          = "",
            },
            {
                .id                   = StatusId::Chill,
                .name                 = "Chill",
                .damageType           = DamageType::Freezing,
                .stack                = StatusStackRule::RefreshDurationMaxMag,
                .maxStacks            = 1,
                .hardCc               = false,
                .ccCategory           = CcCategory::Count,
                .defaultDuration      = 6.f,
                .defaultMagnitude     = 0.5f,
                .tickDamage           = 0.f,
                .tickInterval         = 1.f,
                .tickScalesWithStacks = false,
                .particle             = StatusParticlePreset::ChillMist,
                .particleLoop         = true,
                .applyCue             = "status",
                .loopCue              = "",
                .expireCue            = "",
                .audioPriority        = 0,
                .animBool             = "chilled",
                .animTrigger          = "",
            },
            {
                .id                   = StatusId::Shock,
                .name                 = "Shock",
                .damageType           = DamageType::Electrocution,
                .stack                = StatusStackRule::RefreshDurationMaxMag,
                .maxStacks            = 1,
                .hardCc               = false,
                .ccCategory           = CcCategory::Count,
                .defaultDuration      = 3.f,
                .defaultMagnitude     = 1.f,
                .tickDamage           = 0.f,
                .tickInterval         = 1.f,
                .tickScalesWithStacks = false,
                .particle             = StatusParticlePreset::ShockSparks,
                .particleLoop         = true,
                .applyCue             = "status",
                .loopCue              = "",
                .expireCue            = "",
                .audioPriority        = 0,
                .animBool             = "shocked",
                .animTrigger          = "",
            },
        };

        static_assert(sizeof(kStatusCatalog) / sizeof(kStatusCatalog[0]) == static_cast<size_t>(kStatusIdCount) - 1u);

        struct MutableStatus
        {
            StatusDef   def{};
            std::string name;
            std::string applyCue;
            std::string loopCue;
            std::string expireCue;
            std::string animBool;
            std::string animTrigger;
        };

        MutableStatus gRuntime[kStatusIdCount - 1]{};
        bool          gReady = false;

        void bindStatusStrings(MutableStatus& row)
        {
            row.def.name        = row.name.c_str();
            row.def.applyCue    = row.applyCue.c_str();
            row.def.loopCue     = row.loopCue.c_str();
            row.def.expireCue   = row.expireCue.c_str();
            row.def.animBool    = row.animBool.c_str();
            row.def.animTrigger = row.animTrigger.c_str();
        }

        void copyCompiledStatuses()
        {
            for (size_t i = 0; i < sizeof(kStatusCatalog) / sizeof(kStatusCatalog[0]); ++i)
            {
                MutableStatus& row = gRuntime[i];
                row.def            = kStatusCatalog[i];
                row.name           = kStatusCatalog[i].name ? kStatusCatalog[i].name : "";
                row.applyCue       = kStatusCatalog[i].applyCue ? kStatusCatalog[i].applyCue : "";
                row.loopCue        = kStatusCatalog[i].loopCue ? kStatusCatalog[i].loopCue : "";
                row.expireCue      = kStatusCatalog[i].expireCue ? kStatusCatalog[i].expireCue : "";
                row.animBool       = kStatusCatalog[i].animBool ? kStatusCatalog[i].animBool : "";
                row.animTrigger    = kStatusCatalog[i].animTrigger ? kStatusCatalog[i].animTrigger : "";
                bindStatusStrings(row);
            }
        }

        StatusId statusIdFromName(std::string_view text)
        {
            for (const StatusDef& row : kStatusCatalog)
            {
                if (row.name && text == row.name)
                    return row.id;
            }
            if (text == "stun" || text == "Stun") return StatusId::Stun;
            if (text == "root" || text == "Root") return StatusId::Root;
            if (text == "fear" || text == "Fear") return StatusId::Fear;
            if (text == "knockdown" || text == "Knockdown") return StatusId::Knockdown;
            if (text == "poison" || text == "Poison") return StatusId::Poison;
            if (text == "bleed" || text == "Bleed") return StatusId::Bleed;
            if (text == "ignite" || text == "Ignite") return StatusId::Ignite;
            if (text == "chill" || text == "Chill") return StatusId::Chill;
            if (text == "shock" || text == "Shock") return StatusId::Shock;
            return StatusId::None;
        }

        constexpr uint64_t kMaxStatusJsonBytes = 256u * 1024u;

        // Reads key into out when it is a number in [lo, hi]; otherwise out keeps its value.
        void statusFloatIn(const nlohmann::json& item, const char* key, float lo, float hi, float& out, const std::string& id)
        {
            if (!item.contains(key))
                return;
            float v = out;
            if (!jsonFloatOr(item, key, v, out, "Status: combat/statuses.json"))
                return;
            if (v < lo || v > hi)
            {
                DE_LOG_WARN(LogCategory::Core, "Status: '{}' {} {} is outside [{}, {}]", id, key, v, lo, hi);
                return;
            }
            out = v;
        }

        void overlayStatusFile()
        {
            const std::filesystem::path path = resolveContentFile("combat/statuses.json");
            if (path.empty())
                return;
            std::string text;
            const TextFileStatus status = readTextFileCapped(path, kMaxStatusJsonBytes, text);
            if (status == TextFileStatus::TooLarge)
            {
                DE_LOG_WARN(LogCategory::Core, "Status: combat/statuses.json is over {} bytes", kMaxStatusJsonBytes);
                return;
            }
            if (status != TextFileStatus::Ok)
                return;
            overlayStatusCatalogJson(text);
        }
    } // namespace

    bool overlayStatusCatalogJson(std::string_view text)
    {
        const nlohmann::json root = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
        if (root.is_discarded() || !root.is_object() || !root.contains("statuses") || !root["statuses"].is_array())
        {
            DE_LOG_WARN(LogCategory::Core, "Status: combat/statuses.json is not a statuses list");
            return false;
        }
        for (const nlohmann::json& item : root["statuses"])
        {
            if (!item.is_object())
                continue;
            const std::string id = item.contains("id") && item["id"].is_string() ? item["id"].get<std::string>() : std::string();
            const StatusId status = statusIdFromName(id);
            if (status == StatusId::None)
            {
                DE_LOG_WARN(LogCategory::Core, "Status: '{}' is not a registered status mechanic", id);
                continue;
            }
            MutableStatus& row = gRuntime[static_cast<int>(status) - 1];
            if (item.contains("name") && item["name"].is_string())
                row.name = item["name"].get<std::string>();
            statusFloatIn(item, "duration", 0.0f, 3600.0f, row.def.defaultDuration, id);
            statusFloatIn(item, "magnitude", -10000.0f, 10000.0f, row.def.defaultMagnitude, id);
            statusFloatIn(item, "tickDamage", 0.0f, 100000.0f, row.def.tickDamage, id);
            statusFloatIn(item, "tickInterval", 0.01f, 3600.0f, row.def.tickInterval, id);
            if (item.contains("maxStacks"))
            {
                int stacks = row.def.maxStacks;
                if (jsonIntOr(item, "maxStacks", stacks, row.def.maxStacks, "Status: combat/statuses.json"))
                {
                    if (stacks >= 1 && stacks <= 255)
                        row.def.maxStacks = static_cast<uint8_t>(stacks);
                    else
                        DE_LOG_WARN(LogCategory::Core, "Status: '{}' maxStacks {} is outside [1, 255]", id, stacks);
                }
            }
            bindStatusStrings(row);
        }
        return true;
    }

    void reloadStatusCatalog()
    {
        copyCompiledStatuses();
        overlayStatusFile();
        gReady = true;
    }

    const StatusDef* statusDef(StatusId id)
    {
        if (!gReady)
            reloadStatusCatalog();
        const int i = static_cast<int>(id);
        if (i <= 0 || i >= kStatusIdCount)
            return nullptr;
        const StatusDef& row = gRuntime[i - 1].def;
        if (row.id != id)
            return nullptr;
        return &row;
    }

} // namespace Dark::Combat
