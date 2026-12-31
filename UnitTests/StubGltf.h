#pragma once

// A glTF that names animation clips and nothing else. Engine graph tests use it when the
// shipped skinned mesh is not in the content roots. Pose checks stay on the real mesh.

#include "Core/PathText.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace Dark::TestStub
{

    inline void collectClipNames(std::string_view text, std::vector<std::string>& names)
    {
        constexpr std::string_view key = "\"clip\"";
        std::size_t                pos = 0;
        while (pos < text.size())
        {
            const std::size_t found = text.find(key, pos);
            if (found == std::string_view::npos)
                break;
            pos = found + key.size();
            while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' || text[pos] == '\r' || text[pos] == ':'))
                ++pos;
            if (pos >= text.size() || text[pos] != '"')
                continue;
            ++pos;
            const std::size_t end = text.find('"', pos);
            if (end == std::string_view::npos)
                break;
            const std::string name(text.substr(pos, end - pos));
            bool              seen = false;
            for (const std::string& existing : names)
            {
                if (existing == name)
                    seen = true;
            }
            bool plain = !name.empty();
            for (const char c : name)
                plain = plain && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
            if (!seen && plain)
                names.push_back(name);
            pos = end + 1;
        }
    }

    // Writes a clip-name glTF next to the temp directory. Empty when the sidecar cannot be read.
    inline std::filesystem::path stubGltfForAnimJson(const std::filesystem::path& jsonPath)
    {
        std::ifstream in(jsonPath, std::ios::binary);
        if (!in)
            return {};
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<std::string> names;
        collectClipNames(text, names);
        if (names.empty())
            names.push_back("Idle");

        std::error_code                 ec;
        const std::filesystem::path     temp = std::filesystem::temp_directory_path(ec);
        if (ec)
            return {};
        const std::filesystem::path out = temp / (pathUtf8(jsonPath.stem()) + ".stub.gltf");
        std::ofstream               file(out, std::ios::binary | std::ios::trunc);
        if (!file)
            return {};
        // A triangle cube plus one joint. AnimPlayer::update ignores an empty skeleton, so clip-end
        // transitions need that joint. The mesh itself stays unskinned.
        file << "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0,1]}],"
                "\"nodes\":[{\"name\":\"Root\",\"mesh\":0},{\"name\":\"Hips\"}],"
                "\"skins\":[{\"joints\":[1]}],"
                "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}],"
                "\"accessors\":["
                "{\"bufferView\":0,\"componentType\":5126,\"count\":8,\"type\":\"VEC3\",\"min\":[-0.5,-0.5,-0.5],\"max\":[0.5,0.5,0.5]},"
                "{\"bufferView\":1,\"componentType\":5123,\"count\":36,\"type\":\"SCALAR\"}"
                "],"
                "\"bufferViews\":["
                "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":96},"
                "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":72}"
                "],"
                "\"buffers\":[{\"byteLength\":168,\"uri\":\"data:application/octet-stream;base64,AAAAvwAAAL8AAAC/AAAAPwAAAL8AAAC/AAAAPwAAAD8AAAC/AAAAvwAAAD8AAAC/AAAAvwAAAL8AAAA/AAAAPwAAAL8AAAA/AAAAPwAAAD8AAAA/AAAAvwAAAD8AAAA/AAABAAIAAAACAAMAAQAFAAYAAQAGAAIABQAEAAcABQAHAAYABAAAAAMABAADAAcAAwACAAYAAwAGAAcABAAFAAEABAABAAAA\"}],"
                "\"animations\":[";
        for (std::size_t i = 0; i < names.size(); ++i)
        {
            if (i != 0)
                file << ',';
            file << "{\"name\":\"" << names[i] << "\"}";
        }
        file << "]}";
        if (!file)
            return {};
        return out;
    }

} // namespace Dark::TestStub
