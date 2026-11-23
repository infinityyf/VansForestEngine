#pragma once

#include <filesystem>
#include <string>
#include <system_error>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace Vans
{
// 读取内容时固定目录身份，允许其他读者访问，同时阻止目录整体改名。
class VansPackageReadLease final
{
public:
    VansPackageReadLease() = default;
    VansPackageReadLease(const VansPackageReadLease&) = delete;
    VansPackageReadLease& operator=(const VansPackageReadLease&) = delete;
    ~VansPackageReadLease() { Reset(); }

    bool Open(const std::filesystem::path& directory, std::string& error)
    {
        Reset();
        m_Handle = CreateFileW(directory.c_str(), FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (m_Handle == INVALID_HANDLE_VALUE)
        {
            const auto code = static_cast<int>(GetLastError());
            error = "Cannot open package directory '" + directory.u8string() + "': " +
                std::system_category().message(code);
            return false;
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(m_Handle, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        {
            error = "Package directory is not an ordinary directory: " + directory.u8string();
            Reset();
            return false;
        }
        return true;
    }

    void Reset()
    {
        if (m_Handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(m_Handle);
            m_Handle = INVALID_HANDLE_VALUE;
        }
    }

private:
    HANDLE m_Handle = INVALID_HANDLE_VALUE;
};
}
