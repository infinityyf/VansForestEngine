#include "../../SceneRuntime/Transform/VansTransformStore.h"
#include "VansSceneRenderNodeBuilder.h"

#include "VansSceneMaterialBuilder.h"
#include "VansSceneProjectResourceBuilder.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansMesh.h"
#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../ScriptCore/VansScriptContext.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansLog.h"
#include <stdexcept>

#include <../../GLM/gtc/quaternion.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <../../GLM/gtx/matrix_decompose.hpp>
#include <../../GLM/gtx/quaternion.hpp>

namespace VansGraphics
{
namespace
{
bool DecomposeMatrixToPRS(const glm::mat4& matrix,
                          glm::vec3& outPosition,
                          glm::vec3& outRotationDegrees,
                          glm::vec3& outScale)
{
	glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
	glm::vec3 skew;
	glm::vec4 perspective;
	if (!glm::decompose(matrix, outScale, rotation, outPosition, skew, perspective))
		return false;

	rotation = glm::normalize(rotation);
	outRotationDegrees = glm::degrees(glm::eulerAngles(rotation));
	return true;
}

glm::vec3 ToVec3(const std::array<float, 3>& value)
{
	return glm::vec3(value[0], value[1], value[2]);
}

bool TryParseRenderNodeType(
	const std::string& typeValue,
	VansGraphics::RenderNodeType& outType,
	std::string& error)
{
	const std::string& s = typeValue;
	if (s == "opaque") outType = VansGraphics::OPAQUE_NODE;
	else if (s == "forward_opaque_pre_atmosphere")
		outType = VansGraphics::FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE;
	else if (s == "transparent") outType = VansGraphics::TRANSPARENT_NODE;
	else if (s == "post_process") outType = VansGraphics::POSTPROCESS_NODE;
	else if (s == "decal") outType = VansGraphics::DECAL_NODE;
	else
	{
		error = "Unsupported render type '" + s + "'";
		return false;
	}
	return true;
}

static VansGraphics::RenderNodeType ResolveMaterialRenderNodeType(
    const VansGraphics::VansMaterial* material,
    VansGraphics::RenderNodeType serializedType)
{
    if (!material || material->m_MaterialType != VansGraphics::VansMaterialType::VAN_CUSTOM_SHADER)
        return serializedType;

    if (material->HasPass(VansGraphics::VansPass::GBUFFER))
        return VansGraphics::RenderNodeType::OPAQUE_NODE;

    return material->m_CustomShaderDepthWrite
        ? VansGraphics::RenderNodeType::FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE
        : VansGraphics::RenderNodeType::TRANSPARENT_NODE;
}

bool IsTransparentMaterial(const VansMaterial& material)
{
    return material.m_MaterialType == VAN_TRANSPARENT || material.m_MaterialType == VAN_PBR_TRANSMISSION;
}

RenderNodeType ResolveModelNodeType(const VansMaterial& material, RenderNodeType type,
    bool sliced, bool useHairNode)
{
    if (sliced || type == OPAQUE_NODE)
        type = IsTransparentMaterial(material) ? TRANSPARENT_NODE : OPAQUE_NODE;
    if (useHairNode && material.m_MaterialType == VAN_HAIR)
        return HAIR_NODE;
    return ResolveMaterialRenderNodeType(&material, type);
}

std::unique_ptr<VansRenderNode> CreateRenderNode(VkDevice& device, RenderNodeType type,
    bool supportShadow, uint32_t shadowMask)
{
    switch (type)
    {
    case OPAQUE_NODE:
    case HAIR_NODE:
    case FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE:
    {
        auto node = std::make_unique<VansCommonRenderNode>(device, type);
        node->SetSupportShadow(supportShadow);
        if (supportShadow)
            node->SetShadowCasterMask(shadowMask);
        return node;
    }
    case TRANSPARENT_NODE:
        return std::make_unique<VansTransparentRenderNode>(device, type);
    case POSTPROCESS_NODE:
        return std::make_unique<VansPostProcessRenderNode>(device, type);
    case DECAL_NODE:
        return std::make_unique<VansDecalRenderNode>(device);
    default:
        return {};
    }
}

static bool HasMeshAssetName(const VansGraphics::VansScene& scene, const std::string& name)
{
    for (auto* mesh : scene.GetMeshAssets())
    {
        if (mesh && mesh->m_AssetName == name)
            return true;
    }
    return false;
}

static bool HasMaterialAssetName(const VansGraphics::VansScene& scene, const std::string& name)
{
    for (auto* material : scene.GetMaterialAssets())
    {
        if (material && material->m_AssetName == name)
            return true;
    }
    return false;
}

static std::string MakeUniqueMultiMeshGroupName(const VansGraphics::VansScene& scene, const std::string& baseName)
{
    std::string candidate = baseName;
    int suffix = 1;
    while (scene.HasMultiMeshGroup(candidate))
    {
        candidate = baseName + "_grp" + std::to_string(suffix++);
    }
    return candidate;
}

static std::string MakeUniqueMaterialName(const VansGraphics::VansScene& scene, const std::string& baseName)
{
    std::string candidate = baseName;
    int suffix = 1;
    while (HasMaterialAssetName(scene, candidate))
    {
        candidate = baseName + "_mat" + std::to_string(suffix++);
    }
    return candidate;
}

std::unique_ptr<VansMaterial> CreateImportedSubmeshMaterial(VansScene& scene, const FBXSubmeshMaterialInfo& info,
    const std::string& name, std::string& error)
{
    const auto type = info.IsTransparent() ? VAN_TRANSPARENT : VAN_PBR;
    std::unique_ptr<VansMaterial> material(VansSceneMaterialBuilder::CreateMaterialForType(type));
    material->m_MaterialType = type;
    material->SetName(MakeUniqueMaterialName(scene, name));
    VansSceneMaterialBuilder::PopulateMaterialPassShaders(material.get(), type);
    const auto paths = info.BoundTexturePaths();
    std::array<VansTexture*, 5> textures{};
    for (std::size_t i = 0; i < paths.size(); ++i)
        if (paths[i] && !paths[i]->empty() &&
            !VansSceneProjectResourceBuilder::ResolveImportedTextureForBinding(scene, *paths[i], i == 0, textures[i], error))
            return {};
    if (type == VAN_PBR)
    {
        auto& pbr = static_cast<VansPBRMaterial&>(*material);
        pbr.m_BaseColorTexture = scene.ResolveTextureAssetOrDefault(textures[0], "defaultAlbedo");
        pbr.m_NormalTexture = scene.ResolveTextureAssetOrDefault(textures[1], "defaultNormal");
        pbr.m_MetalTexture = scene.ResolveTextureAssetOrDefault(textures[2], "defaultMetal");
        pbr.m_RoughnessTexture = scene.ResolveTextureAssetOrDefault(textures[3], "defaultRoughness");
        pbr.m_AoTexture = scene.ResolveTextureAssetOrDefault(textures[4], "defaultAo");
        pbr.m_BasePBRParam.m_albedo = glm::vec3(info.diffuseColor[0], info.diffuseColor[1], info.diffuseColor[2]);
        pbr.m_BasePBRParam.m_metallic = info.metallic;
        pbr.m_BasePBRParam.m_roughness = info.roughness;
        pbr.m_BasePBRParam.m_ao = 1.0f;
    }
    else
    {
        auto& transparent = static_cast<VansTransparentMaterial&>(*material);
        const auto bind = [&](const char* slot, VansTexture* texture)
        {
            if (!texture)
                return;
            transparent.m_TransparentTextureMap.push_back({slot, texture->m_AssetName});
            transparent.m_TransparentTextures.push_back(texture);
        };
        bind("diffuse", textures[0]);
        bind("opacity", textures[1]);
    }
    return material;
}

static std::string MakeUniqueRenderNodeName(const VansGraphics::VansScene& scene, const std::string& baseName)
{
    std::string candidate = baseName;
    int suffix = 1;
    while (scene.FindRenderNodeByName(candidate) != nullptr)
    {
        candidate = baseName + "_node" + std::to_string(suffix++);
    }
    return candidate;
}

static std::string MakeUniqueMeshName(const VansGraphics::VansScene& scene, const std::string& baseName)
{
    std::string candidate = baseName;
    int suffix = 1;
    while (HasMeshAssetName(scene, candidate))
    {
        candidate = baseName + "_mesh" + std::to_string(suffix++);
    }
    return candidate;
}

VansScriptRenderComponent* FindModelRenderer(VansScene& scene, const std::string& entityGuid)
{
    auto* object = scene.FindObjectByGuid(entityGuid);
    return object ? object->GetComponent<VansScriptRenderComponent>() : nullptr;
}

bool CanReplaceMaterials(VansScene& scene, const Vans::VansSceneRenderNodeConfig& before,
    const Vans::VansSceneRenderNodeConfig& after)
{
    const auto* renderer = FindModelRenderer(scene, after.entityGuid);
    if (!renderer || renderer->m_RenderNodes.empty() ||
        (after.type != "opaque" && after.type != "transparent" && after.type != "forward_opaque_pre_atmosphere"))
        return false;
    auto* world = scene.GetRuntimeWorld();
    if (!world)
        return false;
    const auto entity = world->Entities().FindByGuid(after.entityGuid);
    if (!entity.IsValid())
        return false;
    return std::all_of(renderer->m_RenderNodes.begin(), renderer->m_RenderNodes.end(), [&](const auto* node)
    {
        if (!node || !node->m_Mesh)
            return false;
        const bool expanded = node->m_EntityGuid.empty() && node->m_ParentEntityGuid == after.entityGuid;
        const auto& from = before.materials.Resolve(node->m_SubmeshIndex, expanded);
        const auto& to = after.materials.Resolve(node->m_SubmeshIndex, expanded);
        if (from == to)
            return true;
        if (!to.empty())
            return scene.FindMaterialAsset(to) != nullptr;
        return node->m_SourceMesh && node->m_SourceMesh->m_IsMultiMesh &&
            node->m_SubmeshIndex < node->m_SourceMesh->m_SubMeshes.size() &&
            node->m_SourceMesh->m_SubMeshes[node->m_SubmeshIndex] == node->m_Mesh;
    });
}
}

std::function<bool(std::string&)> VansSceneRenderNodeBuilder::PrepareMaterialOverride(
    VansScene& scene, const Vans::VansSceneRenderNodeConfig& before, const Vans::VansSceneRenderNodeConfig& after)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!CanReplaceMaterials(scene, before, after))
        return {};
    return [&scene, before, after](std::string& error)
    {
        return ApplyMaterialOverride(scene, before, after, error);
    };
}

