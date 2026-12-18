#include "VansPackagePublication.h"

#include "../AssetCore/Storage/VansFileStorage.h"
#include "../RuntimeCore/VansPackageManifest.h"
#include "../Util/VansFileFingerprint.h"

#include <algorithm>
#include <array>
#include <optional>
#include <system_error>
#include <utility>

#include <nlohmann/json.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace fs = std::filesystem;

namespace Vans
{
namespace
{
std::string NativeError(DWORD code)
{
    return std::system_category().message(static_cast<int>(code));
}

struct VansPackageDirectoryIdentity
{
    std::uint64_t volume = 0;
    std::array<unsigned char, 16> id{};

    bool operator==(const VansPackageDirectoryIdentity& other) const
    {
        return volume == other.volume && id == other.id;
    }
};

using DirectoryIdentity = std::optional<VansPackageDirectoryIdentity>;

bool InspectDirectory(const fs::path& path, DirectoryIdentity& result, std::string& error)
{
    result.reset();
    const HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
            return true;
        error = "Cannot inspect package directory '" + path.u8string() + "': " + NativeError(code);
        return false;
    }

    FILE_ATTRIBUTE_TAG_INFO attributes{};
    FILE_ID_INFO identity{};
    const bool valid = GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &attributes, sizeof(attributes)) &&
        (attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        GetFileInformationByHandleEx(handle, FileIdInfo, &identity, sizeof(identity));
    CloseHandle(handle);
    if (!valid)
    {
        error = "Not an ordinary package directory with a stable identity: " + path.u8string();
        return false;
    }

    result.emplace();
    result->volume = identity.VolumeSerialNumber;
    std::copy_n(identity.FileId.Identifier, result->id.size(), result->id.begin());
    return true;
}

bool RenameWithoutReplace(const fs::path& source, const fs::path& target, std::string& error)
{
    // 同卷目录改名。目标已占用时让系统直接拒绝。
    if (MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH))
        return true;
    const DWORD code = GetLastError();
    error = "Cannot move package directory '" + source.u8string() + "' to '" + target.u8string() + "': " +
        NativeError(code);
    return false;
}

bool RemoveDirectoryIfOwned(const fs::path& path, const DirectoryIdentity& expected, std::string& error)
{
    DirectoryIdentity actual;
    if (!InspectDirectory(path, actual, error)) return false;
    if (!actual) return true;
    if (!(actual == expected))
    {
        error = "Package directory changed before cleanup: " + path.u8string();
        return false;
    }
    std::error_code ec;
    for (fs::recursive_directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
    {
        if (GetFileAttributesW(it->path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
        {
            error = "Linked or inaccessible entry retained: " + it->path().u8string();
            return false;
        }
    }
    if (!ec) fs::remove_all(path, ec);
    if (!ec) return true;
    error = "Cannot clean up package directory '" + path.u8string() + "': " + ec.message();
    return false;
}

std::string OutputKey(const fs::path& output)
{
    auto key = output.filename().u8string();
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c)
    {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
    });
    return key;
}

nlohmann::json EncodeIdentity(const VansPackageDirectoryIdentity& identity)
{
    return { {"volume", identity.volume}, {"id", identity.id} };
}

VansPackageDirectoryIdentity DecodeIdentity(const nlohmann::json& json)
{
    const auto& id = json.at("id");
    if (!id.is_array() || id.size() != 16)
        throw std::runtime_error("Invalid package journal directory identity");
    return { json.at("volume").get<std::uint64_t>(), id.get<std::array<unsigned char, 16>>() };
}
}

