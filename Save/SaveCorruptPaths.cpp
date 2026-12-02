#include "Save/SavePaths.h"

#include <algorithm>
#include <string_view>

namespace Dark::Save
{
    bool corruptSaveFileName(std::string_view name)
    {
        constexpr std::string_view kSuffix = ".json.corrupt";
        if (name.size() <= kSuffix.size() || !name.ends_with(kSuffix))
            return false;
        return validSaveFileName(std::string(name.substr(0, name.size() - 8)));
    }

    SaveResult listCorruptSaveFiles(const std::filesystem::path& dir, std::vector<SaveFileInfo>& out)
    {
        out.clear();
        std::error_code ec;
        if (dir.empty() || !std::filesystem::is_directory(dir, ec) || ec)
            return SaveResult::NoSavesDir;
        for (std::filesystem::directory_iterator it(dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
        {
            std::error_code itemEc;
            if (!it->is_regular_file(itemEc))
                continue;
            const auto name = it->path().filename().string();
            if (!corruptSaveFileName(name))
                continue;
            const auto size = it->file_size(itemEc);
            if (itemEc)
                continue;
            SaveFileInfo info;
            info.name = name;
            info.path = it->path();
            info.size = size;
            out.push_back(std::move(info));
        }
        std::sort(out.begin(), out.end(), [](const SaveFileInfo& a, const SaveFileInfo& b) { return a.name < b.name; });
        return SaveResult::Ok;
    }

    SaveResult listCorruptSaveFiles(std::vector<SaveFileInfo>& out)
    {
        return listCorruptSaveFiles(savesDirectory(), out);
    }

    void trimCorruptSaves(const std::filesystem::path& dir, int cap)
    {
        if (cap < 0)
            return;
        std::vector<SaveFileInfo> files;
        if (listCorruptSaveFiles(dir, files) != SaveResult::Ok)
            return;
        if (static_cast<int>(files.size()) <= cap)
            return;
        const size_t drop = files.size() - static_cast<size_t>(cap);
        for (size_t i = 0; i < drop; ++i)
        {
            std::error_code ec;
            std::filesystem::remove(files[i].path, ec);
        }
    }

    void trimCorruptSaves(int cap)
    {
        trimCorruptSaves(savesDirectory(), cap);
    }
}
