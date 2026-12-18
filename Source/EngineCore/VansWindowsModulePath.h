#pragma once
#include <string>

namespace Vans
{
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
