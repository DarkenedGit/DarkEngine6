#include <gtest/gtest.h>

#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Core/PathText.h"
#include "Core/Paths.h"

#include <filesystem>
#include <string>
#include <vector>

namespace
{

    bool sameDirectory(const std::filesystem::path& left, const std::filesystem::path& right)
    {
        std::error_code ec;
        if (left.empty() || right.empty())
            return false;
        if (!std::filesystem::is_directory(left, ec) || ec)
            return false;
        if (!std::filesystem::is_directory(right, ec) || ec)
            return false;
        const bool same = std::filesystem::equivalent(left, right, ec);
        return !ec && same;
    }

    // Copies a missing relative file. An existing file stays, so a full content tree is not overwritten
    // and a missing game file is filled from the checked-in fixture.
    bool copyIfMissing(const std::filesystem::path& from, const std::filesystem::path& to)
    {
        std::error_code ec;
        if (std::filesystem::is_regular_file(to, ec) && !ec)
            return true;
        ec.clear();
        std::filesystem::create_directories(to.parent_path(), ec);
        if (ec)
            return false;
        std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
        return !ec;
    }

    void installFixtureContent()
    {
        const std::filesystem::path source = std::filesystem::path(__FILE__).parent_path() / "Fixtures" / "content";
        std::error_code             ec;
        if (!std::filesystem::is_directory(source, ec) || ec)
        {
            ADD_FAILURE() << "unit-test fixtures are missing";
            return;
        }

        std::vector<std::filesystem::path> destinations;
        const std::filesystem::path        exeContent = Dark::executableDirectory() / "content";
        std::filesystem::create_directories(exeContent, ec);
        if (!ec)
            destinations.push_back(exeContent);

        const std::filesystem::path authored = Dark::authoringContentRoot();
        if (!authored.empty() && !sameDirectory(authored, exeContent))
        {
            std::filesystem::create_directories(authored, ec);
            if (!ec)
                destinations.push_back(authored);
        }
        if (destinations.empty())
        {
            ADD_FAILURE() << "no content directory for unit-test fixtures";
            return;
        }

        int copied = 0;
        for (std::filesystem::recursive_directory_iterator it(source, ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code fileEc;
            if (!it->is_regular_file(fileEc) || fileEc)
                continue;
            const std::filesystem::path relative = std::filesystem::relative(it->path(), source, fileEc);
            if (fileEc || relative.empty())
                continue;
            for (const std::filesystem::path& destRoot : destinations)
            {
                if (!copyIfMissing(it->path(), destRoot / relative))
                {
                    ADD_FAILURE() << "fixture copy failed for " << Dark::pathUtf8(relative);
                    return;
                }
                ++copied;
            }
        }
        if (ec)
            ADD_FAILURE() << "fixture walk failed";
        else
            DE_LOG_INFO(Dark::LogCategory::Core, "UnitTests: fixture content checked ({} copies)", copied);
    }

    struct FixtureContentEnvironment : testing::Environment
    {
        void SetUp() override
        {
            installFixtureContent();
        }
    };

    [[maybe_unused]] testing::Environment* const g_fixtureContent = testing::AddGlobalTestEnvironment(new FixtureContentEnvironment);

} // namespace
