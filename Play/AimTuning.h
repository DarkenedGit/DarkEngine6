#pragma once

#include "Play/AimHold.h"
#include "Play/AimPosture.h"
#include "Play/AimSway.h"

#include <string>
#include <string_view>

namespace Dark
{

    struct AimRecoilTuning
    {
        float climbFraction             = 0.0f;
        float recoveryHalfLifeSeconds   = 0.12f;
    };

    struct AimViewTuning
    {
        float offsetFraction = 0.0f;
    };

    // Built-in defaults. A game may override them with weapons/aim.json. A missing file keeps these.
    struct AimTuning
    {
        AimRecoilTuning recoil;
        AimViewTuning   view;
        SwayTuning      sway;
        SwingTuning     swing;
        StanceTuning    stance;
        HoldTuning      hold;
    };

    constexpr const char* kAimTuningPath = "weapons/aim.json";

    // False, and `out` unchanged, when the text is empty, oversized, or not a JSON object.
    // A bad field keeps that field's value in `out` and appends to `error` when `error` is set.
    bool parseAimTuning(std::string_view jsonText, AimTuning& out, std::string* error);
    // Reads weapons/aim.json. False when it is missing or not a JSON object; `out` is then unchanged.
    bool loadAimTuning(AimTuning& out);
    // Loaded once from the content roots, or the header defaults when there is no file.
    const AimTuning& aimTuning();

} // namespace Dark
