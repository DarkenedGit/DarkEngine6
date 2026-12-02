#include "Ui/RmlUiPlatform.h"
#include "Ui/RmlPaths.h"

#include "Core/ContentRoots.h"
#include "Core/Log.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702 4996)
#include <RmlUi/Core.h>
#pragma warning(pop)

namespace RmlUiDetail
{

    namespace
    {

        // Placeholder loc table. The pause title is a long German string so the card can be checked for wrap.
        // A finished replacement returns 0. A positive count asks RmlUi to translate the result again.
        const char* lookupLocToken(const Rml::String& input)
        {
            if (input == "[PAUSE_TITLE]")
                return "UNTERBRECHUNG DER FLUGKAMERASIMULATION IM QUARANTAENEBEREICH";
            if (input == "[menu.title]")
                return "CRISPER";
            if (input == "[menu.tagline]")
                return "Edited to survive";
            if (input == "[menu.continue]")
                return "Continue";
            if (input == "[menu.new_game]")
                return "New Game";
            if (input == "[menu.settings]")
                return "Settings";
            if (input == "[menu.credits]")
                return "Credits";
            if (input == "[credits.file_tag]")
                return "SEQ 01";
            if (input == "[credits.title]")
                return "Credits";
            if (input == "[credits.subtitle]")
                return "DarkEngine6";
            if (input == "[credits.thanks]")
                return "Thank you";
            if (input == "[credits.thanks_sub]")
                return "Edited to survive";
            if (input == "[credits.paused]")
                return "Paused";
            if (input == "[credits.fast]")
                return "Fast";
            if (input == "[credits.sec.engine]")
                return "Engine";
            if (input == "[credits.sec.type]")
                return "Type";
            if (input == "[credits.sec.libraries]")
                return "Libraries";
            if (input == "[credits.role.project]")
                return "Project";
            if (input == "[credits.role.shell]")
                return "Play shell";
            if (input == "[credits.role.type]")
                return "Typefaces";
            if (input == "[credits.role.license]")
                return "License";
            if (input == "[hint.speed_up]")
                return "Speed up";
            if (input == "[hint.pause]")
                return "Pause";
            if (input == "[input.key.fast]")
                return "Space";
            if (input == "[input.key.pause]")
                return "Enter";
            if (input == "[input.pad.fast]")
                return "RB";
            if (input == "[input.pad.pause]")
                return "X";
            if (input == "[menu.quit]")
                return "Quit";
            if (input == "[menu.save.playtime]")
                return "Playtime";
            if (input == "[menu.save.saved]")
                return "Saved";
            if (input == "[menu.save.none]")
                return "No save data";
            if (input == "[menu.save.none_hint]")
                return "Start a new game";
            if (input == "[hint.select]")
                return "Select";
            if (input == "[hint.back]")
                return "Back";
            if (input == "[input.key.confirm]")
                return "Enter";
            if (input == "[input.key.back]")
                return "Esc";
            if (input == "[input.pad.confirm]")
                return "A";
            if (input == "[input.pad.back]")
                return "B";
            return nullptr;
        }

    } // namespace

    // UI files resolve only under the content roots (authoring tree first: the exe-adjacent copy is
    // replaced on every build). Absolute, rooted and drive paths from RML or RCSS are refused.
    std::filesystem::path resolveRmlContentFile(const std::string& path)
    {
        std::vector<std::filesystem::path> roots;
        roots.push_back(Dark::authoringContentRoot());
        for (const std::filesystem::path& root : Dark::contentRootCandidates())
            roots.push_back(root);
        return Dark::Ui::resolveConfinedFile(path, roots);
    }

    RmlSystem::RmlSystem()
        : m_start(std::chrono::steady_clock::now())
    {
    }

    int RmlSystem::TranslateString(Rml::String& translated, const Rml::String& input)
    {
        if (const char* found = lookupLocToken(input))
        {
            translated = found;
            if (input == "[PAUSE_TITLE]" && !m_loggedPause)
            {
                m_loggedPause = true;
                DE_LOG_INFO("RmlUi loc: [PAUSE_TITLE] de");
            }
            return 0;
        }
        translated = input;
        return 0;
    }

    double RmlSystem::GetElapsedTime()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count();
    }

    void RmlSystem::JoinPath(Rml::String& translated_path, const Rml::String& document_path, const Rml::String& path)
    {
        translated_path = Dark::Ui::joinRmlPath(document_path, path);
    }

    bool RmlSystem::LogMessage(Rml::Log::Type type, const Rml::String& message)
    {
        switch (type)
        {
        case Rml::Log::LT_ERROR:
        case Rml::Log::LT_ASSERT:
            DE_LOG_ERROR("RmlUi: {}", message);
            break;
        case Rml::Log::LT_WARNING:
            DE_LOG_WARN("RmlUi: {}", message);
            break;
        case Rml::Log::LT_DEBUG:
            DE_LOG_TRACE("RmlUi: {}", message);
            break;
        default:
            DE_LOG_INFO("RmlUi: {}", message);
            break;
        }
        return true;
    }

    Rml::FileHandle RmlFiles::Open(const Rml::String& path)
    {
        const std::filesystem::path resolved = resolveRmlContentFile(path);
        if (resolved.empty())
        {
            DE_LOG_WARN("RmlUi: file not found: {}", path);
            return 0;
        }
        if (path.find("main_menu.rml") != Rml::String::npos || path.find("front.rml") != Rml::String::npos)
            DE_LOG_INFO("RmlUi open {} -> {}", path, resolved.string());
        std::FILE* file = nullptr;
        if (_wfopen_s(&file, resolved.wstring().c_str(), L"rb") != 0 || !file)
        {
            DE_LOG_WARN("RmlUi: could not open {}", path);
            return 0;
        }
        return static_cast<Rml::FileHandle>(reinterpret_cast<uintptr_t>(file));
    }

    void RmlFiles::Close(Rml::FileHandle file)
    {
        if (std::FILE* handle = filePointer(file))
            std::fclose(handle);
    }

    size_t RmlFiles::Read(void* buffer, size_t size, Rml::FileHandle file)
    {
        std::FILE* handle = filePointer(file);
        if (!handle || !buffer || size == 0)
            return 0;
        return std::fread(buffer, 1, size, handle);
    }

    bool RmlFiles::Seek(Rml::FileHandle file, long offset, int origin)
    {
        std::FILE* handle = filePointer(file);
        if (!handle)
            return false;
        return std::fseek(handle, offset, origin) == 0;
    }

    size_t RmlFiles::Tell(Rml::FileHandle file)
    {
        std::FILE* handle = filePointer(file);
        if (!handle)
            return 0;
        const long position = std::ftell(handle);
        if (position < 0)
            return 0;
        return static_cast<size_t>(position);
    }

    std::FILE* RmlFiles::filePointer(Rml::FileHandle file)
    {
        if (file == 0)
            return nullptr;
        return reinterpret_cast<std::FILE*>(static_cast<uintptr_t>(file));
    }

} // namespace RmlUiDetail