struct VansPackagePublication::Lock
{
    HANDLE handle = INVALID_HANDLE_VALUE;
    DirectoryIdentity stage;
    ~Lock() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }

    bool Acquire(const fs::path& workspace, const std::string& key, std::string& error)
    {
        const auto path = workspace / "owner";
        handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
        {
            const DWORD code = GetLastError();
            error = "Cannot acquire the package publisher lock '" + path.u8string() + "': " + NativeError(code);
            return false;
        }

        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
            info.nNumberOfLinks != 1 || info.nFileSizeHigh != 0 || info.nFileSizeLow > 512)
        {
            error = "Invalid package publisher lock file: " + path.u8string();
            return false;
        }

        DWORD transferred = 0;
        if (info.nFileSizeLow == 0)
        {
            // 初次使用时只接管空工作区。已有备份或暂存内容必须有匹配的所有者记录。
            std::error_code ec;
            for (fs::directory_iterator it(workspace, ec), end; !ec && it != end; it.increment(ec))
            {
                if (it->path().filename() != path.filename())
                {
                    error = "Package workspace has no owner record and contains data: " + workspace.u8string();
                    return false;
                }
            }
            if (ec || !WriteFile(handle, key.data(), static_cast<DWORD>(key.size()), &transferred, nullptr) ||
                transferred != key.size() || !FlushFileBuffers(handle))
            {
                error = "Cannot record package workspace ownership: " + path.u8string();
                return false;
            }
            return true;
        }

        std::string owner(info.nFileSizeLow, '\0');
        if (!ReadFile(handle, owner.data(), info.nFileSizeLow, &transferred, nullptr) ||
            transferred != info.nFileSizeLow || owner != key)
        {
            error = "Package workspace ownership does not match the output: " + workspace.u8string();
            return false;
        }
        return true;
    }
};

VansPackagePublication::VansPackagePublication(fs::path output, fs::path workspace, bool overwrite)
    : m_Output(std::move(output)), m_Workspace(std::move(workspace)), m_Stage(m_Workspace / "s"),
      m_Backup(m_Workspace / "b"), m_Journal(m_Workspace / "swap"),
      m_Lock(std::make_unique<Lock>()), m_Overwrite(overwrite)
{
}

VansPackagePublication::~VansPackagePublication()
{
    // Roll back only this call's stage. A pending swap owns its candidate until recovery.
    std::error_code ec;
    std::string error;
    if (m_Lock->stage && !fs::exists(m_Journal, ec) && !ec)
        RemoveDirectoryIfOwned(m_Stage, m_Lock->stage, error);
}

std::unique_ptr<VansPackagePublication> VansPackagePublication::Begin(
    const fs::path& output, bool overwrite, std::string& error)
{
    error.clear();
    std::error_code ec;
    for (auto dir = output; dir.has_relative_path(); dir = dir.parent_path())
    {
        const auto attributes = GetFileAttributesW(dir.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            error = "Linked package destination refused: " + dir.u8string();
            return {};
        }
    }
    fs::create_directories(output.parent_path(), ec);
    const auto parent = ec ? fs::path{} : fs::canonical(output.parent_path(), ec);
    if (ec)
    {
        error = "Cannot resolve package output parent '" + output.parent_path().u8string() + "': " + ec.message();
        return {};
    }

    const auto name = output.filename();
    const auto key = OutputKey(output);
    if (key.empty() || key.size() > 512 || name == "." || name == ".." || key.front() == '.')
    {
        error = "Invalid package output directory name: " + name.u8string();
        return {};
    }
    // 短目录名保留打包资产的 Windows 路径长度预算。
    const auto workspace = parent / (".p." + std::to_string(ComputeMemoryFnv1a64(key.data(), key.size())));
    fs::create_directory(workspace, ec);
    DirectoryIdentity workspaceIdentity;
    if (ec)
    {
        error = "Cannot create package workspace '" + workspace.u8string() + "': " + ec.message();
        return {};
    }
    if (!InspectDirectory(workspace, workspaceIdentity, error) || !workspaceIdentity)
    {
        if (error.empty()) error = "Package workspace is missing: " + workspace.u8string();
        return {};
    }

    auto publication = std::unique_ptr<VansPackagePublication>(new VansPackagePublication(parent / name, workspace, overwrite));
    if (!publication->m_Lock->Acquire(workspace, key, error) || !publication->Recover(error))
        return {};

    DirectoryIdentity existing;
    if (!InspectDirectory(publication->m_Output, existing, error)) return {};
    if (existing && !overwrite)
    {
        error = "Package output already exists: " + publication->m_Output.u8string();
        return {};
    }
    const auto& stage = publication->m_Stage;
    DirectoryIdentity previousStage;
    if (!InspectDirectory(stage, previousStage, error) ||
        (previousStage && !RemoveDirectoryIfOwned(stage, previousStage, error)))
        return {};
    if (!fs::create_directory(stage, ec))
    {
        error = "Cannot create exclusive package stage '" + stage.u8string() + "': " +
            (ec ? ec.message() : "path is occupied");
        return {};
    }
    if (!InspectDirectory(stage, publication->m_Lock->stage, error)) return {};
    return publication;
}

