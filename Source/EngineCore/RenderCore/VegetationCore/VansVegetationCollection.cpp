#include "../VulkanCore/VansTexture.h"
#include "VansVegetationCollection.h"
#include <numeric>
#include "VansVegetationTileStreaming.h"
#include "../../PcgCore/VansPcgResourcePlan.h"
#include "../ShadowCore/VansWorldShadowCache.h"
#include "VansVegetationSystem.h"
#include "../VansScene.h"
#include "../VansMaterial.h"
#include "../GICore/VansGIVoxelSource.h"
#include "../GICore/VansGIWorldData.h"
#include "../VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansMesh.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include "../../PcgCore/VansPcgRuntimePolicy.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <stdexcept>
#include <limits>
#include <unordered_set>
namespace VansGraphics
{
VansVegetationCollection::VansVegetationCollection(std::shared_ptr<const Vans::VansPcgResourcePlan> resources)
    :m_RecipeResources(std::move(resources)),m_TileStreaming(std::make_unique<VansVegetationTileStreaming>()){}
VansVegetationCollection::~VansVegetationCollection()
{
    const auto data=m_TileStreaming->Snapshot();
    if(data.storedBytes || data.failures)
        VANS_LOG("[GrassTileStream] storedBytes="<<data.storedBytes<<" memoryBackingBytes="<<data.memoryBackingBytes
            <<" readBytes="<<data.readBytes<<" barrierReadBytes="<<data.barrierReadBytes<<" requests="<<data.requests<<" completed="<<data.completed
            <<" cancelled="<<data.cancelled<<" failures="<<data.failures<<" lateTiles="<<m_LateGrassTiles);
}
namespace
{
glm::mat4 PlacementMatrix(const std::array<float,3>& position,
    const std::array<float,4>& rotation, const std::array<float,3>& scale)
{
    return glm::translate(glm::mat4(1), glm::vec3(position[0],position[1],position[2])) *
        glm::mat4_cast(glm::quat(rotation[3],rotation[0],rotation[1],rotation[2])) *
        glm::scale(glm::mat4(1), glm::vec3(scale[0],scale[1],scale[2]));
}
std::string VoxelSourceKey(const Vans::VansPcgBatchKey& key)
{
    auto field=[](const std::string& value){return std::to_string(value.size())+":"+value+"/";};
    return "pcg/"+field(key.region)+field(key.layer)+field(key.variant)+std::to_string(key.x)+"/"+std::to_string(key.z);
}
float GiAdmissionDistance(const Vans::VansPlantRenderSettings& render,bool retained=false)
{
    if(!render.giEnabled)return 0;
    const float factor=retained?1.f+render.lodHysteresis:1.f-render.lodHysteresis;
    float distance=render.lodDistances.at(1)*factor;
    if(render.cullingEnabled && render.maximumRenderDistance>0)distance=std::min(distance,render.maximumRenderDistance);
    return distance;
}
GIVoxelSource CaptureVoxelSource(VansScene& scene,const Vans::VansPcgBatchSource& source,
    const std::optional<glm::vec3>& camera,std::vector<size_t>& selectedMembers,
    const std::vector<size_t>* previousMembers=nullptr,const GIWorldBounds* bakeBounds=nullptr,
    bool allInstances=false)
{
    GIVoxelSource result;result.key=VoxelSourceKey(source.key);result.modelIdentity=source.plant;
    if((!camera && !bakeBounds && !allInstances) || !source.plant->render.giEnabled)return result;
    const auto variant=std::find_if(source.plant->variants.begin(),source.plant->variants.end(),[&](const auto& v){return v.id==source.key.variant;});
    if(variant==source.plant->variants.end())throw std::invalid_argument("GI vegetation variant is unavailable.");
    const auto& render=source.plant->render;
    const float admission=GiAdmissionDistance(render);
    const float retention=previousMembers?std::max(admission,GiAdmissionDistance(render,true)):admission;
    const float admissionSquared=admission*admission,retentionSquared=retention*retention;
    size_t retainedIndex=0;
    const auto variantTransform=PlacementMatrix(variant->offset,variant->rotation,variant->scale);
    const auto points=source.points.Read();
    for(size_t index=0;index<points->size();++index)
    {
        const auto& point=points->at(index);
        const bool retained=previousMembers && retainedIndex<previousMembers->size() &&
            (*previousMembers)[retainedIndex]==index;
        if(retained)++retainedIndex;
        const float distanceSquared=retained?retentionSquared:admissionSquared;
        const auto rotation=glm::quat(point.rotation[3],point.rotation[0],point.rotation[1],point.rotation[2]);
        const auto root=glm::vec3(point.position[0],point.position[1],point.position[2])+rotation*
            (glm::vec3(point.scale[0],point.scale[1],point.scale[2])*glm::vec3(variantTransform[3]));
        if (bakeBounds)
        {
            if (glm::any(glm::lessThan(root, bakeBounds->minimum)) || glm::any(glm::greaterThan(root, bakeBounds->maximum)))
                continue;
        }
        else if (!allInstances)
        {
            const auto delta=root-*camera;
            if(glm::dot(delta,delta)>distanceSquared)continue;
        }
        // Previously admitted points in this immutable source have already
        // passed the transform validity test.
        if(!retained)
        {
            const auto transform=PlacementMatrix(point.position,point.rotation,point.scale)*variantTransform;
            if(std::abs(glm::determinant(glm::mat3(transform)))<1.e-10f)continue;
            if(!previousMembers)result.instances.push_back(transform);
        }
        selectedMembers.push_back(index);
    }
    // Material and geometry capture follows the membership test. The full batch is only used for the load-time proxy.
    if(selectedMembers.empty() || (previousMembers && *previousMembers==selectedMembers))return result;
    if(previousMembers)
    {
        result.instances.reserve(selectedMembers.size());
        for(const auto index:selectedMembers)
        {
            const auto& point=points->at(index);
            result.instances.push_back(PlacementMatrix(point.position,point.rotation,point.scale)*variantTransform);
        }
    }
    if(variant->giProxy.levels.size()!=1)throw std::invalid_argument("Near GI proxy has not been baked.");
    for(const auto& part:variant->giProxy.levels.front().parts)
    {
        if(part.sourcePart>=variant->parts.size())throw std::invalid_argument("Near GI proxy source part is invalid.");
        auto* mesh=static_cast<VansMesh*>(scene.FindMeshAsset(part.model.ToString()));
        auto* material=dynamic_cast<VansPBRMaterial*>(static_cast<VansMaterial*>(scene.FindMaterialAsset(part.material.ToString())));
        if(!mesh || !material)
        {result.parts.clear();result.instances.clear();result.availability=GIVoxelSourceAvailability::TemporarilyUnavailable;return result;}
        result.parts.push_back({mesh,material,part.submesh,variant->parts[part.sourcePart].kind==Vans::VansPlantPartKind::Leaves});
    }
    return result;
}
struct VegetationBatch
{
    std::shared_ptr<const Vans::VansPlantTypeAsset> plant;
    float bladeWidth = 0;
    std::vector<GrassRenderConfig> grassParts;
    std::vector<TreePartConfig> treeParts;
    std::vector<GrassInstance> grass;
    std::vector<TreeInstanceGPU> trees;
};
void ResolveParts(VansScene& scene, const Vans::VansPlantVariant& variant, VegetationBatch& batch)
{
    for (const auto& part : variant.parts)
    {
        if (!part.material.IsValid())
            throw std::invalid_argument("PCG part requires an explicit material asset: " + part.id);
        auto* material = static_cast<VansMaterial*>(scene.FindMaterialAsset(part.material.ToString()));
        if (!material) throw std::invalid_argument("PCG material was not preloaded: " + part.material.ToString());
        std::vector<VansMesh*> meshes;
        const bool procedural = variant.geometry == Vans::VansPlantGeometry::ProceduralBlade;
        if (procedural) meshes.push_back(nullptr);
        else
        {
            auto* mesh = static_cast<VansMesh*>(scene.FindMeshAsset(part.mesh.ToString()));
            if (batch.plant->category == Vans::VansPlantCategory::Grass)
                if (auto* cpuMesh=static_cast<VansMesh*>(scene.FindMeshAsset("pcg-cpu/"+part.mesh.ToString()))) mesh=cpuMesh;
            if (!mesh) throw std::invalid_argument("PCG model was not preloaded: " + part.mesh.ToString());
            if (mesh->m_IsMultiMesh)
            {
                for (size_t i=0; i<mesh->m_SubMeshes.size(); ++i)
                    if (part.submesh < 0 || i == static_cast<size_t>(part.submesh)) meshes.push_back(mesh->m_SubMeshes[i]);
            }
            else if (part.submesh <= 0) meshes.push_back(mesh);
            if (meshes.empty()) throw std::invalid_argument("PCG part has no selected submesh: " + part.id);
        }
        for (auto* mesh : meshes)
        {
            if (!procedural && (!mesh || mesh->GetIndexCount() == 0))
                throw std::invalid_argument("PCG part has no drawable geometry: " + part.id);
            if (batch.plant->category == Vans::VansPlantCategory::Grass)
            {
                if (material->m_MaterialType != VansMaterialType::VAN_GRASS)
                    throw std::invalid_argument("PCG grass part requires a Grass material: " + part.id);
                if (!material->GetPassShader(VansPass::GBUFFER))
                    throw std::invalid_argument("PCG grass material has no GBuffer shader: " + part.material.ToString());
                batch.grassParts.push_back({mesh,material,procedural});
            }
            else
            {
                const auto kind = part.kind == Vans::VansPlantPartKind::Trunk ? TreePartType::Trunk :
                    part.kind == Vans::VansPlantPartKind::Leaves ? TreePartType::Leaves : TreePartType::Custom;
                batch.treeParts.push_back({mesh,material,kind});
            }
        }
    }
}

void ResolveLodParts(VansScene& scene, const Vans::VansPlantVariant& variant,
    const Vans::VansModelLodLevel& level, VegetationBatch& batch)
{
    Vans::VansPlantVariant selected = variant;
    selected.parts.clear();
    for (const auto& sourcePart : level.parts)
    {
        if (sourcePart.sourcePart >= variant.parts.size())
            throw std::invalid_argument("Invalid plant LOD source part.");
        auto part = variant.parts[sourcePart.sourcePart];
        part.mesh = sourcePart.model;
        part.material = sourcePart.material;
        part.submesh = sourcePart.submesh;
        selected.parts.push_back(std::move(part));
    }
    ResolveParts(scene, selected, batch);
}
}

namespace
{
Vans::VansPcgBounds BatchRootBounds(const Vans::VansPcgBatchSource& source)
{
    const auto variant=std::find_if(source.plant->variants.begin(),source.plant->variants.end(),
        [&](const auto& item){return item.id==source.key.variant;});
    if (variant==source.plant->variants.end() || source.points.empty())
        throw std::invalid_argument("PCG batch requires a model variant and points.");
    const float limit=std::numeric_limits<float>::max();
    Vans::VansPcgBounds roots{{limit,limit},{-limit,-limit}};
    for (const auto& point:source.points) {
        const glm::vec3 offset=glm::quat(point.rotation[3],point.rotation[0],point.rotation[1],point.rotation[2]) *
            (glm::vec3(point.scale[0],point.scale[1],point.scale[2]) * glm::vec3(variant->offset[0],variant->offset[1],variant->offset[2]));
        const float x=point.position[0]+offset.x,z=point.position[2]+offset.z;
        roots.min[0]=std::min(roots.min[0],x);roots.max[0]=std::max(roots.max[0],x);
        roots.min[1]=std::min(roots.min[1],z);roots.max[1]=std::max(roots.max[1],z);
    }
    return roots;
}
const Vans::VansPlantVariant& FindVariant(const Vans::VansPcgBatchSource& source)
{
    const auto found = std::find_if(source.plant->variants.begin(), source.plant->variants.end(),
        [&](const auto& variant) { return variant.id == source.key.variant; });
    if (found == source.plant->variants.end())
        throw std::invalid_argument("PCG model variant is unavailable.");
    return *found;
}
}

GrassInstance VansVegetationCollection::MakeGrassInstance(const Vans::VansPcgBatchSource& source,
    const Vans::VansPlantVariant& variant, const Vans::VansPcgPoint& point)
{
    GrassInstance result;
    result.modelMatrix = PlacementMatrix(point.position, point.rotation, point.scale) *
        PlacementMatrix(variant.offset, variant.rotation, variant.scale);
    const auto& model = result.modelMatrix;
    const float extent = std::sqrt(glm::dot(glm::vec3(model[0]), glm::vec3(model[0])) +
        glm::dot(glm::vec3(model[1]), glm::vec3(model[1])) + glm::dot(glm::vec3(model[2]), glm::vec3(model[2])));
    result.randomSeed = static_cast<uint32_t>(point.id ^ (point.id >> 32));
    result.boundsRadius = (std::max(variant.cullingRadius, source.plant->grass.bladeHeight) +
        source.plant->grass.scatterRadiusMax) * extent;
    return result;
}

std::vector<GrassRenderConfig> VansVegetationCollection::ResolveGrassGeometry(VansScene& scene,
    const std::shared_ptr<const Vans::VansPlantTypeAsset>& plant, const Vans::VansPlantVariant& variant)
{
    VegetationBatch batch;
    batch.plant = plant;
    ResolveParts(scene, variant, batch);
    if (variant.geometry != Vans::VansPlantGeometry::Mesh) return std::move(batch.grassParts);
    const auto originalCount = batch.grassParts.size();
    for (size_t level = 0; level < variant.lod.levels.size(); ++level)
    {
        const auto first = batch.grassParts.size();
        ResolveLodParts(scene, variant, variant.lod.levels[level], batch);
        if (batch.grassParts.size() - first != originalCount)
            throw std::invalid_argument("Grass LOD submeshes must match their original skinning sources.");
        for (size_t i = first; i < batch.grassParts.size(); ++i)
        {
            batch.grassParts[i].lod = uint32_t(level + 1);
            batch.grassParts[i].skinningSource = batch.grassParts[i - first].mesh;
        }
    }
    return std::move(batch.grassParts);
}

namespace
{
VansRenderAABB GrassCellBounds(const Vans::VansPcgBatchSource& source)
{
    const auto& variant = FindVariant(source);
    VansRenderAABB result;
    for (const auto& point : source.points)
    {
        const auto instance = VansVegetationCollection::MakeGrassInstance(source, variant, point);
        const glm::vec3 center(instance.modelMatrix[3]);
        if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
            !std::isfinite(instance.boundsRadius) || instance.boundsRadius < 0) return {};
        const glm::vec3 extent(instance.boundsRadius + 0.01f);
        result.min = glm::min(result.min, center - extent);
        result.max = glm::max(result.max, center + extent);
    }
    return result;
}
std::shared_ptr<VansVegetationSystem> CreateBatch(VansScene& scene,VansVKDevice& resourceDevice,
    const Vans::VansPcgBatchSource& source, std::vector<GrassInstance> grassInstances,
    std::vector<GrassInstanceRange> grassRanges)
{
    const auto device=resourceDevice.GetLogicDevice();
    VegetationBatch batch;
    batch.plant=source.plant;
    const auto variant=std::find_if(batch.plant->variants.begin(),batch.plant->variants.end(),
        [&](const auto& item){return item.id==source.key.variant;});
    if (variant==batch.plant->variants.end()) throw std::invalid_argument("PCG model variant is unavailable.");
    batch.bladeWidth=variant->bladeWidth;
    batch.grass = std::move(grassInstances);
    if (batch.plant->category == Vans::VansPlantCategory::Grass)
        batch.grassParts = VansVegetationCollection::ResolveGrassGeometry(scene, batch.plant, *variant);
    else
        ResolveParts(scene,*variant,batch);
    const auto appendDerived=[&](const Vans::VansModelLodLevel& level) {
        ResolveLodParts(scene, *variant, level, batch);
    };
    if(batch.plant->category==Vans::VansPlantCategory::Tree && variant->geometry==Vans::VansPlantGeometry::Mesh)
    for(size_t level=0;level<variant->lod.levels.size();++level) {
        const auto treeFirst=batch.treeParts.size();
        appendDerived(variant->lod.levels[level]);
        for(size_t i=treeFirst;i<batch.treeParts.size();++i) {
            batch.treeParts[i].lod=uint32_t(level+1);batch.treeParts[i].purpose=TreeDrawPurpose::MainOnly;
        }
    }
    Vans::VansPlantTreeRuntimeBounds treeBounds;
    if(batch.plant->category==Vans::VansPlantCategory::Tree) {
        std::string boundsError;
        if(!Vans::ResolvePlantTreeRuntimeBounds(*variant,treeBounds,boundsError))throw std::invalid_argument("Tree variant "+boundsError+'.');
        if(variant->shadowProxy.levels.size()!=1)throw std::invalid_argument("Tree static shadow proxy has not been baked.");
        const auto first=batch.treeParts.size();appendDerived(variant->shadowProxy.levels[0]);
        for(size_t i=first;i<batch.treeParts.size();++i) {
            batch.treeParts[i].lod=1;batch.treeParts[i].purpose=TreeDrawPurpose::ShadowOnly;
        }
        if(!variant->billboard)throw std::invalid_argument("Tree LOD2 billboard has not been baked.");
        const auto& billboard=*variant->billboard;
        auto* mesh=static_cast<VansMesh*>(scene.FindMeshAsset(billboard.model.ToString()));
        auto* material=static_cast<VansMaterial*>(scene.FindMaterialAsset(billboard.material.ToString()));
        if(!mesh||!material)throw std::invalid_argument("Tree LOD2 billboard was not preloaded.");
        const auto& a=billboard.anchorRadius;const auto& l=billboard.layout;
        batch.treeParts.push_back({mesh,material,TreePartType::Billboard,2,
            {a[0],a[1],a[2],a[3]},{float(l[0]),float(l[1]),float(l[2]),float(l[3])},TreeDrawPurpose::MainOnly});
        auto& part=batch.treeParts.back();
        part.visibilityPositive=static_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(billboard.visibilityPositive.ToString()));
        part.visibilityNegative=static_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(billboard.visibilityNegative.ToString()));
        if(!part.visibilityPositive||!part.visibilityNegative)throw std::invalid_argument("Tree billboard directional visibility was not preloaded.");
    }
    if(batch.plant->category==Vans::VansPlantCategory::Tree)source.points.SetResident(true);
    if (batch.plant->category == Vans::VansPlantCategory::Tree)
    for (const auto& point : source.points)
    {
        const glm::mat4 model=PlacementMatrix(point.position,point.rotation,point.scale) *
            PlacementMatrix(variant->offset,variant->rotation,variant->scale);
        const uint32_t seed=static_cast<uint32_t>(point.id^(point.id>>32));
        {
            TreeInstanceGPU instance;
            instance.modelMatrix=model;instance.randomSeed=seed;
            const glm::vec3 center(treeBounds.center[0],treeBounds.center[1],treeBounds.center[2]);
            // Wind-expanded LOD0 and static LODs have independent conservative bounds.
            const auto& capture=variant->billboard->anchorRadius;
            const glm::vec3 staticCenter(capture[0],capture[1],capture[2]);
            // Conservative flat root alignment includes the atlas angular hysteresis margin.
            const float staticRadius=capture[3]+.60f*glm::length(staticCenter);
            // A^T A 最大绝对行和给出保守伸缩界；均匀缩放时不会额外膨胀 sqrt(3)。
            float maxScaleSquared=0;
            for(int i=0;i<3;++i){float row=0;for(int j=0;j<3;++j)row+=std::abs(glm::dot(glm::vec3(model[i]),glm::vec3(model[j])));maxScaleSquared=std::max(maxScaleSquared,row);}
            instance.boundsSphere=glm::vec4(glm::vec3(model*glm::vec4(center,1)),treeBounds.radius*std::sqrt(maxScaleSquared));
            instance.staticBoundsSphere=glm::vec4(glm::vec3(model*glm::vec4(staticCenter,1)),staticRadius*std::sqrt(maxScaleSquared));
            batch.trees.push_back(instance);
        }
    }
    auto result=std::shared_ptr<VansVegetationSystem>(new VansVegetationSystem(),
        [device](VansVegetationSystem* system){system->Cleanup(device);delete system;});
    auto& system=*result;
    const auto& plant = *batch.plant;
    const auto& grass = plant.grass;
    system.SetRenderConfigs(batch.grassParts);
    system.SetTreeParts(batch.treeParts);
    system.SetTreeMaximumRenderDistance(batch.plant->render.maximumRenderDistance);
    if(variant->billboard)system.SetTreeBillboardRadiusRatio(variant->billboard->anchorRadius[3]/
        (variant->billboard->anchorRadius[3]+.60f*glm::length(glm::vec3(variant->billboard->anchorRadius[0],variant->billboard->anchorRadius[1],variant->billboard->anchorRadius[2]))));
    system.SetTreeLodSettings(plant.render.lodDistances,plant.render.lodHysteresis);
    system.SetRenderOptions(plant.render.cullingEnabled,plant.render.cullDistance,plant.render.castShadows);
    system.SetBladeHeight(grass.bladeHeight);
    system.SetBladeWidth(batch.bladeWidth);
    system.SetRestLeanDeviation(grass.leanDeviation);
    system.SetSubBladeParams(grass.subBladeCount,grass.scatterRadiusMin,grass.scatterRadiusMax);
    system.SetRestShape(grass.restTipBendDegrees,grass.restRootBendDegrees,grass.scatterSeed);
    system.SetSubBladeLodDistances(grass.subBladeLodMidDistance,grass.subBladeLodFarDistance);
    system.SetSimParams(grass.stiffness,grass.damping,grass.softness,grass.simulationFullDistance,grass.simulationFadeDistance);
    if (plant.render.hizEnabled)
    {
        if (auto* hzb = resourceDevice.GetOcclusionDepthPyramid())
            system.SetHiZDepth(hzb->GetImageView(),hzb->GetSampler(),
                resourceDevice.GetDepthPyramidMipCount(),plant.render.hizBias);
    }

    system.Init(device,std::move(batch.grass),std::move(batch.trees),grass.boneCount,std::move(grassRanges));
    if (scene.GetGlobalDescriptorSet()!=VK_NULL_HANDLE)
    {
        system.SetGlobalDescriptorSet(scene.GetGlobalDescriptorSetLayout(),scene.GetGlobalDescriptorSet());
        for (const auto& part : system.GetRenderConfigsGPU())
        {
            auto* material=static_cast<VansGrassMaterial*>(part.material);
            if (material && material->m_GrassOwnedLayout==VK_NULL_HANDLE) material->BuildGrassTextureDescriptors();
        }
    }
    return result;
}
}
VansVegetationCollection::TreeSources VansVegetationCollection::GroupTreeBatches(const CellSources& cells)
{
    std::map<TreeBatchKey,std::vector<Vans::VansPcgPointPage>> grouped;
    for(const auto& cell:cells) {
        const auto& source=cell.second;
        if(!source || source->plant->category!=Vans::VansPlantCategory::Tree)
            throw std::invalid_argument("Tree render grouping requires tree sources.");
        const TreeBatchKey key{source->plant,source->key.variant};
        grouped[key].push_back(source->points);
    }
    TreeSources result;
    for(const auto& entry:grouped)
    {
        auto batch=std::make_shared<Vans::VansPcgBatchSource>();batch->plant=entry.first.first;
        batch->key.variant=entry.first.second;
        batch->points=Vans::VansPcgPointPage::Concatenate(entry.second);
        result.emplace(entry.first,std::move(batch));
    }
    return result;
}

