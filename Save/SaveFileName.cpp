#include "Save/SavePaths.h"

#include <mutex>

namespace Dark::Save
{
    namespace
    {
        bool digit(char c)
        {
            return c >= '0' && c <= '9';
        }

        bool hexLower(char c)
        {
            return digit(c) || (c >= 'a' && c <= 'f');
        }
    }

    bool validSaveFileName(std::string_view name)
    {
        if (name.empty() || name.size() > 80)
            return false;
        for (unsigned char c : name)
        {
            if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*')
                return false;
        }
        if (name == "." || name == "..")
            return false;

        std::string_view rest;
        if (name.starts_with("save_"))
            rest = name.substr(5);
        else if (name.starts_with("quick_"))
            rest = name.substr(6);
        else if (name.starts_with("auto_"))
            rest = name.substr(5);
        else
            return false;
        // YYYY-MM-DD_HH-MM-SS_hhhh.json
        if (rest.size() != 29)
            return false;
        const int digits[] = { 0, 1, 2, 3, 5, 6, 8, 9, 11, 12, 14, 15, 17, 18 };
        for (int index : digits)
        {
            if (!digit(rest[static_cast<size_t>(index)]))
                return false;
        }
        if (rest[4] != '-' || rest[7] != '-' || rest[10] != '_' || rest[13] != '-' || rest[16] != '-' || rest[19] != '_')
            return false;
        for (int i = 20; i < 24; ++i)
        {
            if (!hexLower(rest[static_cast<size_t>(i)]))
                return false;
        }
        return rest.substr(24) == ".json";
    }

    std::string fileNameUtf8(const std::filesystem::path& path)
    {
        const std::u8string u8 = path.filename().generic_u8string();
        return std::string(u8.begin(), u8.end());
    }

    unsigned nextSaveNameSuffix(uint64_t secondKey, unsigned randomStart)
    {
        static std::mutex m;
        static uint64_t   lastKey    = ~uint64_t{ 0 };
        static unsigned   lastSuffix = 0;
        const std::lock_guard<std::mutex> lock(m);
        if (secondKey == lastKey && lastSuffix < 0xFFFFu)
            ++lastSuffix;
        else
            lastSuffix = randomStart & 0x7FFFu;
        lastKey = secondKey;
        return lastSuffix;
    }

}
