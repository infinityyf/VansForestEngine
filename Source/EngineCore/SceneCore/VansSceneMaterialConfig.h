#pragma once

#include "../AssetCore/VansMaterialAuthoringAsset.h"
#include "../AssetCore/VansShaderAuthoringAsset.h"
#include <memory>

namespace Vans
{
struct VansSceneMaterialConfig
{
    VansAssetGuid guid;
    VansAssetGuid shaderGuid;
    std::shared_ptr<const VansShaderAuthoringAsset> definition;
    VansMaterialValues values;
};

using VansSceneMaterialConfigs = std::vector<VansSceneMaterialConfig>;
}
