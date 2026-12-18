#include "VansDirectoryProvider.h"
#include "VansPakFormat.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <vector>
#include <zstd.h>

namespace Vans
{
using namespace PakFormat;

struct VansPakBlock
{
    std::uint64_t offset, hash;
    std::uint32_t raw, stored;
};

struct VansPakEntry
{
    VansReadFileLease backing;
    VansReadFileMetadata metadata;
    std::vector<VansPakBlock> blocks;
};

struct VansPak
{
    std::uint64_t indexHash;
    std::map<std::filesystem::path, VansPakEntry> entries;
    std::set<std::filesystem::path> directories;
};

namespace
{
struct Cursor
{
    std::string_view bytes;
    template<class T> bool Take(T& value)
    {
        if (bytes.size() < sizeof(T))
            return false;
        std::memcpy(&value, bytes.data(), sizeof(T));
        bytes.remove_prefix(sizeof(T));
        return true;
    }
};

bool DecodeIndex(Cursor input, const VansReadFileLease& backing, std::uint64_t end, VansPak& pak)
{
    std::uint32_t count;
    if (!input.Take(count) || count > input.bytes.size() / 16)
        return false;
    std::vector<VansPakBlock> blocks(count);
    std::uint64_t position = 0;
    for (auto& block : blocks)
    {
        block.offset = position;
        if (!input.Take(block.raw) || !input.Take(block.stored) || !input.Take(block.hash) ||
            !block.stored || block.stored > block.raw || block.raw > BlockSize || block.stored > end - position)
            return false;
        position += block.stored;
    }
    if (position != end || !input.Take(count) || count > MaxEntries)
        return false;
    std::map<std::string, bool> names;
    std::string previous;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        std::uint32_t length, numBlocks;
        if (!input.Take(length) || !length || length > MaxName || length > input.bytes.size())
            return false;
        std::string name(input.bytes.substr(0, length));
        input.bytes.remove_prefix(length);
        std::filesystem::path normalized;
        if (name <= previous || VansNormalizeContentEntry(std::filesystem::u8path(name), normalized) ||
            normalized.generic_u8string() != name || !input.Take(numBlocks) || numBlocks > input.bytes.size() / 4)
            return false;
        previous = name;
        for (char& c : name)
            if (c >= 'A' && c <= 'Z')
                c += 'a' - 'A';
        if (!names.emplace(name, true).second)
            return false;
        if (pak.directories.count(normalized))
            return false;
        for (auto dir = normalized.parent_path(); !dir.empty(); dir = dir.parent_path())
        {
            if (pak.entries.count(dir))
                return false;
            if (!pak.directories.insert(dir).second)
                break;
        }
        auto& file = pak.entries[normalized];
        file.backing = backing;
        file.metadata = backing.Metadata();
        file.metadata.inode ^= Hash(previous);
        file.metadata.size = 0;
        for (std::uint32_t k = 0; k < numBlocks; ++k)
        {
            std::uint32_t id;
            if (!input.Take(id) || id >= blocks.size() || (k + 1 < numBlocks && blocks[id].raw != BlockSize))
                return false;
            file.blocks.push_back(blocks[id]);
            file.metadata.size += blocks[id].raw;
        }
    }
    return input.bytes.empty();
}
}

VansIOError VansMountPackage(const std::filesystem::path& root, const std::filesystem::path& archive,
    VansDirectoryMount& mount)
{
    mount = {};
    VansDirectoryMount candidate;
    if (auto error = VansMountDirectory(root, candidate))
        return error;
    VansReadFileLease file;
    if (auto error = candidate.OpenRead(archive, file))
        return error;
    constexpr VansIOError corrupt{VansIOErrorCode::CorruptData};
    if (file.Size() < TrailerSize)
        return corrupt;
    char trailer[TrailerSize];
    const auto end = file.Size() - TrailerSize;
    if (auto error = VansReadAt(file, end, trailer, sizeof(trailer)))
        return error;
    Cursor footer{{trailer + Magic.size(), TrailerSize - Magic.size()}};
    std::uint64_t size, hash;
    if (std::string_view(trailer, Magic.size()) != Magic || !footer.Take(size) || !footer.Take(hash) ||
        size > MaxIndex || size > end)
        return corrupt;
    try
    {
        std::string bytes(size, 0);
        if (auto error = VansReadAt(file, end - size, bytes.data(), bytes.size()))
            return error;
        auto pak = std::make_shared<VansPak>();
        if (Hash(bytes) != hash || !DecodeIndex({bytes}, file, end - size, *pak))
            return corrupt;
        pak->indexHash = hash;
        candidate.m_State->pak = std::move(pak);
        mount = std::move(candidate);
        return {};
    }
    catch (const std::filesystem::filesystem_error&) { return corrupt; }
    catch (const std::bad_alloc&) { return {VansIOErrorCode::WouldBlock}; }
}

