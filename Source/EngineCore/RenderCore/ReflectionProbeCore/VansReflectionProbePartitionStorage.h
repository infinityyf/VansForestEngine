#pragma once

#include "VansReflectionProbePartitionManifest.h"
#include "../../IOCore/VansReadFile.h"
#include <cstdint>
#include <memory>

namespace Vans { struct VansSceneReflectionProbeConfig; }

namespace VansGraphics
{
    // 文件读取只走 VFS。写入由一次明确的 Editor 分区任务持有。
    class VansReflectionProbePartitionStorage
    {
    public:
        static Vans::VansIOError Locate(const Vans::VansDirectoryMount& mount, Vans::VansAssetGuid scene,
            Vans::VansAssetGuid partition, Vans::VansAssetGuid probe, Vans::VansContentLocator& locator);
        static bool ReadManifest(const Vans::VansDirectoryMount& mount, Vans::VansAssetGuid scene,
            Vans::VansAssetGuid partition, VansReflectionProbePartitionManifest& result, std::string& error);
        static bool CopyForPackage(const Vans::VansDirectoryMount& source, const std::filesystem::path& contentRoot,
            const Vans::VansSceneReflectionProbeConfig& config, uint64_t& copiedFiles, std::string& error);
    };

    class VansReflectionProbeBakeStorage
    {
    public:
        VansReflectionProbeBakeStorage();
        VansReflectionProbeBakeStorage(const VansReflectionProbeBakeStorage&) = delete;
        VansReflectionProbeBakeStorage& operator=(const VansReflectionProbeBakeStorage&) = delete;
        ~VansReflectionProbeBakeStorage();

        bool Prepare(const std::filesystem::path& projectRoot, VansReflectionProbePartitionManifest manifest, std::string& error);
        bool DeletePrevious(std::string& error);
        bool StageCube(Vans::VansAssetGuid probe, const std::string& dds, std::string& error);
        bool Commit(std::string& error);
        const std::filesystem::path& Target() const { return m_Target; }
        bool DeletionCommitted() const { return m_DeletionCommitted; }

    private:
        struct WriterLease;
        std::unique_ptr<WriterLease> m_WriterLease;
        std::filesystem::path m_ProjectRoot;
        std::filesystem::path m_Target;
        std::filesystem::path m_Stage;
        VansReflectionProbePartitionManifest m_Manifest;
        std::uintmax_t m_RequiredStagingBytes = 0;
        bool m_DeletionCommitted = false;
    };
}
