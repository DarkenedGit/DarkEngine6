#include "Core/AtomicFile.h"

#include "Core/Log.h"

#include <algorithm>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace Dark
{
    namespace
    {
        static_assert(atomicRefusesReparseTag(IO_REPARSE_TAG_SYMLINK) && atomicRefusesReparseTag(IO_REPARSE_TAG_MOUNT_POINT));

        bool isReparsePoint(const std::wstring& text)
        {
            if (text.empty())
                return false;
            const DWORD attrs = GetFileAttributesW(text.c_str());
            return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        }

        bool isLinkOrJunction(const std::wstring& text)
        {
            if (!isReparsePoint(text))
                return false;
            // For a reparse point, FindFirstFileW reports the tag in dwReserved0. Unreadable: refuse.
            WIN32_FIND_DATAW found{};
            HANDLE           find = FindFirstFileW(text.c_str(), &found);
            if (find == INVALID_HANDLE_VALUE)
                return true;
            FindClose(find);
            return atomicRefusesReparseTag(found.dwReserved0);
        }

        std::string win32Reason(const char* call, DWORD code)
        {
            return std::string(call) + " failed (Win32 error " + std::to_string(code) + ")";
        }
    } // namespace

    bool atomicPathHasReparsePoint(const std::filesystem::path& path)
    {
        const std::wstring dstText = path.wstring();
        return isReparsePoint(path.parent_path().wstring()) || isReparsePoint(dstText) || isReparsePoint(dstText + L".tmp");
    }

    AtomicWriteResult writeFileAtomic(const std::filesystem::path& path, std::string_view bytes, std::string* errorOut)
    {
        const auto fail = [errorOut](AtomicWriteResult result, std::string reason) {
            DE_LOG_ERROR("AtomicFile: {}", reason);
            if (errorOut)
                *errorOut = std::move(reason);
            return result;
        };

        if (path.empty())
            return fail(AtomicWriteResult::PathInvalid, "empty path");

        std::error_code ec;
        const auto      parent = path.parent_path();
        if (!parent.empty())
        {
            std::filesystem::create_directories(parent, ec);
            if (ec)
                return fail(AtomicWriteResult::DirectoryFailed, "cannot create directory: " + ec.message());
        }

        const std::wstring dstText = path.wstring();
        const std::wstring tmpText = dstText + L".tmp";
        if (isLinkOrJunction(parent.wstring()) || isLinkOrJunction(dstText) || isLinkOrJunction(tmpText))
            return fail(AtomicWriteResult::PathInvalid, "refusing symlink or junction");
        // A stale temp from a crash is removed, then CREATE_NEW without following reparse points:
        // a link planted after the check makes the open fail instead of truncating its target.
        DeleteFileW(tmpText.c_str());
        HANDLE file = CreateFileW(tmpText.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return fail(AtomicWriteResult::OpenFailed, win32Reason("CreateFileW", GetLastError()));

        size_t written = 0;
        while (written < bytes.size())
        {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - written, 1u << 20));
            DWORD       got   = 0;
            if (!WriteFile(file, bytes.data() + written, chunk, &got, nullptr) || got != chunk)
            {
                const DWORD code = GetLastError();
                CloseHandle(file);
                DeleteFileW(tmpText.c_str());
                return fail(AtomicWriteResult::WriteFailed, win32Reason("WriteFile", code));
            }
            written += got;
        }

        if (!FlushFileBuffers(file))
        {
            const DWORD code = GetLastError();
            CloseHandle(file);
            DeleteFileW(tmpText.c_str());
            return fail(AtomicWriteResult::FlushFailed, win32Reason("FlushFileBuffers", code));
        }
        CloseHandle(file);

        if (!MoveFileExW(tmpText.c_str(), dstText.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            const DWORD code = GetLastError();
            DeleteFileW(tmpText.c_str());
            return fail(AtomicWriteResult::RenameFailed, win32Reason("MoveFileExW", code));
        }
        return AtomicWriteResult::Ok;
    }

} // namespace Dark
