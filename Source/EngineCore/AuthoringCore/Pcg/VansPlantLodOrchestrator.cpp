#include "VansPlantLodOrchestrator.h"
#include "VansPlantBillboardBuilder.h"

#include "../../AssetCore/VansAssetDatabase.h"

namespace Vans
{
bool VansPlantLodOrchestrator::Build(VansAssetDatabase& database,
    const VansPlantTypeAsset& source,
    VansModelLodBuildMode mode,
    VansPlantTypeAsset& result,
    std::vector<VansPlantLodVariantSummary>& summaries,
    std::string& error)
{
    error.clear();
    summaries.clear();
    VansPlantTypeAsset candidate=source;
    for(auto& variant:candidate.variants)
    {
        if(variant.geometry!=VansPlantGeometry::Mesh||variant.parts.empty())continue;
        std::vector<VansModelLodSourcePart> parts;
        parts.reserve(variant.parts.size());
        for(const auto& part:variant.parts)
        {
            if(!part.mesh.IsValid()||!part.material.IsValid())
            {
                error=variant.name+": Every model LOD part requires valid model and material references.";
                return false;
            }
            parts.push_back({part.mesh,part.material,part.submesh,
                part.kind==VansPlantPartKind::Leaves||source.category==VansPlantCategory::Grass});
        }
        VansModelLodAsset built;
        if(!VansModelLodBuilder::Build(
            database,parts,variant.lodSettings,mode,VansModelLodGeometryPurpose::Static,built,error))
        {
            error=variant.name+": "+error;
            return false;
        }
        variant.lod=std::move(built);
        if(source.category==VansPlantCategory::Tree)
        {
            // GI 明确申请静态、保留材质 Alpha 的网格用途；不捕获 LOD0 风网格或阴影代理。
            // 当前与主视图静态 Mesh 共用同一内容寻址资源，引用关系仍按用途分别持有。
            variant.giProxy=variant.lod;
            VansPlantBillboardAsset billboard;
            if(!VansPlantBillboardBuilder::Build(database,variant,mode,billboard,error))
            {error=variant.name+": "+error;return false;}
            variant.billboard=std::move(billboard);
            // An independent static caster, never a fourth main-view LOD or a camera card.
            const VansModelLodSettings shadowSettings{{.03f},.08f};
            if(!VansModelLodBuilder::Build(database,parts,shadowSettings,mode,VansModelLodGeometryPurpose::Static,variant.shadowProxy,error))
            {error=variant.name+": shadow proxy: "+error;return false;}
        }
        VansPlantLodVariantSummary summary;
        summary.variantId=variant.id;
        summary.buildKey=variant.lod.buildKey;
        for(const auto& level:variant.lod.levels)
        {
            std::uint64_t triangles=0;
            for(const auto& part:level.parts)triangles+=part.triangleCount;
            summary.triangleCounts.push_back(triangles);
        }
        if(source.category==VansPlantCategory::Tree)summary.triangleCounts.push_back(2);
        summaries.push_back(std::move(summary));
    }
    result=std::move(candidate);
    return true;
}
}
