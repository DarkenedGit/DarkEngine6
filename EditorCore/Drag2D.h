#pragma once

#include "Math/Vector2f.h"

#include <cmath>

namespace Dark
{
    // step <= 0 leaves value unchanged. The 2D editor grid uses this formula.
    inline float snapToStep(float value, float step)
    {
        if (step <= 0.0f)
            return value;
        return std::floor(value / step + 0.5f) * step;
    }

    // Pointer motion accumulates in unsnapped. The snapped cell is what the object stores,
    // and that cell is never copied back into the accumulator.
    struct Drag2D
    {
        bool           initialized = false;
        int            objectIndex = -1;
        Math::Vector2f unsnapped{};
        float          writtenX = 0.0f;
        float          writtenY = 0.0f;

        void reset()
        {
            initialized = false;
            objectIndex = -1;
            unsnapped   = {};
            writtenX    = 0.0f;
            writtenY    = 0.0f;
        }

        void begin(int index, float x, float y)
        {
            initialized = true;
            objectIndex = index;
            unsnapped   = Math::Vector2f(x, y);
            writtenX    = x;
            writtenY    = y;
        }

        // The next apply restarts from the live object even when its coordinates still match the last write.
        void invalidate()
        {
            initialized = false;
        }

        Math::Vector2f apply(int index, float currentX, float currentY, float deltaX, float deltaY, bool snap, float step)
        {
            if (!initialized || index != objectIndex || currentX != writtenX || currentY != writtenY)
                begin(index, currentX, currentY);

            unsnapped.x += deltaX;
            unsnapped.y += deltaY;
            const float outX = snap ? snapToStep(unsnapped.x, step) : unsnapped.x;
            const float outY = snap ? snapToStep(unsnapped.y, step) : unsnapped.y;
            writtenX         = outX;
            writtenY         = outY;
            return Math::Vector2f(outX, outY);
        }
    };
} // namespace Dark
