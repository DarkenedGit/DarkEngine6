#include <gtest/gtest.h>

#include "EditorCore/Drag2D.h"
#include "Math/Vector2f.h"

using Dark::Drag2D;
using Dark::snapToStep;
using Dark::Math::Vector2f;

namespace
{
    Vector2f step(Drag2D& drag, float& x, float& y, float dx, float dy, bool snap, float grid)
    {
        const Vector2f written = drag.apply(0, x, y, dx, dy, snap, grid);
        x = written.x;
        y = written.y;
        return written;
    }
} // namespace

TEST(Drag2D, SlowPositiveDragAccumulatesAndSnaps)
{
    Drag2D drag;
    drag.begin(0, 0.0f, 0.0f);
    float x = 0.0f;
    float y = 0.0f;
    for (int i = 0; i < 4; ++i)
        step(drag, x, y, 0.12f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(x, 0.0f);
    step(drag, x, y, 0.12f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(x, 1.0f);
    EXPECT_NEAR(drag.unsnapped.x, 0.60f, 1.0e-5f);
}

TEST(Drag2D, SlowNegativeAndVerticalDragAccumulates)
{
    Drag2D drag;
    drag.begin(0, 0.0f, 0.0f);
    float x = 0.0f;
    float y = 0.0f;
    for (int i = 0; i < 4; ++i)
        step(drag, x, y, -0.12f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(x, 0.0f);
    step(drag, x, y, -0.12f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(x, -1.0f);

    drag.begin(0, 0.0f, 0.0f);
    x = 0.0f;
    y = 0.0f;
    for (int i = 0; i < 4; ++i)
        step(drag, x, y, 0.0f, 0.12f, true, 1.0f);
    EXPECT_FLOAT_EQ(y, 0.0f);
    step(drag, x, y, 0.0f, 0.12f, true, 1.0f);
    EXPECT_FLOAT_EQ(y, 1.0f);

    drag.begin(0, 0.0f, 0.0f);
    x = 0.0f;
    y = 0.0f;
    for (int i = 0; i < 4; ++i)
        step(drag, x, y, 0.0f, -0.12f, true, 1.0f);
    EXPECT_FLOAT_EQ(y, 0.0f);
    step(drag, x, y, 0.0f, -0.12f, true, 1.0f);
    EXPECT_FLOAT_EQ(y, -1.0f);
}

TEST(Drag2D, ReversingReturnsToStart)
{
    Drag2D drag;
    drag.begin(0, 0.0f, 0.0f);
    float x = 0.0f;
    float y = 0.0f;
    for (int i = 0; i < 8; ++i)
        step(drag, x, y, 0.125f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(x, 1.0f);
    for (int i = 0; i < 8; ++i)
        step(drag, x, y, -0.125f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(x, 0.0f);
    EXPECT_FLOAT_EQ(drag.unsnapped.x, 0.0f);
}

TEST(Drag2D, SplitsDragIndependentlyOfFrameCount)
{
    Drag2D one;
    one.begin(0, 0.0f, 0.0f);
    float x = 0.0f;
    float y = 0.0f;
    const Vector2f once = step(one, x, y, 1.0f, 0.0f, true, 1.0f);

    Drag2D many;
    many.begin(0, 0.0f, 0.0f);
    x = 0.0f;
    y = 0.0f;
    Vector2f split{};
    for (int i = 0; i < 8; ++i)
        split = step(many, x, y, 0.125f, 0.0f, true, 1.0f);

    EXPECT_FLOAT_EQ(once.x, split.x);
    EXPECT_FLOAT_EQ(once.y, split.y);
    EXPECT_FLOAT_EQ(one.unsnapped.x, many.unsnapped.x);
}

TEST(Drag2D, StartsFromOffGridPosition)
{
    Drag2D drag;
    drag.begin(0, 8.0f, 2.2f);
    float x = 8.0f;
    float y = 2.2f;
    step(drag, x, y, 0.0f, 0.25f, true, 1.0f);
    EXPECT_NEAR(drag.unsnapped.x, 8.0f, 1.0e-5f);
    EXPECT_NEAR(drag.unsnapped.y, 2.45f, 1.0e-5f);
    EXPECT_FLOAT_EQ(y, 2.0f);
    step(drag, x, y, 0.0f, 0.125f, true, 1.0f);
    EXPECT_NEAR(drag.unsnapped.y, 2.575f, 1.0e-5f);
    EXPECT_FLOAT_EQ(y, 3.0f);
    EXPECT_FLOAT_EQ(x, 8.0f);
}

TEST(Drag2D, SnapDisabledKeepsFractionalPosition)
{
    Drag2D drag;
    drag.begin(0, 0.0f, 0.0f);
    float x = 0.0f;
    float y = 0.0f;
    step(drag, x, y, 0.3f, -0.4f, false, 1.0f);
    EXPECT_FLOAT_EQ(x, 0.3f);
    EXPECT_FLOAT_EQ(y, -0.4f);
}

TEST(Drag2D, TogglingSnapUsesUnsnappedPosition)
{
    Drag2D drag;
    drag.begin(0, 0.0f, 0.0f);
    float x = 0.0f;
    float y = 0.0f;
    step(drag, x, y, 0.4f, 0.25f, true, 1.0f);
    EXPECT_FLOAT_EQ(x, 0.0f);
    EXPECT_FLOAT_EQ(y, 0.0f);
    step(drag, x, y, 0.0f, 0.0f, false, 1.0f);
    EXPECT_NEAR(x, 0.4f, 1.0e-6f);
    EXPECT_NEAR(y, 0.25f, 1.0e-6f);
}

TEST(Drag2D, GridSizeChangeUsesCurrentStep)
{
    Drag2D drag;
    drag.begin(0, 0.0f, 0.0f);
    float x = 0.0f;
    float y = 0.0f;
    step(drag, x, y, 0.6f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(x, 1.0f);
    step(drag, x, y, 0.0f, 0.0f, true, 0.5f);
    EXPECT_FLOAT_EQ(x, 0.5f);
    EXPECT_NEAR(drag.unsnapped.x, 0.6f, 1.0e-6f);
}

TEST(Drag2D, ExternalChangeAndNewDragRestart)
{
    Drag2D drag;
    drag.begin(0, 0.0f, 0.0f);
    float x = 0.0f;
    float y = 0.0f;
    step(drag, x, y, 0.6f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(x, 1.0f);

    const Vector2f restarted = drag.apply(0, 4.0f, 5.0f, 0.2f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(restarted.x, 4.0f);
    EXPECT_FLOAT_EQ(restarted.y, 5.0f);
    EXPECT_NEAR(drag.unsnapped.x, 4.2f, 1.0e-6f);

    const Vector2f other = drag.apply(1, 1.0f, 1.0f, 0.1f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(other.x, 1.0f);
    EXPECT_EQ(drag.objectIndex, 1);

    drag.invalidate();
    const Vector2f afterUndo = drag.apply(1, 1.0f, 1.0f, 0.6f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(afterUndo.x, 2.0f);
    EXPECT_NEAR(drag.unsnapped.x, 1.6f, 1.0e-6f);

    drag.reset();
    drag.begin(2, 3.0f, 3.0f);
    x = 3.0f;
    y = 3.0f;
    const Vector2f fresh = drag.apply(2, x, y, 0.2f, 0.0f, true, 1.0f);
    EXPECT_FLOAT_EQ(fresh.x, 3.0f);
    EXPECT_NEAR(drag.unsnapped.x, 3.2f, 1.0e-6f);
    EXPECT_EQ(drag.objectIndex, 2);
}

TEST(Drag2D, NonPositiveStepDoesNotSnap)
{
    EXPECT_FLOAT_EQ(snapToStep(1.6f, 0.0f), 1.6f);
    EXPECT_FLOAT_EQ(snapToStep(1.6f, -1.0f), 1.6f);
    EXPECT_FLOAT_EQ(snapToStep(-1.2f, 1.0f), -1.0f);
    EXPECT_FLOAT_EQ(snapToStep(1.5f, 1.0f), 2.0f);
}