struct VansVegetationCollection::GrassPoolBuild
{
    GrassPools pools;
    size_t replaced = 0, reused = 0, uploadPages = 0, uploadInstances = 0;
    struct Update
    {
        std::shared_ptr<VansVegetationSystem> owner;
        VansVegetationSystem::GrassPageUploads uploads;
    };
    std::vector<Update> updates;
    void CommitUploads() noexcept
    {
        for (auto& update : updates) update.owner->CommitGrassPageUpdates(std::move(update.uploads));
    }
    void Log(size_t poolCount) const
    {
        VANS_LOG("[GrassPool] pools="<<poolCount<<" replaced="<<replaced<<" reused="<<reused
            <<" uploadPages="<<uploadPages<<" uploadInstances="<<uploadInstances);
    }
};

VansVegetationCollection::GrassPoolBuild VansVegetationCollection::BuildGrassPools(
    VansScene& scene, VansVKDevice& resourceDevice, const std::vector<GrassCell*>& indexedCells,
    const std::vector<std::uint32_t>& residentCells) const
{
    VANS_PROFILE_SCOPE("Vegetation::BuildGrassPools", Vans::ProfileCategory::RenderPrepare);
    std::map<TreeBatchKey, CellSources> grouped;
    std::map<Vans::VansPcgBatchKey, const GrassCell*> viewCells;
    for (const auto index : residentCells)
    {
        const auto& source=indexedCells[index]->source;
        grouped[{source->plant,source->key.variant}].emplace(source->key,source);
        viewCells.emplace(source->key,indexedCells[index]);
    }
    GrassPoolBuild build;
    auto& result = build.pools;
    for (const auto& group : grouped)
    {
        // 未变化的类型直接保留其全部页，不重新做设备分区和页布局。
        CellSources previousCells;
        for(const auto& old:m_GrassPools)if(old.first.first==group.first)
            previousCells.insert(old.second.cells.begin(),old.second.cells.end());
        if(previousCells==group.second)
        {
            for(const auto& old:m_GrassPools)if(old.first.first==group.first)
            {result.emplace(old.first,old.second);++build.reused;}
            continue;
        }
        const auto& settings=group.first.first->grass;
        const auto limit=GrassPoolInstanceLimit(resourceDevice.GetDeviceProperties().limits.maxStorageBufferRange,
            settings.boneCount,settings.subBladeCount);
        struct PreviousPage
        {
            std::shared_ptr<VansVegetationSystem> owner;
            std::shared_ptr<const Vans::VansPcgBatchSource> source;
            GrassInstanceRange range;
        };
        std::map<GrassPageKey,PreviousPage> previousPages;
        for (const auto& pool:m_GrassPools)
            if (pool.first.first==group.first)
                for (const auto& page:pool.second.layout.pages)
                    previousPages.emplace(page.first,PreviousPage{pool.second.system,
                        pool.second.cells.at(page.first.first),page.second});
        std::map<GrassPageKey,uint32_t> counts;
        for (const auto& cell:group.second)
        {
            const uint64_t count=cell.second->points.size();
            for (uint64_t offset=0,ordinal=0;offset<count;offset+=limit,++ordinal)
            {
                if (ordinal>std::numeric_limits<uint32_t>::max())
                    throw std::invalid_argument("Grass cell exceeds its page address capacity.");
                counts.emplace(GrassPageKey{cell.first,static_cast<uint32_t>(ordinal)},
                    static_cast<uint32_t>(std::min<uint64_t>(count-offset,limit)));
            }
        }
        const auto partitions=PartitionGrassPages(counts,limit);
        for (uint32_t index=0;index<partitions.size();++index)
        {
            const GrassPoolKey key{group.first,index};
            const auto& requested=partitions[index];
            const auto old=m_GrassPools.find(key);
            CellSources poolCells;
            for (const auto& page:requested) poolCells.emplace(page.first.first,group.second.at(page.first.first));
            bool unchanged=old!=m_GrassPools.end() && old->second.cells.size()==poolCells.size() &&
                old->second.layout.pages.size()==requested.size();
            if (unchanged)
                for (const auto& page:requested)
                {
                    const auto previous=old->second.layout.pages.find(page.first);
                    const auto priorSource=old->second.cells.find(page.first.first);
                    const auto& source=poolCells.at(page.first.first);
                    if (previous==old->second.layout.pages.end() || previous->second.instanceCount!=page.second ||
                        priorSource==old->second.cells.end() || (priorSource->second!=source &&
                            !Vans::EqualPcgBatchSources(*priorSource->second,*source)))
                    { unchanged=false;break; }
                }
            if (unchanged) { ++build.reused;result.emplace(key,old->second);continue; }
            GrassPool pool;
            pool.cells=std::move(poolCells);
            pool.layout=BuildGrassPoolLayout(old==m_GrassPools.end()?GrassPoolLayout<GrassPageKey>{}:old->second.layout,requested);
            // Fragmentation can no longer fit in one descriptor range. Replace
            // its layout, preserving each surviving bone plane with its stride.
            if (pool.layout.capacity>limit) pool.layout=BuildGrassPoolLayout(GrassPoolLayout<GrassPageKey>{},requested);
            // Reuse the physical arena only if every unchanged page already
            // belongs to it at the same address/stride. Changed pages are staged
            // now and written by the next GPU submission, never by the CPU.
            bool reusable=old!=m_GrassPools.end() && CanUpdateGrassPoolInPlace(old->second.layout,pool.layout,counts);
            std::vector<VansVegetationSystem::GrassPageUpdate> updates;
            if (reusable)
                for (const auto& page:pool.layout.pages)
                {
                    const auto& source=pool.cells.at(page.first.first);
                    const auto previous=previousPages.find(page.first);
                    const bool sameSource=previous!=previousPages.end() &&
                        (previous->second.source==source || Vans::EqualPcgBatchSources(*previous->second.source,*source));
                    if (sameSource)
                    {
                        const auto& from=previous->second.range;
                        if (previous->second.owner!=old->second.system || from.baseInstance!=page.second.baseInstance ||
                            from.capacity!=page.second.capacity || from.instanceCount!=page.second.instanceCount)
                        { reusable=false;break; }
                    }
                    else
                    {
                        VansVegetationSystem::GrassPageUpdate update;
                        update.range=page.second;
                        const auto& variant=FindVariant(*source);
                        const uint64_t offset=uint64_t(page.first.second)*limit;
                        update.instances.reserve(page.second.instanceCount);
                        const auto points=source->points.Read();
                        for (uint32_t local=0;local<page.second.instanceCount;++local)
                            update.instances.push_back(MakeGrassInstance(*source,variant,points->at(offset+local)));
                        updates.push_back(std::move(update));
                    }
                }
            if (reusable)
            {
                ++build.reused;
                build.uploadPages+=updates.size();
                for (const auto& update:updates) build.uploadInstances+=update.instances.size();
                pool.system=old->second.system;
                auto uploads=pool.system->PrepareGrassPageUpdates(updates);
                if (!uploads.empty()) build.updates.push_back({pool.system,std::move(uploads)});
                result.emplace(key,std::move(pool));
                continue;
            }
            std::vector<GrassInstance> instances(pool.layout.capacity);
            std::vector<GrassInstanceRange> storage;
            std::map<std::shared_ptr<VansVegetationSystem>,std::vector<VansVegetationSystem::GrassStateTransfer>> preserved;
            for (const auto& page:pool.layout.pages)
            {
                const auto& source=pool.cells.at(page.first.first);
                const auto& range=page.second;
                const auto points=source->points.Read();
                const auto& variant=FindVariant(*source);
                const uint64_t offset=uint64_t(page.first.second)*limit;
                for (uint32_t local=0;local<range.instanceCount;++local)
                    instances[range.baseInstance+local]=MakeGrassInstance(*source,variant,points->at(offset+local));
                storage.push_back(range);
                const auto previous=previousPages.find(page.first);
                if (previous!=previousPages.end() && (previous->second.source==source ||
                    Vans::EqualPcgBatchSources(*previous->second.source,*source)))
                    preserved[previous->second.owner].push_back({previous->second.range,range});
            }
            pool.system=CreateBatch(scene,resourceDevice,*pool.cells.begin()->second,std::move(instances),std::move(storage));
            ++build.replaced;
            for (auto& source:preserved) pool.system->PreserveGrassState(source.first,std::move(source.second));
            result.emplace(key,std::move(pool));
        }
    }
    // 即使 GPU arena 复用，Apply 仍可能替换整个 cell map；发布前统一绑定到新 owner。
    for(auto& entry:result)
    {
        auto& pool=entry.second;
        pool.viewPages.clear();pool.viewPages.reserve(pool.layout.pages.size());
        for(const auto& page:pool.layout.pages)
            pool.viewPages.push_back({viewCells.at(page.first.first),page.second});
    }
    return build;
}
bool VansVegetationCollection::Apply(VansScene& scene,VansVKDevice& resourceDevice,
    const Vans::VansPcgBatchUpdate& update,std::string& error,
    std::shared_ptr<const Vans::VansPcgResourcePlan> recipeResources)
{
    error.clear();
    try
    {
        if (recipeResources && (!update.replaceAll || !*recipeResources))
            throw std::invalid_argument("A PCG recipe resource plan requires a complete vegetation replacement.");
        const auto& activeResources = recipeResources ? recipeResources : m_RecipeResources;
        std::unordered_set<const Vans::VansPlantTypeAsset*> checked;
        for (const auto& [key, source] : update.batches)
        {
            if (!source || !source->plant || !(key==source->key) || !update.Contains(key))
                throw std::invalid_argument("PCG batch update contains a foreign target.");
            if (activeResources && checked.insert(source->plant.get()).second &&
                !activeResources->CoversPlantTextureUses(*source->plant))
                throw std::invalid_argument("PCG texture consumers require the prepared recipe preview.");
        }
        auto next=m_GrassCells;
        auto treeCells=m_TreeCells;
        for(auto it=treeCells.begin();it!=treeCells.end();)
            if(update.Contains(it->first))
            {
                it=treeCells.erase(it);
            }
            else ++it;
        for(const auto& entry:update.batches) {
            if(entry.second->plant->category==Vans::VansPlantCategory::Tree)treeCells[entry.first]=entry.second;
        }
        const auto treeSources=GroupTreeBatches(treeCells);
        auto trees=m_TreeBatches;
        for(auto it=trees.begin();it!=trees.end();)
            if(!treeSources.count(it->first))it=trees.erase(it);else ++it;
        for(const auto& entry:treeSources) {
            const auto old=trees.find(entry.first);
            if(old!=trees.end() && Vans::EqualPcgBatchSources(*old->second.source,*entry.second))continue;
            Batch batch;batch.source=entry.second;
            batch.system=CreateBatch(scene,resourceDevice,*entry.second,{},{});
            trees[entry.first]=std::move(batch);
        }
        std::vector<std::shared_ptr<VansVegetationSystem>> retired;
        for (const auto& entry : m_GrassCells)
        {
            if (!update.Contains(entry.first)) continue;
            const auto source=update.batches.find(entry.first);
            if (source!=update.batches.end() && source->second &&
                Vans::EqualPcgBatchSources(*entry.second.source,*source->second)) continue;
            next.erase(entry.first);
        }
        for (const auto& entry : update.batches)
        {
            if (entry.second->plant->category==Vans::VansPlantCategory::Tree || next.count(entry.first)) continue;
            GrassCell batch;
            batch.source=entry.second;batch.roots=BatchRootBounds(*entry.second);
            batch.worldBounds=GrassCellBounds(*entry.second);
            const auto& render=batch.source->plant->render;
            if (!Vans::ResolvePcgGrassResidencyExitDistance(render.cullDistance,entry.second->cellSize,batch.exitDistance))
                throw std::invalid_argument("Invalid PCG grass residency distance or cell size.");
            batch.resident=!render.cullingEnabled ||
                (m_HasView && WithinDistance(batch.roots,m_CameraX,m_CameraZ,render.cullDistance));
            next.emplace(entry.first,std::move(batch));
        }
        if(treeCells.size()>=std::numeric_limits<std::uint32_t>::max())
            throw std::invalid_argument("PCG tree cell count exceeds its spatial index capacity.");
        std::vector<TreeGiCell> giCells;
        std::vector<VansRenderBoundsIndex::Entry> giEntries;
        giCells.reserve(treeCells.size());giEntries.reserve(treeCells.size());
        float maximumGiDistance=0;
        for(const auto& entry:treeCells)
        {
            const auto roots=BatchRootBounds(*entry.second);
            const auto& render=entry.second->plant->render;
            const float admission=GiAdmissionDistance(render);
            const float distance=std::max(admission,GiAdmissionDistance(render,true));
            if(!(distance>0.f))continue;
            maximumGiDistance=std::max(maximumGiDistance,distance);
            const glm::vec3 minimum(roots.min[0],0,roots.min[1]);
            const glm::vec3 maximum(roots.max[0],0,roots.max[1]);
            VansRenderBounds bounds;
            if(std::isfinite(minimum.x) && std::isfinite(minimum.z) &&
                std::isfinite(maximum.x) && std::isfinite(maximum.z))
            {
                bounds=MakeRenderBoundsFromLocalAABB(minimum,maximum,glm::mat4(1));
                bounds.aabb={minimum,maximum};
            }
            giEntries.push_back({static_cast<std::uint32_t>(giCells.size()),bounds,true});
            giCells.push_back({entry.second,roots,admission,distance});
        }
        VansRenderBoundsIndex giBoundsIndex;
        giBoundsIndex.Build(std::move(giEntries));
        if (next.size() >= std::numeric_limits<std::uint32_t>::max())
            throw std::invalid_argument("PCG grass cell count exceeds its spatial index capacity.");
        std::vector<GrassCell*> indexedCells;
        std::vector<std::uint32_t> residentCells;
        std::vector<VansRenderBoundsIndex::Entry> entries;
        indexedCells.reserve(next.size());
        entries.reserve(next.size());
        float maximumCullDistance=0,maximumCellSize=0;
        constexpr double grassViewTileSize=32.0;
        std::map<std::pair<double,double>,std::uint32_t> viewTileKeys;
        std::vector<GrassViewTile> viewTiles;
        for (auto& entry : next)
        {
            auto& cell=entry.second;
            const auto tileKey=std::make_pair(
                std::floor(double(cell.source->key.x)*cell.source->cellSize/grassViewTileSize),
                std::floor(double(cell.source->key.z)*cell.source->cellSize/grassViewTileSize));
            const auto tile=viewTileKeys.emplace(tileKey,static_cast<std::uint32_t>(viewTiles.size()));
            if(tile.second)viewTiles.emplace_back();
            cell.viewTile=tile.first->second;
            auto& viewTile=viewTiles[cell.viewTile];
            if(!cell.worldBounds.IsValid())viewTile.unbounded=true;
            else if(!viewTile.bounds.IsValid())viewTile.bounds=cell.worldBounds;
            else {
                viewTile.bounds.min=glm::min(viewTile.bounds.min,cell.worldBounds.min);
                viewTile.bounds.max=glm::max(viewTile.bounds.max,cell.worldBounds.max);
            }
            maximumCellSize=std::max(maximumCellSize,cell.source->cellSize);
            const auto index=static_cast<std::uint32_t>(indexedCells.size());
            indexedCells.push_back(&cell);
            if (cell.resident) residentCells.push_back(index);
            const auto& render=cell.source->plant->render;
            VansRenderBounds bounds;
            if (render.cullingEnabled)
            {
                maximumCullDistance=std::max(maximumCullDistance,render.cullDistance);
                const glm::vec3 minimum(cell.roots.min[0],0,cell.roots.min[1]);
                const glm::vec3 maximum(cell.roots.max[0],0,cell.roots.max[1]);
                if (std::isfinite(minimum.x) && std::isfinite(minimum.z) &&
                    std::isfinite(maximum.x) && std::isfinite(maximum.z))
                {
                    bounds=MakeRenderBoundsFromLocalAABB(minimum,maximum,glm::mat4(1));
                    // Preserve the original extrema for the inclusive distance test.
                    bounds.aabb={minimum,maximum};
                }
            }
            entries.push_back({index,bounds,render.cullingEnabled});
        }
        VansRenderBoundsIndex boundsIndex;
        boundsIndex.Build(std::move(entries));
        std::vector<VansRenderBoundsIndex::Entry> viewTileEntries;
        viewTileEntries.reserve(viewTiles.size());
        for(std::uint32_t index=0;index<viewTiles.size();++index)
        {
            const auto& tile=viewTiles[index];
            VansRenderBounds bounds;
            const bool bounded=!tile.unbounded && tile.bounds.IsValid();
            if(bounded)bounds=MakeRenderBoundsFromLocalAABB(tile.bounds.min,tile.bounds.max,glm::mat4(1));
            viewTileEntries.push_back({index,bounds,bounded});
        }
        VansRenderBoundsIndex viewTileIndex;
        viewTileIndex.Build(std::move(viewTileEntries));
        for(const auto& entry:next)if(!m_GrassCells.count(entry.first) || m_GrassCells.at(entry.first).source!=entry.second.source)
            m_TileStreaming->Track(entry.second.source);
        std::vector<std::shared_ptr<const Vans::VansPcgPointPage::Points>> pinned;
        pinned.reserve(residentCells.size());
        for(const auto index:residentCells)pinned.push_back(indexedCells[index]->source->points.Read());
        auto grassBuild=BuildGrassPools(scene,resourceDevice,indexedCells,residentCells);
        auto& grassPools=grassBuild.pools;
        for(const auto& entry:m_GrassPools) {
            const auto replacement=grassPools.find(entry.first);
            if(replacement==grassPools.end() || replacement->second.system!=entry.second.system)
                retired.push_back(entry.second.system);
        }
        for(const auto& entry:m_TreeBatches) {
            const auto replacement=trees.find(entry.first);
            if(replacement==trees.end() || replacement->second.system!=entry.second.system)
                retired.push_back(entry.second.system);
        }
        // 保留旧资源至当前帧槽的 fence 完成；普通刷绘无需让整个设备空闲。
        if (!retired.empty())
            resourceDevice.EnqueueDeferredDelete([retired=std::move(retired)](){});
        for(const auto& entry:m_TreeCells)if(!treeCells.count(entry.first))
            m_GIPendingRemovedSources.insert(VoxelSourceKey(entry.first));
        grassBuild.CommitUploads();
        for(const auto& item:next)item.second.source->points.SetResident(item.second.resident);
        m_GrassCells.swap(next);m_GrassPools.swap(grassPools);m_TreeBatches.swap(trees);m_TreeCells.swap(treeCells);
        ++m_Revision;
        m_GrassBoundsIndex=std::move(boundsIndex);
        m_IndexedGrassCells.swap(indexedCells);
        m_ResidentGrassCells.swap(residentCells);
        m_GrassViewTiles.swap(viewTiles);m_GrassViewTileIndex=std::move(viewTileIndex);m_GrassViewSerial=0;
        m_MaximumGrassCullDistance=maximumCullDistance;
        m_MaximumGrassCellSize=maximumCellSize;m_StreamPrefetchDirty=true;
        m_TreeGiCells.swap(giCells);m_TreeGiBoundsIndex=std::move(giBoundsIndex);
        m_MaximumTreeGiDistance=maximumGiDistance;m_GIRefreshNeeded=true;
        grassBuild.Log(m_GrassPools.size());
        size_t treeInstances=0,treeDrawBatches=0,treeShadowBatches=0;
        for(const auto& entry:m_TreeBatches) {
            treeInstances+=entry.second.source->points.size();
            for(const auto& config:entry.second.system->GetTreeDrawConfigsGPU()) {
                treeDrawBatches+=config.purpose!=TreeDrawPurpose::ShadowOnly;
                treeShadowBatches+=entry.second.source->plant->render.castShadows && config.purpose!=TreeDrawPurpose::MainOnly;
            }
        }
        if (recipeResources)
            m_RecipeResources = std::move(recipeResources);
        VANS_LOG("[TreeLOD] cells="<<m_TreeCells.size()<<" species="<<m_TreeBatches.size()
            <<" instances="<<treeInstances<<" mainIndirectBatches="<<treeDrawBatches
            <<" shadowIndirectBatchesPerCascade="<<treeShadowBatches);
        {std::lock_guard<std::mutex> lock(m_StatusMutex);m_LastUpdateError.clear();}
        return true;
    }
    catch (const std::exception& exception) {
        error=exception.what();std::lock_guard<std::mutex> lock(m_StatusMutex);m_LastUpdateError=error;return false;
    }
}
void VansVegetationCollection::ForEach(const std::function<void(VansVegetationSystem&)>& visit) const
{
    for (const auto& entry : m_GrassPools)
        visit(*entry.second.system);
    for (const auto& entry : m_TreeBatches)
        if (entry.second.system) visit(*entry.second.system);
}