std::uint64_t VansDirectoryMount::PackageIndexHash() const
{
    return m_State && m_State->pak ? m_State->pak->indexHash : 0;
}

bool VansDirectoryMount::ContainsPacked(const std::filesystem::path& entry) const
{
    VansContentLocator locator;
    return m_State && m_State->pak && !Locate(entry, locator) && m_State->pak->entries.count(locator.m_Entry);
}

bool VansDirectoryMount::ContainsDirectory(const std::filesystem::path& entry) const
{
    if (!m_State || !m_State->pak || !m_State->accepting)
        return false;
    if (entry.empty())
        return true;
    VansContentLocator locator;
    return !Locate(entry, locator) && m_State->pak->directories.count(locator.m_Entry);
}

std::vector<std::filesystem::path> VansListContentFiles(const std::filesystem::path& directory)
{
    std::vector<std::filesystem::path> files;
    VansDirectoryMount mount;
    std::filesystem::path prefix;
    if (VansRouteContent(directory, mount, prefix))
    {
        if (mount.ContainsDirectory(prefix))
        {
            const auto& entries = mount.m_State->pak->entries;
            for (auto it = entries.lower_bound(prefix); it != entries.end(); ++it)
            {
                const auto& path = it->first;
                auto part = path.begin();
                auto p = prefix.begin();
                while (p != prefix.end() && part != path.end() && *part == *p)
                {
                    ++p;
                    ++part;
                }
                if (p != prefix.end())
                    break;
                if (path.parent_path() == prefix)
                    files.push_back(mount.Root() / path);
            }
        }
    }
    else
    {
        std::error_code ec;
        for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec))
                files.push_back(it->path());
        std::sort(files.begin(), files.end());
    }
    return files;
}

bool VansBindPacked(const VansDirectoryMountState& mount, const std::filesystem::path& entry, VansReadFileState& state)
{
    if (!mount.pak)
        return false;
    const auto it = mount.pak->entries.find(entry);
    if (it == mount.pak->entries.end())
        return false;
    state.packed = std::shared_ptr<const VansPakEntry>(mount.pak, &it->second);
    state.metadata = it->second.metadata;
    return true;
}

VansIOError VansReadPacked(const std::shared_ptr<const VansPakEntry>& file, std::uint64_t offset, void* destination, std::size_t size)
{
    try
    {
        auto* out = static_cast<char*>(destination);
        // One verified partial block per worker. Weak ownership never pins an unmounted archive.
        const auto& entry = *file;
        thread_local std::weak_ptr<const VansPakEntry> owner;
        thread_local std::uint64_t lastOffset = 0;
        thread_local std::string stored, decoded;
        while (size)
        {
            const auto& block = entry.blocks[offset / BlockSize];
            const auto skip = offset % BlockSize;
            const auto take = std::min<std::size_t>(size, block.raw - skip);
            const bool partial = take != block.raw;
            if (partial && lastOffset == block.offset && owner.lock().get() == file.get())
            {
                std::memcpy(out, decoded.data() + skip, take);
                size -= take;
                out += take;
                offset += take;
                continue;
            }
            if (partial)
            {
                owner.reset();
                decoded.resize(block.raw);
            }
            char* target = partial ? decoded.data() : out;
            if (block.raw == block.stored)
            {
                if (auto error = VansReadAt(entry.backing, block.offset, target, block.raw))
                    return error;
            }
            else
            {
                stored.resize(block.stored);
                if (auto error = VansReadAt(entry.backing, block.offset, stored.data(), stored.size()))
                    return error;
                if (ZSTD_decompress(target, block.raw, stored.data(), stored.size()) != block.raw)
                    return {VansIOErrorCode::CorruptData};
            }
            if (Hash({target, block.raw}) != block.hash)
                return {VansIOErrorCode::CorruptData};
            if (partial)
            {
                lastOffset = block.offset;
                owner = file;
                std::memcpy(out, target + skip, take);
            }
            size -= take;
            out += take;
            offset += take;
        }
        return {};
    }
    catch (const std::bad_alloc&) { return {VansIOErrorCode::WouldBlock}; }
}
}