bool VansSceneRenderNodeBuilder::ApplyMaterialOverride(VansScene& scene,
    const Vans::VansSceneRenderNodeConfig& before, const Vans::VansSceneRenderNodeConfig& after, std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!CanReplaceMaterials(scene, before, after))
    {
        error = "Model renderer changed while preparing its material override";
        return false;
    }
    auto& renderer = *FindModelRenderer(scene, after.entityGuid);
    auto& world = *scene.GetRuntimeWorld();
    const auto entity = world.Entities().FindByGuid(after.entityGuid);
    const auto handle = world.FindComponentOwnedBy(entity, Vans::VansRuntimeComponentType_Render);
    auto* storage = world.FindStorage<Vans::VansRuntimeRenderComponent>(Vans::VansRuntimeComponentType_Render);
    auto* runtime = storage ? storage->Get(handle) : nullptr;
    if (!runtime || runtime->renderNode != renderer.m_RenderNode || runtime->renderNodes != renderer.m_RenderNodes)
    {
        error = "Model renderer references are out of sync";
        return false;
    }
    RenderNodeType serializedType;
    if (!TryParseRenderNodeType(after.type, serializedType, error))
        return false;

    struct Replacement
    {
        VansRenderNode* previous;
        MultiMeshGroup* group;
        std::unique_ptr<VansMaterial> imported;
        std::unique_ptr<VansRenderNode> node;
        bool registered = false;
    };
    std::vector<Replacement> replacements;
    VansRayTracingGeometryEdits geometry;
    bool updateGeometry = false;
    try
    {
        for (auto* previous : runtime->renderNodes)
        {
            const bool expanded = previous->m_EntityGuid.empty() && previous->m_ParentEntityGuid == after.entityGuid;
            const auto& from = before.materials.Resolve(previous->m_SubmeshIndex, expanded);
            const auto& to = after.materials.Resolve(previous->m_SubmeshIndex, expanded);
            if (from == to)
                continue;
            const auto owned = scene.m_NodeMaterials.find(previous);
            const auto* source = from.empty() ? (owned == scene.m_NodeMaterials.end() ? nullptr : owned->second)
                : static_cast<VansMaterial*>(scene.FindMaterialAsset(from));
            if (!source || source != previous->m_Material)
                throw std::runtime_error("Model renderer material changed: " + previous->m_NodeName);
            std::unique_ptr<VansMaterial> imported;
            if (to.empty())
            {
                imported = CreateImportedSubmeshMaterial(scene,
                    previous->m_SourceMesh->GetSubmeshMaterialInfo(previous->m_SubmeshIndex), previous->m_NodeName, error);
                if (!imported)
                    throw std::runtime_error(error);
            }
            auto* material = imported ? imported.get() : static_cast<VansMaterial*>(scene.FindMaterialAsset(to));
            if (!material)
                throw std::runtime_error("Model renderer material is missing: " + to);
            MultiMeshGroup* group = nullptr;
            if (!previous->m_ParentGroupKey.empty())
            {
                const auto found = scene.m_MultiMeshGroups.find(previous->m_ParentGroupKey);
                if (found == scene.m_MultiMeshGroups.end())
                    throw std::runtime_error("Model renderer group is missing");
                group = &found->second;
                if (std::find(group->childNodes.begin(), group->childNodes.end(), previous) == group->childNodes.end())
                    throw std::runtime_error("Model renderer group member is missing");
            }

            const auto type = ResolveModelNodeType(*material, expanded ? OPAQUE_NODE : serializedType,
                expanded || after.submesh.has_value(), !expanded || !after.materials.submeshMaterialOverrides.empty());
            if (type == TRANSPARENT_NODE && !IsTransparentMaterial(*material) && material->m_MaterialType != VAN_CUSTOM_SHADER)
                throw std::runtime_error("Material does not provide the transparent render layout: " + to);
            auto node = CreateRenderNode(previous->m_Device, type, after.supportShadow, after.shadowCasterMask);
            node->ShareTransform(*previous);
            node->SetTransformSlot(previous->m_TransfromIndex);
            node->SetMesh(previous->m_Mesh);
            node->SetDrawMesh(previous->m_DrawMesh);
            node->SetDrawLodMeshes(previous->m_DrawLodMeshes);
            node->m_SourceMesh = previous->m_SourceMesh;
            node->m_SubmeshIndex = previous->m_SubmeshIndex;
            node->SetMaterial(material);
            node->m_EntityGuid = previous->m_EntityGuid;
            node->m_ParentGroupKey = previous->m_ParentGroupKey;
            node->m_ParentEntityGuid = previous->m_ParentEntityGuid;
            node->m_RenderLayer = previous->m_RenderLayer;
            node->SetGroundWeatherEffects(previous->m_GroundWeatherEffects);
            node->SetInstanceRefractionGlitch(previous->HasInstanceRefractionGlitch());
            node->SetInstanceGlitchStrength(previous->InstanceGlitchStrength());
            node->SetDecalReceiverId(previous->m_DecalReceiverId);
            node->SetDecalMinimumNormalDot(previous->m_DecalMinimumNormalDot);
            node->SetRayTracingEnabled(after.rayTracingMode != "disabled" && !IsTransparentMaterial(*material));
            node->SetName(previous->m_NodeName);
            node->SetEnabled(previous->IsEnabled());
            if (!scene.StageRenderNodeDeformation(after.entityGuid, *previous, *node, error))
                throw std::runtime_error(error);
            node->CreateDescriptorSets(scene.m_Camera, scene.m_LightManager, scene.m_MaterialManager);
            std::vector<VkDescriptorSetLayout> layouts;
            std::vector<VkDescriptorSet> sets;
            const auto materialType = material->m_MaterialType;
            const bool materialSet = materialType == VAN_SKIN || materialType == VAN_CLOTH || materialType == VAN_HAIR;
            if (!node->CopyProjectDrawBindings(layouts, sets) || (materialSet && sets.size() < 5) ||
                (materialType == VAN_TRANSPARENT && sets.size() < 4))
                throw std::runtime_error("Model renderer material descriptors are incomplete: " + to);

            geometry.removedNodes.insert(previous);
            updateGeometry |= (scene.m_RayTracingGeometry && scene.m_RayTracingGeometry->meshIndices.count(previous)) ||
                (type == OPAQUE_NODE && node->IsEnabled() && node->m_RayTracingEnabled &&
                    !node->m_HasSkeletonBone && !node->m_AnimationEnabled && !node->m_ClothRenderBinding &&
                    node->m_Mesh->m_SupportRayTracing);
            replacements.push_back({previous, group, std::move(imported), std::move(node)});
        }
        // 维护点暂挂候选节点，供同一光追拓扑事务读取。组件引用继续指向旧节点。
        for (auto& replacement : replacements)
        {
            if (!scene.AdoptNodeMaterial(*replacement.node, replacement.imported, error))
                throw std::runtime_error(error);
            scene.RegistRenderNode(replacement.node.get(), replacement.node->GetNodeType());
            replacement.registered = true;
        }
        if (updateGeometry && !scene.ReplaceRayTracingGeometry(geometry, error))
            throw std::runtime_error(error);
    }
    catch (const std::exception& exception)
    {
        for (auto& replacement : replacements)
            if (replacement.registered || scene.m_NodeMaterials.count(replacement.node.get()))
                scene.DestroyRegisteredRenderNode(replacement.node.release());
        error = exception.what();
        return false;
    }

    // 资源和光追均已就绪，再交接 Transform 所有权和所有借用引用。
    auto* lod = scene.FindObjectByGuid(after.entityGuid)->GetComponent<VansScriptLodGroupComponent>();
    for (auto& replacement : replacements)
    {
        auto* previous = replacement.previous;
        auto* node = replacement.node.release();
        node->TakeTransformOwnershipFrom(*previous);
        std::replace(runtime->renderNodes.begin(), runtime->renderNodes.end(), previous, node);
        std::replace(renderer.m_RenderNodes.begin(), renderer.m_RenderNodes.end(), previous, node);
        if (runtime->renderNode == previous)
            runtime->renderNode = renderer.m_RenderNode = node;
        if (replacement.group)
            std::replace(replacement.group->childNodes.begin(), replacement.group->childNodes.end(), previous, node);
        if (lod)
            std::replace(lod->m_RenderNodes.begin(), lod->m_RenderNodes.end(), previous, node);
        scene.PublishRenderNodeDeformation(after.entityGuid, *previous, *node);
        scene.ReleaseMainRenderProxyBinding(previous, scene.m_PendingRenderMutations);
        scene.DestroyRegisteredRenderNode(previous);
    }
    storage->NotifyValueChanged(handle);
    VANS_LOG("[MaterialLiveEdit] Committed renderer material structure entity=" << after.entityGuid
        << " nodes=" << replacements.size());
    return true;
}

