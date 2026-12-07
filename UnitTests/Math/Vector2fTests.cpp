#include <gtest/gtest.h>
#include "Math/Vector2f.h"

using namespace Dark::Math;

TEST(Vector2f, BraceAssignmentIsUnambiguous)
{
    Vector2f v(1.0f, 2.0f);
    // Value-initialization zeros the defaulted constructor's members.
    v = {};
    EXPECT_EQ(v.x, 0.0f);
    EXPECT_EQ(v.y, 0.0f);

    v = { 4.0f, 5.0f };
    EXPECT_EQ(v.x, 4.0f);
    EXPECT_EQ(v.y, 5.0f);

    v = Vect2f::ONE;
    EXPECT_EQ(v.x, 1.0f);
    EXPECT_EQ(v.y, 1.0f);
}
