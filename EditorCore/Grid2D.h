#pragma once

#include "Assets/MeshData.h"
#include "Math/Vector2f.h"

#include <cmath>
#include <cstdint>

namespace Dark
{
    inline void addGridLine(LineMeshData& data, float x0, float y0, float x1, float y1, float z)
    {
        const uint32_t base = static_cast<uint32_t>(data.positions.size());
        data.positions.push_back({ x0, y0, z });
        data.positions.push_back({ x1, y1, z });
        data.indices.push_back(base);
        data.indices.push_back(base + 1);
    }

    inline void buildGridLines(LineMeshData& minor, LineMeshData& major, const Math::Vector2f& worldMin, const Math::Vector2f& worldMax, float step)
    {
        minor = {};
        major = {};
        if (step < 0.1f)
            step = 0.1f;
        if (worldMax.x <= worldMin.x || worldMax.y <= worldMin.y)
            return;

        const float z          = 0.15f;
        const int   majorEvery = 4;
        const float startX     = std::floor(worldMin.x / step) * step;
        const float startY     = std::floor(worldMin.y / step) * step;
        int         lineCount  = 0;
        constexpr int kMaxLines = 2048;

        for (float x = startX; x <= worldMax.x + step * 0.5f && lineCount < kMaxLines; x += step, ++lineCount)
        {
            const int index = static_cast<int>(std::lround(x / step));
            LineMeshData& dest = (index % majorEvery == 0) ? major : minor;
            addGridLine(dest, x, worldMin.y, x, worldMax.y, z);
        }
        for (float y = startY; y <= worldMax.y + step * 0.5f && lineCount < kMaxLines; y += step, ++lineCount)
        {
            const int index = static_cast<int>(std::lround(y / step));
            LineMeshData& dest = (index % majorEvery == 0) ? major : minor;
            addGridLine(dest, worldMin.x, y, worldMax.x, y, z);
        }
    }

    // Component compare is exact. Vector2f::operator== treats values within 0.1 as equal.
    struct Grid2DCache
    {
        bool           built = false;
        float          size  = 0.0f;
        Math::Vector2f worldMin{};
        Math::Vector2f worldMax{};

        bool needsRebuild(bool showGrid, float gridSize, const Math::Vector2f& min, const Math::Vector2f& max) const
        {
            if (!showGrid)
                return false;
            if (!built)
                return true;
            return size != gridSize || worldMin.x != min.x || worldMin.y != min.y || worldMax.x != max.x || worldMax.y != max.y;
        }

        void record(float gridSize, const Math::Vector2f& min, const Math::Vector2f& max)
        {
            size     = gridSize;
            worldMin = min;
            worldMax = max;
            built    = true;
        }

        void invalidate()
        {
            built = false;
        }
    };
} // namespace Dark
