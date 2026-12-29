#include <gtest/gtest.h>

#include "Animation/AnimSampler.h"
#include "Animation/Pose.h"
#include "Assets/GltfLoader.h"
#include "Math/MathHelper.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <fstream>
#include <string>
#include <vector>

using Dark::AnimPose;
using Dark::GltfCpuModel;
using Dark::parseGltfFile;

namespace
{
    std::filesystem::path writeTempGltf(const std::string& name, const std::string& json)
    {
        const auto dir = std::filesystem::temp_directory_path() / "de_gltf_tests";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const auto path = dir / name;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << json;
        out.close();
        return path;
    }

    std::filesystem::path writeTempGltf(const std::string& name, const char* json)
    {
        return writeTempGltf(name, std::string(json));
    }

    void appendU8(std::vector<uint8_t>& b, uint8_t v) { b.push_back(v); }

    void appendU16(std::vector<uint8_t>& b, uint16_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    }

    void appendF32(std::vector<uint8_t>& b, float v)
    {
        uint32_t u = 0;
        std::memcpy(&u, &v, 4);
        b.push_back(static_cast<uint8_t>(u & 0xff));
        b.push_back(static_cast<uint8_t>((u >> 8) & 0xff));
        b.push_back(static_cast<uint8_t>((u >> 16) & 0xff));
        b.push_back(static_cast<uint8_t>((u >> 24) & 0xff));
    }

    void appendMat4Translation(std::vector<uint8_t>& b, float x, float y, float z)
    {
        const float m[16] = {
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            x, y, z, 1
        };
        for (int i = 0; i < 16; ++i)
            appendF32(b, m[i]);
    }

    std::string base64Encode(const std::vector<uint8_t>& data)
    {
        static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve(((data.size() + 2) / 3) * 4);
        size_t i = 0;
        while (i + 3 <= data.size())
        {
            const uint32_t n = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | uint32_t(data[i + 2]);
            out.push_back(tbl[(n >> 18) & 63]);
            out.push_back(tbl[(n >> 12) & 63]);
            out.push_back(tbl[(n >> 6) & 63]);
            out.push_back(tbl[n & 63]);
            i += 3;
        }
        if (i < data.size())
        {
            uint32_t n = uint32_t(data[i]) << 16;
            if (i + 1 < data.size())
                n |= uint32_t(data[i + 1]) << 8;
            out.push_back(tbl[(n >> 18) & 63]);
            out.push_back(tbl[(n >> 12) & 63]);
            out.push_back((i + 1 < data.size()) ? tbl[(n >> 6) & 63] : '=');
            out.push_back('=');
        }
        return out;
    }

