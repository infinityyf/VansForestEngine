#pragma once
#include <filesystem>
#include <string>
#include <Windows.h>

// The linker defines this for the image containing the calling code (EXE or DLL).
extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace Vans
{
inline std::filesystem::path VansCurrentModuleDirectory()
{
    wchar_t path[32768];
    const auto length = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), path, 32768);
    if (!length || length >= 32768) return {};
    // Streamline appends "/plugin.dll". Extended Win32 paths disable slash
    // conversion, so provide the normal spelling for DOS and UNC directories.
    std::wstring name(path, length);
    if (name.compare(0, 8, L"\\\\?\\UNC\\") == 0)
        name = L"\\\\" + name.substr(8);
    else if (name.compare(0, 4, L"\\\\?\\") == 0 && length > 6 && name[5] == L':')
        name.erase(0, 4);
    return std::filesystem::path(name).parent_path();
}

// 仅用于进程模块派生的绝对路径。间接 DLL 也可能超过普通路径上限。
inline std::wstring VansWindowsModulePath(const std::wstring& path)
{
    if (path.compare(0, 4, L"\\\\?\\") == 0 || path.compare(0, 4, L"\\\\.\\") == 0)
        return path;
    if (path.compare(0, 2, L"\\\\") == 0)
        return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}
}
