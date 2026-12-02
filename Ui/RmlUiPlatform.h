#pragma once

// RmlUi system and file interfaces (private to Ui/RmlUi*.cpp).

#include <filesystem>
#include <string>

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702 4996)
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/SystemInterface.h>
#pragma warning(pop)

namespace RmlUiDetail
{

    // UI files resolve only under the content roots (authoring tree first: the exe-adjacent copy is
    // replaced on every build). Absolute, rooted and drive paths from RML or RCSS are refused.
    std::filesystem::path resolveRmlContentFile(const std::string& path);

    class RmlSystem final : public Rml::SystemInterface
    {
    public:
        RmlSystem();

        int TranslateString(Rml::String& translated, const Rml::String& input) override;

        double GetElapsedTime() override;

        void JoinPath(Rml::String& translated_path, const Rml::String& document_path, const Rml::String& path) override;

        bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;

    private:
        std::chrono::steady_clock::time_point m_start;
        bool                                  m_loggedPause = false;
    };

    class RmlFiles final : public Rml::FileInterface
    {
    public:
        Rml::FileHandle Open(const Rml::String& path) override;

        void Close(Rml::FileHandle file) override;

        size_t Read(void* buffer, size_t size, Rml::FileHandle file) override;

        bool Seek(Rml::FileHandle file, long offset, int origin) override;

        size_t Tell(Rml::FileHandle file) override;

    private:
        static std::FILE* filePointer(Rml::FileHandle file);
    };

} // namespace RmlUiDetail