    std::string makeSkinnedGltfJson(const std::vector<uint8_t>& buf, bool childFirstJoints)
    {
        const std::string uri = "data:application/octet-stream;base64," + base64Encode(buf);
        const char* joints = childFirstJoints ? "[2, 1]" : "[1, 2]";
        std::string json;
        json += "{\n  \"asset\": { \"version\": \"2.0\" },\n  \"scene\": 0,\n";
        json += "  \"scenes\": [{ \"nodes\": [0, 3] }],\n  \"nodes\": [\n";
        json += "    { \"name\": \"Armature\", \"translation\": [0, 4, 0], \"children\": [1] },\n";
        json += "    { \"name\": \"Hips\", \"children\": [2] },\n";
        json += "    { \"name\": \"Spine\", \"translation\": [0, 1, 0] },\n";
        json += "    { \"name\": \"Mesh\", \"translation\": [3, 0, 0], \"mesh\": 0, \"skin\": 0 }\n  ],\n";
        json += "  \"skins\": [{ \"joints\": ";
        json += joints;
        json += ", \"skeleton\": 0, \"inverseBindMatrices\": 4 }],\n";
        json += "  \"meshes\": [{ \"primitives\": [{ \"attributes\": { \"POSITION\": 0, \"JOINTS_0\": 1, \"WEIGHTS_0\": 2 }, \"indices\": 3 }] }],\n";
        json += "  \"animations\": [{ \"name\": \"Walk\", \"channels\": [{ \"sampler\": 0, \"target\": { \"node\": 1, \"path\": \"translation\" } }],\n";
        json += "    \"samplers\": [{ \"input\": 5, \"output\": 6, \"interpolation\": \"LINEAR\" }] }],\n";
        json += "  \"accessors\": [\n";
        json += "    { \"bufferView\": 0, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" },\n";
        json += "    { \"bufferView\": 1, \"componentType\": 5121, \"count\": 3, \"type\": \"VEC4\" },\n";
        json += "    { \"bufferView\": 2, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC4\" },\n";
        json += "    { \"bufferView\": 3, \"componentType\": 5123, \"count\": 3, \"type\": \"SCALAR\" },\n";
        json += "    { \"bufferView\": 4, \"componentType\": 5126, \"count\": 2, \"type\": \"MAT4\" },\n";
        json += "    { \"bufferView\": 5, \"componentType\": 5126, \"count\": 2, \"type\": \"SCALAR\" },\n";
        json += "    { \"bufferView\": 6, \"componentType\": 5126, \"count\": 2, \"type\": \"VEC3\" }\n  ],\n";
        json += "  \"bufferViews\": [\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 0, \"byteLength\": 36 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 36, \"byteLength\": 12 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 48, \"byteLength\": 48 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 96, \"byteLength\": 6 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 104, \"byteLength\": 128 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 232, \"byteLength\": 8 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 240, \"byteLength\": 24 }\n  ],\n";
        json += "  \"buffers\": [{ \"byteLength\": 264, \"uri\": \"";
        json += uri;
        json += "\" }]\n}\n";
        return json;
    }

    std::vector<uint8_t> makeSkinnedBuffer()
    {
        std::vector<uint8_t> b;
        b.reserve(264);
        appendF32(b, 0); appendF32(b, 0); appendF32(b, 0);
        appendF32(b, 1); appendF32(b, 0); appendF32(b, 0);
        appendF32(b, 0); appendF32(b, 1); appendF32(b, 0);
        appendU8(b, 0); appendU8(b, 0); appendU8(b, 0); appendU8(b, 0);
        appendU8(b, 0); appendU8(b, 0); appendU8(b, 0); appendU8(b, 0);
        appendU8(b, 0); appendU8(b, 0); appendU8(b, 0); appendU8(b, 0);
        for (int v = 0; v < 3; ++v)
        {
            appendF32(b, 1); appendF32(b, 0); appendF32(b, 0); appendF32(b, 0);
        }
        appendU16(b, 0); appendU16(b, 1); appendU16(b, 2);
        while (b.size() < 104)
            b.push_back(0);
        appendMat4Translation(b, 0, -4, 0);
        appendMat4Translation(b, 0, -5, 0);
        appendF32(b, 0); appendF32(b, 1);
        appendF32(b, 0); appendF32(b, 0); appendF32(b, 0);
        appendF32(b, 1); appendF32(b, 0); appendF32(b, 0);
        return b;
    }

    constexpr const char* kCubeJson = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [{ "nodes": [0] }],
  "nodes": [{ "mesh": 0 }],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 }] }],
  "materials": [{ "pbrMetallicRoughness": { "baseColorFactor": [1, 0, 0, 1], "metallicFactor": 0.1, "roughnessFactor": 0.4 } }],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3", "min": [-0.5,-0.5,-0.5], "max": [0.5,0.5,0.5] },
    { "bufferView": 1, "componentType": 5123, "count": 36, "type": "SCALAR" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 96 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 72 }
  ],
  "buffers": [{ "byteLength": 168, "uri": "data:application/octet-stream;base64,AAAAvwAAAL8AAAC/AAAAPwAAAL8AAAC/AAAAPwAAAD8AAAC/AAAAvwAAAD8AAAC/AAAAvwAAAL8AAAA/AAAAPwAAAL8AAAA/AAAAPwAAAD8AAAA/AAAAvwAAAD8AAAA/AAABAAIAAAACAAMAAQAFAAYAAQAGAAIABQAEAAcABQAHAAYABAAAAAMABAADAAcAAwACAAYAAwAGAAcABAAFAAEABAABAAAA" }]
})";

    constexpr const char* kGlassJson = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [{ "nodes": [0] }],
  "nodes": [{ "mesh": 0 }],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 }] }],
  "materials": [{ "alphaMode": "BLEND", "pbrMetallicRoughness": { "baseColorFactor": [0.2, 0.6, 1, 0.3] } }],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3", "min": [-0.5,-0.5,-0.5], "max": [0.5,0.5,0.5] },
    { "bufferView": 1, "componentType": 5123, "count": 36, "type": "SCALAR" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 96 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 72 }
  ],
  "buffers": [{ "byteLength": 168, "uri": "data:application/octet-stream;base64,AAAAvwAAAL8AAAC/AAAAPwAAAL8AAAC/AAAAPwAAAD8AAAC/AAAAvwAAAD8AAAC/AAAAvwAAAL8AAAA/AAAAPwAAAL8AAAA/AAAAPwAAAD8AAAA/AAAAvwAAAD8AAAA/AAABAAIAAAACAAMAAQAFAAYAAQAGAAIABQAEAAcABQAHAAYABAAAAAMABAADAAcAAwACAAYAAwAGAAcABAAFAAEABAABAAAA" }]
})";

    constexpr const char* kMapsJson = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [{ "nodes": [0] }],
  "nodes": [{ "mesh": 0 }],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 }] }],
  "materials": [{
    "alphaMode": "MASK",
    "alphaCutoff": 0.3,
    "normalTexture": { "index": 2, "scale": 1.5 },
    "occlusionTexture": { "index": 3, "strength": 0.7 },
    "emissiveTexture": { "index": 4 },
    "emissiveFactor": [0.2, 0.4, 0.6],
    "pbrMetallicRoughness": {
      "baseColorFactor": [1, 0, 0, 1],
      "metallicFactor": 0.1,
      "roughnessFactor": 0.4,
      "baseColorTexture": { "index": 0 },
      "metallicRoughnessTexture": { "index": 1 }
    }
  }],
  "textures": [
    { "source": 0 }, { "source": 1 }, { "source": 2 }, { "source": 3 }, { "source": 4 }
  ],
  "images": [
    { "uri": "albedo.png" },
    { "uri": "mr.png" },
    { "uri": "normal.png" },
    { "uri": "occ.png" },
    { "uri": "emis.png" }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3", "min": [-0.5,-0.5,-0.5], "max": [0.5,0.5,0.5] },
    { "bufferView": 1, "componentType": 5123, "count": 36, "type": "SCALAR" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 96 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 72 }
  ],
  "buffers": [{ "byteLength": 168, "uri": "data:application/octet-stream;base64,AAAAvwAAAL8AAAC/AAAAPwAAAL8AAAC/AAAAPwAAAD8AAAC/AAAAvwAAAD8AAAC/AAAAvwAAAL8AAAA/AAAAPwAAAL8AAAA/AAAAPwAAAD8AAAA/AAAAvwAAAD8AAAA/AAABAAIAAAACAAMAAQAFAAYAAQAGAAIABQAEAAcABQAHAAYABAAAAAMABAADAAcAAwACAAYAAwAGAAcABAAFAAEABAABAAAA" }]
})";

    constexpr const char* kCutoffJson = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [{ "nodes": [0] }],
  "nodes": [{ "mesh": 0 }],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 }] }],
  "materials": [{ "alphaMode": "MASK", "alphaCutoff": 0.25, "pbrMetallicRoughness": { "baseColorFactor": [1, 1, 1, 1] } }],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3", "min": [-0.5,-0.5,-0.5], "max": [0.5,0.5,0.5] },
    { "bufferView": 1, "componentType": 5123, "count": 36, "type": "SCALAR" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 96 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 72 }
  ],
  "buffers": [{ "byteLength": 168, "uri": "data:application/octet-stream;base64,AAAAvwAAAL8AAAC/AAAAPwAAAL8AAAC/AAAAPwAAAD8AAAC/AAAAvwAAAD8AAAC/AAAAvwAAAL8AAAA/AAAAPwAAAL8AAAA/AAAAPwAAAD8AAAA/AAAAvwAAAD8AAAA/AAABAAIAAAACAAMAAQAFAAYAAQAGAAIABQAEAAcABQAHAAYABAAAAAMABAADAAcAAwACAAYAAwAGAAcABAAFAAEABAABAAAA" }]
})";

    constexpr const char* kMaskDefaultCutoffJson = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [{ "nodes": [0] }],
  "nodes": [{ "mesh": 0 }],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 }] }],
  "materials": [{ "alphaMode": "MASK", "pbrMetallicRoughness": { "baseColorFactor": [1, 1, 1, 1] } }],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3", "min": [-0.5,-0.5,-0.5], "max": [0.5,0.5,0.5] },
    { "bufferView": 1, "componentType": 5123, "count": 36, "type": "SCALAR" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 96 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 72 }
  ],
  "buffers": [{ "byteLength": 168, "uri": "data:application/octet-stream;base64,AAAAvwAAAL8AAAC/AAAAPwAAAL8AAAC/AAAAPwAAAD8AAAC/AAAAvwAAAD8AAAC/AAAAvwAAAL8AAAA/AAAAPwAAAL8AAAA/AAAAPwAAAD8AAAA/AAAAvwAAAD8AAAA/AAABAAIAAAACAAMAAQAFAAYAAQAGAAIABQAEAAcABQAHAAYABAAAAAMABAADAAcAAwACAAYAAwAGAAcABAAFAAEABAABAAAA" }]
})";

    enum class TangentMode
    {
        None,
        Vec4,
        Vec4CountMismatch,
        Vec3
    };

    std::string makeTriGltfJson(TangentMode mode, const char* extraMaterialJson = nullptr, bool clockwise = false)
    {
        std::vector<uint8_t> buf;
        appendF32(buf, 0); appendF32(buf, 0); appendF32(buf, 0);
        appendF32(buf, 1); appendF32(buf, 0); appendF32(buf, 0);
        appendF32(buf, 0); appendF32(buf, 1); appendF32(buf, 0);
        for (int i = 0; i < 3; ++i)
        {
            appendF32(buf, 0); appendF32(buf, 0); appendF32(buf, 1);
        }
        appendF32(buf, 0); appendF32(buf, 0);
        appendF32(buf, 1); appendF32(buf, 0);
        appendF32(buf, 0); appendF32(buf, 1);
        const uint32_t tanOffset = static_cast<uint32_t>(buf.size());
        uint32_t tanBytes = 0;
        uint32_t tanCount = 0;
        const char* tanType = "VEC4";
        if (mode == TangentMode::Vec4)
        {
            tanCount = 3;
            for (int i = 0; i < 3; ++i)
            {
                appendF32(buf, 1); appendF32(buf, 0); appendF32(buf, 0); appendF32(buf, -1);
            }
            tanBytes = 48;
        }
        else if (mode == TangentMode::Vec4CountMismatch)
        {
            tanCount = 1;
            appendF32(buf, 1); appendF32(buf, 0); appendF32(buf, 0); appendF32(buf, -1);
            tanBytes = 16;
        }
        else if (mode == TangentMode::Vec3)
        {
            tanCount = 3;
            tanType  = "VEC3";
            for (int i = 0; i < 3; ++i)
            {
                appendF32(buf, 1); appendF32(buf, 0); appendF32(buf, 0);
            }
            tanBytes = 36;
        }
        const uint32_t idxOffset = static_cast<uint32_t>(buf.size());
        // (0,0,0) (1,0,0) (0,1,0) with normal +Z. 0,1,2 is counter-clockwise.
        if (clockwise)
        {
            appendU16(buf, 0); appendU16(buf, 2); appendU16(buf, 1);
        }
        else
        {
            appendU16(buf, 0); appendU16(buf, 1); appendU16(buf, 2);
        }
        const uint32_t total = static_cast<uint32_t>(buf.size());
        const std::string uri = "data:application/octet-stream;base64," + base64Encode(buf);

        std::string json;
        json += "{\n  \"asset\": { \"version\": \"2.0\" },\n  \"scene\": 0,\n";
        json += "  \"scenes\": [{ \"nodes\": [0] }],\n  \"nodes\": [{ \"mesh\": 0 }],\n";
        json += "  \"meshes\": [{ \"primitives\": [{ \"attributes\": { \"POSITION\": 0, \"NORMAL\": 1, \"TEXCOORD_0\": 2";
        if (mode != TangentMode::None)
            json += ", \"TANGENT\": 3";
        json += " }, \"indices\": ";
        json += (mode != TangentMode::None) ? "4" : "3";
        if (extraMaterialJson)
            json += ", \"material\": 0";
        json += " }] }],\n";
        if (extraMaterialJson)
        {
            json += "  \"materials\": [";
            json += extraMaterialJson;
            json += "],\n";
        }
        json += "  \"accessors\": [\n";
        json += "    { \"bufferView\": 0, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" },\n";
        json += "    { \"bufferView\": 1, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" },\n";
        json += "    { \"bufferView\": 2, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC2\" },\n";
        if (mode != TangentMode::None)
        {
            json += "    { \"bufferView\": 3, \"componentType\": 5126, \"count\": ";
            json += std::to_string(tanCount);
            json += ", \"type\": \"";
            json += tanType;
            json += "\" },\n";
            json += "    { \"bufferView\": 4, \"componentType\": 5123, \"count\": 3, \"type\": \"SCALAR\" }\n  ],\n";
        }
        else
        {
            json += "    { \"bufferView\": 3, \"componentType\": 5123, \"count\": 3, \"type\": \"SCALAR\" }\n  ],\n";
        }
        json += "  \"bufferViews\": [\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 0, \"byteLength\": 36 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 36, \"byteLength\": 36 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 72, \"byteLength\": 24 },\n";
        if (mode != TangentMode::None)
        {
            json += "    { \"buffer\": 0, \"byteOffset\": ";
            json += std::to_string(tanOffset);
            json += ", \"byteLength\": ";
            json += std::to_string(tanBytes);
            json += " },\n";
            json += "    { \"buffer\": 0, \"byteOffset\": ";
            json += std::to_string(idxOffset);
            json += ", \"byteLength\": 6 }\n  ],\n";
        }
        else
        {
            json += "    { \"buffer\": 0, \"byteOffset\": 96, \"byteLength\": 6 }\n  ],\n";
        }
        json += "  \"buffers\": [{ \"byteLength\": ";
        json += std::to_string(total);
        json += ", \"uri\": \"";
        json += uri;
        json += "\" }]\n}\n";
        return json;
    }
} // namespace

