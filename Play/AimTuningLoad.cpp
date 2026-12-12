#include "Play/AimTuning.h"

#include "Core/Json.h"
#include "Core/Log.h"
#include "Scene/EntityMaster.h"

#include <filesystem>
#include <string>

namespace Dark
{
    namespace
    {
        constexpr uint64_t kMaxJsonBytes = 64u * 1024u;
    }

    bool loadAimTuning(AimTuning& out)
    {
        const std::filesystem::path path = resolveContentFile(kAimTuningPath);
        std::string                 text;
        if (path.empty() || readTextFileCapped(path, kMaxJsonBytes, text) != TextFileStatus::Ok)
        {
            DE_LOG_WARN(LogCategory::Core, "AimTuning: {} not found; using the built-in defaults", kAimTuningPath);
            return false;
        }
        std::string error;
        const bool  ok = parseAimTuning(text, out, &error);
        if (!error.empty())
            DE_LOG_WARN(LogCategory::Core, "AimTuning: {}", error);
        if (!ok)
            DE_LOG_ERROR(LogCategory::Core, "AimTuning: {} is not a json object", kAimTuningPath);
        return ok;
    }

    const AimTuning& aimTuning()
    {
        static const AimTuning tuning = [] {
            AimTuning t;
            loadAimTuning(t);
            return t;
        }();
        return tuning;
    }

} // namespace Dark
