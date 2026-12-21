#include <gtest/gtest.h>

#include "Render/Mesh.h"
#include "Render/Renderer.h"

using namespace Dark;

TEST(Mesh, TryCreateRejectsEmptyData)
{
    Renderer renderer(RendererTestDevice{});
    Mesh     mesh;
    MeshData data;
    EXPECT_FALSE(Mesh::tryCreate(renderer, data, mesh));
    EXPECT_FALSE(mesh.valid());
}