bool VansSceneRenderNodeBuilder::BuildScreenPassNodes(
    VansScene& scene,
    VkDevice& device,
    std::string& error)
{
    VansMesh* mesh = static_cast<VansMesh*>(scene.FindMeshAsset("fullScreenQuad"));
	if (mesh == nullptr)
	{
		error = "Required engine mesh 'fullScreenQuad' is missing";
		return false;
	}

    auto material = std::make_unique<VansDeferredMaterial>();
    material->m_MaterialType = VAN_DEFERRED;
    VansSceneMaterialBuilder::PopulateMaterialPassShaders(material.get(), VAN_DEFERRED);
    for (const auto& [pass, program] : VansSceneMaterialBuilder::GetDefaultMaterialPasses(VAN_DEFERRED))
        if (!material->HasPass(pass))
        {
            error = "Missing deferred lighting shader: " + std::string(program);
            return false;
        }
    material->SetName("DeferredMaterial");
    auto renderNode = std::make_unique<VansDeferredRenderNode>(device, DEFERRED_NODE);
    renderNode->SetMesh(mesh);
    renderNode->SetMaterial(material.get());
    renderNode->SetName("DeferredNode");
    scene.AddMaterialAsset(material.release());
    scene.RegistRenderNode(renderNode.release(), DEFERRED_NODE);

    // Scenes without an authored post-process node still need the standard display conversion.
    if (scene.GetPostProcessRenderNodes().empty())
    {
        std::unique_ptr<VansMaterial> displayMaterial = std::make_unique<VansPostProcessMaterial>();
        displayMaterial->m_MaterialType = VAN_POST_PROCESS;
        VansSceneMaterialBuilder::PopulateMaterialPassShaders(displayMaterial.get(), VAN_POST_PROCESS);
        if (!displayMaterial->HasPass(VansPass::POST_PROCESS))
        {
            error = "Required display post-process shader is missing";
            return false;
        }
        displayMaterial->SetName(MakeUniqueMaterialName(scene, "DefaultDisplayPostProcess"));

        auto displayNode = std::make_unique<VansPostProcessRenderNode>(device, POSTPROCESS_NODE);
        displayNode->SetName("DefaultDisplayPostProcess");
        displayNode->SetMesh(mesh);
        displayNode->SetMaterial(displayMaterial.get());
        if (!scene.AdoptNodeMaterial(*displayNode, displayMaterial, error))
            return false;
        scene.RegistRenderNode(displayNode.release(), POSTPROCESS_NODE);
    }
	return true;
}



