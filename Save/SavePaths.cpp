#include "Save/SavePaths.h"

#include "Core/Log.h"
#include "Core/Paths.h"
#include "Core/UUID.h"
#include "Save/AtomicFile.h"

#include <algorithm>
#include <chrono>
#include <format>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <ShlObj.h>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace Dark::Save
{
    namespace
    {
        bool probeDirectory(const std::filesystem::path& dir)
        {
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            if (ec)
                return false;
            const auto probe = dir / L".probe";
            if (writeAtomic(probe, "ok") != SaveResult::Ok)
                return false;
            std::filesystem::remove(probe, ec);
            return true;
        }

        std::filesystem::path localAppDataSaves()
        {
            const std::filesystem::path user = userDataDirectory();
            if (!user.empty())
                return user / "Saves";
            // LOCALAPPDATA unset: ask the shell for the known folder.
            PWSTR known = nullptr;
            std::filesystem::path dir;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &known)) && known)
                dir = std::filesystem::path(known) / "DarkEngine6" / "Saves";
            CoTaskMemFree(known);
            return dir;
        }

        void deleteStaleTempsIn(const std::filesystem::path& dir)
        {
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec))
                return;
            const auto now = std::filesystem::file_time_type::clock::now();
            for (std::filesystem::directory_iterator it(dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
            {
                std::error_code itemEc;
                if (!it->is_regular_file(itemEc))
                    continue;
                const auto name = fileNameUtf8(it->path());
                if (name.size() < 5 || name.rfind(".tmp") != name.size() - 4)
                    continue;
                const auto stamp = it->last_write_time(itemEc);
                if (itemEc)
                    continue;
                if (now - stamp < std::chrono::minutes(1))
                    continue;
                std::filesystem::remove(it->path(), itemEc);
            }
        }

        bool holdsSaves(const std::filesystem::path& dir)
        {
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec))
                return false;
            for (std::filesystem::directory_iterator it(dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
            {
                std::error_code itemEc;
                if (it->is_regular_file(itemEc) && validSaveFileName(fileNameUtf8(it->path())))
                    return true;
            }
            return false;
        }

        bool fileExists(const std::filesystem::path& path)
        {
            std::error_code ec;
            return std::filesystem::is_regular_file(path, ec);
        }

        std::filesystem::path& overrideDirectory()
        {
            static std::filesystem::path dir;
            return dir;
        }

        std::filesystem::path& chosenDirectory()
        {
            static std::filesystem::path dir;
            static bool                  ready = false;
            if (ready)
                return dir;

            const auto exe = executableDirectory();
            dir            = pickSavesDirectory(exe, localAppDataSaves());
            if (dir.empty())
            {
                DE_LOG_ERROR("Save: no writable Saves directory");
                dir = exe.empty() ? std::filesystem::path{} : exe / "Saves";
            }
            else
            {
                const std::u8string u8 = dir.generic_u8string();
                DE_LOG_INFO("Save: using {}", std::string(reinterpret_cast<const char*>(u8.data()), u8.size()));
                deleteStaleTempsIn(dir);
            }
            ready = true;
            return dir;
        }
    } // namespace

    std::filesystem::path pickSavesDirectory(const std::filesystem::path& exeDir, const std::filesystem::path& profileSaves)
    {
        const std::filesystem::path exeSaves = exeDir.empty() ? std::filesystem::path{} : exeDir / "Saves";
        if (!exeDir.empty() && fileExists(exeDir / "portable.txt") && probeDirectory(exeSaves))
            return exeSaves;
        if (!exeDir.empty() && holdsSaves(exeSaves) && probeDirectory(exeSaves))
        {
            DE_LOG_WARN("Save: saves found next to the executable; keeping them there (add portable.txt to make this explicit)");
            return exeSaves;
        }
        if (!profileSaves.empty() && probeDirectory(profileSaves))
            return profileSaves;
        if (!exeDir.empty() && probeDirectory(exeSaves))
            return exeSaves;
        return {};
    }

    void setSavesDirectoryOverride(const std::filesystem::path& dir)
    {
        overrideDirectory() = dir;
        if (!dir.empty())
        {
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
        }
    }

    std::filesystem::path savesDirectory()
    {
        if (!overrideDirectory().empty())
            return overrideDirectory();
        return chosenDirectory();
    }

    SaveResult makeSaveName(SaveKind kind, std::string& outName)
    {
        const char* prefix = "save";
        if (kind == SaveKind::Quick)
            prefix = "quick";
        else if (kind == SaveKind::Auto)
            prefix = "auto";

        SYSTEMTIME st{};
        GetSystemTime(&st);
        const uint64_t secondKey = ((((static_cast<uint64_t>(st.wYear) * 12 + st.wMonth) * 31 + st.wDay) * 24 + st.wHour) * 60 + st.wMinute) * 60 + st.wSecond;
        const unsigned suffix    = nextSaveNameSuffix(secondKey, static_cast<unsigned>(static_cast<uint64_t>(UUID{}) & 0xFFFFu));
        outName = std::format("{}_{:04}-{:02}-{:02}_{:02}-{:02}-{:02}_{:04x}.json", prefix, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, suffix);
        if (!validSaveFileName(outName))
            return SaveResult::PathInvalid;
        return SaveResult::Ok;
    }

    SaveResult listSaveFiles(std::vector<SaveFileInfo>& out)
    {
        out.clear();
        const auto dir = savesDirectory();
        if (dir.empty())
            return SaveResult::NoSavesDir;
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec) || ec)
            return SaveResult::NoSavesDir;

        for (std::filesystem::directory_iterator it(dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
        {
            std::error_code itemEc;
            if (!it->is_regular_file(itemEc))
                continue;
            const auto name = fileNameUtf8(it->path());
            if (!validSaveFileName(name))
                continue;
            const auto size = it->file_size(itemEc);
            if (itemEc || size > kMaxFileBytes)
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

    void deleteStaleTemps()
    {
        const auto dir = savesDirectory();
        if (!dir.empty())
            deleteStaleTempsIn(dir);
    }

} // namespace Dark::Save
