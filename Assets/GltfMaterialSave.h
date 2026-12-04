#pragma once

#include <filesystem>
#include <string>

namespace Dark
{

    class Model;

    // Patch glTF JSON materials[] from Model parts (by materialIndex). Does not rewrite meshes.
    bool patchGltfMaterialsJson(const char* jsonText, const Model& model, std::string& outJson, std::string* errorOut = nullptr);

    // .gltf: rewrite JSON. .glb: rewrite JSON chunk, keep BIN chunk. The file is replaced through "<path>.tmp".
    bool saveGltfMaterials(const std::filesystem::path& path, const Model& model, std::string* errorOut = nullptr);

} // namespace Dark