bool VansPackagePublication::Recover(std::string& error)
{
    std::error_code ec;
    const bool journalExists = fs::exists(m_Journal, ec);
    if (ec)
    {
        error = "Cannot inspect package publication journal: " + ec.message();
        return false;
    }
    DirectoryIdentity backup;
    if (!InspectDirectory(m_Backup, backup, error)) return false;
    if (!journalExists)
    {
        if (!backup) return true;
        error = "Untracked package backup retained: " + m_Backup.u8string();
        return false;
    }

    const auto failure = [&]()
    {
        error += "; journal '" + m_Journal.u8string() + "', backup '" + m_Backup.u8string() + "'";
        return false;
    };
    std::string bytes;
    if (!VansFileStorage::ReadAllBytes(m_Journal, bytes, error, 4096)) return failure();

    DirectoryIdentity previous, candidate;
    try
    {
        const auto json = nlohmann::json::parse(bytes);
        previous = DecodeIdentity(json.at("previous"));
        candidate = DecodeIdentity(json.at("candidate"));
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return failure();
    }

    DirectoryIdentity current, stage;
    if (!InspectDirectory(m_Output, current, error) || !InspectDirectory(m_Stage, stage, error)) return failure();
    if (current == candidate && !stage && (!backup || backup == previous))
    {
        if (backup && !RemoveDirectoryIfOwned(m_Backup, previous, error)) return failure();
    }
    else if (!current && backup == previous && stage == candidate)
    {
        if (!RenameWithoutReplace(m_Backup, m_Output, error)) return failure();
    }
    else if (!(current == previous && !backup && stage == candidate))
    {
        error = "Package identities disagree with the publication journal; retained all directories";
        return failure();
    }

    fs::remove(m_Journal, ec);
    if (!ec) return true;
    error = "Cannot clear package publication journal: " + ec.message();
    return failure();
}

bool VansPackagePublication::Publish(std::string& error)
{
    error.clear();
    DirectoryIdentity candidate, previous;
    if (!InspectDirectory(m_Stage, candidate, error) || !InspectDirectory(m_Output, previous, error)) return false;
    if (!candidate || !(candidate == m_Lock->stage))
    {
        error = "Staged package is missing or replaced: " + m_Stage.u8string();
        return false;
    }

    const auto stagedManifest = VansPackageManifestIO::Load(m_Stage / "Content" / "ForestPackage.json");
    if (!stagedManifest)
    {
        error = "Cannot publish an incomplete staged package: " + stagedManifest.error;
        return false;
    }

    if (!previous)
        return RenameWithoutReplace(m_Stage, m_Output, error);

    if (!m_Overwrite)
    {
        error = "Package output already exists: " + m_Output.u8string();
        return false;
    }

    const auto existingManifest = VansPackageManifestIO::Load(m_Output / "Content" / "ForestPackage.json");
    if (!existingManifest)
    {
        error = "Output does not contain a valid package; retained '" + m_Output.u8string() + "': " + existingManifest.error;
        return false;
    }

    const nlohmann::json journal{
        {"previous", EncodeIdentity(*previous)}, {"candidate", EncodeIdentity(*candidate)}
    };
    VansStagedFile journalFile;
    if (!VansFileStorage::StageWriteBytes(m_Journal, journal.dump(), journalFile, error)) return false;
    journalFile.requireAbsent = true;
    VansStagedFileTransaction journalWrite;
    journalWrite.Add(std::move(journalFile));
    if (!journalWrite.Publish(error)) return false;

    const bool committed = RenameWithoutReplace(m_Output, m_Backup, error) &&
        RenameWithoutReplace(m_Stage, m_Output, error);
    std::string recoveryError;
    if (!Recover(recoveryError))
    {
        if (!error.empty()) error += "; ";
        error += recoveryError;
    }
    return committed;
}
}
