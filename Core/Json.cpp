#include "Core/Json.h"

#include "Core/Log.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace Dark
{
    [[noreturn]] void jsonThrow(const std::exception& ex, const char* file, int line)
    {
        const char* what  = ex.what() ? ex.what() : "(no message)";
        const char* where = (file && file[0]) ? file : "?";
        DE_LOG_FATAL("nlohmann json throw: {} ({}:{})", what, where, line);
        // stderr too: Log may be quiet in tests, and the process is about to end.
        std::fprintf(stderr, "nlohmann json throw: %s (%s:%d)\n", what, where, line);
        std::fflush(stderr);
        // abort() shows a CRT dialog in Windows debug builds; DE_NO_ASSERT_DIALOG does not cover it.
#if defined(_WIN32)
        TerminateProcess(GetCurrentProcess(), 0xDE06u);
        // TerminateProcess on the current process does not return. _Exit keeps [[noreturn]] true without abort's dialog.
        std::_Exit(0xDE06);
#else
        std::abort();
#endif
    }

    namespace
    {
        bool rejectType(const char* where, const char* key, const nlohmann::json& value, const char* expected, std::string* error)
        {
            const std::string message = std::string("\"") + key + "\" is a " + value.type_name() + ", expected " + expected;
            if (where != nullptr && where[0] != '\0')
                DE_LOG_ERROR("{}: {}", where, message);
            else
                DE_LOG_ERROR("{}", message);
            if (error != nullptr)
                *error = message;
            return false;
        }
    } // namespace

    bool jsonStringOr(const nlohmann::json& object, const char* key, std::string& out, const std::string& fallback, const char* where, std::string* error)
    {
        if (!object.contains(key))
        {
            out = fallback;
            return true;
        }
        const nlohmann::json& value = object[key];
        if (!value.is_string())
        {
            out = fallback;
            return rejectType(where, key, value, "a string", error);
        }
        out = value.get<std::string>();
        return true;
    }

    bool jsonBoolOr(const nlohmann::json& object, const char* key, bool& out, bool fallback, const char* where, std::string* error)
    {
        if (!object.contains(key))
        {
            out = fallback;
            return true;
        }
        const nlohmann::json& value = object[key];
        if (!value.is_boolean())
        {
            out = fallback;
            return rejectType(where, key, value, "a bool", error);
        }
        out = value.get<bool>();
        return true;
    }

    bool jsonIntOr(const nlohmann::json& object, const char* key, int& out, int fallback, const char* where, std::string* error)
    {
        if (!object.contains(key))
        {
            out = fallback;
            return true;
        }
        const nlohmann::json& value = object[key];
        if (!value.is_number())
        {
            out = fallback;
            return rejectType(where, key, value, "a number", error);
        }
        const double number = value.get<double>();
        if (!std::isfinite(number))
        {
            out = fallback;
            return rejectType(where, key, value, "a finite number", error);
        }
        // Casting a double outside int's range is undefined behavior. In-range values truncate
        // toward zero, as before; the bounds are exact doubles.
        if (!(number > -2147483649.0 && number < 2147483648.0))
        {
            out = fallback;
            return rejectType(where, key, value, "a number in int range", error);
        }
        out = static_cast<int>(number);
        return true;
    }

    bool jsonDoubleOr(const nlohmann::json& object, const char* key, double& out, double fallback, const char* where, std::string* error)
    {
        if (!object.contains(key))
        {
            out = fallback;
            return true;
        }
        const nlohmann::json& value = object[key];
        if (!value.is_number())
        {
            out = fallback;
            return rejectType(where, key, value, "a number", error);
        }
        const double number = value.get<double>();
        if (!std::isfinite(number))
        {
            out = fallback;
            return rejectType(where, key, value, "a finite number", error);
        }
        out = number;
        return true;
    }

    bool jsonFloatOr(const nlohmann::json& object, const char* key, float& out, float fallback, const char* where, std::string* error)
    {
        double number = fallback;
        if (!jsonDoubleOr(object, key, number, fallback, where, error))
        {
            out = fallback;
            return false;
        }
        // Casting a finite double outside float's range is undefined (e.g. 1e300).
        if (number < -static_cast<double>(FLT_MAX) || number > static_cast<double>(FLT_MAX))
        {
            out = fallback;
            return rejectType(where, key, object[key], "a number in float range", error);
        }
        out = static_cast<float>(number);
        return true;
    }

    TextFileStatus readTextFileCapped(const std::filesystem::path& path, uint64_t maxBytes, std::string& out)
    {
        out.clear();
        std::error_code ec;
        if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec)
            return TextFileStatus::NotAFile;
        const uint64_t size = std::filesystem::file_size(path, ec);
        if (ec)
            return TextFileStatus::ReadFailed;
        if (size > maxBytes)
            return TextFileStatus::TooLarge;

        std::ifstream in(path, std::ios::binary);
        if (!in)
            return TextFileStatus::ReadFailed;

        // Stop one byte past the cap so a file that grew since file_size() is still rejected.
        char buffer[4096];
        for (;;)
        {
            const uint64_t room = maxBytes + 1 - out.size();
            in.read(buffer, static_cast<std::streamsize>(std::min<uint64_t>(sizeof(buffer), room)));
            const std::streamsize got = in.gcount();
            out.append(buffer, static_cast<size_t>(got));
            if (out.size() > maxBytes)
            {
                out.clear();
                return TextFileStatus::TooLarge;
            }
            if (!in)
                break;
        }
        if (in.bad())
        {
            out.clear();
            return TextFileStatus::ReadFailed;
        }
        return TextFileStatus::Ok;
    }

} // namespace Dark