std::vector<VansReflectionTreeBatch> VansVegetationCollection::BuildReflectionTreeBatches() const
{
    std::vector<VansReflectionTreeBatch> batches;
    batches.reserve(m_TreeBatches.size());
    for (const auto& [key, batch] : m_TreeBatches)
        if (batch.system && batch.system->HasTrees())
            batches.push_back({batch.system.get(), batch.system->BuildReflectionTreeIndex()});
    return batches;
}

VansRenderBoundsIndex VansVegetationCollection::BuildReflectionGrassIndex() const
{
    std::vector<VansRenderBoundsIndex::Entry> entries;
    entries.reserve(m_IndexedGrassCells.size());
    for (uint32_t i = 0; i < m_IndexedGrassCells.size(); ++i)
    {
        const auto& world = m_IndexedGrassCells[i]->worldBounds;
        VansRenderBounds bounds;
        if (world.IsValid()) bounds = MakeRenderBoundsFromLocalAABB(world.min, world.max, glm::mat4(1.0f));
        entries.push_back({i, bounds, world.IsValid()});
    }
    VansRenderBoundsIndex index;
    index.Build(std::move(entries));
    return index;
}

void VansVegetationCollection::VisitReflectionGrassCells(const VansRenderBoundsIndex& bounds, const glm::mat4& worldToClip,
    const std::function<void(const Vans::VansPcgBatchSource&, const Vans::VansPlantVariant&)>& visitor) const
{
    std::vector<uint32_t> indices;
    bounds.QueryClipFrustum(worldToClip, UINT32_MAX, indices);
    for (const auto index : indices)
    {
        const auto& source = *m_IndexedGrassCells[index]->source;
        visitor(source, FindVariant(source));
    }
}
void VansVegetationCollection::VisitGrassPools(
    const std::function<void(const VansVegetationSystem&, const std::vector<GrassInstanceRange>&)>& visit) const
{
    std::vector<GrassInstanceRange> ranges;
    for (const auto& [key, pool] : m_GrassPools)
    {
        ranges.clear();
        for (const auto& page : pool.viewPages) ranges.push_back(page.range);
        visit(*pool.system, ranges);
    }
}
void VansVegetationCollection::ForEachViewRelevant(const std::function<void(VansVegetationSystem&)>& visit) const
{
    for (const auto& entry : m_GrassPools)
        if (entry.second.viewRelevant || entry.second.system->HasGrassStateTransfer())
            visit(*entry.second.system);
    for (const auto& entry : m_TreeBatches)
        if (entry.second.system) visit(*entry.second.system);
}