TEST(GltfLoader, ParsesOpaqueCube)
{
    const auto path = writeTempGltf("cube.gltf", kCubeJson);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    EXPECT_FALSE(model.primitives[0].translucent);
    EXPECT_EQ(model.primitives[0].mesh.positions.size(), 8u);
    EXPECT_EQ(model.primitives[0].mesh.indices.size(), 36u);
    EXPECT_EQ(model.primitives[0].mesh.normals.size(), 8u);
    EXPECT_TRUE(model.primitives[0].mesh.morphs.empty());
    EXPECT_TRUE(model.primitives[0].mesh.morphWeights.empty());
    EXPECT_EQ(model.primitives[0].morphNode, 0);
    EXPECT_NEAR(model.primitives[0].baseColor[0], 1.0f, 1.0e-4f);
    EXPECT_NEAR(model.primitives[0].metallic, 0.1f, 1.0e-4f);
    EXPECT_NEAR(model.primitives[0].roughness, 0.4f, 1.0e-4f);
}

TEST(GltfLoader, MarksBlendMaterialTranslucent)
{
    const auto path = writeTempGltf("glass.gltf", kGlassJson);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    EXPECT_TRUE(model.primitives[0].translucent);
    EXPECT_NEAR(model.primitives[0].baseColor[3], 0.3f, 1.0e-4f);
}

TEST(GltfLoader, MissingFileFails)
{
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile("Z:/definitely/not/a/model.gltf", model));
    EXPECT_TRUE(model.primitives.empty());
}

TEST(GltfLoader, ComputesNormalsWhenMissing)
{
    const auto path = writeTempGltf("cube.gltf", kCubeJson);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    float len = 0.0f;
    for (const auto& n : model.primitives[0].mesh.normals)
        len += n.x * n.x + n.y * n.y + n.z * n.z;
    EXPECT_GT(len, 1.0f);
}

TEST(GltfLoader, ParsesSkinAndClip)
{
    const auto path = writeTempGltf("skinned.gltf", makeSkinnedGltfJson(makeSkinnedBuffer(), false));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.skeleton.joints.size(), 2u);
    ASSERT_EQ(model.clips.size(), 1u);
    EXPECT_EQ(model.clips[0].name, "Walk");
    ASSERT_EQ(model.primitives.size(), 1u);
    EXPECT_TRUE(model.primitives[0].skinned);
    EXPECT_EQ(model.primitives[0].mesh.jointPacked.size(), 3u);
    EXPECT_EQ(model.primitives[0].mesh.weights.size(), 3u);
    EXPECT_TRUE(model.primitives[0].mesh.morphs.empty());
    EXPECT_NEAR(model.skeleton.joints[0].restT.x, 0.0f, 1.0e-4f);
    EXPECT_NEAR(model.skeleton.joints[0].restT.y, 0.0f, 1.0e-4f);
    EXPECT_GT(std::fabs(model.skeleton.joints[0].ancestorBindWorld.GetTranslation().y), 3.0f);
    EXPECT_NEAR(model.skeleton.meshWorld.GetTranslation().x, 3.0f, 1.0e-3f);
}

namespace
{
    void overwriteF32(std::vector<uint8_t>& b, size_t offset, float v)
    {
        std::memcpy(b.data() + offset, &v, sizeof(v));
    }

    size_t clipChannelCount(const std::vector<uint8_t>& buf, const char* name)
    {
        const auto   path = writeTempGltf(name, makeSkinnedGltfJson(buf, false));
        GltfCpuModel model;
        if (!parseGltfFile(path, model) || model.clips.empty())
            return 0;
        return model.clips[0].channels.size();
    }
} // namespace

TEST(GltfLoader, ClipChannelRejectsBadKeyTimesAndValues)
{
    // Key times sit at byte 232 (0, 1); translation values at 240.
    EXPECT_EQ(clipChannelCount(makeSkinnedBuffer(), "keys_ok.gltf"), 1u);

    std::vector<uint8_t> backwards = makeSkinnedBuffer();
    overwriteF32(backwards, 232, 1.0f);
    overwriteF32(backwards, 236, 0.0f);
    EXPECT_EQ(clipChannelCount(backwards, "keys_backwards.gltf"), 0u);

    std::vector<uint8_t> repeated = makeSkinnedBuffer();
    overwriteF32(repeated, 236, 0.0f);
    EXPECT_EQ(clipChannelCount(repeated, "keys_repeated.gltf"), 0u);

    std::vector<uint8_t> nanTime = makeSkinnedBuffer();
    overwriteF32(nanTime, 236, std::nanf(""));
    EXPECT_EQ(clipChannelCount(nanTime, "keys_nan.gltf"), 0u);

    std::vector<uint8_t> negative = makeSkinnedBuffer();
    overwriteF32(negative, 232, -1.0f);
    EXPECT_EQ(clipChannelCount(negative, "keys_negative.gltf"), 0u);

    std::vector<uint8_t> infValue = makeSkinnedBuffer();
    overwriteF32(infValue, 244, std::numeric_limits<float>::infinity());
    EXPECT_EQ(clipChannelCount(infValue, "value_inf.gltf"), 0u);
}

TEST(GltfLoader, ChildFirstJointsKeepAccessorOrder)
{
    const auto path = writeTempGltf("childfirst.gltf", makeSkinnedGltfJson(makeSkinnedBuffer(), true));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.skeleton.joints.size(), 2u);
    EXPECT_EQ(model.skeleton.joints[0].name, "Spine");
    EXPECT_EQ(model.skeleton.joints[1].name, "Hips");
    EXPECT_EQ(model.skeleton.joints[0].parent, 1);
    ASSERT_EQ(model.skeleton.fkOrder.size(), 2u);
    EXPECT_EQ(model.skeleton.fkOrder[0], 1u);
    EXPECT_EQ(model.skeleton.fkOrder[1], 0u);
}

namespace
{
    // A cube whose skin lists `jointCount` empty joint nodes, followed by the mesh node.
    std::string makeManyJointsGltfJson(int jointCount)
    {
        std::string nodes  = "[";
        std::string joints = "[";
        for (int i = 0; i < jointCount; ++i)
        {
            if (i)
            {
                nodes += ",";
                joints += ",";
            }
            nodes += "{}";
            joints += std::to_string(i);
        }
        nodes += ",{\"mesh\":0}]";
        joints += "]";
        return std::string(R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [{ "nodes": [)") + std::to_string(jointCount) + R"(] }],
  "nodes": )" + nodes + R"(,
  "skins": [{ "joints": )" + joints + R"( }],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1 }] }],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3", "min": [-0.5,-0.5,-0.5], "max": [0.5,0.5,0.5] },
    { "bufferView": 1, "componentType": 5123, "count": 36, "type": "SCALAR" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 96 },
    { "buffer": 0, "byteOffset": 96, "byteLength": 72 }
  ],
  "buffers": [{ "byteLength": 168, "uri": "data:application/octet-stream;base64,AAAAvwAAAL8AAAC/AAAAPwAAAL8AAAC/AAAAPwAAAD8AAAC/AAAAvwAAAD8AAAC/AAAAvwAAAL8AAAA/AAAAPwAAAL8AAAA/AAAAPwAAAD8AAAA/AAAAvwAAAD8AAAA/AAABAAIAAAACAAMAAQAFAAYAAQAGAAIABQAEAAcABQAHAAYABAAAAAMABAADAAcAAwACAAYAAwAGAAcABAAFAAEABAABAAAA" }]
})";
    }
} // namespace

TEST(GltfLoader, TooManyJointsFails)
{
    const auto path = writeTempGltf("toomany.gltf", makeManyJointsGltfJson(static_cast<int>(AnimPose::kMaxBones) + 1));
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
}

TEST(GltfLoader, RigWithFingersLoads)
{
    // Mixamo and UE rigs with fingers have 65 or more joints.
    const auto path = writeTempGltf("fingers.gltf", makeManyJointsGltfJson(100));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    EXPECT_EQ(model.skeleton.joints.size(), 100u);
    const auto maxPath = writeTempGltf("maxjoints.gltf", makeManyJointsGltfJson(static_cast<int>(AnimPose::kMaxBones)));
    GltfCpuModel maxModel;
    EXPECT_TRUE(parseGltfFile(maxPath, maxModel));
}

