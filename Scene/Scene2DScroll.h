#pragma once

#include <cstdint>
#include <string_view>

namespace Dark
{

    enum class Scene2DScrollMode : uint8_t
    {
        Follow = 0,
        Forward,
    };

    enum class Scene2DScrollAxis : uint8_t
    {
        X = 0,
        Y,
    };

    // 2D camera travel. Follow is the side-scroller camera. Forward advances on its own.
    struct Scene2DScrollDesc
    {
        Scene2DScrollMode mode      = Scene2DScrollMode::Follow;
        Scene2DScrollAxis axis      = Scene2DScrollAxis::Y;
        float             direction = 1.0f;
        float             speed     = 3.0f;
    };

    inline const char* toString(Scene2DScrollMode mode)
    {
        return mode == Scene2DScrollMode::Forward ? "forward" : "follow";
    }

    inline const char* toString(Scene2DScrollAxis axis)
    {
        return axis == Scene2DScrollAxis::X ? "x" : "y";
    }

    inline bool tryParseScene2DScrollMode(std::string_view text, Scene2DScrollMode& out)
    {
        if (text == "follow" || text == "side" || text.empty())
        {
            out = Scene2DScrollMode::Follow;
            return true;
        }
        if (text == "forward")
        {
            out = Scene2DScrollMode::Forward;
            return true;
        }
        return false;
    }

    inline bool tryParseScene2DScrollAxis(std::string_view text, Scene2DScrollAxis& out)
    {
        if (text == "x" || text == "X" || text == "horizontal")
        {
            out = Scene2DScrollAxis::X;
            return true;
        }
        if (text == "y" || text == "Y" || text == "vertical" || text.empty())
        {
            out = Scene2DScrollAxis::Y;
            return true;
        }
        return false;
    }

    inline bool scene2dForwardScroll(const Scene2DScrollDesc& scroll)
    {
        return scroll.mode == Scene2DScrollMode::Forward;
    }

    inline float scene2dScrollSign(float direction)
    {
        return direction < 0.0f ? -1.0f : 1.0f;
    }

    inline void clampScene2DScroll(Scene2DScrollDesc& scroll)
    {
        scroll.direction = scene2dScrollSign(scroll.direction);
        if (!(scroll.speed > 0.0f))
            scroll.speed = 3.0f;
        if (scroll.speed > 40.0f)
            scroll.speed = 40.0f;
    }

} // namespace Dark