VansRenderNodeBuildResult VansSceneRenderNodeBuilder::BuildRenderNode(
	VansScene& scene,
	VkDevice& device,
	const Vans::VansSceneRenderNodeConfig& sceneRenderNode)
{
	VansRenderNodeBuildResult result;
	RenderNodeType type = RenderNodeType::NONE_NODE;
	if (!TryParseRenderNodeType(sceneRenderNode.type, type, result.error))
		return result;
    std::string meshName = sceneRenderNode.mesh;

    // ── Resolve mesh ──────────────────────────────────────────────────────
    VansMesh* mesh = static_cast<VansMesh*>(scene.FindMeshAsset(meshName));
	if (!mesh || !mesh->HasGpuGeometry())
	{
		result.error = "Render node '" + sceneRenderNode.name + "' could not resolve mesh '" +
			meshName + "'";
		return result;
	}
	std::string materialName = sceneRenderNode.materials.material;
	VansMaterial* material = static_cast<VansMaterial*>(scene.FindMaterialAsset(materialName));
    VansMesh* sourceMesh = nullptr;
    uint32_t submeshIndex = UINT32_MAX;
    const bool hasSerializedSubmesh = sceneRenderNode.submesh.has_value();
    std::unique_ptr<VansMaterial> imported;

    if (hasSerializedSubmesh)
    {
        sourceMesh = mesh;
        submeshIndex = *sceneRenderNode.submesh;
        if (!sourceMesh || !sourceMesh->m_IsMultiMesh)
        {
			result.error = "Render node '" + sceneRenderNode.name + "' references submesh " +
				std::to_string(submeshIndex) + " but mesh '" + meshName +
				"' is not a loaded multi-mesh";
			return result;
        }
        if (submeshIndex >= sourceMesh->m_SubMeshes.size() || sourceMesh->m_SubMeshes[submeshIndex] == nullptr)
        {
			result.error = "Render node '" + sceneRenderNode.name + "' has invalid submesh index " +
				std::to_string(submeshIndex) + " for mesh '" + meshName + "'";
			return result;
        }

        if (!material && !materialName.empty())
        {
            result.error = "Render node '" + sceneRenderNode.name + "' could not resolve material '" + materialName + "'";
            return result;
        }

        // 每个子网格都拥有独立的顶点/索引 GPU buffer；它和普通网格一样是
        // TLAS 的完整几何单元。不得因为来源是 multi-mesh 而关闭 RT，否则
        // 场景可见墙体会从 DDGI 相交中消失。
        mesh = sourceMesh->m_SubMeshes[submeshIndex];

        if (!material)
        {
            const auto& info = sourceMesh->GetSubmeshMaterialInfo(submeshIndex);
            const auto& slot = sceneRenderNode.submeshSlotName.empty() ? info.materialName : sceneRenderNode.submeshSlotName;
            std::string name = sceneRenderNode.name.empty() ? meshName : sceneRenderNode.name;
            if (!slot.empty())
                name += "_" + slot;
            imported = CreateImportedSubmeshMaterial(scene, info, name, result.error);
            if (!imported)
                return result;
            material = imported.get();
        }
    }

    // ── Multi-mesh auto-expansion ─────────────────────────────────────────
    if (mesh && mesh->m_IsMultiMesh && !hasSerializedSubmesh)
    {
        glm::vec3 position(0), rotation(0), scale(1);
        if (sceneRenderNode.transform.has_value())
        {
            position = ToVec3(sceneRenderNode.transform->position);
            rotation = ToVec3(sceneRenderNode.transform->rotation);
            scale = ToVec3(sceneRenderNode.transform->scale);
        }
        bool supportShadow = sceneRenderNode.supportShadow;
        uint32_t shadowCasterMask = sceneRenderNode.shadowCasterMask;
        std::string parentName = sceneRenderNode.name.empty() ? "MultiMesh" : sceneRenderNode.name;

		return VansSceneRenderNodeBuilder::ExpandMultiMeshToRenderNodes(scene,
			device, mesh, parentName, sceneRenderNode.entityGuid,
			position, rotation, scale, supportShadow, shadowCasterMask,
			sceneRenderNode.rayTracingMode != "disabled",
			sceneRenderNode.materials);
	}
	if (!material)
	{
		result.error = "Render node '" + sceneRenderNode.name + "' could not resolve material '" +
			materialName + "'";
		return result;
	}

    type = ResolveModelNodeType(*material, type, hasSerializedSubmesh, true);
    auto renderNode = CreateRenderNode(device, type, sceneRenderNode.supportShadow, sceneRenderNode.shadowCasterMask);
	if (!renderNode)
	{
		result.error = "Render node '" + sceneRenderNode.name + "' was not allocated";
		return result;
    }

    if (sceneRenderNode.transform.has_value())
    {
		glm::vec3 position = ToVec3(sceneRenderNode.transform->position);
        glm::vec3 rotation = ToVec3(sceneRenderNode.transform->rotation);
        glm::vec3 scale = ToVec3(sceneRenderNode.transform->scale);
		renderNode->SetTransformData(position, rotation, scale);
	}

	renderNode->SetMesh(mesh);
	renderNode->m_SourceMesh = sourceMesh;
	renderNode->m_SubmeshIndex = submeshIndex;
	renderNode->m_EntityGuid = sceneRenderNode.entityGuid;
	renderNode->m_RenderLayer = sceneRenderNode.renderLayer;
	renderNode->m_ParentEntityGuid = sceneRenderNode.parentEntityGuid;
	renderNode->SetMaterial(material);
	if (auto* decal = dynamic_cast<VansDecalRenderNode*>(renderNode.get()))
	{
		decal->m_ImpactPoolConfig = sceneRenderNode.impactPool;
		decal->m_DecalSortPriority = sceneRenderNode.decalSortPriority;
	}
	const std::string rayTracingMode = sceneRenderNode.rayTracingMode;
	renderNode->SetRayTracingEnabled(rayTracingMode != "disabled" && !IsTransparentMaterial(*material));
	renderNode->SetName(sceneRenderNode.name);
	if (!scene.AdoptNodeMaterial(*renderNode, imported, result.error))
		return result;
	if (sourceMesh)
	{
		const std::string meshAlias = MakeUniqueMeshName(scene, (sceneRenderNode.name.empty() ? meshName : sceneRenderNode.name) + "_mesh");
		mesh->SetName(meshAlias);
		scene.AddSceneSubMeshAsset(mesh);
		result.registeredSubMeshes.push_back(mesh);
	}

	scene.RegistRenderNode(renderNode.get(), type);

	result.success = true;
	result.nodes.push_back(renderNode.release());
	return result;
}

