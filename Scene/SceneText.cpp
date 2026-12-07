#include "Scene/SceneText.h"

#include "Core/PathText.h"

namespace Dark
{
    namespace
    {
        constexpr std::string_view kReplacementUtf8 = "\xEF\xBF\xBD";

        bool damaged(std::string_view text)
        {
            return text.find(kReplacementUtf8) != std::string_view::npos;
        }
    } // namespace

    std::string sceneNameFor(std::string_view storedName, const std::filesystem::path& scenePath)
    {
        if (!storedName.empty() && !damaged(storedName))
            return std::string(storedName);
        if (scenePath.has_stem())
            return pathUtf8(scenePath.stem());
        return std::string(storedName);
    }

    std::filesystem::path sceneSidecarPath(const std::filesystem::path& scenePath, std::string_view file, std::string_view storedName)
    {
        if (file.empty())
            return {};
        const std::filesystem::path p = pathFromText(file);
        if (p.is_absolute())
            return p;
        const std::filesystem::path parent = scenePath.has_parent_path() ? scenePath.parent_path() : std::filesystem::path{};
        const std::filesystem::path stored = parent / p;
        if (storedName.empty() || !damaged(storedName) || !file.starts_with(storedName) || !scenePath.has_stem())
            return stored;
        std::error_code ec;
        if (std::filesystem::exists(stored, ec))
            return stored;
        std::filesystem::path repaired = scenePath.stem();
        repaired += pathFromText(file.substr(storedName.size()));
        const std::filesystem::path candidate = parent / repaired;
        if (std::filesystem::exists(candidate, ec) && !ec)
            return candidate;
        return stored;
    }

} // namespace Dark
