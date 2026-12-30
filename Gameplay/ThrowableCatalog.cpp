#include "Gameplay/ThrowableCatalog.h"

#include "ContentDb/ContentDb.h"
#include "Core/ConfinedPath.h"
#include "Core/ContentRoots.h"
#include "Core/Json.h"
#include "Core/Log.h"
#include "Core/PathText.h"

#include "third_party/nlohmann/json.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Dark
{
    namespace
    {
        using json   = nlohmann::json;
        namespace fs = std::filesystem;

        constexpr std::uintmax_t kMaxJsonBytes         = 64u * 1024u;
        constexpr int            kThrowableFileVersion = 1;

        bool readPositive(const json& obj, const char* key, float& out)
        {
            const auto it = obj.find(key);
            if (it == obj.end())
                return false;
            double d = 0.0;
            if (!jsonToDouble(*it, d))
                return false;
            const float f = static_cast<float>(d);
            if (!std::isfinite(f) || !(f > 0.0f))
                return false;
            out = f;
            return true;
        }

        bool requirePositive(const json& obj, const char* key, const std::string& id, const char* label, float& out)
        {
            if (obj.find(key) == obj.end())
            {
                DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: entry '{}' missing {}", id, label);
                return false;
            }
            if (!readPositive(obj, key, out))
            {
                DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: entry '{}' has a bad {}", id, label);
                return false;
            }
            return true;
        }

        bool requireText(const json& obj, const char* key, const std::string& id, const char* label, std::string& out)
        {
            if (obj.find(key) == obj.end())
            {
                DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: entry '{}' missing {}", id, label);
                return false;
            }
            if (!readString(obj, key, out) || out.empty())
            {
                DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: entry '{}' has a bad {}", id, label);
                return false;
            }
            return true;
        }

        // Model and impact sound are content-relative; a rooted or .. path is rejected.
        bool requireConfinedRelative(const json& obj, const char* key, const std::string& id, const char* label, std::string& out)
        {
            if (!requireText(obj, key, id, label, out))
                return false;
            std::filesystem::path rel;
            if (!pathFromUtf8(out, rel) || !isPlainRelativePath(rel))
            {
                DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: entry '{}' has a {} that is not a confined relative path", id, label);
                return false;
            }
            return true;
        }

        bool parseEntry(const json& item, ThrowableDef& def)
        {
            if (!item.is_object())
            {
                DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: entry is not an object");
                return false;
            }
            if (item.find("id") == item.end())
            {
                DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: entry missing id");
                return false;
            }
            if (!readString(item, "id", def.id) || def.id.empty())
            {
                DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: entry has a bad id");
                return false;
            }
            if (!requirePositive(item, "weight", def.id, "weight", def.weight))
                return false;
            if (!requirePositive(item, "throwDistance", def.id, "throw distance", def.throwDistance))
                return false;
            if (!requireConfinedRelative(item, "impactSound", def.id, "impact sound", def.impactSound))
                return false;
            if (!requirePositive(item, "callDistance", def.id, "call distance", def.callDistance))
                return false;
            if (!requireConfinedRelative(item, "model", def.id, "model", def.model))
                return false;
            return true;
        }

        enum class ContentFile
        {
            Missing,
            Ok,
            Invalid,
        };

        struct LoadedText
        {
            ContentFile state = ContentFile::Missing;
            fs::path    path;
            std::string text;
        };

        LoadedText readFirst()
        {
            LoadedText out;
            for (const fs::path& root : contentRootCandidates())
            {
                if (root.empty())
                    continue;
                const fs::path  path = root / "items" / "throwables.json";
                std::error_code ec;
                if (!fs::is_regular_file(path, ec) || ec)
                    continue;
                out.path = path;
                if (readTextFileCapped(path, kMaxJsonBytes, out.text) != TextFileStatus::Ok)
                {
                    DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: unreadable or oversized '{}'", pathUtf8(path));
                    out.state = ContentFile::Invalid;
                    return out;
                }
                out.state = ContentFile::Ok;
                return out;
            }
            return out;
        }
    } // namespace

    ThrowableCatalog::ThrowableCatalog() = default;

    bool ThrowableCatalog::parse(std::string_view jsonText)
    {
        json        root;
        const json* doc = parseRoot(jsonText, root, "ThrowableCatalog");
        if (!doc)
            return false;
        if (!readFileVersion(*doc, kThrowableFileVersion, "ThrowableCatalog"))
            return false;

        const auto itemsIt = doc->find("throwables");
        if (itemsIt == doc->end() || !itemsIt->is_array())
        {
            DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: throwables must be an array");
            return false;
        }

        std::vector<ThrowableDef> parsed;
        parsed.reserve(itemsIt->size());
        for (const json& item : *itemsIt)
        {
            ThrowableDef def;
            if (!parseEntry(item, def))
                return false;
            for (const ThrowableDef& existing : parsed)
            {
                if (existing.id == def.id)
                {
                    DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: duplicate id '{}'", def.id);
                    return false;
                }
            }
            parsed.push_back(std::move(def));
        }
        if (parsed.empty())
        {
            DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: throwables is empty");
            return false;
        }

        m_items = std::move(parsed);
        return true;
    }

    bool ThrowableCatalog::loadFromContent()
    {
        if (m_loaded)
            return m_loadOk;

        const LoadedText file = readFirst();
        bool             ok   = false;
        if (file.state == ContentFile::Missing)
        {
            m_items.clear();
            reportCatalogIssue("ThrowableCatalog", "items/throwables.json is missing; no throwables");
            ok = false;
        }
        else if (file.state != ContentFile::Ok)
        {
            DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: load failed; keeping the previous catalog");
            ok = false;
        }
        else
        {
            ThrowableCatalog temp;
            if (!temp.parse(file.text))
            {
                DE_LOG_ERROR(LogCategory::Core, "ThrowableCatalog: load failed; keeping the previous catalog");
                ok = false;
            }
            else
            {
                m_items = std::move(temp.m_items);
                DE_LOG_INFO(LogCategory::Core, "ThrowableCatalog: loaded '{}'", pathUtf8(file.path));
                ok = true;
            }
        }

        m_loaded = true;
        m_loadOk = ok;
        return ok;
    }

    const ThrowableDef* ThrowableCatalog::find(std::string_view id) const
    {
        for (const ThrowableDef& item : m_items)
        {
            if (item.id == id)
                return &item;
        }
        return nullptr;
    }

    ThrowableCatalog& throwableCatalog()
    {
        static ThrowableCatalog catalog;
        catalog.loadFromContent();
        return catalog;
    }

} // namespace Dark
