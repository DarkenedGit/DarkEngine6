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

    bool jsonToDouble(const nlohmann::json& v, double& out)
    {
        if (const auto* f = v.get_ptr<const nlohmann::json::number_float_t*>())
        {
            out = *f;
            return std::isfinite(out);
        }
        if (const auto* i = v.get_ptr<const nlohmann::json::number_integer_t*>())
        {
            out = static_cast<double>(*i);
            return true;
        }
        if (const auto* u = v.get_ptr<const nlohmann::json::number_unsigned_t*>())
        {
            out = static_cast<double>(*u);
            return true;
        }
        return false;
    }

    bool isExactInt(double d, int& out)
    {
        if (!std::isfinite(d) || d < -2147483648.0 || d > 2147483647.0)
            return false;
        const int i = static_cast<int>(d);
        if (static_cast<double>(i) != d)
            return false;
        out = i;
        return true;
    }

    bool readBool(const nlohmann::json& obj, const char* key, bool& out)
    {
        const auto it = obj.find(key);
        if (it == obj.end() || !it->is_boolean())
            return false;
        if (const auto* b = it->get_ptr<const nlohmann::json::boolean_t*>())
        {
            out = *b;
            return true;
        }
        return false;
    }

    bool readString(const nlohmann::json& obj, const char* key, std::string& out)
    {
        const auto it = obj.find(key);
        if (it == obj.end() || !it->is_string())
            return false;
        if (const auto* s = it->get_ptr<const nlohmann::json::string_t*>())
        {
            out = *s;
            return true;
        }
        return false;
    }

    bool readFloat(const nlohmann::json& v, float& out)
    {
        if (v.is_number_float())
        {
            out = static_cast<float>(v.get<double>());
            return std::isfinite(out);
        }
        if (v.is_number_integer())
        {
            out = static_cast<float>(v.get<int64_t>());
            return std::isfinite(out);
        }
        if (v.is_number_unsigned())
        {
            out = static_cast<float>(v.get<uint64_t>());
            return std::isfinite(out);
        }
        return false;
    }

    float numberAt(const nlohmann::json& value, float fallback)
    {
        if (const auto* number = value.get_ptr<const nlohmann::json::number_float_t*>())
            return static_cast<float>(*number);
        if (const auto* number = value.get_ptr<const nlohmann::json::number_integer_t*>())
            return static_cast<float>(*number);
        if (const auto* number = value.get_ptr<const nlohmann::json::number_unsigned_t*>())
            return static_cast<float>(*number);
        return fallback;
    }

    const nlohmann::json* parseRoot(std::string_view jsonText, nlohmann::json& root, const char* where)
    {
        constexpr std::uintmax_t kMaxJsonBytes = 64u * 1024u;
        const char*              label         = (where && where[0]) ? where : "json";
        if (jsonText.empty() || jsonText.size() > kMaxJsonBytes)
        {
            DE_LOG_ERROR(LogCategory::Core, "{}: empty or oversized json", label);
            return nullptr;
        }
        root = nlohmann::json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
        if (root.is_discarded() || !root.is_object())
        {
            DE_LOG_ERROR(LogCategory::Core, "{}: discarded or non-object json", label);
            return nullptr;
        }
        return &root;
    }

    bool readFileVersion(const nlohmann::json& doc, int expected, const char* where)
    {
        const auto verIt  = doc.find("version");
        double     ver    = 0.0;
        int        verInt = 0;
        const char* label = (where && where[0]) ? where : "json";
        if (verIt == doc.end() || !jsonToDouble(*verIt, ver) || !isExactInt(ver, verInt) || verInt != expected)
        {
            DE_LOG_ERROR(LogCategory::Core, "{}: unsupported version", label);
            return false;
        }
        return true;
    }

} // namespace Dark
