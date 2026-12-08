#include "Render/SkinningRingConfig.h"

#include "Core/ContentRoots.h"
#include "Core/Json.h"
#include "Core/Log.h"

#include "third_party/nlohmann/json.hpp"

#include <cmath>
#include <filesystem>

namespace Dark
{
    namespace
    {
        using nlohmann::json;

        constexpr uint64_t kMaxJsonBytes = 64u * 1024u;

        // A present value must be a whole number in [lo, hi]; anything else is logged and ignored.
        void takeCount(const json& obj, const char* key, uint32_t lo, uint32_t& dest)
        {
            const auto it = obj.find(key);
            if (it == obj.end())
                return;
            double v = 0.0;
            if (!jsonDoubleOr(obj, key, v, static_cast<double>(dest), "SkinningRingConfig") || !std::isfinite(v) || v < static_cast<double>(lo) ||
                v >= 4294967296.0 || std::floor(v) != v)
            {
                DE_LOG_WARN(LogCategory::Render, "SkinningRingConfig: ignoring '{}'", key);
                return;
            }
            dest = static_cast<uint32_t>(v);
        }
    } // namespace

    bool parseSkinningRingConfig(std::string_view jsonText, SkinningRingConfig& out)
    {
        json root = json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
        if (root.is_discarded() || !root.is_object())
        {
            DE_LOG_WARN(LogCategory::Render, "SkinningRingConfig: {} is not a JSON object", kSkinningRingConfigPath);
            return false;
        }
        SkinningRingConfig parsed = out;
        takeCount(root, "initialPosesPerFrame", 1, parsed.initialPosesPerFrame);
        takeCount(root, "maxPosesPerFrame", 0, parsed.maxPosesPerFrame);
        if (parsed.maxPosesPerFrame != 0 && parsed.initialPosesPerFrame > parsed.maxPosesPerFrame)
        {
            DE_LOG_WARN(LogCategory::Render, "SkinningRingConfig: initialPosesPerFrame {} is above maxPosesPerFrame {}; starting at the limit",
                            parsed.initialPosesPerFrame, parsed.maxPosesPerFrame);
            parsed.initialPosesPerFrame = parsed.maxPosesPerFrame;
        }
        takeCount(root, "initialInstancePalettesPerFrame", 1, parsed.initialInstancePalettesPerFrame);
        takeCount(root, "maxInstancePalettesPerFrame", 0, parsed.maxInstancePalettesPerFrame);
        if (parsed.maxInstancePalettesPerFrame != 0 && parsed.initialInstancePalettesPerFrame > parsed.maxInstancePalettesPerFrame)
        {
            DE_LOG_WARN(LogCategory::Render, "SkinningRingConfig: initialInstancePalettesPerFrame {} is above maxInstancePalettesPerFrame {}; starting at the limit",
                            parsed.initialInstancePalettesPerFrame, parsed.maxInstancePalettesPerFrame);
            parsed.initialInstancePalettesPerFrame = parsed.maxInstancePalettesPerFrame;
        }
        takeCount(root, "initialSkinnedPartsPerFrame", 1, parsed.initialSkinnedPartsPerFrame);
        takeCount(root, "maxSkinnedPartsPerFrame", 0, parsed.maxSkinnedPartsPerFrame);
        if (parsed.maxSkinnedPartsPerFrame != 0 && parsed.initialSkinnedPartsPerFrame > parsed.maxSkinnedPartsPerFrame)
        {
            DE_LOG_WARN(LogCategory::Render, "SkinningRingConfig: initialSkinnedPartsPerFrame {} is above maxSkinnedPartsPerFrame {}; starting at the limit",
                            parsed.initialSkinnedPartsPerFrame, parsed.maxSkinnedPartsPerFrame);
            parsed.initialSkinnedPartsPerFrame = parsed.maxSkinnedPartsPerFrame;
        }
        out = parsed;
        return true;
    }

    const SkinningRingConfig& skinningRingConfig()
    {
        static const SkinningRingConfig config = [] {
            SkinningRingConfig c;
            for (const std::filesystem::path& root : contentRootCandidates())
            {
                const std::filesystem::path path = root / kSkinningRingConfigPath;
                std::string                 text;
                if (readTextFileCapped(path, kMaxJsonBytes, text) != TextFileStatus::Ok)
                    continue;
                parseSkinningRingConfig(text, c);
                return c;
            }
            DE_LOG_INFO(LogCategory::Render, "SkinningRingConfig: {} not found; using the built-in defaults", kSkinningRingConfigPath);
            return c;
        }();
        return config;
    }

    uint32_t nextSkinningRingCapacity(uint32_t capacity, uint32_t demand, uint32_t maxPosesPerFrame)
    {
        if (demand <= capacity)
            return capacity;
        if (maxPosesPerFrame != 0 && capacity >= maxPosesPerFrame)
            return capacity;
        uint32_t next = capacity > UINT32_MAX / 2u ? UINT32_MAX : capacity * 2u;
        if (next < demand)
            next = demand;
        if (maxPosesPerFrame != 0 && next > maxPosesPerFrame)
            next = maxPosesPerFrame;
        return next < capacity ? capacity : next;
    }

} // namespace Dark
