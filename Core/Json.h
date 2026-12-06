#pragma once

#include <exception>

namespace Dark
{
    // Logs ex.what() (parse errors include the document line and column) and the json.hpp
    // location, then ends the process. Never returns and never throws.
    [[noreturn]] void jsonThrow(const std::exception& ex, const char* file, int line);
} // namespace Dark

// Constraint: translation units include this header, never json.hpp directly, so
// JSON_THROW_USER is in place before the first include of the library. A throw
// logs and aborts instead of escaping uncaught (the compiler may still have
// exceptions on; MSVC /EHsc does). JSON_NOEXCEPTION is left unset until an MSVC
// build is confirmed clean.
#ifndef JSON_THROW_USER
#define JSON_THROW_USER(exception) ::Dark::jsonThrow((exception), __FILE__, __LINE__)
#endif

#include "third_party/nlohmann/json.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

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