TEST(GltfLoader, HasMatrixJointDecomposesTranslation)
{
    std::vector<uint8_t> buf;
    appendF32(buf, 0); appendF32(buf, 0); appendF32(buf, 0);
    appendF32(buf, 1); appendF32(buf, 0); appendF32(buf, 0);
    appendF32(buf, 0); appendF32(buf, 1); appendF32(buf, 0);
    appendU8(buf, 0); appendU8(buf, 0); appendU8(buf, 0); appendU8(buf, 0);
    appendU8(buf, 0); appendU8(buf, 0); appendU8(buf, 0); appendU8(buf, 0);
    appendU8(buf, 0); appendU8(buf, 0); appendU8(buf, 0); appendU8(buf, 0);
    for (int v = 0; v < 3; ++v)
    {
        appendF32(buf, 1); appendF32(buf, 0); appendF32(buf, 0); appendF32(buf, 0);
    }
    appendU16(buf, 0); appendU16(buf, 1); appendU16(buf, 2);
    while (buf.size() < 104)
        buf.push_back(0);
    appendMat4Translation(buf, -3, 0, 0);
    const std::string uri = "data:application/octet-stream;base64," + base64Encode(buf);
    std::string json;
    json += "{\n  \"asset\": { \"version\": \"2.0\" },\n  \"scene\": 0,\n";
    json += "  \"scenes\": [{ \"nodes\": [0] }],\n";
    json += "  \"nodes\": [{ \"matrix\": [1,0,0,0, 0,1,0,0, 0,0,1,0, 3,0,0,1], \"mesh\": 0, \"skin\": 0 }],\n";
    json += "  \"skins\": [{ \"joints\": [0], \"inverseBindMatrices\": 4 }],\n";
    json += "  \"meshes\": [{ \"primitives\": [{ \"attributes\": { \"POSITION\": 0, \"JOINTS_0\": 1, \"WEIGHTS_0\": 2 }, \"indices\": 3 }] }],\n";
    json += "  \"accessors\": [\n";
    json += "    { \"bufferView\": 0, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" },\n";
    json += "    { \"bufferView\": 1, \"componentType\": 5121, \"count\": 3, \"type\": \"VEC4\" },\n";
    json += "    { \"bufferView\": 2, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC4\" },\n";
    json += "    { \"bufferView\": 3, \"componentType\": 5123, \"count\": 3, \"type\": \"SCALAR\" },\n";
    json += "    { \"bufferView\": 4, \"componentType\": 5126, \"count\": 1, \"type\": \"MAT4\" }\n  ],\n";
    json += "  \"bufferViews\": [\n";
    json += "    { \"buffer\": 0, \"byteOffset\": 0, \"byteLength\": 36 },\n";
    json += "    { \"buffer\": 0, \"byteOffset\": 36, \"byteLength\": 12 },\n";
    json += "    { \"buffer\": 0, \"byteOffset\": 48, \"byteLength\": 48 },\n";
    json += "    { \"buffer\": 0, \"byteOffset\": 96, \"byteLength\": 6 },\n";
    json += "    { \"buffer\": 0, \"byteOffset\": 104, \"byteLength\": 64 }\n  ],\n";
    json += "  \"buffers\": [{ \"byteLength\": ";
    json += std::to_string(buf.size());
    json += ", \"uri\": \"";
    json += uri;
    json += "\" }]\n}\n";
    const auto path = writeTempGltf("matrixjoint.gltf", json);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.skeleton.joints.size(), 1u);
    EXPECT_NEAR(model.skeleton.joints[0].restT.x, 3.0f, 1.0e-3f);
}

TEST(GltfLoader, StaticCubeStillUnskinned)
{
    const auto path = writeTempGltf("cube2.gltf", kCubeJson);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    EXPECT_TRUE(model.skeleton.joints.empty());
    EXPECT_TRUE(model.clips.empty());
    EXPECT_FALSE(model.primitives[0].skinned);
}

TEST(GltfLoader, ReadsTangent)
{
    const auto path = writeTempGltf("tangent.gltf", makeTriGltfJson(TangentMode::Vec4));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    ASSERT_EQ(model.primitives[0].mesh.tangents.size(), 3u);
    for (const auto& t : model.primitives[0].mesh.tangents)
    {
        EXPECT_NEAR(t.x, 1.0f, 1.0e-5f);
        EXPECT_NEAR(t.y, 0.0f, 1.0e-5f);
        EXPECT_NEAR(t.z, 0.0f, 1.0e-5f);
        EXPECT_NEAR(t.w, -1.0f, 1.0e-5f);
    }
}

TEST(GltfLoader, ComputesTangentsWhenMissing)
{
    const auto path = writeTempGltf("notangent.gltf", makeTriGltfJson(TangentMode::None));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    ASSERT_EQ(model.primitives[0].mesh.tangents.size(), model.primitives[0].mesh.positions.size());
    EXPECT_FALSE(model.primitives[0].mesh.tangents.empty());
}

TEST(GltfLoader, TangentCountMismatchIsRejected)
{
    // The TANGENT accessor does not cover the vertices. cgltf_validate refuses the file
    // instead of letting the loader invent tangents from an out-of-range read.
    const auto path = writeTempGltf("tanmismatch.gltf", makeTriGltfJson(TangentMode::Vec4CountMismatch));
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
}

TEST(GltfLoader, TangentNotVec4Computes)
{
    const auto path = writeTempGltf("tanvec3.gltf", makeTriGltfJson(TangentMode::Vec3));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    ASSERT_EQ(model.primitives[0].mesh.tangents.size(), 3u);
}

TEST(GltfLoader, LoadsMrNormalEmissiveOcclusion)
{
    const auto path = writeTempGltf("maps.gltf", kMapsJson);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    const auto& p = model.primitives[0];
    EXPECT_EQ(p.albedoImageIndex, 0);
    EXPECT_EQ(p.mrImageIndex, 1);
    EXPECT_EQ(p.normalImageIndex, 2);
    EXPECT_EQ(p.occImageIndex, 3);
    EXPECT_EQ(p.emisImageIndex, 4);
    EXPECT_EQ(p.albedo.imageIndex, 0);
    EXPECT_EQ(p.metallicRoughness.imageIndex, 1);
    EXPECT_EQ(p.normal.imageIndex, 2);
    EXPECT_EQ(p.occlusion.imageIndex, 3);
    EXPECT_EQ(p.emissive.imageIndex, 4);
    EXPECT_EQ(p.albedo.file.filename(), "albedo.png");
    EXPECT_EQ(p.metallicRoughness.file.filename(), "mr.png");
    EXPECT_EQ(p.normal.file.filename(), "normal.png");
    EXPECT_EQ(p.occlusion.file.filename(), "occ.png");
    EXPECT_EQ(p.emissive.file.filename(), "emis.png");
    EXPECT_FALSE(p.albedo.hasBytes());
    EXPECT_NEAR(p.normalScale, 1.5f, 1.0e-5f);
    EXPECT_NEAR(p.ao, 0.7f, 1.0e-5f);
    EXPECT_NEAR(p.alphaCutoff, 0.3f, 1.0e-5f);
    EXPECT_NEAR(p.emissiveColor[0], 0.2f, 1.0e-5f);
    EXPECT_NEAR(p.emissiveColor[1], 0.4f, 1.0e-5f);
    EXPECT_NEAR(p.emissiveColor[2], 0.6f, 1.0e-5f);
    EXPECT_EQ(p.alphaMode, Dark::MaterialAlphaMode::Mask);
    EXPECT_FALSE(p.translucent);
}

TEST(GltfLoader, AlphaCutoff)
{
    {
        const auto path = writeTempGltf("cutoff.gltf", kCutoffJson);
        GltfCpuModel model;
        ASSERT_TRUE(parseGltfFile(path, model));
        ASSERT_EQ(model.primitives.size(), 1u);
        EXPECT_NEAR(model.primitives[0].alphaCutoff, 0.25f, 1.0e-5f);
        EXPECT_EQ(model.primitives[0].alphaMode, Dark::MaterialAlphaMode::Mask);
    }
    {
        const auto path = writeTempGltf("cutoff-default.gltf", kMaskDefaultCutoffJson);
        GltfCpuModel model;
        ASSERT_TRUE(parseGltfFile(path, model));
        ASSERT_EQ(model.primitives.size(), 1u);
        EXPECT_NEAR(model.primitives[0].alphaCutoff, 0.5f, 1.0e-5f);
    }
    {
        const auto path = writeTempGltf("cutoff-opaque.gltf", kCubeJson);
        GltfCpuModel model;
        ASSERT_TRUE(parseGltfFile(path, model));
        ASSERT_EQ(model.primitives.size(), 1u);
        EXPECT_NEAR(model.primitives[0].alphaCutoff, 0.5f, 1.0e-5f);
    }
}

TEST(GltfLoader, BadDataUriTextureStillLoadsMesh)
{
    const std::string json = makeTriGltfJson(TangentMode::None, R"({ "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } })");
    // inject images/textures after materials
    const auto materialsPos = json.find("\"materials\"");
    ASSERT_NE(materialsPos, std::string::npos);
    const auto afterMats = json.find("],", materialsPos);
    ASSERT_NE(afterMats, std::string::npos);
    std::string patched = json;
    patched.insert(afterMats + 2, "\n  \"textures\": [{ \"source\": 0 }],\n  \"images\": [{ \"uri\": \"data:image/png,not-base64\" }],");
    const auto path = writeTempGltf("baduri.gltf", patched);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    EXPECT_EQ(model.primitives[0].albedoImageIndex, 0);
    EXPECT_FALSE(model.primitives[0].albedo.hasBytes());
    EXPECT_TRUE(model.primitives[0].albedo.file.empty());
    EXPECT_EQ(model.primitives[0].mesh.positions.size(), 3u);
}

