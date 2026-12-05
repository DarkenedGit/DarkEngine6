#pragma once

#include "Math/Vector3f.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Dark::Physics
{
    // Box3D treats a triangle's counter-clockwise cross product as its only solid side: shapes and rays on
    // the other side pass through. Model meshes loaded with authored normals are stored clockwise for the
    // D3D front face (the cross product opposes the outward normal), so a collision mesh cooked from them
    // must be reordered before it reaches Box3D.
    //
    // True when the triangles, taken as stored, face against the vertex normals.
    inline bool meshOpposesNormals(const std::vector<Math::Vector3f>& positions, const std::vector<Math::Vector3f>& normals,
                                   const std::vector<uint32_t>& indices)
    {
        if (normals.size() != positions.size())
            return false;
        double score = 0.0;
        for (size_t i = 0; i + 2 < indices.size(); i += 3)
        {
            const uint32_t i0 = indices[i];
            const uint32_t i1 = indices[i + 1];
            const uint32_t i2 = indices[i + 2];
            if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
                continue;
            const Math::Vector3f cr = (positions[i1] - positions[i0]).Cross(positions[i2] - positions[i0]);
            const Math::Vector3f nn = normals[i0] + normals[i1] + normals[i2];
            score += static_cast<double>(cr.x) * nn.x + static_cast<double>(cr.y) * nn.y + static_cast<double>(cr.z) * nn.z;
        }
        return score < 0.0;
    }

    // Reorders indices so each triangle's counter-clockwise cross product points outward in the baked
    // (rooted, scaled) space. localPositions and normals are the source mesh's, before baking, and are
    // used only to decide the order. mirrored is true when the bake flips handedness (a negative-
    // determinant transform or scale), which reverses every triangle on its own.
    inline void orientMeshOutward(const std::vector<Math::Vector3f>& localPositions, const std::vector<Math::Vector3f>& normals,
                                  std::vector<uint32_t>& indices, bool mirrored)
    {
        const bool flip = meshOpposesNormals(localPositions, normals, indices) != mirrored;
        if (!flip)
            return;
        for (size_t i = 0; i + 2 < indices.size(); i += 3)
        {
            const uint32_t first = indices[i];
            indices[i]           = indices[i + 1];
            indices[i + 1]       = first;
        }
    }
}
