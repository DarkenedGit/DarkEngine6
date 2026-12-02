#include <gtest/gtest.h>

#include "Render/Mesh.h"
#include "Render/Renderer.h"

using namespace Dark;

TEST(Mesh, UploadBuffersRejectsZeroStride)
{
    Renderer renderer(RendererTestDevice{});
    Mesh     mesh;
    const float    verts[9]  = {};
    const uint32_t indices[3] = { 0, 1, 2 };
    EXPECT_FALSE(Mesh::uploadBuffers(renderer, verts, sizeof(verts), 0, indices, 3, mesh));
}