TEST(GltfLoader, EmbeddedImageIsSharedAcrossTextureSlots)
{
    const std::string json = makeTriGltfJson(TangentMode::None,
        R"({ "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 }, "metallicRoughnessTexture": { "index": 0 } }, "normalTexture": { "index": 0 } })");
    const auto materialsPos = json.find("\"materials\"");
    ASSERT_NE(materialsPos, std::string::npos);
    const auto afterMats = json.find("],", materialsPos);
    ASSERT_NE(afterMats, std::string::npos);
    std::string patched = json;
    patched.insert(afterMats + 2, "\n  \"textures\": [{ \"source\": 0 }],\n  \"images\": [{ \"uri\": \"data:application/octet-stream;base64,AAECAw==\" }],");
    const auto path = writeTempGltf("shared-embedded.gltf", patched);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    const auto& p = model.primitives[0];
    ASSERT_TRUE(p.albedo.hasBytes());
    EXPECT_EQ(p.albedo.bytes->size(), 4u);
    EXPECT_EQ(p.albedo.bytes.get(), p.metallicRoughness.bytes.get());
    EXPECT_EQ(p.albedo.bytes.get(), p.normal.bytes.get());
}

TEST(GltfLoader, EmissiveTextureUriDoesNotSetScalarWithoutFactor)
{
    const std::string json = makeTriGltfJson(TangentMode::None, R"({ "emissiveTexture": { "index": 0 } })");
    const auto materialsPos = json.find("\"materials\"");
    ASSERT_NE(materialsPos, std::string::npos);
    const auto afterMats = json.find("],", materialsPos);
    ASSERT_NE(afterMats, std::string::npos);
    std::string patched = json;
    patched.insert(afterMats + 2, "\n  \"textures\": [{ \"source\": 0 }],\n  \"images\": [{ \"uri\": \"emis.png\" }],");
    const auto path = writeTempGltf("emis-uri-only.gltf", patched);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    EXPECT_EQ(model.primitives[0].emisImageIndex, 0);
    EXPECT_EQ(model.primitives[0].emissive.file.filename(), "emis.png");
    EXPECT_FLOAT_EQ(model.primitives[0].emissiveScalar, 0.0f);
    EXPECT_NEAR(model.primitives[0].emissiveColor[0], 0.0f, 1.0e-5f);
}

TEST(GltfLoader, EmissiveFactorTurnsScalarOn)
{
    const auto path = writeTempGltf("emis-factor.gltf", makeTriGltfJson(TangentMode::None, R"({ "emissiveFactor": [1, 1, 1] })"));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    EXPECT_NEAR(model.primitives[0].emissiveColor[0], 1.0f, 1.0e-5f);
    EXPECT_NEAR(model.primitives[0].emissiveColor[1], 1.0f, 1.0e-5f);
    EXPECT_NEAR(model.primitives[0].emissiveColor[2], 1.0f, 1.0e-5f);
    EXPECT_FLOAT_EQ(model.primitives[0].emissiveScalar, 1.0f);
}

TEST(GltfLoader, CubeWithoutMapsLeavesBlobsEmpty)
{
    const auto path = writeTempGltf("cube-nomaps.gltf", kCubeJson);
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    const auto& p = model.primitives[0];
    EXPECT_TRUE(p.albedo.file.empty());
    EXPECT_FALSE(p.albedo.hasBytes());
    EXPECT_TRUE(p.normal.file.empty());
    EXPECT_TRUE(p.metallicRoughness.file.empty());
    EXPECT_TRUE(p.occlusion.file.empty());
    EXPECT_TRUE(p.emissive.file.empty());
    EXPECT_EQ(p.albedoImageIndex, -1);
    EXPECT_EQ(p.mrImageIndex, -1);
    EXPECT_EQ(p.occImageIndex, -1);
    EXPECT_EQ(p.normalImageIndex, -1);
    EXPECT_EQ(p.emisImageIndex, -1);
    EXPECT_NEAR(p.normalScale, 1.0f, 1.0e-5f);
    EXPECT_NEAR(p.ao, 1.0f, 1.0e-5f);
    EXPECT_NEAR(p.emissiveColor[0], 0.0f, 1.0e-5f);
    EXPECT_NEAR(p.emissiveColor[1], 0.0f, 1.0e-5f);
    EXPECT_NEAR(p.emissiveColor[2], 0.0f, 1.0e-5f);
}

TEST(GltfLoader, FlipsCounterClockwiseNormalsToEngineFront)
{
    const auto path = writeTempGltf("ccw.gltf", makeTriGltfJson(TangentMode::None));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    const auto& idx = model.primitives[0].mesh.indices;
    ASSERT_EQ(idx.size(), 3u);
    EXPECT_EQ(idx[0], 1u);
    EXPECT_EQ(idx[1], 0u);
    EXPECT_EQ(idx[2], 2u);
    EXPECT_NEAR(model.primitives[0].mesh.normals[0].z, 1.0f, 1.0e-5f);
}

TEST(GltfLoader, KeepsClockwiseNormalsAsEngineFront)
{
    const auto path = writeTempGltf("cw.gltf", makeTriGltfJson(TangentMode::None, nullptr, true));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    const auto& idx = model.primitives[0].mesh.indices;
    ASSERT_EQ(idx.size(), 3u);
    EXPECT_EQ(idx[0], 0u);
    EXPECT_EQ(idx[1], 2u);
    EXPECT_EQ(idx[2], 1u);
}

TEST(GltfLoader, ValidateRejectsANodeCycle)
{
    const char* json = R"({
        "asset": { "version": "2.0" },
        "nodes": [ { "children": [1] }, { "children": [0] } ],
        "scenes": [ { "nodes": [0] } ],
        "scene": 0
    })";
    const auto path = writeTempGltf("cycle.gltf", json);
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
}

TEST(GltfLoader, ValidateRejectsAnAccessorPastTheBuffer)
{
    // A 3-float VEC3 accessor with a 4-byte buffer view is invalid; without cgltf_validate
    // unpacking that accessor would read past the buffer.
    const char* json = R"({
        "asset": { "version": "2.0" },
        "buffers": [ { "uri": "data:application/octet-stream;base64,AAAAAA==", "byteLength": 4 } ],
        "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 4 } ],
        "accessors": [ { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" } ],
        "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 } } ] } ],
        "nodes": [ { "mesh": 0 } ],
        "scenes": [ { "nodes": [0] } ],
        "scene": 0
    })";
    const auto path = writeTempGltf("short-accessor.gltf", json);
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
}

TEST(GltfLoader, ExternalImageUriStaysInTheDocumentFolder)
{
    const auto dir = std::filesystem::temp_directory_path() / "de_gltf_tests" / "uri_tree";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir / "model", ec);
    std::filesystem::create_directories(dir / "outside", ec);
    {
        std::ofstream out(dir / "outside" / "secret.png", std::ios::binary);
        out << "secret";
    }
    {
        std::ofstream out(dir / "model" / "ok.png", std::ios::binary);
        out << "ok";
    }
    const std::string json = makeTriGltfJson(TangentMode::None, R"({ "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } })");
    const auto materialsPos = json.find("\"materials\"");
    ASSERT_NE(materialsPos, std::string::npos);
    const auto afterMats = json.find("],", materialsPos);
    ASSERT_NE(afterMats, std::string::npos);

    auto loadWithUri = [&](const char* name, const char* uri) {
        std::string patched = json;
        patched.insert(afterMats + 2, std::string("\n  \"textures\": [{ \"source\": 0 }],\n  \"images\": [{ \"uri\": \"") + uri + "\" }],");
        const auto path = dir / "model" / name;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << patched;
        out.close();
        GltfCpuModel model;
        EXPECT_TRUE(parseGltfFile(path, model)) << uri;
        return model;
    };

    const GltfCpuModel ok = loadWithUri("ok-uri.gltf", "ok.png");
    ASSERT_EQ(ok.primitives.size(), 1u);
    EXPECT_EQ(ok.primitives[0].albedo.file.filename(), "ok.png");

    for (const char* uri : { "../outside/secret.png", "/tmp/secret.png", "C:/Windows/secret.png", "ok.png:stream" })
    {
        const GltfCpuModel escaped = loadWithUri("escape.gltf", uri);
        ASSERT_EQ(escaped.primitives.size(), 1u) << uri;
        EXPECT_TRUE(escaped.primitives[0].albedo.file.empty()) << uri;
        EXPECT_FALSE(escaped.primitives[0].albedo.hasBytes()) << uri;
    }

    std::filesystem::remove_all(dir, ec);
}

