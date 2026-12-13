#pragma once
#include "../PostProcessCore/VansPostProcessCompositor.h"
#include "../AssetCore/VansAssetGuid.h"
#include <optional>

namespace Vans
{
struct VansSerializedValue;
struct VansScenePostProcessVolumeConfig
{
    VansGraphics::VansPostProcessVolumeGeometry geometry;
    std::optional<VansAssetGuid> profile;
    std::vector<std::size_t> overrideFields;
    std::int32_t priority=0;
    bool enabled=true;
    bool cameraScope=false;
    std::string focusTargetEntityGuid;
};
bool VansReadPostProcessVolumeData(const VansSerializedValue& data,
    VansScenePostProcessVolumeConfig& result,std::string& error);
VansSerializedValue VansDefaultPostProcessVolumeData();
}
