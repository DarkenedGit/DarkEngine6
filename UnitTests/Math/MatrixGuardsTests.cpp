#include <gtest/gtest.h>

#include "Math/Matrix3f.h"
#include "Math/Matrix4f.h"
#include "Math/Quaternion.h"
#include "Math/Vector2f.h"
#include "Math/Vector3f.h"
#include "Sprite/Camera2D.h"

using Dark::Math::Matrix3f;
using Dark::Math::Matrix4f;
using Dark::Math::Quaternion;
using Dark::Math::Vector3f;

TEST(Matrix4f, InverseOfZeroIsIdentity)
{
    const Matrix4f z{Matrix4f::ZERO};
    const Matrix4f inv = z.Inverse();
    const Matrix4f id{Matrix4f::IDENTITY};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            EXPECT_FLOAT_EQ(inv(r, c), id(r, c)) << r << "," << c;
    Matrix4f out = id;
    EXPECT_FALSE(z.TryInverse(out));
    EXPECT_FLOAT_EQ(out(0, 0), 1.0f); // untouched
}

TEST(Matrix4f, InverseOfIdentityIsIdentity)
{
    const Matrix4f id{Matrix4f::IDENTITY};
    Matrix4f       out;
    ASSERT_TRUE(id.TryInverse(out));
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            EXPECT_NEAR(out(r, c), id(r, c), 1.0e-5f) << r << "," << c;
}

TEST(Matrix3f, OrthonormalizeZeroIsIdentity)
{
    Matrix3f m{Matrix3f::ZERO};
    m.Orthonormalize();
    const Matrix3f id{Matrix3f::IDENTITY};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            EXPECT_FLOAT_EQ(m(r, c), id(r, c)) << r << "," << c;
}

TEST(Matrix3f, OrthonormalizeIdentityStaysOrthonormal)
{
    Matrix3f m{Matrix3f::IDENTITY};
    m.Orthonormalize();
    EXPECT_NEAR(m(0, 0), 1.0f, 1.0e-5f);
    EXPECT_NEAR(m(1, 1), 1.0f, 1.0e-5f);
    EXPECT_NEAR(m(2, 2), 1.0f, 1.0e-5f);
}

TEST(Quaternion, FromAxisAngleZeroAxisIsIdentity)
{
    const Quaternion q = Quaternion::FromAxisAngle(Vector3f::ZERO, 1.57079637f);
    EXPECT_FLOAT_EQ(q.w, 1.0f);
    EXPECT_FLOAT_EQ(q.x, 0.0f);
    EXPECT_FLOAT_EQ(q.y, 0.0f);
    EXPECT_FLOAT_EQ(q.z, 0.0f);
}

TEST(Matrix4f, InverseOfSmallUniformScale)
{
    const Matrix4f s   = Matrix4f::ScaleMatrix(0.001f);
    const Matrix4f inv = s.Inverse();
    const Matrix4f expect = Matrix4f::ScaleMatrix(1000.0f);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            EXPECT_NEAR(inv(r, c), expect(r, c), 1.0e-3f) << r << "," << c;
    Matrix4f out;
    ASSERT_TRUE(s.TryInverse(out));
}

TEST(Matrix4f, EditorOrthoViewProjInverseMapsNdcToWorld)
{
    Dark::Camera2D cam;
    cam.SetOrthoHeight(16.0f);
    cam.SetClipPlanes(0.0f, 80.0f);
    cam.SetAspect(16.0f / 9.0f);
    // Visible height 1700: |det| of the view-projection is under the old 1e-8 cutoff.
    cam.SetZoom(16.0f / 1700.0f);

    Matrix4f out;
    ASSERT_TRUE(cam.GetViewProj().TryInverse(out));
    const Matrix4f inv = cam.GetViewProj().Inverse();
    const Matrix4f id{Matrix4f::IDENTITY};
    EXPECT_FALSE(inv(0, 0) == id(0, 0) && inv(1, 1) == id(1, 1) && inv(3, 3) == id(3, 3) && inv(0, 3) == 0.0f);

    const Dark::Math::Vector2f world(10.0f, 20.0f);
    const Dark::Math::Vector2f screen = cam.WorldToScreen(world, 1920.0f, 1080.0f);
    const Dark::Math::Vector2f back   = cam.ScreenToWorld(screen, 1920.0f, 1080.0f);
    EXPECT_NEAR(back.x, world.x, 0.05f);
    EXPECT_NEAR(back.y, world.y, 0.05f);
}