TEST(GltfLoader, ShortExternalBinIsRefused)
{
    // JSON sizes agree (byteLength, view, and accessor all cover 36 bytes) but the
    // external bin is shorter. The read must fail rather than validate and unpack past the allocation.
    const auto dir = std::filesystem::temp_directory_path() / "de_gltf_tests" / "short_bin";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const char* json = R"({
        "asset": { "version": "2.0" },
        "buffers": [ { "uri": "mesh.bin", "byteLength": 36 } ],
        "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 } ],
        "accessors": [ { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "max": [1, 1, 1], "min": [0, 0, 0] } ],
        "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 } } ] } ],
        "nodes": [ { "mesh": 0 } ],
        "scenes": [ { "nodes": [0] } ],
        "scene": 0
    })";
    {
        std::ofstream bin(dir / "mesh.bin", std::ios::binary);
        const char shortBuf[8] = {};
        bin.write(shortBuf, sizeof(shortBuf));
    }
    const auto path = dir / "short-bin.gltf";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << json;
    }
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
    std::filesystem::remove_all(dir, ec);
}

TEST(GltfLoader, BareFilenameLoadsFromTheWorkingDirectory)
{
    const auto path = writeTempGltf("bare-name.gltf", makeTriGltfJson(TangentMode::None));
    struct CwdRestore
    {
        std::filesystem::path previous = std::filesystem::current_path();
        ~CwdRestore()
        {
            std::error_code ec;
            std::filesystem::current_path(previous, ec);
        }
    } cwd;
    std::error_code ec;
    std::filesystem::current_path(path.parent_path(), ec);
    ASSERT_FALSE(ec) << ec.message();
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path.filename(), model));
    EXPECT_FALSE(model.primitives.empty());
}

namespace
{
    enum class MorphWeightEdit
    {
        None,
        Vec2,
        BadCount
    };

    std::string makeMorphFaceGltf(bool nodeWeights, MorphWeightEdit weights = MorphWeightEdit::None)
    {
        std::vector<uint8_t> buf;
        const float pos[] = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
        for (float v : pos)
            appendF32(buf, v);
        appendU16(buf, 0);
        appendU16(buf, 1);
        appendU16(buf, 2);
        appendU16(buf, 0);
        const float dpos[] = { 0.0f, 0.0f, 0.1f, 0.0f, 0.0f, 0.1f, 0.0f, 0.0f, 0.2f };
        for (float v : dpos)
            appendF32(buf, v);
        const float dnrm[] = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f };
        for (float v : dnrm)
            appendF32(buf, v);
        appendF32(buf, 0.0f);
        appendF32(buf, 1.0f);
        appendF32(buf, 0.0f);
        appendF32(buf, 1.0f);
        if (weights == MorphWeightEdit::Vec2)
        {
            appendF32(buf, 0.0f);
            appendF32(buf, 0.0f);
        }
        else if (weights == MorphWeightEdit::BadCount)
            appendF32(buf, 0.0f);

        const std::string uri = "data:application/octet-stream;base64," + base64Encode(buf);
        std::string json;
        json += "{\n  \"asset\": { \"version\": \"2.0\" },\n  \"scene\": 0,\n";
        json += "  \"scenes\": [{ \"nodes\": [0] }],\n  \"nodes\": [\n    { \"name\": \"Head\", \"mesh\": 0";
        if (nodeWeights)
            json += ", \"weights\": [0.5]";
        json += " }\n  ],\n";
        json += "  \"meshes\": [{ \"name\": \"Face\", \"weights\": [0.25], \"extras\": { \"targetNames\": [\"jawOpen\"] },\n";
        json += "    \"primitives\": [{ \"attributes\": { \"POSITION\": 0 }, \"indices\": 1,\n";
        json += "      \"targets\": [{ \"POSITION\": 2, \"NORMAL\": 3 }] }] }],\n";
        json += "  \"animations\": [{ \"name\": \"Talk\", \"channels\": [{ \"sampler\": 0, \"target\": { \"node\": 0, \"path\": \"weights\" } }],\n";
        json += "    \"samplers\": [{ \"input\": 4, \"interpolation\": \"LINEAR\", \"output\": 5 }] }],\n";
        json += "  \"accessors\": [\n";
        json += "    { \"bufferView\": 0, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" },\n";
        json += "    { \"bufferView\": 1, \"componentType\": 5123, \"count\": 3, \"type\": \"SCALAR\" },\n";
        json += "    { \"bufferView\": 2, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" },\n";
        json += "    { \"bufferView\": 3, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" },\n";
        json += "    { \"bufferView\": 4, \"componentType\": 5126, \"count\": 2, \"type\": \"SCALAR\" },\n";
        if (weights == MorphWeightEdit::Vec2)
            json += "    { \"bufferView\": 5, \"componentType\": 5126, \"count\": 2, \"type\": \"VEC2\" }\n";
        else if (weights == MorphWeightEdit::BadCount)
            json += "    { \"bufferView\": 5, \"componentType\": 5126, \"count\": 3, \"type\": \"SCALAR\" }\n";
        else
            json += "    { \"bufferView\": 5, \"componentType\": 5126, \"count\": 2, \"type\": \"SCALAR\" }\n";
        json += "  ],\n  \"bufferViews\": [\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 0, \"byteLength\": 36 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 36, \"byteLength\": 6 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 44, \"byteLength\": 36 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 80, \"byteLength\": 36 },\n";
        json += "    { \"buffer\": 0, \"byteOffset\": 116, \"byteLength\": 8 },\n";
        const int weightBytes = (weights == MorphWeightEdit::Vec2) ? 16 : (weights == MorphWeightEdit::BadCount ? 12 : 8);
        json += "    { \"buffer\": 0, \"byteOffset\": 124, \"byteLength\": " + std::to_string(weightBytes) + " }\n  ],\n";
        json += "  \"buffers\": [{ \"byteLength\": ";
        json += std::to_string(buf.size());
        json += ", \"uri\": \"";
        json += uri;
        json += "\" }]\n}\n";
        return json;
    }
}

TEST(GltfLoader, LoadsMorphTargetsAndWeightCurve)
{
    const auto path = writeTempGltf("morph.gltf", makeMorphFaceGltf(true));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    const auto& prim = model.primitives[0];
    EXPECT_EQ(prim.morphNode, 0);
    EXPECT_EQ(prim.meshName, "Face");
    ASSERT_EQ(prim.mesh.positions.size(), 3u);
    EXPECT_NEAR(prim.mesh.positions[2].y, 1.0f, 1.0e-5f);
    EXPECT_NEAR(prim.mesh.positions[2].z, 0.0f, 1.0e-5f);
    EXPECT_TRUE(prim.mesh.weights.empty());
    ASSERT_EQ(prim.mesh.morphs.size(), 1u);
    EXPECT_EQ(prim.mesh.morphs[0].name, "jawOpen");
    ASSERT_EQ(prim.mesh.morphs[0].positions.size(), 3u);
    EXPECT_NEAR(prim.mesh.morphs[0].positions[2].z, 0.2f, 1.0e-5f);
    ASSERT_EQ(prim.mesh.morphs[0].normals.size(), 3u);
    EXPECT_NEAR(prim.mesh.morphs[0].normals[0].z, 1.0f, 1.0e-5f);
    EXPECT_TRUE(prim.mesh.morphs[0].tangents.empty());
    ASSERT_EQ(prim.mesh.morphWeights.size(), 1u);
    EXPECT_NEAR(prim.mesh.morphWeights[0], 0.5f, 1.0e-5f);

    ASSERT_EQ(model.clips.size(), 1u);
    EXPECT_EQ(model.clips[0].name, "Talk");
    EXPECT_NEAR(model.clips[0].duration, 1.0f, 1.0e-5f);
    ASSERT_EQ(model.clips[0].channels.size(), 1u);
    const Dark::AnimChannel& channel = model.clips[0].channels[0];
    EXPECT_EQ(channel.path, Dark::AnimPath::Weights);
    EXPECT_EQ(channel.node, prim.morphNode);
    ASSERT_EQ(channel.times.size(), 2u);
    ASSERT_EQ(channel.values.size(), 2u);

    float weight = -1.0f;
    ASSERT_TRUE(Dark::sampleMorphWeights(model.clips[0], prim.morphNode, 0.0f, &weight, 1));
    EXPECT_NEAR(weight, 0.0f, 1.0e-5f);
    ASSERT_TRUE(Dark::sampleMorphWeights(model.clips[0], prim.morphNode, 0.5f, &weight, 1));
    EXPECT_NEAR(weight, 0.5f, 1.0e-5f);
    ASSERT_TRUE(Dark::sampleMorphWeights(model.clips[0], prim.morphNode, 1.0f, &weight, 1));
    EXPECT_NEAR(weight, 1.0f, 1.0e-5f);
}

TEST(GltfLoader, MorphDefaultsComeFromTheMeshWhenTheNodeOmitsThem)
{
    const auto path = writeTempGltf("morph-mesh-weights.gltf", makeMorphFaceGltf(false));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    ASSERT_EQ(model.primitives[0].mesh.morphWeights.size(), 1u);
    EXPECT_NEAR(model.primitives[0].mesh.morphWeights[0], 0.25f, 1.0e-5f);
    EXPECT_EQ(model.primitives[0].mesh.morphs[0].name, "jawOpen");
}

