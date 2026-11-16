#include "VansDirectoryProvider.h"

#include <algorithm>
#include <new>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace Vans
{
namespace
{
thread_local VansBlockingIOStats* g_BlockingIOStats = nullptr;

class VansBlockingIOCall
{
public:
    VansBlockingIOCall() noexcept : m_Start(g_BlockingIOStats ? uv_hrtime() : 0) {}
    ~VansBlockingIOCall()
    {
        if (m_Start)
        {
            ++g_BlockingIOStats->operations;
            g_BlockingIOStats->nanoseconds += uv_hrtime() - m_Start;
        }
    }
private:
    std::uint64_t m_Start;
};

VansIOError MapPathError(const std::error_code& error)
{
    if (error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory)
        return {VansIOErrorCode::NotFound};
    if (error == std::errc::permission_denied)
        return {VansIOErrorCode::PermissionDenied};
    return {VansIOErrorCode::IOError};
}

bool IsStrictDescendant(const std::filesystem::path& root, const std::filesystem::path& path)
{
    auto child = path.begin();
    for (const auto& component : root)
    {
        if (child == path.end() || *child != component)
            return false;
        ++child;
    }
    return child != path.end();
}

template<typename Location>
VansIOError ReadAllFrom(const Location& location, std::string& bytes, std::uint64_t maxBytes)
{
    VansReadFileLease file;
    if (const auto error = VansOpenRead(location, file))
    {
        bytes.clear();
        return error;
    }
    return VansReadAll(file, bytes, maxBytes);
}
}

VansReadFileState::~VansReadFileState()
{
    if (file < 0)
        return;
    uv_fs_t request{};
    uv_fs_close(nullptr, &request, file, nullptr);
    uv_fs_req_cleanup(&request);
}

VansScopedBlockingIOObservation::VansScopedBlockingIOObservation(VansBlockingIOStats& stats) noexcept
    : m_Previous(std::exchange(g_BlockingIOStats, &stats))
{
}

VansScopedBlockingIOObservation::~VansScopedBlockingIOObservation()
{
    g_BlockingIOStats = m_Previous;
}

VansIOError VansMapUVError(int status)
{
    switch (status)
    {
    case UV_ENOENT:
    case UV_ENOTDIR: return {VansIOErrorCode::NotFound, status};
    case UV_EACCES:
    case UV_EPERM: return {VansIOErrorCode::PermissionDenied, status};
    case UV_EINVAL:
    case UV_EISDIR: return {VansIOErrorCode::InvalidPath, status};
    case UV_ECANCELED: return {VansIOErrorCode::Cancelled, status};
    case UV_ENOMEM:
    case UV_EMFILE:
    case UV_ENFILE: return {VansIOErrorCode::WouldBlock, status};
    default: return {VansIOErrorCode::IOError, status};
    }
}

std::string VansIOError::Message() const
{
    if (backendCode != 0)
        return uv_strerror(backendCode);
    switch (code)
    {
    case VansIOErrorCode::None: return {};
    case VansIOErrorCode::NotFound: return "File not found";
    case VansIOErrorCode::PermissionDenied: return "File access denied";
    case VansIOErrorCode::InvalidPath: return "Invalid file path or mount entry";
    case VansIOErrorCode::InvalidHandle: return "Invalid file lease or channel";
    case VansIOErrorCode::InvalidRange: return "Requested byte range is outside the file";
    case VansIOErrorCode::TooLarge: return "File or byte range exceeds the allowed size";
    case VansIOErrorCode::UnexpectedEof: return "Unexpected EOF while reading file range";
    case VansIOErrorCode::Cancelled: return "File request cancelled";
    case VansIOErrorCode::WouldBlock: return "File request capacity exhausted";
    case VansIOErrorCode::ShuttingDown: return "File request scope is closed";
    case VansIOErrorCode::IOError: return "File I/O failed";
    }
    return "Unknown file I/O error";
}

VansIOError VansReadMetadata(const uv_stat_t& stat, VansReadFileMetadata& metadata)
{
    // POSIX st_mode 位也由 libuv 的 Windows 实现填充。
    constexpr unsigned fileTypeMask = 0170000;
    constexpr unsigned regularFile = 0100000;
    if ((stat.st_mode & fileTypeMask) != regularFile)
        return {VansIOErrorCode::InvalidPath};
    if (stat.st_size > INT64_MAX)
        return {VansIOErrorCode::TooLarge};
    metadata = {stat.st_size, stat.st_dev, stat.st_ino, stat.st_mtim.tv_sec, stat.st_mtim.tv_nsec,
        stat.st_ctim.tv_sec, stat.st_ctim.tv_nsec};
    return {};
}

VansIOError VansEncodePath(const std::filesystem::path& path, std::string& utf8)
{
    try
    {
        utf8 = path.u8string();
    }
    catch (const std::filesystem::filesystem_error&)
    {
        return {VansIOErrorCode::InvalidPath};
    }
    if (utf8.empty() || utf8.find('\0') != std::string::npos)
        return {VansIOErrorCode::InvalidPath};
    return {};
}

VansIOError VansResolveEntry(const VansDirectoryMountState& mount,
    const std::filesystem::path& entry, std::filesystem::path& path)
{
    const VansBlockingIOCall observe;
    std::error_code error;
    path = std::filesystem::weakly_canonical(mount.root / entry, error);
    if (error)
        return MapPathError(error);
    if (!IsStrictDescendant(mount.root, path))
        return {VansIOErrorCode::PermissionDenied};
    return {};
}

VansIOError VansMountDirectory(const std::filesystem::path& root, VansDirectoryMount& mount)
{
    mount = {};
    if (root.empty())
        return {VansIOErrorCode::InvalidPath};
    const VansBlockingIOCall observe;
    std::error_code error;
    auto canonical = std::filesystem::canonical(root, error);
    if (error)
        return MapPathError(error);
    const bool directory = std::filesystem::is_directory(canonical, error);
    if (error)
        return MapPathError(error);
    if (!directory)
        return {VansIOErrorCode::InvalidPath};
    mount.m_State = std::make_shared<VansDirectoryMountState>();
    mount.m_State->root = std::move(canonical);
    return {};
}

VansIOError VansNormalizeContentEntry(const std::filesystem::path& entry, std::filesystem::path& normalized)
{
    std::filesystem::path result;
    if (entry.empty() || entry.has_root_path())
        return {VansIOErrorCode::InvalidPath};
    for (const auto& component : entry)
    {
        if (component == ".")
            continue;
        std::string utf8;
        if (const auto error = VansEncodePath(component, utf8))
            return error;
        if (utf8 == ".." || utf8.find_first_of(":\\") != std::string::npos ||
            utf8.back() == '.' || utf8.back() == ' ')
            return {VansIOErrorCode::InvalidPath};
        result /= component;
    }
    if (result.empty())
        return {VansIOErrorCode::InvalidPath};
    normalized = std::move(result);
    return {};
}

VansIOError VansDirectoryMount::Locate(const std::filesystem::path& entry, VansContentLocator& locator) const
{
    locator = {};
    if (!m_State || !m_State->accepting.load())
        return {VansIOErrorCode::ShuttingDown};
    if (const auto error = VansNormalizeContentEntry(entry, locator.m_Entry))
        return error;
    locator.m_Mount = m_State;
    return {};
}

VansIOError VansDirectoryMount::OpenRead(const std::filesystem::path& entry, VansReadFileLease& file) const
{
    VansContentLocator locator;
    if (const auto error = Locate(entry, locator))
    {
        file = {};
        return error;
    }
    return VansOpenRead(locator, file);
}

std::filesystem::path VansDirectoryMount::Root() const
{
    return m_State ? m_State->root : std::filesystem::path{};
}

VansIOError VansDirectoryMount::ResolvePath(const std::filesystem::path& entry, std::filesystem::path& path) const
{
    path.clear();
    VansContentLocator locator;
    if (const auto error = Locate(entry, locator))
        return error;
    return VansResolveEntry(*locator.m_Mount, locator.m_Entry, path);
}

VansIOError VansDirectoryMount::ReadAll(const std::filesystem::path& entry, std::string& bytes,
    std::uint64_t maxBytes) const
{
    VansContentLocator locator;
    if (const auto error = Locate(entry, locator))
    {
        bytes.clear();
        return error;
    }
    return VansReadAll(locator, bytes, maxBytes);
}

void VansDirectoryMount::StopAccepting() const noexcept
{
    if (m_State)
        m_State->accepting.store(false);
}

VansReadFileMetadata VansReadFileLease::Metadata() const noexcept
{
    return m_State ? m_State->metadata : VansReadFileMetadata{};
}

VansIOError VansOpenRead(const std::filesystem::path& path, VansReadFileLease& file)
{
    file = {};
    std::string utf8;
    if (const auto error = VansEncodePath(path, utf8))
        return error;
    auto state = std::make_shared<VansReadFileState>();
    const VansBlockingIOCall observe;
    uv_fs_t request{};
    const int opened = uv_fs_open(nullptr, &request, utf8.c_str(), UV_FS_O_RDONLY | UV_FS_O_NONBLOCK, 0, nullptr);
    uv_fs_req_cleanup(&request);
    if (opened < 0)
        return VansMapUVError(opened);
    state->file = opened;
    const int result = uv_fs_fstat(nullptr, &request, state->file, nullptr);
    const auto stat = request.statbuf;
    uv_fs_req_cleanup(&request);
    if (result < 0)
        return VansMapUVError(result);
    if (const auto error = VansReadMetadata(stat, state->metadata))
        return error;
    file.m_State = std::move(state);
    return {};
}

VansIOError VansOpenRead(const VansContentLocator& locator, VansReadFileLease& file)
{
    file = {};
    if (!locator.m_Mount)
        return {VansIOErrorCode::InvalidPath};
    if (!locator.m_Mount->accepting.load())
        return {VansIOErrorCode::ShuttingDown};
    std::filesystem::path path;
    if (const auto error = VansResolveEntry(*locator.m_Mount, locator.m_Entry, path))
        return error;
    return VansOpenRead(path, file);
}

VansIOError VansValidateRead(const VansReadFileLease& file, std::uint64_t offset, std::size_t size)
{
    if (!file)
        return {VansIOErrorCode::InvalidHandle};
    if (offset > file.Size() || size > file.Size() - offset)
        return {VansIOErrorCode::InvalidRange};
    return {};
}

VansIOError VansReadAt(const VansReadFileLease& file, std::uint64_t offset, void* destination, std::size_t size)
{
    if (const auto error = VansValidateRead(file, offset, size))
        return error;
    if (size != 0 && destination == nullptr)
        return {VansIOErrorCode::InvalidRange};
    if (size == 0)
        return {};

    const VansBlockingIOCall observe;
    auto* bytes = static_cast<char*>(destination);
    while (size != 0)
    {
        auto buffer = uv_buf_init(bytes, static_cast<unsigned>(std::min(size, VansMaxReadChunk)));
        uv_fs_t request{};
        const int count = uv_fs_read(nullptr, &request, file.m_State->file, &buffer, 1,
            static_cast<std::int64_t>(offset), nullptr);
        uv_fs_req_cleanup(&request);
        if (count < 0)
            return VansMapUVError(count);
        if (count == 0)
            return {VansIOErrorCode::UnexpectedEof};
        offset += count;
        bytes += count;
        size -= count;
    }
    return {};
}

VansIOError VansReadAll(const VansReadFileLease& file, std::string& bytes, std::uint64_t maxBytes)
{
    bytes.clear();
    if (!file)
        return {VansIOErrorCode::InvalidHandle};
    if (file.Size() > maxBytes || file.Size() > bytes.max_size())
        return {VansIOErrorCode::TooLarge};
    try
    {
        bytes.resize(static_cast<std::size_t>(file.Size()));
    }
    catch (const std::bad_alloc&)
    {
        return {VansIOErrorCode::WouldBlock};
    }
    const auto error = VansReadAt(file, 0, bytes.data(), bytes.size());
    if (error)
        bytes.clear();
    return error;
}

VansIOError VansReadAll(const std::filesystem::path& path, std::string& bytes, std::uint64_t maxBytes)
{
    return ReadAllFrom(path, bytes, maxBytes);
}

VansIOError VansReadAll(const VansContentLocator& locator, std::string& bytes, std::uint64_t maxBytes)
{
    return ReadAllFrom(locator, bytes, maxBytes);
}
}
