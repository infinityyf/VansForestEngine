#pragma once
#include "../ModelLod/VansModelLodBuilder.h"
#include "../../PcgCore/VansPlantTypeAsset.h"

namespace Vans
{
class VansAssetDatabase;
// Offline, deterministic PBR attribute rasterisation. Never modifies a live view,
// weather, exposure or GI; shared by Editor authoring and ForestAssetTool.
class VansPlantBillboardBuilder
{
public:
    static bool Build(VansAssetDatabase& database,const VansPlantVariant& source,
        VansModelLodBuildMode mode,VansPlantBillboardAsset& result,std::string& error);
    static bool PreviewVertexAO(VansAssetDatabase& database,const VansPlantVariant& source,
        const std::filesystem::path& output,float strength,std::string& error);
};
}