TEST(GltfLoader, SparseAccessorCountOverCapIsRejected)
{
    const std::string json = std::string(R"({
        "asset": { "version": "2.0" },
        "buffers": [ { "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAA", "byteLength": 12 } ],
        "bufferViews": [
            { "buffer": 0, "byteOffset": 0, "byteLength": 1 },
            { "buffer": 0, "byteOffset": 0, "byteLength": 12 }
        ],
        "accessors": [ {
            "componentType": 5126,
            "count": )")
        + std::to_string(Dark::kMaxGltfAccessorCount + 1) + R"(,
            "type": "VEC3",
            "sparse": {
                "count": 1,
                "indices": { "bufferView": 0, "componentType": 5121 },
                "values": { "bufferView": 1 }
            }
        } ],
        "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 } } ] } ],
        "nodes": [ { "mesh": 0 } ],
        "scenes": [ { "nodes": [0] } ],
        "scene": 0
    })";
    const auto path = writeTempGltf("sparse-count.gltf", json);
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
}

TEST(GltfLoader, DeepNodeChainIsRejected)
{
    std::string json = "{ \"asset\": { \"version\": \"2.0\" }, \"nodes\": [";
    const uint32_t depth = Dark::kMaxGltfNodeDepth + 2;
    for (uint32_t i = 0; i < depth; ++i)
    {
        if (i)
            json += ",";
        json += "{";
        if (i + 1 < depth)
            json += "\"children\": [" + std::to_string(i + 1) + "]";
        json += "}";
    }
    json += "], \"scenes\": [ { \"nodes\": [0] } ], \"scene\": 0 }";
    const auto path = writeTempGltf("deep-nodes.gltf", json);
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
}

TEST(GltfLoader, OversizeFileIsRejected)
{
    const auto path = writeTempGltf("oversize.gltf", "{ \"asset\": { \"version\": \"2.0\" } }");
    std::error_code ec;
    std::filesystem::resize_file(path, Dark::kMaxGltfFileBytes + 1, ec);
    ASSERT_FALSE(ec) << ec.message();
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
}

namespace
{
    std::string cappedFloatAccessor(const char* type)
    {
        return std::string("{\"componentType\":5126,\"count\":") + std::to_string(Dark::kMaxGltfAccessorCount) + ",\"type\":\"" + type + "\"}";
    }

    // Zero-filled attributes keep the byte charge and skip generating normals or tangents for a million vertices.
    std::string makeMorphInstanceGltf(int nodeCount)
    {
        std::string json = "{\n\"asset\":{\"version\":\"2.0\"},\n\"scene\":0,\n\"scenes\":[{\"nodes\":[";
        for (int i = 0; i < nodeCount; ++i)
        {
            if (i)
                json += ",";
            json += std::to_string(i);
        }
        json += "]}],\n\"nodes\":[";
        for (int i = 0; i < nodeCount; ++i)
        {
            if (i)
                json += ",";
            json += "{\"mesh\":0}";
        }
        json += "],\n\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"TANGENT\":3},\"targets\":[";
        for (int t = 0; t < 11; ++t)
        {
            if (t)
                json += ",";
            json += "{\"POSITION\":" + std::to_string(4 + t) + "}";
        }
        json += "]}]}],\n\"accessors\":[";
        json += cappedFloatAccessor("VEC3") + "," + cappedFloatAccessor("VEC3") + "," + cappedFloatAccessor("VEC2") + "," + cappedFloatAccessor("VEC4");
        for (int t = 0; t < 11; ++t)
            json += "," + cappedFloatAccessor("VEC3");
        json += "]\n}\n";
        return json;
    }

    std::string makeMeshBudgetGltf(int meshCount)
    {
        std::string json = "{\n\"asset\":{\"version\":\"2.0\"},\n\"meshes\":[";
        for (int m = 0; m < meshCount; ++m)
        {
            if (m)
                json += ",";
            json += "{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"TANGENT\":3}}]}";
        }
        json += "],\n\"accessors\":[";
        json += cappedFloatAccessor("VEC3") + "," + cappedFloatAccessor("VEC3") + "," + cappedFloatAccessor("VEC2") + "," + cappedFloatAccessor("VEC4");
        json += "]\n}\n";
        return json;
    }

    std::string makeAnimationBudgetGltf()
    {
        std::vector<uint8_t> buf;
        for (int i = 0; i < 4096; ++i)
            appendF32(buf, static_cast<float>(i));
        const std::string uri = "data:application/octet-stream;base64," + base64Encode(buf);

        std::string json = "{\n\"asset\":{\"version\":\"2.0\"},\n\"scene\":0,\n\"scenes\":[{\"nodes\":[0]}],\n\"nodes\":[{\"mesh\":0}],\n";
        json += "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"targets\":[";
        for (int t = 0; t < 256; ++t)
        {
            if (t)
                json += ",";
            json += "{}";
        }
        json += "]}]}],\n\"animations\":[";
        for (int a = 0; a < 32; ++a)
        {
            if (a)
                json += ",";
            json += "{\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"weights\"}}],";
            json += "\"samplers\":[{\"input\":1,\"interpolation\":\"LINEAR\",\"output\":2}]}";
        }
        json += "],\n\"accessors\":[";
        json += "{\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},";
        json += "{\"bufferView\":0,\"componentType\":5126,\"count\":4096,\"type\":\"SCALAR\"},";
        json += "{\"componentType\":5126,\"count\":" + std::to_string(Dark::kMaxGltfAccessorCount) + ",\"type\":\"SCALAR\"}";
        json += "],\n\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":" + std::to_string(buf.size()) + "}],\n";
        json += "\"buffers\":[{\"byteLength\":" + std::to_string(buf.size()) + ",\"uri\":\"" + uri + "\"}]\n}\n";
        return json;
    }

    std::string makeSparseCubicWeightsGltf()
    {
        std::vector<uint8_t> buf;
        appendF32(buf, 0.0f);
        appendF32(buf, 1.0f);
        appendU8(buf, 1);
        appendU8(buf, 4);
        appendU8(buf, 0);
        appendU8(buf, 0);
        appendF32(buf, 0.25f);
        appendF32(buf, 0.75f);
        const std::string uri = "data:application/octet-stream;base64," + base64Encode(buf);

        std::string json = "{\n\"asset\":{\"version\":\"2.0\"},\n\"scene\":0,\n\"scenes\":[{\"nodes\":[0]}],\n\"nodes\":[{\"mesh\":0}],\n";
        json += "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"targets\":[{}]}]}],\n";
        json += "\"animations\":[{\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"weights\"}}],";
        json += "\"samplers\":[{\"input\":1,\"interpolation\":\"CUBICSPLINE\",\"output\":2}]}],\n";
        json += "\"accessors\":[";
        json += "{\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},";
        json += "{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},";
        json += "{\"componentType\":5126,\"count\":6,\"type\":\"SCALAR\",\"sparse\":{\"count\":2,";
        json += "\"indices\":{\"bufferView\":1,\"componentType\":5121},\"values\":{\"bufferView\":2}}}";
        json += "],\n\"bufferViews\":[";
        json += "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":8},";
        json += "{\"buffer\":0,\"byteOffset\":8,\"byteLength\":2},";
        json += "{\"buffer\":0,\"byteOffset\":12,\"byteLength\":8}";
        json += "],\n\"buffers\":[{\"byteLength\":" + std::to_string(buf.size()) + ",\"uri\":\"" + uri + "\"}]\n}\n";
        return json;
    }

    std::string makeOver256WeightsGltf()
    {
        std::vector<uint8_t> buf;
        appendF32(buf, 0.0f);
        appendF32(buf, 1.0f);
        for (int i = 0; i < 257; ++i)
            appendF32(buf, static_cast<float>(i));
        for (int i = 0; i < 257; ++i)
            appendF32(buf, 1000.0f + static_cast<float>(i));
        const std::string uri = "data:application/octet-stream;base64," + base64Encode(buf);

        std::string json = "{\n\"asset\":{\"version\":\"2.0\"},\n\"scene\":0,\n\"scenes\":[{\"nodes\":[0]}],\n\"nodes\":[{\"mesh\":0}],\n";
        json += "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"targets\":[";
        for (int t = 0; t < 257; ++t)
        {
            if (t)
                json += ",";
            json += "{}";
        }
        json += "]}]}],\n\"animations\":[{\"channels\":[{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"weights\"}}],";
        json += "\"samplers\":[{\"input\":1,\"interpolation\":\"LINEAR\",\"output\":2}]}],\n";
        json += "\"accessors\":[";
        json += "{\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},";
        json += "{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},";
        json += "{\"bufferView\":1,\"componentType\":5126,\"count\":514,\"type\":\"SCALAR\"}";
        json += "],\n\"bufferViews\":[";
        json += "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":8},";
        json += "{\"buffer\":0,\"byteOffset\":8,\"byteLength\":2056}";
        json += "],\n\"buffers\":[{\"byteLength\":" + std::to_string(buf.size()) + ",\"uri\":\"" + uri + "\"}]\n}\n";
        return json;
    }

    std::string makeSparseMorphGltf()
    {
        std::vector<uint8_t> buf;
        appendF32(buf, 0.0f); appendF32(buf, 0.0f); appendF32(buf, 0.0f);
        appendF32(buf, 1.0f); appendF32(buf, 0.0f); appendF32(buf, 0.0f);
        appendF32(buf, 0.0f); appendF32(buf, 1.0f); appendF32(buf, 0.0f);
        appendU8(buf, 2);
        appendU8(buf, 0);
        appendU8(buf, 0);
        appendU8(buf, 0);
        appendF32(buf, 0.0f); appendF32(buf, 0.0f); appendF32(buf, 0.5f);
        appendF32(buf, 0.0f); appendF32(buf, 1.0f); appendF32(buf, 0.0f);
        appendF32(buf, 1.0f); appendF32(buf, 0.0f); appendF32(buf, 0.0f);
        const std::string uri = "data:application/octet-stream;base64," + base64Encode(buf);

        auto sparseVec3 = [](int valuesView) {
            return std::string("{\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"sparse\":{\"count\":1,")
                + "\"indices\":{\"bufferView\":1,\"componentType\":5121},\"values\":{\"bufferView\":" + std::to_string(valuesView) + "}}}";
        };

        std::string json = "{\n\"asset\":{\"version\":\"2.0\"},\n\"scene\":0,\n\"scenes\":[{\"nodes\":[0]}],\n\"nodes\":[{\"mesh\":0}],\n";
        json += "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"targets\":[{\"POSITION\":1,\"NORMAL\":2,\"TANGENT\":3}]}]}],\n";
        json += "\"accessors\":[";
        json += "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},";
        json += sparseVec3(2) + "," + sparseVec3(3) + "," + sparseVec3(4);
        json += "],\n\"bufferViews\":[";
        json += "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},";
        json += "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":1},";
        json += "{\"buffer\":0,\"byteOffset\":40,\"byteLength\":12},";
        json += "{\"buffer\":0,\"byteOffset\":52,\"byteLength\":12},";
        json += "{\"buffer\":0,\"byteOffset\":64,\"byteLength\":12}";
        json += "],\n\"buffers\":[{\"byteLength\":" + std::to_string(buf.size()) + ",\"uri\":\"" + uri + "\"}]\n}\n";
        return json;
    }
}

