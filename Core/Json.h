#pragma once

// JSON_THROW_USER must be defined before the first include of json.hpp.
#include "Core/JsonThrowConfig.h"

#include "third_party/nlohmann/json.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace Dark
{

    // nlohmann value()/get<T>() hits JSON_THROW_USER (log and abort) on a type mismatch.
    // A missing key writes fallback and returns true. A wrong type logs
    // `{where}: "{key}" is a {type}, expected ...`, writes fallback, stores that detail
    // in `error` when it is non-null, and returns false.
    bool jsonStringOr(const nlohmann::json& object, const char* key, std::string& out, const std::string& fallback, const char* where,
                      std::string* error = nullptr);
    bool jsonBoolOr(const nlohmann::json& object, const char* key, bool& out, bool fallback, const char* where, std::string* error = nullptr);
    bool jsonIntOr(const nlohmann::json& object, const char* key, int& out, int fallback, const char* where, std::string* error = nullptr);
    bool jsonFloatOr(const nlohmann::json& object, const char* key, float& out, float fallback, const char* where, std::string* error = nullptr);
    bool jsonDoubleOr(const nlohmann::json& object, const char* key, double& out, double fallback, const char* where, std::string* error = nullptr);

    // Strict readers. A missing key or a wrong type returns false and leaves `out` unchanged.
    bool jsonToDouble(const nlohmann::json& v, double& out);
    bool isExactInt(double d, int& out);
    bool readBool(const nlohmann::json& obj, const char* key, bool& out);
    bool readString(const nlohmann::json& obj, const char* key, std::string& out);
    bool readFloat(const nlohmann::json& v, float& out);
    float numberAt(const nlohmann::json& value, float fallback);
    const nlohmann::json* parseRoot(std::string_view jsonText, nlohmann::json& root, const char* where);
    bool readFileVersion(const nlohmann::json& doc, int expected, const char* where);

    enum class TextFileStatus
    {
        Ok,
        NotAFile,   // empty path, missing, or not a regular file
        TooLarge,   // more than maxBytes
        ReadFailed, // open or read error
    };

    // Reads a whole regular file as bytes. `out` is empty unless the result is Ok. An empty
    // file is Ok with empty text. The cap holds even if the file grows after the size check.
    // Does not log; the caller names the file and the reason.
    TextFileStatus readTextFileCapped(const std::filesystem::path& path, uint64_t maxBytes, std::string& out);

} // namespace Dark
