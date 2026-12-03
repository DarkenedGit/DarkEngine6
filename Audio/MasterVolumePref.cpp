#include "Audio/MasterVolumePref.h"

#include "Core/AtomicFile.h"
#include "Core/Json.h"
#include "Core/Log.h"

#include "third_party/nlohmann/json.hpp"

#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace Dark
{
    namespace
    {
        std::filesystem::path settingsPath()
        {
            char*  env = nullptr;
            size_t len = 0;
            if (_dupenv_s(&env, &len, "LOCALAPPDATA") != 0 || !env || env[0] == '\0')
            {
                free(env);
                return {};
            }
            std::filesystem::path path(env);
            free(env);
            return path / "DarkEngine6" / "settings.json";
        }

        float clampVolume(float volume)
        {
            if (!(volume >= 0.0f))
                return 0.0f;
            if (volume > 1.0f)
                return 1.0f;
            return volume;
        }

        std::string pathUtf8(const std::filesystem::path& path)
        {
            const std::u8string u8 = path.generic_u8string();
            return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
        }

    } // namespace

    float loadMasterVolume(float fallback)
    {
        const std::filesystem::path path = settingsPath();
        if (path.empty())
            return clampVolume(fallback);
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return clampVolume(fallback);
        std::ostringstream text;
        text << in.rdbuf();
        const nlohmann::json root = nlohmann::json::parse(text.str(), nullptr, false);
        if (root.is_discarded() || !root.is_object())
            return clampVolume(fallback);
        double number = fallback;
        if (!jsonDoubleOr(root, "masterVolume", number, fallback, "settings", nullptr))
            return clampVolume(fallback);
        // A finite double outside the float range must not be narrowed; use the fallback.
        if (!std::isfinite(number) || number < -static_cast<double>(FLT_MAX) || number > static_cast<double>(FLT_MAX))
            return clampVolume(fallback);
        return clampVolume(static_cast<float>(number));
    }

    bool saveMasterVolume(float volume)
    {
        const std::filesystem::path path = settingsPath();
        if (path.empty())
            return false;
        nlohmann::json root = nlohmann::json::object();
        {
            std::ifstream in(path, std::ios::binary);
            if (in)
            {
                std::ostringstream text;
                text << in.rdbuf();
                nlohmann::json parsed = nlohmann::json::parse(text.str(), nullptr, false);
                if (!parsed.is_discarded() && parsed.is_object())
                    root = std::move(parsed);
            }
        }
        root["masterVolume"] = clampVolume(volume);
        const std::string bytes = root.dump(2) + "\n";
        std::string       error;
        const AtomicWriteResult result = writeFileAtomic(path, bytes, &error);
        if (result != AtomicWriteResult::Ok)
        {
            DE_LOG_WARN(LogCategory::Audio, "Settings: could not write '{}': {}", pathUtf8(path), error);
            return false;
        }
        return true;
    }

} // namespace Dark
