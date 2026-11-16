#include "VansReflectionProbePartitionStorage.h"
#include "../../AssetCore/VansDerivedArtifactLayout.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../SceneCore/VansSceneResourceLoadContext.h"
#include "../../SceneCore/VansSceneReflectionProbeConfig.h"

#include <algorithm>
#include <fstream>
#include <limits>
#include <system_error>
#ifdef _WIN32
#include <Windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace VansGraphics
{
    namespace
    {
        namespace fs = std::filesystem;
        using Vans::VansAssetGuid;
        using Vans::VansDerivedArtifactLayout;

        bool Fail(std::string& error, const char* message, const fs::path& path)
        {
            error = std::string(message) + path.u8string();
            return false;
        }

        bool CheckStagingSpace(const fs::path& path, std::uintmax_t required, std::string& error)
        {
            std::error_code code;
            const auto available = fs::space(path, code).available;
            if (code || available == std::numeric_limits<std::uintmax_t>::max())
                return Fail(error, "Cannot query reflection staging space: ", path);
            if (available >= required) return true;
            error = "Insufficient reflection staging space: need " + std::to_string(required) +
                " bytes, have " + std::to_string(available) + " bytes at " + path.u8string();
            return false;
        }

        bool IsReparsePoint(const fs::path& path, const fs::file_status& status)
        {
            if (fs::is_symlink(status)) return true;
#ifdef _WIN32
            const DWORD attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
            return false;
#endif
        }

        bool SafeDirectoryChain(const fs::path& root, const fs::path& target, std::string& error)
        {
            const auto relative = target.lexically_relative(root);
            if (relative.empty() || relative == ".") return Fail(error, "Invalid reflection output path: ", target);
            auto current = root;
            for (const auto& part : relative)
            {
                if (part == ".." || part == ".") return Fail(error, "Reflection output escapes project: ", target);
                current /= part;
                std::error_code code;
                const auto status = fs::symlink_status(current, code);
                if (status.type() == fs::file_type::not_found) continue;
                if (code || !fs::is_directory(status) || IsReparsePoint(current, status))
                    return Fail(error, "Reflection output includes an unsafe directory: ", current);
            }
            return true;
        }

        bool IsOwnedOutputName(fs::path name, bool allowTemporary)
        {
            if (allowTemporary)
            {
                auto text = name.u8string();
                const auto marker = text.rfind(".tmp.");
                if (marker != std::string::npos && marker + 5 < text.size() &&
                    std::all_of(text.begin() + marker + 5, text.end(), [](char c) { return c >= '0' && c <= '9'; }))
                    name = fs::u8path(text.substr(0, marker));
            }
            VansAssetGuid id;
            const auto stem = name.stem().u8string();
            return name == VansDerivedArtifactLayout::ReflectionProbeManifestName ||
                (name.extension() == ".dds" && VansAssetGuid::TryParse(stem, id) && id.ToString() == stem);
        }

        bool EnumerateOwnedFiles(const fs::path& target, std::vector<fs::path>& files, std::string& error,
            bool allowTemporary = false)
        {
            files.clear();
            std::error_code code;
            const bool exists = fs::exists(target, code);
            if (code) return Fail(error, "Cannot inspect reflection output: ", target);
            if (!exists) return true;
            for (fs::directory_iterator it(target, code), end; !code && it != end; it.increment(code))
            {
                const auto file = it->path();
                const auto status = it->symlink_status(code);
                if (code || !fs::is_regular_file(status) || IsReparsePoint(file, status) ||
                    !IsOwnedOutputName(file.filename(), allowTemporary))
                    return Fail(error, "Unexpected file in reflection partition: ", file);
                files.push_back(file);
            }
            return !code || Fail(error, "Cannot enumerate reflection output: ", target);
        }

        bool RemoveStaging(const fs::path& root, const fs::path& stage, std::string& error)
        {
            std::vector<fs::path> files;
            if (!SafeDirectoryChain(root, stage, error) || !EnumerateOwnedFiles(stage, files, error, true))
                return false;
            std::error_code code;
            for (const auto& file : files)
            {
                fs::remove(file, code);
                if (code) return Fail(error, "Cannot remove stale reflection staging file: ", file);
            }
            fs::remove(stage, code);
            return !code || Fail(error, "Cannot remove stale reflection staging: ", stage);
        }
    }

    struct VansReflectionProbeBakeStorage::WriterLease
    {
#ifdef _WIN32
        HANDLE file = INVALID_HANDLE_VALUE;
        ~WriterLease() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }

        bool Acquire(const fs::path& path)
        {
            file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            BY_HANDLE_FILE_INFORMATION info{};
            if (file == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file, &info) ||
                (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                info.nNumberOfLinks != 1 || info.nFileSizeHigh != 0 || info.nFileSizeLow != 0)
                return false;
            FILE_DISPOSITION_INFO disposition{TRUE};
            return SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
        }
#else
        int file = -1;
        ~WriterLease() { if (file >= 0) close(file); }

        bool Acquire(const fs::path& path)
        {
            file = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
            struct stat info{};
            return file >= 0 && fstat(file, &info) == 0 && S_ISREG(info.st_mode) &&
                info.st_nlink == 1 && info.st_size == 0 && flock(file, LOCK_EX | LOCK_NB) == 0;
        }
#endif
    };

    Vans::VansIOError VansReflectionProbePartitionStorage::Locate(const Vans::VansDirectoryMount& mount,
        Vans::VansAssetGuid scene, Vans::VansAssetGuid partition, Vans::VansAssetGuid probe,
        Vans::VansContentLocator& locator)
    {
        return Vans::VansSceneResourceLoadContext::LocateReflectionProbeArtifact(mount, scene, partition,
            probe.IsValid() ? std::optional<VansAssetGuid>(probe) : std::nullopt, locator);
    }

    bool VansReflectionProbePartitionStorage::ReadManifest(const Vans::VansDirectoryMount& mount,
        Vans::VansAssetGuid scene, Vans::VansAssetGuid partition,
        VansReflectionProbePartitionManifest& result, std::string& error)
    {
        Vans::VansContentLocator locator;
        auto ioError = Locate(mount, scene, partition, {}, locator);
        std::string bytes;
        if (!ioError) ioError = Vans::VansReadAll(locator, bytes, VansReflectionProbePartitionManifest::MaxBytes);
        if (ioError) { error = ioError.Message(); return false; }
        return VansReflectionProbePartitionManifest::Decode(bytes, scene, partition, result, error);
    }

    bool VansReflectionProbePartitionStorage::CopyForPackage(const Vans::VansDirectoryMount& source,
        const fs::path& contentRoot, const Vans::VansSceneReflectionProbeConfig& config,
        uint64_t& copiedFiles, std::string& error)
    {
        for (const auto& partition : config.partitions)
        {
            if (!partition.enabled || std::none_of(partition.probes.begin(), partition.probes.end(),
                [](const auto& p) { return p.enabled; })) continue;
            VansReflectionProbePartitionManifest manifest;
            if (!ReadManifest(source, config.sceneGuid, partition.id, manifest, error))
            {
                error = "Reflection partition '" + partition.name + "' requires a complete bake: " + error;
                return false;
            }
            VansReflectionProbePartitionManifest packaged;
            packaged.sceneGuid = manifest.sceneGuid;
            packaged.partitionGuid = manifest.partitionGuid;
            for (const auto& probe : partition.probes)
            {
                if (!probe.enabled) continue;
                const auto* record = manifest.FindMatchingCapture(probe);
                if (!record)
                {
                    error = "Reflection partition '" + partition.name + "' must be rebaked for probe '" + probe.name + "'";
                    return false;
                }
                packaged.probes.push_back(*record);
            }
            const auto directory = VansDerivedArtifactLayout::ReflectionProbeAuthoringAssetSet(
                contentRoot / "Assets", config.sceneGuid, partition.id).path;
            std::error_code code;
            fs::create_directories(directory, code);
            if (code) return Fail(error, "Cannot create packaged reflection partition: ", directory);
            const auto write = [&](const fs::path& path, std::string_view bytes)
            {
                std::ofstream output(path, std::ios::binary | std::ios::trunc);
                output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                output.close();
                if (!output) return Fail(error, "Cannot write packaged reflection asset: ", path);
                ++copiedFiles;
                return true;
            };
            for (const auto& record : packaged.probes)
            {
                Vans::VansContentLocator locator;
                auto ioError = Locate(source, config.sceneGuid, partition.id, record.id, locator);
                std::string bytes;
                if (!ioError) ioError = Vans::VansReadAll(locator, bytes, record.bytes);
                if (ioError)
                {
                    error = "Cannot read reflection cube " + record.id.ToString() + ": " + ioError.Message();
                    return false;
                }
                VansReflectionProbeCacheView view;
                if (!VansReflectionProbePartitionManifest::InspectCube(record, bytes, view, error) ||
                    !write(directory / VansDerivedArtifactLayout::ReflectionProbeCubeName(record.id), bytes)) return false;
            }
            std::string bytes;
            if (!packaged.Encode(bytes, error) ||
                !write(directory / VansDerivedArtifactLayout::ReflectionProbeManifestName, bytes)) return false;
        }
        return true;
    }

    VansReflectionProbeBakeStorage::VansReflectionProbeBakeStorage() = default;

    VansReflectionProbeBakeStorage::~VansReflectionProbeBakeStorage()
    {
        if (m_Stage.empty()) return;
        std::string error;
        RemoveStaging(m_ProjectRoot, m_Stage, error);
    }

    bool VansReflectionProbeBakeStorage::Prepare(const fs::path& projectRoot,
        VansReflectionProbePartitionManifest manifest, std::string& error)
    {
        if (m_WriterLease || projectRoot.empty() || manifest.probes.empty())
        { error = "Invalid reflection bake request"; return false; }
        std::uintmax_t requiredBytes = 0;
        {
            auto verified = manifest;
            for (auto& probe : verified.probes) probe.checksum.assign(64, '0');
            std::string validation;
            if (!verified.Encode(validation, error)) return false;
            requiredBytes = validation.size();
            for (const auto& probe : verified.probes) requiredBytes += probe.bytes;
        }
        std::error_code code;
        const auto root = fs::canonical(projectRoot, code);
        if (code) return Fail(error, "Cannot resolve project root: ", projectRoot);
        const auto target = VansDerivedArtifactLayout::ReflectionProbeAuthoringAssetSet(
            root / "Assets", manifest.sceneGuid, manifest.partitionGuid);
        if (!target) { error = "Invalid reflection partition identity"; return false; }
        std::vector<fs::path> files;
        if (!SafeDirectoryChain(root, target.path, error) || !EnumerateOwnedFiles(target.path, files, error))
            return false;

        const auto stageParent = root / "Library" / "ReflectionProbeBake";
        if (!SafeDirectoryChain(root, stageParent, error)) return false;
        fs::create_directories(stageParent, code);
        if (code) return Fail(error, "Cannot create reflection staging root: ", stageParent);
        // Serial authoring keeps at most one unpublished partition per project.
        const auto stage = stageParent / "stage";
        const auto lockPath = stageParent / "writer.lock";
        auto lease = std::make_unique<WriterLease>();
        if (!lease->Acquire(lockPath)) return Fail(error, "Cannot acquire reflection bake writer: ", lockPath);
        if (!RemoveStaging(root, stage, error) || !CheckStagingSpace(stageParent, requiredBytes, error)) return false;
        fs::create_directories(target.path.parent_path(), code);
        if (code) return Fail(error, "Cannot create reflection partition root: ", target.path.parent_path());
        if (!fs::create_directory(stage, code) || code) return Fail(error, "Cannot create reflection staging: ", stage);
        m_WriterLease = std::move(lease);
        m_ProjectRoot = root;
        m_Target = target.path;
        m_Stage = stage;
        m_Manifest = std::move(manifest);
        m_RequiredStagingBytes = requiredBytes;
        return true;
    }

    bool VansReflectionProbeBakeStorage::DeletePrevious(std::string& error)
    {
        if (m_Stage.empty() || m_DeletionCommitted)
        { error = "Reflection bake has no prepared deletion"; return false; }
        std::vector<fs::path> files;
        if (!SafeDirectoryChain(m_ProjectRoot, m_Target, error) || !EnumerateOwnedFiles(m_Target, files, error))
            return false;
        if (!SafeDirectoryChain(m_ProjectRoot, m_Stage, error) ||
            !CheckStagingSpace(m_Stage, m_RequiredStagingBytes, error)) return false;
        const auto manifest = m_Target / VansDerivedArtifactLayout::ReflectionProbeManifestName;
        std::error_code code;
        fs::remove(manifest, code);
        if (code) return Fail(error, "Cannot remove old reflection manifest: ", manifest);
        m_DeletionCommitted = true;
        for (const auto& file : files)
        {
            if (file == manifest) continue;
            if (!fs::remove(file, code) || code) return Fail(error, "Cannot remove old reflection cube: ", file);
        }
        fs::remove(m_Target, code);
        return !code || Fail(error, "Cannot remove old reflection partition: ", m_Target);
    }

    bool VansReflectionProbeBakeStorage::StageCube(Vans::VansAssetGuid probe, const std::string& dds, std::string& error)
    {
        auto item = std::find_if(m_Manifest.probes.begin(), m_Manifest.probes.end(),
            [&](const auto& entry) { return entry.id == probe; });
        if (!m_DeletionCommitted || m_Stage.empty() || item == m_Manifest.probes.end() || !item->checksum.empty())
        { error = "Reflection cube is outside its active bake"; return false; }
        VansReflectionProbeCacheView decoded;
        if (!VansReflectionProbeCache::Inspect(dds, decoded, error) ||
            decoded.resolution != item->resolution || decoded.mipCount != item->mipCount)
        { error = "Reflection cube does not match its frozen capture: " + probe.ToString(); return false; }
        const auto checksum = VansReflectionProbePartitionManifest::ContentDigest(dds);
        if (checksum.empty()) { error = "Reflection cube checksum failed"; return false; }
        Vans::VansScopedIOContext context(Vans::VansIODomain::Derived, "ReflectionBake.StageCube");
        if (!Vans::VansFileStorage::WriteAtomicBytes(
            m_Stage / VansDerivedArtifactLayout::ReflectionProbeCubeName(probe), dds, error)) return false;
        item->bytes = dds.size();
        item->checksum = checksum;
        return true;
    }

    bool VansReflectionProbeBakeStorage::Commit(std::string& error)
    {
        if (m_Stage.empty() || !m_DeletionCommitted)
        { error = "Reflection bake did not start"; return false; }
        std::string manifest;
        if (!m_Manifest.Encode(manifest, error) || !SafeDirectoryChain(m_ProjectRoot, m_Target, error)) return false;
        Vans::VansScopedIOContext context(Vans::VansIODomain::Derived, "ReflectionBake.Commit");
        if (!Vans::VansFileStorage::WriteAtomicBytes(
            m_Stage / VansDerivedArtifactLayout::ReflectionProbeManifestName, manifest, error)) return false;
        std::error_code code;
        if (fs::exists(m_Target, code) || code) return Fail(error, "Reflection output changed before publication: ", m_Target);
        fs::rename(m_Stage, m_Target, code);
        if (code) return Fail(error, "Cannot publish reflection partition: ", m_Target);
        m_Stage.clear();
        return true;
    }
}
