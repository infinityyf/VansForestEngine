#pragma once

#include "VansReflectionProbeCache.h"
#include "../../SceneCore/VansSceneReflectionProbeConfig.h"

#include <array>

namespace VansGraphics
{
    struct VansBakedReflectionProbe
    {
        Vans::VansAssetGuid id;
        std::array<float, 3> capturePosition{};
        float nearPlane = 0.1f;
        float farPlane = Vans::DefaultReflectionProbeCaptureFar;
        uint32_t cullingMask = 0xffffffffu;
        uint32_t resolution = 0;
        uint32_t mipCount = 0;
        uint32_t specularSamples = 128;
        uint64_t bytes = 0;
        std::string checksum;
    };

    // 持久烘焙快照。文件名从 ID 导出，GPU 页和层只存在于运行时。
    struct VansReflectionProbePartitionManifest
    {
        static constexpr std::size_t MaxBytes = 4 * 1024 * 1024;

        Vans::VansAssetGuid sceneGuid;
        Vans::VansAssetGuid partitionGuid;
        std::vector<VansBakedReflectionProbe> probes;

        bool Encode(std::string& bytes, std::string& error) const;
        static bool Decode(std::string_view bytes, Vans::VansAssetGuid sceneGuid, Vans::VansAssetGuid partitionGuid,
            VansReflectionProbePartitionManifest& result, std::string& error);
        static bool InspectCube(const VansBakedReflectionProbe& probe, std::string_view bytes,
            VansReflectionProbeCacheView& result, std::string& error);
        static std::string ContentDigest(std::string_view bytes);
        const VansBakedReflectionProbe* FindMatchingCapture(const Vans::VansSceneReflectionProbeDescConfig& probe) const;
    };
}
