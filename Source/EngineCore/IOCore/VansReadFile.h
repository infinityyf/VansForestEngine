#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Vans
{
enum class VansIOErrorCode
{
    None,
    NotFound,
    PermissionDenied,
    InvalidPath,
    InvalidHandle,
    InvalidRange,
    TooLarge,
    UnexpectedEof,
    Cancelled,
    WouldBlock,
    ShuttingDown,
    CorruptData,
    IOError
};

struct VansIOError
{
    VansIOErrorCode code = VansIOErrorCode::None;
    int backendCode = 0;

    explicit operator bool() const noexcept { return code != VansIOErrorCode::None; }
    std::string Message() const;
};

struct VansReadFileMetadata
{
    std::uint64_t size = 0;
    std::uint64_t device = 0;
    std::uint64_t inode = 0;
    std::int64_t modifiedSeconds = 0;
    std::int64_t modifiedNanoseconds = 0;
    std::int64_t changedSeconds = 0;
    std::int64_t changedNanoseconds = 0;

    bool operator==(const VansReadFileMetadata& other) const noexcept
    {
        return device == other.device && inode == other.inode && size == other.size &&
            modifiedSeconds == other.modifiedSeconds && modifiedNanoseconds == other.modifiedNanoseconds &&
            changedSeconds == other.changedSeconds && changedNanoseconds == other.changedNanoseconds;
    }
};

struct VansBlockingIOStats
{
    std::uint64_t operations = 0;
    std::uint64_t nanoseconds = 0;
};

// 由需要观察阻塞读的调用阶段持有。只累计当前线程的原生文件操作。
class VansScopedBlockingIOObservation
{
public:
    explicit VansScopedBlockingIOObservation(VansBlockingIOStats& stats) noexcept;
    ~VansScopedBlockingIOObservation();
    VansScopedBlockingIOObservation(const VansScopedBlockingIOObservation&) = delete;
    VansScopedBlockingIOObservation& operator=(const VansScopedBlockingIOObservation&) = delete;

private:
    VansBlockingIOStats* m_Previous;
};

struct VansReadFileState;
struct VansDirectoryMountState;
struct VansAsyncIOState;
class VansDirectoryMount;
class VansContentLocator;

class VansReadFileLease
{
public:
    explicit operator bool() const noexcept { return static_cast<bool>(m_State); }
    VansReadFileMetadata Metadata() const noexcept;
    std::uint64_t Size() const noexcept { return Metadata().size; }

private:
    friend struct VansAsyncIOState;
    friend VansIOError VansOpenRead(const std::filesystem::path&, VansReadFileLease&);
    friend VansIOError VansOpenRead(const VansContentLocator&, VansReadFileLease&);
    friend VansIOError VansReadAt(const VansReadFileLease&, std::uint64_t, void*, std::size_t);

    std::shared_ptr<VansReadFileState> m_State;
};

class VansContentLocator
{
public:
    explicit operator bool() const noexcept { return static_cast<bool>(m_Mount); }

private:
    friend class VansDirectoryMount;
    friend struct VansAsyncIOState;
    friend VansIOError VansOpenRead(const VansContentLocator&, VansReadFileLease&);

    std::shared_ptr<const VansDirectoryMountState> m_Mount;
    std::filesystem::path m_Entry;
};

class VansDirectoryMount
{
public:
    explicit operator bool() const noexcept { return static_cast<bool>(m_State); }
    std::filesystem::path Root() const;
    bool BindContentRoot() const;
    bool ContainsDirectory(const std::filesystem::path& entry) const;
    std::uint64_t PackageIndexHash() const;
    bool ContainsPacked(const std::filesystem::path& entry) const;
    VansIOError ResolvePath(const std::filesystem::path& entry, std::filesystem::path& path) const;
    VansIOError Locate(const std::filesystem::path& entry, VansContentLocator& locator) const;
    VansIOError OpenRead(const std::filesystem::path& entry, VansReadFileLease& file) const;
    VansIOError ReadAll(const std::filesystem::path& entry, std::string& bytes,
        std::uint64_t maxBytes = UINT64_MAX) const;
    // 所有 mount 副本停止接收新打开请求。已有租约仍可读取。
    void StopAccepting() const noexcept;

private:
    friend VansIOError VansMountPackage(const std::filesystem::path&, const std::filesystem::path&, VansDirectoryMount&);
    friend VansIOError VansMountDirectory(const std::filesystem::path&, VansDirectoryMount&);
    friend bool VansRouteContent(const std::filesystem::path&, VansDirectoryMount&, std::filesystem::path&);
    friend std::vector<std::filesystem::path> VansListContentFiles(const std::filesystem::path&);
    std::shared_ptr<VansDirectoryMountState> m_State;
    std::filesystem::path m_Prefix;
};

bool VansIsReadOnlyContent(const std::filesystem::path& path);
bool VansContentIsFile(const std::filesystem::path& path);
bool VansContentIsDirectory(const std::filesystem::path& path);
std::vector<std::filesystem::path> VansListContentFiles(const std::filesystem::path& directory);
VansIOError VansMountPackage(const std::filesystem::path& root, const std::filesystem::path& archive, VansDirectoryMount& mount);
VansIOError VansMountDirectory(const std::filesystem::path& root, VansDirectoryMount& mount);
VansIOError VansNormalizeContentEntry(const std::filesystem::path& entry, std::filesystem::path& normalized);
VansIOError VansOpenRead(const std::filesystem::path& path, VansReadFileLease& file);
VansIOError VansOpenRead(const VansContentLocator& locator, VansReadFileLease& file);
// 读取完整范围。失败时目标中可能包含部分字节，调用方须丢弃。
VansIOError VansReadAt(const VansReadFileLease& file, std::uint64_t offset,
    void* destination, std::size_t size);
VansIOError VansReadAll(const VansReadFileLease& file, std::string& bytes,
    std::uint64_t maxBytes = UINT64_MAX);
VansIOError VansReadAll(const std::filesystem::path& path, std::string& bytes,
    std::uint64_t maxBytes = UINT64_MAX);
VansIOError VansReadAll(const VansContentLocator& locator, std::string& bytes,
    std::uint64_t maxBytes = UINT64_MAX);
}