void VansVegetationCollection::PrepareTreeTemporalTarget(
    VkImageView hints, uint64_t targetGeneration, uint32_t frameSlot) const
{
    ForEach([&](VansVegetationSystem& system)
    {
        system.PrepareTreeTemporalView(hints, targetGeneration, frameSlot);
    });
}

void VansVegetationCollection::RecordSimulation(VansVKCommandBuffer& command, uint32_t frameSlot,
    bool sameQueue, float deltaTime, const Vans::VansWindSample& wind,
    const VansDirectionalLightGPU* shadowLight, bool producesHZB, const VansCameraDataGPU& camera) const
{
    const auto lane = sameQueue ? Vans::VansGpuQueueLane::Graphics : Vans::VansGpuQueueLane::Compute;
    struct Work
    {
        VansVegetationSystem* system;
        bool grassCullReady = false;
        bool treeCullReady = false;
    };
    std::vector<Work> work;
    work.reserve(BatchCount());
    ForEachViewRelevant([&](VansVegetationSystem& system) { work.push_back({&system}); });

    bool hasTransfer = false;
    for (const auto& item : work)
    {
        if (item.system->HasGrassStateTransfer())
        {
            item.system->RecordGrassStateTransfer(command);
            hasTransfer = true;
        }
    }
    if (hasTransfer)
    {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
            (sameQueue ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : 0u), {barrier});
    }

    // Profile one scope per phase across all batches to keep GPU query use bounded.
    {
        VANS_PROFILE_SCOPE("Vegetation::GrassCull", Vans::ProfileCategory::CommandRecord);
        VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Vegetation Grass Cull", lane);
        bool hasGrassCull = false;
        for (auto& item : work)
        {
            item.grassCullReady = item.system->PrepareGrassCull(command);
            hasGrassCull |= item.grassCullReady;
        }
        if (hasGrassCull)
        {
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {barrier});
            for (auto& item : work)
                if (item.grassCullReady)
                    item.system->DispatchGrassCull(command, frameSlot, producesHZB, camera);

            // 未命中的 LOD 直接复制 FillBuffer 写入的零，命中的计数还要等待原子追加。
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                    (sameQueue ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : 0u), {barrier});
            for (auto& item : work)
                if (item.grassCullReady)
                    item.system->CopyGrassCullCounts(command);

            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, {barrier});
        }
    }
    {
        VANS_PROFILE_SCOPE("Vegetation::TreeCull", Vans::ProfileCategory::CommandRecord);
        VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Vegetation Tree Cull", lane);
        bool hasTreeCull = false;
        for (auto& item : work)
        {
            item.treeCullReady = item.system->PrepareTreeCull(command, frameSlot);
            hasTreeCull |= item.treeCullReady;
        }
        if (hasTreeCull)
        {
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {barrier});
            for (auto& item : work)
                if (item.treeCullReady)
                    item.system->DispatchTreeCull(command, shadowLight, frameSlot, deltaTime, producesHZB);

            // 未命中的 LOD 直接复制 FillBuffer 写入的零，命中的计数还要等待原子追加。
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                    (sameQueue ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : 0u), {barrier});
            for (auto& item : work)
                if (item.treeCullReady)
                    item.system->CopyTreeCullCounts(command, frameSlot);

            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, {barrier});
        }
    }
    {
        VANS_PROFILE_SCOPE("Vegetation::GrassSimulation", Vans::ProfileCategory::CommandRecord);
        VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Vegetation Grass Simulation", lane);
        for (const auto& item : work)
        {
            // Off-camera grass can still contribute to cascade shadows and needs current bone poses.
            auto& system = *item.system;
            if (!system.GetInstanceCount()) continue;
            system.UpdateGrassSimulation(command, deltaTime, static_cast<float>(wind.timeSeconds), wind,
                !m_WholeWorld && item.grassCullReady && !system.CastsShadows(), sameQueue, frameSlot);
        }
    }
    {
        VANS_PROFILE_SCOPE("Vegetation::TreeWindSimulation", Vans::ProfileCategory::CommandRecord);
        for (const auto& entry : m_TreeBatches)
            entry.second.system->UpdateTreeWind(command, deltaTime, sameQueue, frameSlot);
    }
}