bool VansSceneRenderNodeBuilder::BuildRenderNodes(
	VansScene& scene,
	VkDevice& device,
	const Vans::VansSceneRenderNodeConfigs& renderNodes,
	std::string& error)
{
	for (const Vans::VansSceneRenderNodeConfig& sceneRenderNode : renderNodes)
	{
		VansRenderNodeBuildResult result = BuildRenderNode(scene, device, sceneRenderNode);
		if (!result.success)
		{
			error = std::move(result.error);
			return false;
		}
	}

	return true;
}

// ===========================================================================
// Multi-mesh expansion

VansRenderNodeBuildResult VansSceneRenderNodeBuilder::ExpandMultiMeshToRenderNodes(VansScene& scene,
    VkDevice& device,
    VansMesh* multiMesh,
    const std::string& parentName,
    const std::string& parentEntityGuid,
    const glm::vec3& position,
	const glm::vec3& rotation,
	const glm::vec3& scale,
	bool supportShadow,
	uint32_t shadowCasterMask,
	bool rayTracingEnabled,
	const Vans::VansSceneModelMaterialBindings& materials)
{
	VansRenderNodeBuildResult result;
    if (!multiMesh || !multiMesh->m_IsMultiMesh)
	{
		result.error = "Multi-mesh expansion requires a loaded multi-mesh";
		return result;
	}

    const auto& subMeshes = multiMesh->m_SubMeshes;
    std::vector<VansMaterial*> overrides(subMeshes.size());
    bool hasRenderableSubMesh = false;
    for (std::size_t i = 0; i < subMeshes.size(); ++i)
    {
        auto* mesh = subMeshes[i];
        if (!mesh || mesh->GetMeshVertexCount() == 0 || mesh->GetIndexCount() < 3)
            continue;
        hasRenderableSubMesh = true;
        const auto& guid = materials.Resolve(static_cast<std::uint32_t>(i), true);
        if (guid.empty())
            continue;
        overrides[i] = static_cast<VansMaterial*>(scene.FindMaterialAsset(guid));
        if (!overrides[i])
        {
            result.error = "Multi-mesh '" + multiMesh->m_AssetName + "' could not resolve material '" + guid + "'";
            return result;
        }
    }
    if (!hasRenderableSubMesh)
    {
        result.error = "Multi-mesh '" + multiMesh->m_AssetName + "' produced no render nodes";
        return result;
    }

    const std::string resolvedParentName = parentEntityGuid.empty()
        ? MakeUniqueMultiMeshGroupName(scene, parentName) : parentName;
    const std::string groupKey = parentEntityGuid.empty() ? resolvedParentName : parentEntityGuid;
    if (resolvedParentName != parentName)
    {
        VANS_LOG_WARN("[ExpandMultiMesh] Parent group name conflict for '" << parentName
            << "', renamed to '" << resolvedParentName << "'.");
    }

    // ── Create or retrieve the multi-mesh group for hierarchy display ─────
    MultiMeshGroup& group = scene.GetOrCreateMultiMeshGroup(groupKey);
    group.parentName = resolvedParentName;
    group.parentEntityGuid = parentEntityGuid;
    group.sourceMesh = multiMesh;
    group.position   = position;
    group.rotation   = rotation;
    group.scale      = scale;
    const bool hasNodeTransformAnimation = multiMesh->m_HasNodeTransformAnimation;
    if (hasNodeTransformAnimation)
    {
        group.sharedTransformID = Vans::VansTransformStore::Allocate();
        group.ownsSharedTransform = true;
        Vans::VansTransform rootTransform = Vans::VansTransformStore::Read(group.sharedTransformID);
        rootTransform.m_Position = position;
        rootTransform.m_Rotation = rotation;
        rootTransform.m_Scale = scale;
        Vans::VansTransformStore::Write(group.sharedTransformID, rootTransform);
    }
    else
    {
        group.ownsSharedTransform = false;
    }

    const auto discardBuild = [&]
    {
        if (!result.nodes.empty())
            scene.DiscardRenderNodeBuild(result);
        else
        {
            if (group.ownsSharedTransform)
                Vans::VansTransformStore::Release(group.sharedTransformID);
            scene.m_MultiMeshGroups.erase(groupKey);
        }
    };

    for (size_t i = 0; i < subMeshes.size(); ++i)
    {
        VansMesh* subMesh = subMeshes[i];
        if (subMesh == nullptr)
        {
            VANS_LOG_WARN("[ExpandMultiMesh] Submesh[" << i << "] is null in group '"
                << resolvedParentName << "'. Skipping.");
            continue;
        }

        const uint32_t vertexCount = subMesh->GetMeshVertexCount();
        const uint32_t indexCount = subMesh->GetIndexCount();
        const uint32_t triangleCount = indexCount / 3;

        if (vertexCount == 0 || triangleCount == 0)
        {
            VANS_LOG_WARN("[ExpandMultiMesh] Submesh[" << i << "] is invalid for group '"
                << resolvedParentName << "' (vertices=" << vertexCount
                << ", triangles=" << triangleCount << "). Skipping.");
            continue;
        }

        const auto& info = multiMesh->GetSubmeshMaterialInfo(i);
        const std::string nodeBaseName = resolvedParentName + "_" + subMesh->m_SourceNodeName + "_" + info.materialName;
        auto* material = overrides[i];
        std::unique_ptr<VansMaterial> imported;
        if (!material)
        {
            imported = CreateImportedSubmeshMaterial(scene, info, nodeBaseName, result.error);
            material = imported.get();
        }
        if (!material)
        {
            discardBuild();
            return result;
        }

        const auto nodeType = ResolveModelNodeType(*material, OPAQUE_NODE, true,
            !materials.submeshMaterialOverrides.empty());
        auto renderNode = CreateRenderNode(device, nodeType, supportShadow, shadowCasterMask);

        std::string renderNodeName = MakeUniqueRenderNodeName(scene, nodeBaseName);
        std::string meshName = MakeUniqueMeshName(scene, nodeBaseName);

        renderNode->SetMesh(subMesh);
        renderNode->m_SourceMesh = multiMesh;
        renderNode->m_SubmeshIndex = static_cast<uint32_t>(i);
        renderNode->SetMaterial(material);
        renderNode->m_ParentGroupKey = groupKey;
        renderNode->m_ParentEntityGuid = parentEntityGuid;
		renderNode->SetRayTracingEnabled(rayTracingEnabled && !IsTransparentMaterial(*material));

        if (hasNodeTransformAnimation)
        {
            glm::vec3 childPosition(0.0f);
            glm::vec3 childRotation(0.0f);
            glm::vec3 childScale(1.0f);
            const glm::mat4 rootWorld =
                Vans::VansTransformStore::Read(group.sharedTransformID).GetModelMatrix();
            if (DecomposeMatrixToPRS(rootWorld * subMesh->m_SourceNodeBindModelTransform,
                                     childPosition,
                                     childRotation,
                                     childScale))
            {
                renderNode->SetTransformData(childPosition, childRotation, childScale);
            }
            else
            {
                renderNode->SetTransformData(position, rotation, scale);
            }
        }
        else if (group.childNodes.empty())
        {
            // First child owns the transform; set position from JSON.
            renderNode->SetTransformData(position, rotation, scale);
            group.sharedTransformID = renderNode->m_TransformID;
        }
        else
        {
            renderNode->ShareTransform(group.sharedTransformID);
        }
        renderNode->SetName(renderNodeName);
        if (!scene.AdoptNodeMaterial(*renderNode, imported, result.error))
        {
            discardBuild();
            return result;
        }

        // Register the sub-mesh in the scene-level lookup list so it can be found by name.
        // 子网格对象由父级 multi-mesh 持有，不能混入项目级 m_Meshes 所有权列表。
        subMesh->SetName(meshName);
        scene.AddSceneSubMeshAsset(subMesh);
		result.registeredSubMeshes.push_back(subMesh);

        scene.RegistRenderNode(renderNode.get(), nodeType);
        group.childNodes.push_back(renderNode.get());
		result.nodes.push_back(renderNode.release());

        // Shadow nodes are no longer created here — shadow passes now iterate
        // opaque nodes and use material->GetPassShader(VansPass::SHADOW).

		const char* nodeTypeName = nodeType == OPAQUE_NODE ? "OPAQUE"
			: (nodeType == HAIR_NODE ? "HAIR"
			: (nodeType == FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE ? "FORWARD_OPAQUE" : "TRANSPARENT"));
		VANS_LOG("[ExpandMultiMesh] Created render node: " << renderNodeName
				 << " (type=" << nodeTypeName << ")");
    }

	// ExpandMultiMesh 仅负责几何体到渲染节点的展开，动画由 animation component 创建。
	result.success = true;
	return result;
}

}

