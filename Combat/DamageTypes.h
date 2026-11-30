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

} // namespace Dark::Combat