void VansVegetationCollection::ResolveRecordedTransfers(bool submitted) const
{
    ForEach([submitted](VansVegetationSystem& system) { system.ResolveGrassStateTransfer(submitted); });
}

VansVegetationCollection::FrameResources VansVegetationCollection::CollectFrameResources(uint32_t frameSlot) const
{
    FrameResources resources;
    ForEachViewRelevant([&](VansVegetationSystem& system)
    {
        system.ForEachFrameBuffer(frameSlot, [&](VkBuffer buffer, VansVegetationBufferUse use)
        {
            resources.m_Buffers.push_back({buffer, use});
        });
    });
    return resources;
}

void VansVegetationCollection::FrameResources::AppendTo(VansFrameSubmitNode& node, FrameAccess mode) const
{
    VkPipelineStageFlags stages = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
    VkAccessFlags access = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    const bool writes = mode != FrameAccess::Draw;
    if (mode == FrameAccess::Simulation)
    {
        stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    }
    else if (mode == FrameAccess::SimulationAndDraw)
    {
        stages = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    }

    for (std::size_t index = 0; index < m_Buffers.size(); ++index)
    {
        const auto& buffer = m_Buffers[index];
        const bool transferRead = buffer.use == VansVegetationBufferUse::TransferRead;
        const bool transferWrite = buffer.use == VansVegetationBufferUse::TransferWrite;
        if (transferRead || transferWrite)
        {
            if (writes)
                node.resources.push_back({"GrassStateTransfer" + std::to_string(index), VK_PIPELINE_STAGE_TRANSFER_BIT,
                    static_cast<VkAccessFlags>(transferWrite ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT),
                    VK_IMAGE_LAYOUT_UNDEFINED, false, transferWrite, true, false,
                    VansPhysicalResourceIdentity::ForBuffer(buffer.handle)});
            continue;
        }
        if (!writes && buffer.use == VansVegetationBufferUse::ComputeOnly)
            continue;
        const bool computeRead = buffer.use == VansVegetationBufferUse::ComputeRead;
        const bool vertexRead = buffer.use == VansVegetationBufferUse::VertexRead;
        const bool uniform = buffer.use == VansVegetationBufferUse::ScatterUniform;
        if ((computeRead && !writes) || (vertexRead && mode == FrameAccess::Simulation)) continue;
        const bool readOnly = computeRead || vertexRead || uniform || buffer.use == VansVegetationBufferUse::ReadOnlyDraw;
        const VkPipelineStageFlags readStages =
            (writes && !vertexRead ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0u) |
            (mode != FrameAccess::Simulation && !computeRead ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : 0u);
        node.resources.push_back({"VegetationFrameBuffer" + std::to_string(index), readOnly ? readStages : stages,
            uniform ? VK_ACCESS_UNIFORM_READ_BIT : readOnly ? VK_ACCESS_SHADER_READ_BIT : access, VK_IMAGE_LAYOUT_UNDEFINED, false, writes && !readOnly,
            true, false, VansPhysicalResourceIdentity::ForBuffer(buffer.handle)});
    }
}

