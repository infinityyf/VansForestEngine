#pragma once

#include "../../Storage/VansFileStorage.h"
#include "../../../IOCore/VansReadFile.h"

#include <vector>

namespace Vans
{
// 调用方按编译输出或产物挂载打开文件，读取和格式检查共用该租约。
inline bool VansReadSpirvWords(const VansReadFileLease& file, const std::filesystem::path& path,
    std::vector<std::uint32_t>& words, std::string& error, std::uint64_t maxBytes)
{
    words.clear();
    const auto size = file.Size();
    if (size == 0 || size > maxBytes || size % sizeof(std::uint32_t) != 0 ||
        size / sizeof(std::uint32_t) > words.max_size())
    {
        VansIOAudit::Record(VansIOAudit::CurrentContext(), VansIOOperation::Read, path, false);
        error = "Invalid SPIR-V byte size: " + path.u8string();
        return false;
    }

    words.resize(static_cast<std::size_t>(size / sizeof(std::uint32_t)));
    if (!VansFileStorage::ReadByteRange(file, path, 0, words.data(), static_cast<std::size_t>(size), error))
    {
        error = "Cannot read SPIR-V: " + path.u8string() + " (" + error + ")";
        words.clear();
        return false;
    }
    if (words.front() != 0x07230203u)
    {
        error = "Invalid SPIR-V magic: " + path.u8string();
        words.clear();
        return false;
    }
    return true;
}
}
