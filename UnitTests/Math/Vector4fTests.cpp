#include <gtest/gtest.h>
#include "Math/Vector4f.h"

using namespace Dark::Math;

TEST(Vector4f, BraceAssignmentIsUnambiguous)
{
    Vector4f v(1.0f, 2.0f, 3.0f, 4.0f);
    // Value-initialization zeros the defaulted constructor's members.
    v = {};
    EXPECT_EQ(v.x, 0.0f);
    EXPECT_EQ(v.y, 0.0f);
    EXPECT_EQ(v.z, 0.0f);
    EXPECT_EQ(v.w, 0.0f);

    v = { 5.0f, 6.0f, 7.0f, 8.0f };
    EXPECT_EQ(v.x, 5.0f);
    EXPECT_EQ(v.w, 8.0f);

    v = Vect4f::ONE;
    EXPECT_EQ(v.x, 1.0f);
    EXPECT_EQ(v.y, 1.0f);
    EXPECT_EQ(v.z, 1.0f);
    EXPECT_EQ(v.w, 1.0f);
}
