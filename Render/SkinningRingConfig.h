#pragma once

#include <cstdint>
#include <string_view>

namespace Dark
{

    // Skinning upload ring sizing from content/render/skinning.json. The member initializers are
    // the one built-in default set: a field the file lacks, or a value it gives that is not usable,
    // keeps the value here. The shipped file holds the same numbers.
    struct SkinningRingConfig
    {
        // Distinct poses per frame the ring holds when it is created.
        uint32_t initialPosesPerFrame = 256;
        // Largest size the ring grows to, in distinct poses per frame. 0 means no limit.
        uint32_t maxPosesPerFrame = 0;
        // Distinct poses per frame SkinnedInstanceBuffer's palette upload holds when it is created.
        uint32_t initialInstancePalettesPerFrame = 256;
        // Largest size that palette upload grows to, in distinct poses per frame. 0 means no limit.
        uint32_t maxInstancePalettesPerFrame = 0;
        // Parts per frame SkinnedInstanceBuffer's instance and index uploads and its cull hold when created.
        uint32_t initialSkinnedPartsPerFrame = 1024;
        // Largest size those grow to, in parts per frame. 0 means no limit.
        uint32_t maxSkinnedPartsPerFrame = 0;
    };

    constexpr const char* kSkinningRingConfigPath = "render/skinning.json";

    // Parses the file text. False (and `out` unchanged) when the text is not a JSON object.
    // Missing or unusable fields keep their value in `out`; each one is logged.
    bool parseSkinningRingConfig(std::string_view jsonText, SkinningRingConfig& out);
    // The config loaded once from the content roots, or the built-in defaults when there is no file.
    const SkinningRingConfig& skinningRingConfig();

    // Capacity for the next frame, given this frame's capacity, the distinct poses this frame asked
    // for (including ones refused because the ring was full) and the configured limit (0 = none).
    // Returns `capacity` when no growth is needed or the limit already stops it; otherwise doubles,
    // or fits the demand when doubling is not enough, clamped to the limit.
    uint32_t nextSkinningRingCapacity(uint32_t capacity, uint32_t demand, uint32_t maxPosesPerFrame);

} // namespace Dark
