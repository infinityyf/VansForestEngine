#include "VansPakWriter.h"
#include "../Util/VansFileFingerprint.h"
#include "IOCore/VansPakFormat.h"
#include "IOCore/VansReadFile.h"
#include <fstream>
#include <memory>
#include <unordered_map>
#include <zstd.h>

namespace Vans
{
namespace
{
template<class T> void Append(std::string& bytes, T value)
{
    bytes.append(reinterpret_cast<const char*>(&value), sizeof(value));
}
}

bool VansWritePak(const std::filesystem::path& path, const VansPakInputs& inputs, int zstdLevel, std::string& error)
{
    using namespace PakFormat;
    try
    {
        if (inputs.size() > MaxEntries)
            throw std::runtime_error("Too many package entries");
        std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> encoder(
            zstdLevel ? ZSTD_createCCtx() : nullptr, ZSTD_freeCCtx);
        if (zstdLevel && !encoder)
            throw std::runtime_error("Cannot allocate Zstd encoder");
        std::ofstream stream;
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        stream.open(path, std::ios::binary | std::ios::trunc);
        std::unordered_map<std::uint64_t, std::uint32_t> ids;
        std::string table, files, raw(BlockSize, 0), compressed(ZSTD_compressBound(BlockSize), 0);
        Append(files, static_cast<std::uint32_t>(inputs.size()));
        for (const auto& [name, source] : inputs)
        {
            VansReadFileLease file;
            if (auto issue = VansOpenRead(source.path, file))
                throw std::runtime_error(name + ": " + issue.Message());
            const auto count = (file.Size() + BlockSize - 1) / BlockSize;
            if (name.size() > MaxName || count > MaxIndex / 4)
                throw std::runtime_error("Invalid package entry: " + name);
            Append(files, static_cast<std::uint32_t>(name.size()));
            files += name;
            Append(files, static_cast<std::uint32_t>(count));
            for (std::uint64_t pos = 0; pos < file.Size(); pos += BlockSize)
            {
                raw.resize(std::min<std::uint64_t>(file.Size() - pos, BlockSize));
                if (auto issue = VansReadAt(file, pos, raw.data(), raw.size()))
                    throw std::runtime_error(name + ": " + issue.Message());
                const auto hash = Hash(raw);
                auto [it, fresh] = ids.emplace(hash, static_cast<std::uint32_t>(ids.size()));
                Append(files, it->second);
                if (files.size() + table.size() + 20 > MaxIndex)
                    throw std::runtime_error("Package index too large");
                if (!fresh)
                    continue;
                const auto length = encoder ? ZSTD_compressCCtx(encoder.get(), compressed.data(),
                    compressed.size(), raw.data(), raw.size(), zstdLevel) : raw.size();
                if (ZSTD_isError(length))
                    throw std::runtime_error(name + ": " + ZSTD_getErrorName(length));
                const bool store = length + 64 >= raw.size();
                const auto used = store ? raw.size() : length;
                stream.write(store ? raw.data() : compressed.data(), used);
                Append(table, static_cast<std::uint32_t>(raw.size()));
                Append(table, static_cast<std::uint32_t>(used));
                Append(table, hash);
            }
        }
        std::string index;
        Append(index, static_cast<std::uint32_t>(ids.size()));
        index += table;
        index += files;
        std::string footer(Magic);
        Append(footer, static_cast<std::uint64_t>(index.size()));
        Append(footer, Hash(index));
        stream << index << footer;
        stream.close();

        // Verify even shared blocks byte-for-byte. A hash collision or changing input aborts staging.
        VansDirectoryMount check;
        if (auto issue = VansMountPackage(path.parent_path(), path.filename(), check))
            throw std::runtime_error(issue.Message());
        std::string restored(BlockSize, 0);
        for (const auto& [name, source] : inputs)
        {
            VansReadFileLease file, packed;
            const auto entry = std::filesystem::u8path(name);
            if (!check.ContainsPacked(entry) || check.OpenRead(entry, packed) || VansOpenRead(source.path, file) ||
                file.Size() != source.size || file.Size() != packed.Size())
                throw std::runtime_error("Failed package entry verification: " + name);
            auto digest = VANS_FNV1A64_OFFSET_BASIS;
            for (std::uint64_t pos = 0; pos < file.Size(); pos += BlockSize)
            {
                raw.resize(std::min<std::uint64_t>(file.Size() - pos, BlockSize));
                restored.resize(raw.size());
                if (VansReadAt(file, pos, raw.data(), raw.size()) ||
                    VansReadAt(packed, pos, restored.data(), restored.size()) || raw != restored)
                    throw std::runtime_error("Package data mismatch: " + name);
                digest = ContinueMemoryFnv1a64(digest, restored.data(), restored.size());
            }
            if (digest != source.hash)
                throw std::runtime_error("Frozen content changed: " + name);
        }
        return true;
    }
    catch (const std::exception& ex)
    {
        error = path.u8string() + ": " + ex.what();
        return false;
    }
}
}