bool VansVegetationCollection::WithinDistance(const Vans::VansPcgBounds& roots,
    float cameraX,float cameraZ,float distance)
{
    const double x=std::max({static_cast<double>(roots.min[0])-cameraX,0.0,static_cast<double>(cameraX)-roots.max[0]});
    const double z=std::max({static_cast<double>(roots.min[1])-cameraZ,0.0,static_cast<double>(cameraZ)-roots.max[1]});
    return x*x+z*z<=static_cast<double>(distance)*distance;
}
bool VansVegetationCollection::UpdateResidency(VansScene& scene,VansVKDevice& resourceDevice,
    const glm::vec3& cameraPosition,const glm::mat4& worldToClip,uint32_t frameSlot,std::string& error,bool wholeWorld)
{
    VANS_PROFILE_SCOPE("Vegetation::Residency", Vans::ProfileCategory::RenderPrepare);
    error.clear();
    const float cameraX=cameraPosition.x,cameraZ=cameraPosition.z;
    if (!std::isfinite(cameraX) || !std::isfinite(cameraZ)) {error="Invalid vegetation view position.";return false;}
    try {
        {
            VANS_PROFILE_SCOPE("Vegetation::TilePump", Vans::ProfileCategory::RenderPrepare);
            if(!m_TileStreaming->Pump(error))throw std::runtime_error(error);
        }
        const glm::vec2 prefetchPosition(cameraX,cameraZ);
        const auto movement=prefetchPosition-m_StreamPrefetchCenter;
        if(!wholeWorld && (m_StreamPrefetchDirty || !m_HasView || glm::dot(movement,movement)>=64.f))
        {
            std::vector<std::uint32_t> indices;
            m_GrassBoundsIndex.QueryXZRadius({cameraX,cameraZ},m_MaximumGrassCullDistance+2*m_MaximumGrassCellSize,indices);
            const auto distance=[&](std::uint32_t index)
            {
                const auto& bounds=m_IndexedGrassCells[index]->roots;
                const float x=cameraX-std::clamp(cameraX,bounds.min[0],bounds.max[0]);
                const float z=cameraZ-std::clamp(cameraZ,bounds.min[1],bounds.max[1]);return x*x+z*z;
            };
            std::sort(indices.begin(),indices.end(),[&](auto a,auto b){return distance(a)<distance(b);});
            std::vector<VansVegetationTileStreaming::Source> sources;
            for(const auto index:indices)
            {
                const auto& cell=*m_IndexedGrassCells[index];const auto& render=cell.source->plant->render;
                if(!cell.resident && (!render.cullingEnabled || WithinDistance(cell.roots,cameraX,cameraZ,
                    render.cullDistance+2*cell.source->cellSize)))sources.push_back(cell.source);
            }
            m_TileStreaming->Prefetch(sources);m_StreamPrefetchCenter=prefetchPosition;m_StreamPrefetchDirty=false;
        }
        for (auto& pool:m_GrassPools) pool.second.system->RetireGrassStateTransfer(resourceDevice);
        std::vector<std::uint32_t> nearbyCells, candidates, nextResident;
        if (wholeWorld)
        {
            nearbyCells.resize(m_IndexedGrassCells.size());
            std::iota(nearbyCells.begin(),nearbyCells.end(),0u);
        }
        else m_GrassBoundsIndex.QueryXZRadius({cameraX,cameraZ},m_MaximumGrassCullDistance,nearbyCells);
        candidates.reserve(nearbyCells.size()+m_ResidentGrassCells.size());
        // Include prior residents so cells outside the current query can leave the pool.
        std::set_union(nearbyCells.begin(),nearbyCells.end(),m_ResidentGrassCells.begin(),
            m_ResidentGrassCells.end(),std::back_inserter(candidates));
        nextResident.reserve(candidates.size());
        // 任何准备失败都恢复发布前的 CPU 可见性状态。
        struct ViewRollback
        {
            struct CellState
            {
                GrassCell* cell;
                bool resident,relevant;
            };
            std::vector<CellState> cells;
            std::vector<std::pair<GrassPool*,bool>> pools;
            bool committed=false;
            ~ViewRollback()
            {
                if (committed) return;
                for (const auto& state:cells) {
                    state.cell->resident=state.resident;
                    state.cell->viewRelevant=state.relevant;
                }
                for (const auto& state:pools) state.first->viewRelevant=state.second;
            }
        } rollback;
        rollback.cells.reserve(candidates.size());
        rollback.pools.reserve(m_GrassPools.size());
        std::vector<std::shared_ptr<const Vans::VansPcgPointPage::Points>> pinned;
        const float viewDeltaX=cameraX-m_CameraX,viewDeltaZ=cameraZ-m_CameraZ;
        // 相机切换先准备本次输入再发布；普通连续移动只消费异步就绪结果。
        const bool initialOrCut=!m_HasView || viewDeltaX*viewDeltaX+viewDeltaZ*viewDeltaZ>4*m_MaximumGrassCellSize*m_MaximumGrassCellSize;
        std::size_t created=0,evicted=0,activeBatches=0,viewRelevantBatches=0,grass=0,viewGrass=0,trees=0;
        const VansRenderClipFrustum frustum(worldToClip);
        if (!wholeWorld)
        {
            VANS_PROFILE_SCOPE("Vegetation::GrassTileViewCulling", Vans::ProfileCategory::RenderPrepare);
            if(++m_GrassViewSerial==0) {
                for(auto& tile:m_GrassViewTiles)tile.visibleSerial=0;
                ++m_GrassViewSerial;
            }
            std::vector<std::uint32_t> nearbyTiles;
            m_GrassViewTileIndex.QueryXZRadius({cameraX,cameraZ},m_MaximumGrassCullDistance,nearbyTiles);
            for(const auto index:nearbyTiles) {
                auto& tile=m_GrassViewTiles[index];
                if(tile.unbounded || frustum.IntersectsAABB(tile.bounds.min,tile.bounds.max))
                    tile.visibleSerial=m_GrassViewSerial;
            }
        }
        {
        VANS_PROFILE_SCOPE("Vegetation::GrassViewSelection", Vans::ProfileCategory::RenderPrepare);
        for (const auto index : candidates) {
            auto& batch=*m_IndexedGrassCells[index];
            rollback.cells.push_back({&batch,batch.resident,batch.viewRelevant});
            const auto& render=batch.source->plant->render;
            const bool active=wholeWorld || !render.cullingEnabled || WithinDistance(batch.roots,cameraX,cameraZ,render.cullDistance);
            if(active && !batch.resident)
            {
                auto points=m_TileStreaming->Ready(batch.source,wholeWorld || initialOrCut);
                if(!points){batch.viewRelevant=false;++m_LateGrassTiles;continue;}
                pinned.push_back(std::move(points));
            }
            if (active && !batch.resident) { batch.resident=true;++created; }
            // 留一格缓存避免在边界来回移动时反复创建；缓存格不参与模拟、主画面或阴影。
            if (!active && batch.resident && !WithinDistance(batch.roots,cameraX,cameraZ,batch.exitDistance))
            { batch.resident=false;++evicted; }
            if (batch.resident) nextResident.push_back(index);
            batch.viewRelevant = active &&
                (wholeWorld || render.castShadows || !render.cullingEnabled ||
                    m_GrassViewTiles[batch.viewTile].visibleSerial==m_GrassViewSerial);
            if (active) { ++activeBatches;grass+=batch.source->points.size(); }
            if (batch.viewRelevant) { ++viewRelevantBatches;viewGrass+=batch.source->points.size(); }
        }
        }
        GrassPoolBuild build;
        const bool rebuild=created || evicted;
        if (rebuild) build=BuildGrassPools(scene,resourceDevice,m_IndexedGrassCells,nextResident);
        auto& pools=rebuild?build.pools:m_GrassPools;
        std::vector<std::shared_ptr<VansVegetationSystem>> retired;
        if (rebuild) for (const auto& old:m_GrassPools) {
            const auto replacement=pools.find(old.first);
            if (replacement==pools.end() || replacement->second.system!=old.second.system)
                retired.push_back(old.second.system);
        }
        auto* hzb=resourceDevice.GetOcclusionDepthPyramid();
        std::size_t poolGroups=0;
        {
        VANS_PROFILE_SCOPE("Vegetation::GrassWorksets", Vans::ProfileCategory::RenderPrepare);
        for (auto& entry:pools) {
            auto& pool=entry.second;
            if (!rebuild) rollback.pools.emplace_back(&pool,pool.viewRelevant);
            std::vector<GrassInstanceRange> work;
            work.reserve(pool.viewPages.size());
            for (const auto& page:pool.viewPages)
                if (page.cell->viewRelevant) work.push_back(page.range);
            pool.viewRelevant=!work.empty();
            for (const auto& range:work)
                poolGroups+=(uint64_t(range.instanceCount)+GrassWorkgroupWidth-1u)/GrassWorkgroupWidth;
            pool.system->SetGrassWorkRanges(frameSlot,work);
            const auto& render=entry.first.first.first->render;
            if (render.hizEnabled && hzb)
                pool.system->SetHiZDepth(hzb->GetImageView(),hzb->GetSampler(),
                    resourceDevice.GetDepthPyramidMipCount(),render.hizBias);
        }
        }
        {
        VANS_PROFILE_SCOPE("Vegetation::TreeViewPreparation", Vans::ProfileCategory::RenderPrepare);
        for(auto& entry:m_TreeBatches) {
            auto& batch=entry.second;const auto& render=batch.source->plant->render;
            batch.system->PrepareTreeWindView(cameraPosition,frameSlot);
            if(render.hizEnabled && hzb && batch.system)
                batch.system->SetHiZDepth(hzb->GetImageView(),hzb->GetSampler(),
                    resourceDevice.GetDepthPyramidMipCount(),render.hizBias);
            ++activeBatches;++viewRelevantBatches;trees+=batch.source->points.size();
        }
        }
        if (!retired.empty()) resourceDevice.EnqueueDeferredDelete([retired=std::move(retired)](){});
        build.CommitUploads();
        if (rebuild) { m_GrassPools.swap(pools); ++m_Revision; }
        m_WholeWorld=wholeWorld;
        for(const auto& state:rollback.cells)if(state.resident!=state.cell->resident)
            state.cell->source->points.SetResident(state.cell->resident);
        m_ResidentGrassCells.swap(nextResident);
        rollback.committed=true;
        if (rebuild) build.Log(m_GrassPools.size());
        if (!m_HasView || created || evicted)
            VANS_LOG("[Vegetation] Nearby batches="<<activeBatches<<"/"<<(m_GrassCells.size()+m_TreeBatches.size())
                <<" viewRelevant="<<viewRelevantBatches
                <<" grassCandidates="<<grass<<" viewGrassCandidates="<<viewGrass
                <<" treeCandidates="<<trees
                <<" grassPools="<<m_GrassPools.size()<<" grassWorkgroups="<<poolGroups
                <<" created="<<created<<" retired="<<evicted);
        m_HasView=true;m_CameraX=cameraX;m_CameraZ=cameraZ;
        m_GICameraPosition=cameraPosition;RefreshGIVoxelSources(scene);
        {std::lock_guard<std::mutex> lock(m_StatusMutex);m_LastUpdateError.clear();}
        return true;
    } catch (const std::exception& exception) {
        error=exception.what();std::lock_guard<std::mutex> lock(m_StatusMutex);m_LastUpdateError=error;return false;
    }
}

