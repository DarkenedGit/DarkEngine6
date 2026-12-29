#pragma once

#include "Core/Log.h"

#include <cstdint>

namespace Dark
{
    enum class GltfBudgetKind : uint8_t
    {
        MorphDelta,
        MeshData,
        Animation
    };

    // One parseGltfFile call. Counters only grow. A rejected charge leaves them unchanged and sets failed.
    struct GltfLoadBudget
    {
        uint64_t morphBytes = 0;
        uint64_t meshBytes  = 0;
        uint64_t animBytes  = 0;
        bool     failed    = false;

        bool charge(uint64_t count, uint64_t bytesPerElement, GltfBudgetKind kind, uint64_t limit)
        {
            if (failed)
                return false;

            if (bytesPerElement != 0 && count > UINT64_MAX / bytesPerElement)
            {
                failed = true;
                DE_LOG_ERROR("GltfLoader: {} byte count overflows", budgetLabel(kind));
                return false;
            }

            const uint64_t bytes = count * bytesPerElement;
            uint64_t&      used  = counter(kind);
            if (used > limit || bytes > limit - used)
            {
                failed = true;
                DE_LOG_ERROR("GltfLoader: {} budget exceeded ({} + {} > {})", budgetLabel(kind), used, bytes, limit);
                return false;
            }
            used += bytes;
            return true;
        }

    private:
        static const char* budgetLabel(GltfBudgetKind kind)
        {
            if (kind == GltfBudgetKind::MorphDelta)
                return "morph delta";
            if (kind == GltfBudgetKind::Animation)
                return "animation";
            return "mesh data";
        }

        uint64_t& counter(GltfBudgetKind kind)
        {
            if (kind == GltfBudgetKind::MorphDelta)
                return morphBytes;
            if (kind == GltfBudgetKind::Animation)
                return animBytes;
            return meshBytes;
        }
    };
} // namespace Dark