TEST(GltfLoader, MorphWeightsWrongTypeSkipsChannel)
{
    const auto path = writeTempGltf("morph-vec2.gltf", makeMorphFaceGltf(true, MorphWeightEdit::Vec2));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    ASSERT_EQ(model.primitives[0].mesh.morphs.size(), 1u);
    ASSERT_EQ(model.clips.size(), 1u);
    EXPECT_TRUE(model.clips[0].channels.empty());
}

TEST(GltfLoader, MorphWeightsWrongCountFailsValidation)
{
    const auto path = writeTempGltf("morph-bad-count.gltf", makeMorphFaceGltf(true, MorphWeightEdit::BadCount));
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
    EXPECT_TRUE(model.primitives.empty());
    EXPECT_TRUE(model.clips.empty());
}

TEST(GltfLoader, SparseMorphWeightsAndCubicCurvesLoad)
{
    const auto path = writeTempGltf("sparse-cubic.gltf", makeSparseCubicWeightsGltf());
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    ASSERT_EQ(model.clips.size(), 1u);
    ASSERT_EQ(model.clips[0].channels.size(), 1u);
    const Dark::AnimChannel& channel = model.clips[0].channels[0];
    EXPECT_EQ(channel.path, Dark::AnimPath::Weights);
    EXPECT_EQ(channel.interp, Dark::AnimInterp::CubicSpline);
    ASSERT_EQ(channel.values.size(), 6u);
    EXPECT_FLOAT_EQ(channel.values[1], 0.25f);
    EXPECT_FLOAT_EQ(channel.values[4], 0.75f);

    float weight = -1.0f;
    ASSERT_TRUE(Dark::sampleMorphWeights(model.clips[0], model.primitives[0].morphNode, 0.0f, &weight, 1));
    EXPECT_FLOAT_EQ(weight, 0.25f);
    ASSERT_TRUE(Dark::sampleMorphWeights(model.clips[0], model.primitives[0].morphNode, 1.0f, &weight, 1));
    EXPECT_FLOAT_EQ(weight, 0.75f);
}

TEST(GltfLoader, MorphWeightsOver256TargetsArePacked)
{
    const auto path = writeTempGltf("morph-257.gltf", makeOver256WeightsGltf());
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    EXPECT_EQ(model.primitives[0].mesh.morphs.size(), 256u);
    ASSERT_EQ(model.clips.size(), 1u);
    ASSERT_EQ(model.clips[0].channels.size(), 1u);
    const Dark::AnimChannel& channel = model.clips[0].channels[0];
    ASSERT_EQ(channel.values.size(), 512u);
    EXPECT_FLOAT_EQ(channel.values[0], 0.0f);
    EXPECT_FLOAT_EQ(channel.values[255], 255.0f);
    EXPECT_FLOAT_EQ(channel.values[256], 1000.0f);
    EXPECT_FLOAT_EQ(channel.values[511], 1255.0f);

    std::vector<float> sampled(256, -1.0f);
    ASSERT_TRUE(Dark::sampleMorphWeights(model.clips[0], model.primitives[0].morphNode, 0.0f, sampled.data(), 256));
    EXPECT_FLOAT_EQ(sampled[0], 0.0f);
    EXPECT_FLOAT_EQ(sampled[255], 255.0f);
    ASSERT_TRUE(Dark::sampleMorphWeights(model.clips[0], model.primitives[0].morphNode, 1.0f, sampled.data(), 256));
    EXPECT_FLOAT_EQ(sampled[0], 1000.0f);
    EXPECT_FLOAT_EQ(sampled[255], 1255.0f);
}

TEST(GltfLoader, SparseMorphDeltasWithinBudgetLoad)
{
    const auto path = writeTempGltf("sparse-morph.gltf", makeSparseMorphGltf());
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    const auto& mesh = model.primitives[0].mesh;
    EXPECT_NEAR(mesh.positions[2].y, 1.0f, 1.0e-5f);
    ASSERT_EQ(mesh.morphs.size(), 1u);
    ASSERT_EQ(mesh.morphs[0].positions.size(), 3u);
    ASSERT_EQ(mesh.morphs[0].normals.size(), 3u);
    ASSERT_EQ(mesh.morphs[0].tangents.size(), 3u);
    EXPECT_FLOAT_EQ(mesh.morphs[0].positions[0].x, 0.0f);
    EXPECT_FLOAT_EQ(mesh.morphs[0].positions[0].y, 0.0f);
    EXPECT_FLOAT_EQ(mesh.morphs[0].positions[0].z, 0.0f);
    EXPECT_FLOAT_EQ(mesh.morphs[0].positions[2].z, 0.5f);
    EXPECT_FLOAT_EQ(mesh.morphs[0].normals[2].y, 1.0f);
    EXPECT_FLOAT_EQ(mesh.morphs[0].normals[0].y, 0.0f);
    EXPECT_FLOAT_EQ(mesh.morphs[0].tangents[2].x, 1.0f);
    EXPECT_FLOAT_EQ(mesh.morphs[0].tangents[0].x, 0.0f);
}

TEST(GltfLoader, MorphDeltaBudgetAcrossInstancesFailsLoad)
{
    const auto tooMany = writeTempGltf("morph-budget-2.gltf", makeMorphInstanceGltf(2));
    GltfCpuModel failed;
    EXPECT_FALSE(parseGltfFile(tooMany, failed));
    EXPECT_TRUE(failed.primitives.empty());
    EXPECT_TRUE(failed.clips.empty());

    const auto one = writeTempGltf("morph-budget-1.gltf", makeMorphInstanceGltf(1));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(one, model));
    ASSERT_EQ(model.primitives.size(), 1u);
    EXPECT_EQ(model.primitives[0].mesh.morphs.size(), 11u);
    EXPECT_EQ(model.primitives[0].mesh.positions.size(), static_cast<size_t>(Dark::kMaxGltfAccessorCount));
}

TEST(GltfLoader, MeshDataBudgetAcrossInstancesFailsLoad)
{
    const auto path = writeTempGltf("mesh-budget.gltf", makeMeshBudgetGltf(10));
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
    EXPECT_TRUE(model.primitives.empty());
    EXPECT_TRUE(model.clips.empty());
}

TEST(GltfLoader, AnimationBudgetAcrossChannelsFailsLoad)
{
    const auto path = writeTempGltf("anim-budget.gltf", makeAnimationBudgetGltf());
    GltfCpuModel model;
    EXPECT_FALSE(parseGltfFile(path, model));
    EXPECT_TRUE(model.primitives.empty());
    EXPECT_TRUE(model.clips.empty());
}

TEST(GltfLoader, BudgetResetsBetweenLoads)
{
    const auto over = writeTempGltf("anim-budget-reset.gltf", makeAnimationBudgetGltf());
    GltfCpuModel failed;
    EXPECT_FALSE(parseGltfFile(over, failed));
    EXPECT_TRUE(failed.primitives.empty());

    const auto path = writeTempGltf("morph-after-budget.gltf", makeMorphFaceGltf(true));
    GltfCpuModel model;
    ASSERT_TRUE(parseGltfFile(path, model));
    EXPECT_FALSE(model.primitives.empty());
    ASSERT_EQ(model.clips.size(), 1u);
    ASSERT_EQ(model.clips[0].channels.size(), 1u);
    EXPECT_EQ(model.clips[0].channels[0].path, Dark::AnimPath::Weights);
}