VansRenderBoundsIndex VansVegetationCollection::BuildTreeReceiverIndex() const
{
    std::vector<VansRenderBoundsIndex::Entry> entries;
    for (const auto& batch : m_TreeBatches)
        batch.second.system->AppendTreeReceiverBounds(entries);
    VansRenderBoundsIndex index;
    index.Build(std::move(entries));
    return index;
}

void VansVegetationCollection::CollectGIVoxelSources(VansScene& scene,std::vector<GIVoxelSource>& sources) const
{
    m_GIRefreshNeeded=true;
    m_GIPublishedTreeCells.clear();
    for(const auto& [key,source]:m_TreeCells)
    {
        std::vector<size_t> members;auto captured=CaptureVoxelSource(scene,*source,m_GICameraPosition,members);
        if(captured.availability!=GIVoxelSourceAvailability::Available||members.empty())continue;
        m_GIPublishedTreeCells.emplace(key,GiMembership{source,std::move(members)});
        sources.push_back(std::move(captured));
    }
}

void VansVegetationCollection::CollectReflectionBakeGIVoxelSources(VansScene& scene, const GIWorldBounds& bounds,
    std::vector<GIVoxelSource>& sources) const
{
    const auto center = (bounds.minimum + bounds.maximum) * 0.5f;
    const auto extent = (bounds.maximum - bounds.minimum) * 0.5f;
    std::vector<uint32_t> cells;
    m_TreeGiBoundsIndex.QueryXZRadius({center.x, center.z}, glm::length(glm::vec2(extent.x, extent.z)), cells);
    for (const auto index : cells)
    {
        const auto& source = *m_TreeGiCells[index].source;
        std::vector<size_t> members;
        auto captured = CaptureVoxelSource(scene, source, std::nullopt, members, nullptr, &bounds);
        if (captured.availability != GIVoxelSourceAvailability::Available)
            throw std::runtime_error("Reflection GI requires the tree voxel proxy for " + source.key.variant);
        if (!members.empty()) sources.push_back(std::move(captured));
    }
}
void VansVegetationCollection::CollectFarGIVoxelSources(VansScene& scene, std::vector<GIVoxelSource>& sources) const
{
    // 批次已经按树种和变体合并。静态场只在 GI 世界建立时读取这些实例。
    for (const auto& entry : m_TreeBatches)
    {
        std::vector<size_t> members;
        auto source = CaptureVoxelSource(scene, *entry.second.source, std::nullopt, members, nullptr, nullptr, true);
        if (source.availability == GIVoxelSourceAvailability::Available && !source.instances.empty())
            sources.push_back(std::move(source));
    }
}

