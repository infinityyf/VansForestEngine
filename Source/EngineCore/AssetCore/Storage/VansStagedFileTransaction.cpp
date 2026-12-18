#include "VansStagedFileTransaction.h"

#include "../../Util/VansLog.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <new>
#include <optional>
#include <stdexcept>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace Vans
{
namespace
{
struct VansOwnedFileIdentity
{
    DWORD volume;
    ULONGLONG index;
    ULONGLONG size;
    ULONGLONG lastWrite;
    bool readOnly;

    bool operator==(const VansOwnedFileIdentity& other) const
    {
        return volume == other.volume && index == other.index &&
            size == other.size && lastWrite == other.lastWrite;
    }
};

class VansTransactionFileHandle final
{
public:
    VansTransactionFileHandle(const std::filesystem::path& path, DWORD access, DWORD share)
        : m_Handle(CreateFileW(path.c_str(), access, share, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT, nullptr))
    {
        if (m_Handle == INVALID_HANDLE_VALUE)
            m_Error = GetLastError();
    }

    ~VansTransactionFileHandle()
    {
        if (m_Handle != INVALID_HANDLE_VALUE)
            CloseHandle(m_Handle);
    }

    VansTransactionFileHandle(VansTransactionFileHandle&& other) noexcept
        : m_Handle(std::exchange(other.m_Handle, INVALID_HANDLE_VALUE)), m_Error(other.m_Error)
    {
    }

    VansTransactionFileHandle(const VansTransactionFileHandle&) = delete;
    VansTransactionFileHandle& operator=(const VansTransactionFileHandle&) = delete;

    HANDLE Get() const { return m_Handle; }
    DWORD Error() const { return m_Error; }
    bool Missing() const { return m_Error == ERROR_FILE_NOT_FOUND || m_Error == ERROR_PATH_NOT_FOUND; }

    std::optional<VansOwnedFileIdentity> ReadIdentity() const
    {
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(m_Handle, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0)
            return std::nullopt;

        const auto combine = [](DWORD high, DWORD low)
        {
            return (static_cast<ULONGLONG>(high) << 32u) | low;
        };
        return VansOwnedFileIdentity{ info.dwVolumeSerialNumber,
            combine(info.nFileIndexHigh, info.nFileIndexLow),
            combine(info.nFileSizeHigh, info.nFileSizeLow),
            combine(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime),
            (info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0 };
    }

private:
    HANDLE m_Handle;
    DWORD m_Error = ERROR_SUCCESS;
};

std::filesystem::path MakeBackupPath(const std::filesystem::path& target)
{
    auto path = target;
    path += ".bak." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    return path;
}

std::string Win32Error(const char* action, const std::filesystem::path& path, DWORD code)
{
    return std::string(action) + " '" + path.u8string() + "' (Win32 error " + std::to_string(code) + ")";
}

bool CheckIdentity(const VansTransactionFileHandle& handle, const std::filesystem::path& path,
    const std::optional<VansOwnedFileIdentity>& expected, std::optional<VansOwnedFileIdentity>& actual,
    std::string& error)
{
    actual = handle.ReadIdentity();
    if (!actual || (expected && !(*actual == *expected)))
    {
        error = "Cannot verify transaction file ownership: '" + path.u8string() + "'";
        return false;
    }
    return true;
}

bool MatchesExpectedTarget(const VansTransactionFileHandle& handle, const VansOwnedFileIdentity& identity,
    const VansFileFingerprint& expected)
{
    const auto& metadata = expected.metadata;
    if (identity.size != expected.size || identity.lastWrite != static_cast<ULONGLONG>(expected.writeTime) ||
        (metadata.device != 0 && identity.volume != metadata.device) ||
        (metadata.inode != 0 && identity.index != metadata.inode))
        return false;

    std::array<char, 16 * 1024> buffer;
    std::uint64_t hash = VANS_FNV1A64_OFFSET_BASIS;
    std::uint64_t remaining = identity.size;
    while (remaining)
    {
        const auto request = static_cast<DWORD>(std::min<std::uint64_t>(remaining, buffer.size()));
        DWORD count = 0;
        if (!ReadFile(handle.Get(), buffer.data(), request, &count, nullptr) || count == 0)
            return false;
        hash = ContinueMemoryFnv1a64(hash, buffer.data(), count);
        remaining -= count;
    }
    return hash == expected.contentHash;
}

bool MoveFileWithoutReplace(const std::filesystem::path& from, const std::filesystem::path& to,
    const std::optional<VansOwnedFileIdentity>& expected, std::optional<VansOwnedFileIdentity>& moved,
    bool allowMissing, std::string& error, const VansFileFingerprint* expectedTarget = nullptr)
{
    // 通过同一个句柄校验及操作，防止检查后路径被其他写入者替换。
    const DWORD access = DELETE | (expectedTarget ? GENERIC_READ : FILE_READ_ATTRIBUTES);
    const VansTransactionFileHandle handle(from, access, FILE_SHARE_READ);
    if (handle.Error())
    {
        if (allowMissing && handle.Missing())
            return true;
        if (expectedTarget && handle.Missing())
            error = "Document changed on disk after it was loaded: " + from.u8string();
        else
            error = Win32Error("Cannot open for rename", from, handle.Error());
        return false;
    }
    std::optional<VansOwnedFileIdentity> identity;
    if (!CheckIdentity(handle, from, expected, identity, error))
        return false;
    if (expectedTarget && identity->readOnly)
    {
        error = "Cannot replace read-only document: " + from.u8string();
        return false;
    }
    if (expectedTarget && !MatchesExpectedTarget(handle, *identity, *expectedTarget))
    {
        error = "Document changed on disk after it was loaded: " + from.u8string();
        return false;
    }

    const auto name = std::filesystem::absolute(to).native();
    const auto bytes = name.size() * sizeof(wchar_t);
    const auto total = offsetof(FILE_RENAME_INFO, FileName) + bytes + sizeof(wchar_t);
    std::vector<std::byte> buffer(total);
    auto* rename = new (buffer.data()) FILE_RENAME_INFO{};
    rename->FileNameLength = static_cast<DWORD>(bytes);
    std::memcpy(rename->FileName, name.data(), bytes);
    if (!SetFileInformationByHandle(handle.Get(), FileRenameInfo, rename, static_cast<DWORD>(total)))
    {
        const DWORD code = GetLastError();
        error = Win32Error("Rename destination rejected", to, code) + "; source '" + from.u8string() + "'";
        return false;
    }
    moved = identity;
    return true;
}

bool RemoveOwnedFile(const std::filesystem::path& path, const VansOwnedFileIdentity& identity, std::string& error)
{
    const VansTransactionFileHandle handle(path, DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ);
    if (handle.Missing())
        return true;
    if (handle.Error())
    {
        error = Win32Error("Cannot open for removal", path, handle.Error());
        return false;
    }
    std::optional<VansOwnedFileIdentity> actual;
    if (!CheckIdentity(handle, path, identity, actual, error))
        return false;

    FILE_DISPOSITION_INFO disposition{TRUE};
    if (!SetFileInformationByHandle(handle.Get(), FileDispositionInfo, &disposition, sizeof(disposition)))
    {
        error = Win32Error("Cannot remove", path, GetLastError());
        return false;
    }
    return true;
}
}

struct VansStagedFileTransaction::FileState
{
    VansStagedFile file;
    std::filesystem::path backupPath;
    std::optional<VansOwnedFileIdentity> temporary;
    std::optional<VansOwnedFileIdentity> backup;
    std::optional<VansOwnedFileIdentity> published;
    std::optional<VansTransactionFileHandle> publicationLease;
};

VansStagedFileTransaction::VansStagedFileTransaction() = default;

VansStagedFileTransaction::~VansStagedFileTransaction()
{
    try
    {
        if (m_Phase == Phase::Committed)
            return;
        std::string error;
        if (!Rollback(error))
            VANS_LOG_ERROR("[FileTransaction] " << error);
    }
    catch (...)
    {
        // 退出路径保留未恢复的备份。
    }
}

bool VansStagedFileTransaction::Empty() const { return m_Files.empty(); }

void VansStagedFileTransaction::Add(VansStagedFile file)
{
    if (m_Phase != Phase::Staging)
        throw std::logic_error("Cannot add a file after publishing a transaction");

    FileState state;
    state.file = std::move(file);
    if (!state.file.temporaryPath.empty())
    {
        const VansTransactionFileHandle handle(state.file.temporaryPath, FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
        state.temporary = handle.ReadIdentity();
    }
    m_Files.push_back(std::move(state));
}

bool VansStagedFileTransaction::Publish(std::string& error)
{
    if (!PreparePublish(error))
        return false;
    Commit();
    return true;
}

bool VansStagedFileTransaction::PreparePublish(std::string& error)
{
    if (m_Phase == Phase::Prepared || m_Phase == Phase::Committed)
        return true;
    if (m_Phase != Phase::Staging)
    {
        error = "Cannot publish after rollback has started";
        return false;
    }

    const auto fail = [&]()
    {
        Rollback(error);
        return false;
    };

    for (FileState& state : m_Files)
    {
        if (state.file.targetPath.empty() || !state.temporary)
        {
            error = "Invalid staged file: '" + state.file.temporaryPath.u8string() + "'";
            return fail();
        }

        if (!state.file.requireAbsent)
        {
            state.backupPath = MakeBackupPath(state.file.targetPath);
            const auto* expected = state.file.expectedTarget ? &*state.file.expectedTarget : nullptr;
            if (!MoveFileWithoutReplace(state.file.targetPath, state.backupPath, {}, state.backup,
                expected == nullptr, error, expected))
                return fail();
        }

        if (!MoveFileWithoutReplace(state.file.temporaryPath, state.file.targetPath,
            state.temporary, state.published, false, error))
            return fail();

        state.temporary.reset();
        // 允许索引和解码读取，提交之前禁止通过目标路径改写或替换文件。
        state.publicationLease.emplace(state.file.targetPath, GENERIC_READ, FILE_SHARE_READ);
        std::optional<VansOwnedFileIdentity> observed;
        if (!CheckIdentity(*state.publicationLease, state.file.targetPath, state.published, observed, error))
            return fail();
    }

    m_Phase = Phase::Prepared;
    return true;
}

void VansStagedFileTransaction::Commit()
{
    if (m_Phase == Phase::Committed)
        return;
    if (m_Phase != Phase::Prepared)
        throw std::logic_error("File transaction must be prepared before commit");

    m_Phase = Phase::Committed;
    for (FileState& state : m_Files)
        state.publicationLease.reset();
    for (FileState& state : m_Files)
    {
        if (!state.backup)
            continue;
        std::string error;
        if (!RemoveOwnedFile(state.backupPath, *state.backup, error))
            VANS_LOG_WARN("[FileTransaction] Committed files; retained backup '" << state.backupPath.u8string() << "': " << error);
    }
}

bool VansStagedFileTransaction::Rollback(std::string& error)
{
    if (m_Phase == Phase::RolledBack || m_Phase == Phase::Committed)
        return true;

    m_Phase = Phase::Recovery;
    bool complete = true;
    for (auto it = m_Files.rbegin(); it != m_Files.rend(); ++it)
    {
        FileState& state = *it;
        state.publicationLease.reset();
        const auto report = [&](const std::string& reason)
        {
            if (!error.empty())
                error += '\n';
            error += "Rollback incomplete for '" + state.file.targetPath.u8string() + "': " + reason;
            if (state.backup)
                error += "; retained backup '" + state.backupPath.u8string() + "'";
            complete = false;
        };

        std::string reason;
        if (state.published)
        {
            if (RemoveOwnedFile(state.file.targetPath, *state.published, reason))
                state.published.reset();
            else
                report(reason);
        }
        if (state.backup && !state.published)
        {
            std::optional<VansOwnedFileIdentity> restored;
            if (MoveFileWithoutReplace(state.backupPath, state.file.targetPath, state.backup,
                restored, false, reason))
                state.backup.reset();
            else
                report(reason);
        }
        if (state.temporary)
        {
            if (RemoveOwnedFile(state.file.temporaryPath, *state.temporary, reason))
                state.temporary.reset();
            else
                report(reason);
        }
    }
    if (complete)
        m_Phase = Phase::RolledBack;
    return complete;
}
}
