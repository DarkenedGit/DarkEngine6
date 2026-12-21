#pragma once

#include <cstdint>
#include <cstddef>

namespace Dark::Combat
{

    enum class DamageType : uint8_t
    {
        Undefined = 0,
        Laceration,
        Pierce,
        Crush,
        Burning,
        Freezing,
        Electrocution,
        Poison,
        Blinding,
        Asphyxiation,
        Radiation,
        Acoustic,
        Shock,
        Count
    };

    inline constexpr size_t kDamageTypeCount = static_cast<size_t>(DamageType::Count);

    // Hazard types read ArmorStats::resist. Laceration, Pierce, Crush, Shock, and Undefined use armor.
    inline bool isElemental(DamageType type)
    {
        switch (type)
        {
        case DamageType::Burning:
        case DamageType::Freezing:
        case DamageType::Electrocution:
        case DamageType::Poison:
        case DamageType::Blinding:
        case DamageType::Asphyxiation:
        case DamageType::Radiation:
        case DamageType::Acoustic:
            return true;
        default:
            return false;
        }
    }

} // namespace Dark::Combat