void VansVegetationCollection::RefreshGIVoxelSources(VansScene& scene)
{
    if(!scene.GetGIVoxelSourceManager().IsBound())
    {m_GIPublishedTreeCells.clear();m_GIPendingRemovedSources.clear();m_GIRefreshNeeded=true;return;}
    if(!m_GIRefreshNeeded && m_GIPendingRemovedSources.empty() && m_GIRefreshedCamera==m_GICameraPosition)return;
    VANS_PROFILE_SCOPE("Vegetation::GiMembership",Vans::ProfileCategory::RenderPrepare);
    bool retry=false;
    std::set<Vans::VansPcgBatchKey> nearCells;
    GIVoxelSourceChanges changes;
    changes.residencyOnly = !m_GIRefreshNeeded && m_GIPendingRemovedSources.empty();
    auto published=m_GIPublishedTreeCells;
    for(const auto& key:m_GIPendingRemovedSources)changes.removed.push_back(key);
    for(auto it=published.begin();it!=published.end();)
        if(!m_TreeCells.count(it->first))it=published.erase(it);else ++it;
    std::vector<std::uint32_t> nearbyGiCells;
    if(m_GICameraPosition && m_MaximumTreeGiDistance>0.f)
        m_TreeGiBoundsIndex.QueryXZRadius({m_GICameraPosition->x,m_GICameraPosition->z},
            m_MaximumTreeGiDistance,nearbyGiCells);
    // The index returns source indices in the same order as the tree-cell map.
    std::vector<size_t> members;
    for(const auto index:nearbyGiCells)
    {
        const auto& cell=m_TreeGiCells[index];
        if(!WithinDistance(cell.roots,m_GICameraPosition->x,m_GICameraPosition->z,cell.retention))continue;
        const auto& source=cell.source;const auto& key=source->key;
        const auto previous=published.find(key);
        if(previous!=published.end() && previous->second.source!=source)changes.residencyOnly=false;
        // The prior point indices are meaningful only for this immutable source revision.
        const auto* previousMembers=previous!=published.end() && previous->second.source==source?
            &previous->second.members:nullptr;
        if(!previousMembers && (cell.admission<=0 ||
            !WithinDistance(cell.roots,m_GICameraPosition->x,m_GICameraPosition->z,cell.admission)))continue;
        nearCells.insert(key);
        members.clear();
        auto captured=CaptureVoxelSource(scene,*source,m_GICameraPosition,members,previousMembers);
        if(members.empty())
        {
            if(previous!=published.end()){changes.removed.push_back(captured.key);published.erase(previous);}
            continue;
        }
        const bool same=previous!=published.end()&&previous->second.source==source&&previous->second.members==members;
        if(captured.availability!=GIVoxelSourceAvailability::Available)
        {
            retry=true;
            // 替换资源暂不可用时，离开近域的旧成员仍须明确移除。
            if(previous!=published.end()&&!same){changes.removed.push_back(captured.key);published.erase(previous);}
            continue;
        }
        if(same)continue;
        changes.updated.push_back(std::move(captured));published[key]={source,std::move(members)};
    }
    for(auto it=published.begin();it!=published.end();)
        if(!nearCells.count(it->first)) {
            changes.removed.push_back(VoxelSourceKey(it->first));it=published.erase(it);
        } else ++it;
    // 同一发布周期中先删除再重建的 cell 只提交最终状态，避免同键双操作。
    std::unordered_set<std::string> updatedKeys;
    for(const auto& source:changes.updated)updatedKeys.insert(source.key);
    changes.removed.erase(std::remove_if(changes.removed.begin(),changes.removed.end(),
        [&](const auto& key){return updatedKeys.count(key)!=0;}),changes.removed.end());
    if(changes.Empty()) {m_GIRefreshedCamera=m_GICameraPosition;m_GIRefreshNeeded=retry;return;}
    if(!scene.GetGIVoxelSourceManager().Submit(std::move(changes)))return;
    m_GIPublishedTreeCells.swap(published);m_GIPendingRemovedSources.clear();
    m_GIRefreshedCamera=m_GICameraPosition;m_GIRefreshNeeded=retry;
}
}

void VansVegetationCollection::CollectWorldShadowInput(VansWorldShadowInput& input) const
{
    for (const auto& entry:m_TreeBatches)
    {
        const auto& system=*entry.second.system;
        if (!system.CastsShadows()) continue;
        input.Include(system.WorldShadowBounds());
        const auto identity=reinterpret_cast<uintptr_t>(entry.second.system.get());
        input.Observe(&identity,sizeof(identity));
        for (const auto& part:system.GetTreeDrawConfigsGPU())
            if (part.partType==TreePartType::Billboard && part.mesh)
            {
                const auto geometry=part.mesh->GetGeometryContentRevision();
                input.Observe(&geometry,sizeof(geometry));
                const auto* material=dynamic_cast<const VansPBRMaterial*>(part.material);
                if (material && material->m_BaseColorTexture)
                {
                    const auto image=material->m_BaseColorTexture->GetImage().GetImage();
                    input.Observe(&image,sizeof(image));
                }
            }
    }
}
