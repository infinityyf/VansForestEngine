#include "../SceneRuntime/Transform/VansTransformStore.h"
#include "VansRenderNode.h"
#include "Animation/VansAnimationRenderBinding.h"
#include "PcgCore/VansPcgSplineFieldResources.h"
#include "VansPostProcessProfile.h"
#include "VansDrawSubmission.h"
#include "VansCamera.h"
#include "VansScene.h"
#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansVKDevice.h"
#include "VulkanCore/VansVKDescriptorManager.h"
#include "VulkanCore/VansDescriptorSetLayouts.h"
#include "VulkanCore/VansRenderPass.h"
#include "../../EngineCore/RenderCore/TerrainCore/VansTerrain.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
using namespace VansGraphics;

namespace
{
	std::atomic<std::uint64_t> g_RenderNodeDescriptorValidationFailures{ 0 };

	bool SameVectorInput(const glm::vec3& a, const glm::vec3& b)
	{
		return std::memcmp(&a.x, &b.x, sizeof(float) * 3) == 0;
	}

	bool SameTransformInput(const Vans::VansTransform& a, const Vans::VansTransform& b)
	{
		return SameVectorInput(a.m_Position, b.m_Position) &&
			SameVectorInput(a.m_Rotation, b.m_Rotation) && SameVectorInput(a.m_Scale, b.m_Scale);
	}

	std::array<glm::vec3, 5> LocalBoundsInputs(const VansMeshLocalOBB& local)
	{
		return { local.center, local.axes[0], local.axes[1], local.axes[2], local.halfExtent };
	}

	bool SameLocalBoundsInputs(const std::array<glm::vec3, 5>& a, const VansMeshLocalOBB& b)
	{
		return SameVectorInput(a[0], b.center) && SameVectorInput(a[1], b.axes[0]) &&
			SameVectorInput(a[2], b.axes[1]) && SameVectorInput(a[3], b.axes[2]) &&
			SameVectorInput(a[4], b.halfExtent);
	}
}

VansGraphics::VansRenderNode::VansRenderNode(VkDevice& device, RenderNodeType typee)
{
	m_Device = device;
	m_NodeType = typee;

	// Allocate ECS Data
    m_TransformID = Vans::VansTransformStore::Allocate();
	SetTransformData();
	m_DescriptorsetsDirty = true;

	m_DescriptorsetsSetDone = false;
}

VansGraphics::VansRenderNode::~VansRenderNode()
{
	DestroyDescriptorSets();

	if (m_OwnsTransform)
		Vans::VansTransformStore::Release(m_TransformID);
	//m_RenderNodeDataBuffer.DestroyVulkanBuffer();
}

bool VansGraphics::VansRenderNode::CheckRenderNodeState()
{
	if (!m_Mesh)
	{
		VANS_LOG_ERROR("[VansRenderNode] Skipping draw for node '" << m_NodeName << "': missing mesh.");
		return false;
	}

	if (!m_Material)
	{
		VANS_LOG_ERROR("[VansRenderNode] Skipping draw for node '" << m_NodeName << "': missing material.");
		return false;
	}

	return true;
}

bool VansGraphics::VansRenderNode::ValidateDescriptorBindings(
	const char* passName,
	const std::vector<VkDescriptorSetLayout>& layouts,
	const std::vector<VkDescriptorSet>& sets) const
{
	if (layouts.size() != sets.size())
	{
		g_RenderNodeDescriptorValidationFailures.fetch_add(1, std::memory_order_relaxed);
		VANS_LOG_ERROR("[VansRenderNode] Skipping draw for node '" << m_NodeName
			<< "' pass '" << (passName ? passName : "Unknown")
			<< "': descriptor layout/set count mismatch. layouts=" << layouts.size()
			<< ", sets=" << sets.size());
		return false;
	}

	for (size_t i = 0; i < layouts.size(); ++i)
	{
		if (layouts[i] == VK_NULL_HANDLE || sets[i] == VK_NULL_HANDLE)
		{
			g_RenderNodeDescriptorValidationFailures.fetch_add(1, std::memory_order_relaxed);
			VANS_LOG_ERROR("[VansRenderNode] Skipping draw for node '" << m_NodeName
				<< "' pass '" << (passName ? passName : "Unknown")
				<< "': null descriptor binding at set " << i);
			return false;
		}
	}

	return true;
}

std::uint64_t VansGraphics::VansRenderNode::GetDescriptorValidationFailureCount()
{
	return g_RenderNodeDescriptorValidationFailures.load(std::memory_order_relaxed);
}

void VansGraphics::VansRenderNode::ResetDescriptorValidationFailureCount()
{
	g_RenderNodeDescriptorValidationFailures.store(0, std::memory_order_relaxed);
}

void VansGraphics::VansRenderNode::DestroyDescriptorSets()
{
	VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(modelBufferLayout);
	VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(modelBufferDescriptorSets);

	VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(textureResourceLayout);
	VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(textureResourceDescriptorSets);

	VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(frameBufferInputLayout);
	VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(frameBufferInputDescriptorSets);

	modelBufferLayout = VK_NULL_HANDLE;
	textureResourceLayout = VK_NULL_HANDLE;
	frameBufferInputLayout = VK_NULL_HANDLE;
	modelBufferDescriptorSets.clear();
	m_AnimationDescriptorDirtySlots.fill(true);
	textureResourceDescriptorSets.clear();
	frameBufferInputDescriptorSets.clear();
	m_UsedDescSetLayouts.clear();
	m_UsedDescSets.clear();
	m_DescriptorsetsDirty = true;
	m_DescriptorsetsSetDone = false;
}

bool VansGraphics::VansRenderNode::EnsureAnimationDescriptorSets()
{
	if (!HasValidSkeletalSkinningResources() || m_Scene == nullptr)
		return false;
	if (modelBufferDescriptorSets.size() == VansCommandRecordingConfig::MaximumFramesInFlight)
		return true;
	if (!modelBufferDescriptorSets.empty())
		return false;
	const std::vector<VkDescriptorSetLayout> layouts(
		VansCommandRecordingConfig::MaximumFramesInFlight,
		m_Scene->GetVertexDeformationDescriptorSetLayout());
	if (!VansVKDescriptorManager::GetInstance()->AllocateDescriptorSet(
		layouts, modelBufferDescriptorSets, VansDescriptorLifetimeRole::ScenePersistent))
		return false;
	m_AnimationDescriptorDirtySlots.fill(true);
	return true;
}

VansMesh* VansGraphics::VansRenderNode::ResolveDrawLod(std::uint32_t level) const
{
	if (level==0 || level>m_DrawLodMeshes.size()) return m_Mesh;
	auto* mesh=m_DrawLodMeshes[level-1];
	if (!mesh || mesh==m_Mesh || m_ClothRenderBinding) return m_Mesh;
	const auto& deformation=m_VertexDeformationState;
	if (deformation.HasValidSkeletalSkinningResources())
	{
		if (BuildVertexFeatureMask()!=VANS_VERTEX_FEATURE_SKELETAL_SKINNING ||
			deformation.gpuBinding->FindLodSkinStream(mesh)==UINT32_MAX) return m_Mesh;
	}
	else if (!mesh->GetLodSkin().vertices.empty()) return m_Mesh;
	return mesh;
}

std::uint32_t VansGraphics::VansRenderNode::GetDrawSkinStream(const VansMesh* mesh) const
{
	const auto& deformation=m_VertexDeformationState;
	return mesh!=m_Mesh && deformation.gpuBinding ? deformation.gpuBinding->FindLodSkinStream(mesh)
		: deformation.submeshIndex;
}

void VansGraphics::VansRenderNode::SetDrawMesh(VansMesh* mesh)
{
	if (GetDrawMesh()==mesh) return;
	m_DrawMesh=mesh==m_Mesh?nullptr:mesh;
	if (HasValidSkeletalSkinningResources()) MarkAnimationDescriptorDirty();
}

void VansGraphics::VansRenderNode::UpdateAnimationDescriptorSetForSlot(std::uint32_t slot)
{
	if (slot >= modelBufferDescriptorSets.size() || !HasValidSkeletalSkinningResources())
		return;
	auto* descriptors = VansVKDescriptorManager::GetInstance();
	const VkDescriptorSet set = modelBufferDescriptorSets[slot];
	const auto stream=GetDrawSkinStream(GetDrawMesh());
	const auto* ids=m_VertexDeformationState.boneIDBuffer;
	const auto* weights=m_VertexDeformationState.boneWeightBuffer;
	if (stream!=UINT32_MAX && stream!=m_VertexDeformationState.submeshIndex)
	{
		ids=&m_VertexDeformationState.gpuBinding->GetBoneIdBuffer(stream);
		weights=&m_VertexDeformationState.gpuBinding->GetBoneWeightBuffer(stream);
	}
	descriptors->BeginDescriptorUpdate();
	descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_BONEID_SSBO,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ ids->GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
	descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_BONE_SSBO,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_VertexDeformationState.gpuBinding->GetCurrentPoseBuffer(slot).GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
	descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_BONEWEIGHT_SSBO,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ weights->GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
	descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_PREVIOUS_BONE_SSBO,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_VertexDeformationState.gpuBinding->GetPreviousPoseBuffer(slot).GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
    descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ m_VertexDeformationState.gpuBinding->GetCurrentPoseBuffer(slot).GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
	descriptors->CommitDescriptorUpdates();
	m_AnimationDescriptorDirtySlots[slot] = false;
}

void VansGraphics::VansRenderNode::RecreateDescriptorSets(
	VansCamera* camera,
	VansLightManager& lightManager,
	VansMaterialManager& materialManager)
{
	DestroyDescriptorSets();
	CreateDescriptorSets(camera, lightManager, materialManager);
	m_DescriptorsetsDirty = true;
}

void VansGraphics::VansRenderNode::ComputeModelDataFromTransform()
{
	const Vans::VansTransform& transform = Vans::VansTransformStore::Read(m_TransformID);
	// Write 不要求同步推进 dirty revision；逐位核对实际输入，保留所有既有写入路径。
	if (!m_ModelTransformValid || !SameTransformInput(m_ModelTransformInput, transform))
	{
		// Build model matrix
		m_ModelData.ModelMatrix = glm::translate(glm::mat4x4(1.0f), transform.m_Position);
	
		glm::vec3 radians = glm::radians(transform.m_Rotation);
		glm::mat4 rotX = glm::rotate(glm::mat4(1.0f), radians.x, glm::vec3(1, 0, 0));
		glm::mat4 rotY = glm::rotate(glm::mat4(1.0f), radians.y, glm::vec3(0, 1, 0));
		glm::mat4 rotZ = glm::rotate(glm::mat4(1.0f), radians.z, glm::vec3(0, 0, 1));
	
		// XYZ order: first X, then Y, then Z
		glm::mat4 rotationMatrix = rotZ * rotY * rotX;
		m_ModelData.ModelMatrix = m_ModelData.ModelMatrix * rotationMatrix;
	
		m_ModelData.ModelMatrix = glm::scale(m_ModelData.ModelMatrix, transform.m_Scale);
		m_ModelData.NormalMatrix = glm::transpose(glm::inverse(m_ModelData.ModelMatrix));
		m_ModelTransformInput = transform;
		m_ModelTransformValid = true;
	}
	// 贴花接收组与阈值独立于矩阵输入，必须每次刷新。
	m_ModelData.Postion = glm::vec4(transform.m_Position, static_cast<float>(m_DecalReceiverId));
	m_ModelData.Scale = glm::vec4(transform.m_Scale, m_DecalMinimumNormalDot);
}

void VansGraphics::VansRenderNode::UpdateWorldBoundsFromModelData()
{
    if (m_ClothWorldBounds)
    { m_WorldBounds=*m_ClothWorldBounds;m_HasWorldBounds=m_WorldBounds.IsValid();return; }
	m_HasWorldBounds = false;
	m_WorldBounds = VansRenderBounds{};
	if (m_Mesh == nullptr || !m_Mesh->HasLocalOBB() || m_HasSkeletonBone)
		return;

	const VansMeshLocalOBB& localOBB = m_Mesh->GetLocalOBB();
	if (!m_ModelBoundsMemo.initialized ||
		!SameLocalBoundsInputs(m_ModelBoundsMemo.localInputs, localOBB) ||
		std::memcmp(&m_ModelBoundsInput, &m_ModelData.ModelMatrix, sizeof(glm::mat4)) != 0)
	{
		m_ModelBoundsMemo.result = MakeRenderBoundsFromLocalOBB(
			localOBB.center, localOBB.axes, localOBB.halfExtent, m_ModelData.ModelMatrix);
		m_ModelBoundsMemo.localInputs = LocalBoundsInputs(localOBB);
		m_ModelBoundsInput = m_ModelData.ModelMatrix;
		m_ModelBoundsMemo.initialized = true;
	}
	m_WorldBounds = m_ModelBoundsMemo.result;
	m_HasWorldBounds = m_WorldBounds.IsValid();
}

void VansGraphics::VansRenderNode::UpdateWorldBoundsFromTransform()
{
    if (m_ClothWorldBounds)
    { m_WorldBounds=*m_ClothWorldBounds;m_HasWorldBounds=m_WorldBounds.IsValid();return; }
	m_HasWorldBounds = false;
	m_WorldBounds = VansRenderBounds{};
	if (m_Mesh == nullptr || !m_Mesh->HasLocalOBB() || m_HasSkeletonBone)
		return;

	const VansMeshLocalOBB& localOBB = m_Mesh->GetLocalOBB();
	const auto& transform = Vans::VansTransformStore::Read(m_TransformID);
	if (!m_TransformBoundsMemo.initialized ||
		!SameLocalBoundsInputs(m_TransformBoundsMemo.localInputs, localOBB) ||
		!SameTransformInput(m_TransformBoundsInput, transform))
	{
		m_TransformBoundsMemo.result = MakeRenderBoundsFromLocalOBB(
			localOBB.center, localOBB.axes, localOBB.halfExtent, transform.GetModelMatrix());
		m_TransformBoundsMemo.localInputs = LocalBoundsInputs(localOBB);
		m_TransformBoundsInput = transform;
		m_TransformBoundsMemo.initialized = true;
	}
	m_WorldBounds = m_TransformBoundsMemo.result;
	m_HasWorldBounds = m_WorldBounds.IsValid();
}

void VansGraphics::VansRenderNode::BeforeDrawCall()
{
	ComputeModelDataFromTransform();
	UpdateWorldBoundsFromModelData();
	// Initialize PrevModelMatrix to current so first frame has zero motion
	m_ModelData.PrevModelMatrix = m_ModelData.ModelMatrix;
}

bool VansGraphics::VansRenderNode::HasValidSkeletalSkinningResources() const
{
	return m_VertexDeformationState.HasValidSkeletalSkinningResources();
}

std::uint32_t VansGraphics::VansRenderNode::BuildVertexFeatureMask() const
{
	std::uint32_t mask = m_VertexDeformationState.BuildFeatureMask();
    if (m_ClothRenderBinding) return VANS_VERTEX_FEATURE_CLOTH;
	if (HasValidSkeletalSkinningResources())
		mask |= VANS_VERTEX_FEATURE_SKELETAL_SKINNING;
	return mask;
}

void VansGraphics::VansRenderNode::PrepareModelDataForRenderFrame()
{
	// Save current ModelMatrix as previous before computing new one
	m_ModelData.PrevModelMatrix = m_ModelData.ModelMatrix;

	ComputeModelDataFromTransform();
	UpdateWorldBoundsFromModelData();
}

// Helper: map node type to its primary render-pass name.
static const char* GetPrimaryPassName(VansGraphics::RenderNodeType type, bool roadDecal = false, bool splineDecal = false)
{
	using namespace VansGraphics;
	switch (type)
	{
	case OPAQUE_NODE:       return VansPass::GBUFFER;
	case HAIR_NODE:         return VansPass::HAIR_VISIBILITY;
	case FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE:
		return VansPass::FORWARD_OPAQUE_PRE_ATMOSPHERE;
	case TRANSPARENT_NODE:  return VansPass::FORWARD_TRANSPARENT;
	case POSTPROCESS_NODE:  return VansPass::POST_PROCESS;
	case DEFERRED_NODE:     return VansPass::DEFERRED;
	case DECAL_NODE:        return roadDecal ? VansPass::ROAD_DECAL_MODIFIER :
		splineDecal ? VansPass::SPLINE_DECAL_MODIFIER : VansPass::DECAL_MODIFIER;
	default:                return VansPass::GBUFFER;
	}
}

static bool UsesDrawSubmission(VansGraphics::RenderNodeType type);

void VansGraphics::VansRenderNode::Draw(VansVKCommandBuffer& cmd, GlobalStateData& globalStateData)
{
	if (!CheckRenderNodeState())
		return;
	if (UsesDrawSubmission(m_NodeType))
	{
		VANS_LOG_ERROR("[VansRenderNode] Submission-managed node '" << m_NodeName
			<< "' cannot be recorded through VansRenderNode::Draw.");
		return;
	}

	VansGraphicsShader* shader = m_Material->GetPassShader(GetPrimaryPassName(m_NodeType, m_UsesRoadDecalPass, m_UsesSplineDecalPass));
	if (!shader) return;

	if (!ValidateDescriptorBindings(GetPrimaryPassName(m_NodeType, m_UsesRoadDecalPass, m_UsesSplineDecalPass), m_UsedDescSetLayouts, m_UsedDescSets))
		return;

	VansMesh* drawMesh = GetDrawMesh();
	if (drawMesh == nullptr)
		return;
	cmd.BindMesh(*drawMesh, 0, globalStateData);

	VansVKGraphicsPipeline* pipeline = cmd.EnsureGraphicsShader(*shader, globalStateData, m_UsedDescSetLayouts);
	if (pipeline == nullptr)
		return;

	cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline, 0, m_UsedDescSets, {});

	cmd.DrawMesh(*drawMesh, *pipeline, 1);
}

static bool UsesDrawSubmission(VansGraphics::RenderNodeType type)
{
	using namespace VansGraphics;
	switch (type)
	{
	case OPAQUE_NODE:
	case HAIR_NODE:
	case FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE:
	case TRANSPARENT_NODE:
	case DECAL_NODE:
		return true;
	default:
		return false;
	}
}

bool VansGraphics::VansRenderNode::BuildPrimaryDrawPacket(
	VkDevice& device,
	GlobalStateData globalState,
	const char* passName,
	int passUser0,
	std::uint64_t orderGroup,
	std::uint64_t stableOrder,
	float cameraDepth,
	VansDrawPacket& packet)
{
	if (m_Material == nullptr || passName == nullptr)
		return false;
	return BuildPassDrawPacket(
		device,
		globalState,
		passName,
		m_Material->GetPassShader(passName),
		m_UsedDescSets,
		m_UsedDescSetLayouts,
		passUser0,
		orderGroup,
		stableOrder,
		cameraDepth,
		packet);
}

bool VansGraphics::VansRenderNode::BuildPassDrawPacket(
	VkDevice& device,
	GlobalStateData globalState,
	const char* passName,
	VansGraphicsShader* shader,
	const std::vector<VkDescriptorSet>& descriptorSets,
	const std::vector<VkDescriptorSetLayout>& descriptorSetLayouts,
	int passUser0,
	std::uint64_t orderGroup,
	std::uint64_t stableOrder,
	float cameraDepth,
	VansDrawPacket& packet)
{
	if (shader == nullptr || !CheckRenderNodeState())
		return false;
	if (!ValidateDescriptorBindings(passName, descriptorSetLayouts, descriptorSets))
		return false;
	return VansDrawSubmission::BuildPacket(
		device,
		*this,
		*shader,
		descriptorSetLayouts,
		descriptorSets,
		globalState,
		passUser0,
		orderGroup,
		stableOrder,
		cameraDepth,
		packet);
}

bool VansGraphics::VansRenderNode::PreparePipelineForDraw(VkDevice& device, GlobalStateData global_state)
{
	if (GetDrawMesh() == nullptr || m_Material == nullptr)
		return true;

	VansGraphicsShader* shader = m_Material->GetPassShader(GetPrimaryPassName(m_NodeType, m_UsesRoadDecalPass, m_UsesSplineDecalPass));
	return PreparePipelineForShader(device, global_state, shader, m_UsedDescSetLayouts, m_UsedDescSets);
}

bool VansGraphics::VansRenderNode::PreparePipelineForShader(
	VkDevice& device,
	GlobalStateData global_state,
	VansGraphicsShader* shader,
	const std::vector<VkDescriptorSetLayout>& layouts,
	const std::vector<VkDescriptorSet>& sets)
{
	VansMesh* drawMesh = GetDrawMesh();
	if (drawMesh == nullptr || shader == nullptr)
		return true;

	if (layouts.size() != sets.size())
		return true;
	for (size_t i = 0; i < layouts.size(); ++i)
	{
		if (layouts[i] == VK_NULL_HANDLE || sets[i] == VK_NULL_HANDLE)
			return true;
	}

	global_state.vertexInputAttributeDescriptions = &drawMesh->m_VertexInputAttributeDescriptions;
	global_state.vertexInputBindingDescriptions = &drawMesh->m_VertexInputBindingDescriptions;
	return shader->GetGraphicsPipeline(device, global_state, layouts) != nullptr;
}

//void VansGraphics::VansRenderNode::DrawWithMaterial(VansMaterial* material, VansVKCommandBuffer& cmd, GlobalStateData& global_state)
//{
//	BeforeDrawCall();
//
//	//apply mesh
//	cmd.BindMesh(*m_Mesh, 0, global_state);
//
//	cmd.EnsureGraphicsShader(*(material->m_Shader), global_state, m_UsedDescSetLayouts);
//
//	cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *(material->m_Shader), 0, m_UsedDescSets, {});
//
//	cmd.DrawMesh(*m_Mesh, *(material->m_Shader), 1);
//}

void VansGraphics::VansCommonRenderNode::CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager)
{
	// Set 0: Global (Camera + Lights + Materials + IBL + Bindless)
	m_UsedDescSetLayouts.push_back(m_Scene->GetGlobalDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetGlobalDescriptorSet());

	// Set 1: Per-Pass (empty for common geometry pass)
	m_UsedDescSetLayouts.push_back(m_Scene->GetEmptyPassLayout());
	m_UsedDescSets.push_back(m_Scene->GetEmptyPassDescriptorSet());

	// Set 2: Per-Object — shared Transform SSBO (all nodes, animated or not)
	m_UsedDescSetLayouts.push_back(m_Scene->GetObjectDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetObjectDescriptorSet());

	// Set 3: Per-Node Animation (Bone IDs + Bone Matrices + Bone Weights)
	// Animated nodes get a freshly allocated descriptor set with real GPU buffers.
	// Each submesh has its own bone ID and weight buffers — no offset needed.
	// Static nodes reuse the scene-shared dummy set, guarded by vertexFeatureMask.
	m_UsedDescSetLayouts.push_back(m_Scene->GetVertexDeformationDescriptorSetLayout());

	if (HasValidSkeletalSkinningResources())
	{
		if (!EnsureAnimationDescriptorSets())
			throw std::runtime_error("Failed to allocate frame-local animation descriptor sets");
		m_UsedDescSets.push_back(modelBufferDescriptorSets[0]);
		VANS_LOG("[VansCommonRenderNode] " << m_NodeName << ": per-node animation descriptor set (Set 3) created");
	}
	else
	{
		// Static node: bind shared dummy animation set — bone/weight data is never read
		m_UsedDescSets.push_back(m_Scene->GetVertexDeformationDescriptorSet());
	}

	// Set 4: Per-Material Skin Texture (albedo + normal)
	// Owned by VansSkinMaterial; built once and shared by all nodes using this material.
	if (m_Material && m_Material->m_MaterialType == VansMaterialType::VAN_SKIN)
	{
		VansSkinMaterial* skin = static_cast<VansSkinMaterial*>(m_Material);
		if (skin->m_SkinOwnedLayout == VK_NULL_HANDLE)
		{
			skin->BuildSkinTextureDescriptors();
		}
		if (skin->m_SkinOwnedLayout != VK_NULL_HANDLE && !skin->m_SkinOwnedDescSets.empty())
		{
			m_UsedDescSetLayouts.push_back(skin->m_SkinOwnedLayout);
			m_UsedDescSets.push_back(skin->m_SkinOwnedDescSets[0]);
		}
		else
		{
			VANS_LOG_ERROR("[VansCommonRenderNode] " << m_NodeName << ": skin material descriptors are not ready.");
		}
	}

	// Set 4: the seven canonical Cloth texture slots.
	// Owned by VansClothMaterial; built once and shared by all nodes using this material.
	if (m_Material && m_Material->m_MaterialType == VansMaterialType::VAN_CLOTH)
	{
		VansClothMaterial* cloth = static_cast<VansClothMaterial*>(m_Material);
		if (cloth->m_ClothOwnedLayout == VK_NULL_HANDLE)
		{
			cloth->BuildClothTextureDescriptors();
		}
		if (cloth->m_ClothOwnedLayout != VK_NULL_HANDLE && !cloth->m_ClothOwnedDescSets.empty())
		{
			m_UsedDescSetLayouts.push_back(cloth->m_ClothOwnedLayout);
			m_UsedDescSets.push_back(cloth->m_ClothOwnedDescSets[0]);
		}
		else
		{
			VANS_LOG_ERROR("[VansCommonRenderNode] " << m_NodeName << ": cloth material descriptors are not ready.");
		}
	}

	// Set 4: 发片纹理与共享 Hair 参数缓冲
	// Owned by VansHairMaterial; built once and shared by all nodes using this material.
	if (m_Material && m_Material->m_MaterialType == VansMaterialType::VAN_HAIR)
	{
		VansHairMaterial* hair = static_cast<VansHairMaterial*>(m_Material);
		if (hair->m_HairOwnedLayout == VK_NULL_HANDLE)
		{
			hair->BuildHairDescriptors(materialManager);
		}
		if (hair->m_HairOwnedLayout != VK_NULL_HANDLE && !hair->m_HairOwnedDescSets.empty())
		{
			m_UsedDescSetLayouts.push_back(hair->m_HairOwnedLayout);
			m_UsedDescSets.push_back(hair->m_HairOwnedDescSets[0]);
		}
		else
		{
			VANS_LOG_ERROR("[VansCommonRenderNode] " << m_NodeName << ": hair material descriptors are not ready.");
		}
	}

	// ── Shadow descriptor sets (Global + EmptyPass + Object + Animation) ──
	// 动画节点使用独立的每节点骨骼描述符集；静态节点使用场景共享的 dummy set。
	VkDescriptorSet shadowAnimSet = HasValidSkeletalSkinningResources()
		? modelBufferDescriptorSets[0]
		: m_Scene->GetVertexDeformationDescriptorSet();

	m_ShadowDescSetLayouts = {
		m_Scene->GetGlobalDescriptorSetLayout(),        // Set 0
		m_Scene->GetEmptyPassLayout(),                  // Set 1
		m_Scene->GetObjectDescriptorSetLayout(),        // Set 2
		m_Scene->GetVertexDeformationDescriptorSetLayout(),     // Set 3
	};
	m_ShadowDescSets = {
		m_Scene->GetGlobalDescriptorSet(),              // Set 0
		m_Scene->GetEmptyPassDescriptorSet(),           // Set 1
		m_Scene->GetObjectDescriptorSet(),              // Set 2
		shadowAnimSet,                               // Set 3
	};
	if (m_Material && m_Material->m_MaterialType == VansMaterialType::VAN_CLOTH)
	{
		auto* cloth = static_cast<VansClothMaterial*>(m_Material);
		if (cloth->m_ClothOwnedLayout == VK_NULL_HANDLE || cloth->m_ClothOwnedDescSets.empty())
			throw std::runtime_error("Cloth shadow coverage descriptors are not ready");
		m_ShadowDescSetLayouts.push_back(cloth->m_ClothOwnedLayout);
		m_ShadowDescSets.push_back(cloth->m_ClothOwnedDescSets[0]);
	}

	if (m_Material && m_Material->m_MaterialType == VansMaterialType::VAN_HAIR)
	{
		VansHairMaterial* hair = static_cast<VansHairMaterial*>(m_Material);
		if (hair->m_HairOwnedLayout != VK_NULL_HANDLE && !hair->m_HairOwnedDescSets.empty())
		{
			m_ShadowDescSetLayouts.push_back(hair->m_HairOwnedLayout);
			m_ShadowDescSets.push_back(hair->m_HairOwnedDescSets[0]);
		}
	}
}

void VansGraphics::VansCommonRenderNode::RefreshAnimationDescriptorSet()
{
	if (!m_Scene)
		return;

	if (!HasValidSkeletalSkinningResources())
		return;

	if (!EnsureAnimationDescriptorSets())
		return;

	const auto* device = m_Scene->GetRuntimeResourceDevice();
	const std::uint32_t slot = device ? device->GetFrameResourceSlot() : 0u;
	VkDescriptorSet animationSet = modelBufferDescriptorSets.at(slot);
	if (m_UsedDescSets.size() > 3)
	{
		m_UsedDescSets[3] = animationSet;
	}
	if (m_ShadowDescSets.size() > 3)
	{
		m_ShadowDescSets[3] = animationSet;
	}

}

void VansGraphics::VansCommonRenderNode::MarkAnimationDescriptorDirty()
{
	m_AnimationDescriptorDirtySlots.fill(true);
	m_DescriptorsetsDirty = true;
}

void VansGraphics::VansCommonRenderNode::UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera)
{
	UpdateDescriptorSets(materialManager);
}

void VansGraphics::VansCommonRenderNode::UpdateDescriptorSets(VansMaterialManager& materialManager)
{
	if (m_DescriptorsetsDirty)
	{
		m_AnimationDescriptorDirtySlots.fill(true);
		m_DescriptorsetsDirty = false;
	}
	if (HasValidSkeletalSkinningResources())
	{
		RefreshAnimationDescriptorSet();
		if (modelBufferDescriptorSets.empty() || m_Scene == nullptr)
			return;
		const auto* device = m_Scene->GetRuntimeResourceDevice();
		const std::uint32_t slot = device ? device->GetFrameResourceSlot() : 0u;
		if (slot < m_AnimationDescriptorDirtySlots.size() &&
			m_AnimationDescriptorDirtySlots[slot])
			UpdateAnimationDescriptorSetForSlot(slot);
	}
}

// ============================================================
// VansTransparentRenderNode
// ============================================================

void VansGraphics::VansTransparentRenderNode::CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager)
{
	// Set 0: Global (Camera UBO is universal, still needed for VP matrices)
	m_UsedDescSetLayouts.push_back(m_Scene->GetGlobalDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetGlobalDescriptorSet());

	if (m_Material->m_MaterialType == VansMaterialType::VAN_PBR_TRANSMISSION)
	{
		VansVKDevice* device = camera ? static_cast<VansVKDevice*>(camera->GetGraphicsDevice()) : nullptr;
		const VkDescriptorSetLayout passLayout = device ? device->GetTransmissionGlassPassLayout() : VK_NULL_HANDLE;
		const VkDescriptorSet passSet = device ? device->GetTransmissionGlassPassDescriptorSet(0u) : VK_NULL_HANDLE;
		if (passLayout != VK_NULL_HANDLE && passSet != VK_NULL_HANDLE)
		{
			m_UsedDescSetLayouts.push_back(passLayout);
			m_UsedDescSets.push_back(passSet);
		}
		else
		{
			m_UsedDescSetLayouts.push_back(m_Scene->GetEmptyPassLayout());
			m_UsedDescSets.push_back(m_Scene->GetEmptyPassDescriptorSet());
		}
	}
	else if (m_Material->m_MaterialType == VansMaterialType::VAN_CUSTOM_SHADER)
	{
		// Custom forward shaders consume global custom material payloads from set 0.
		// Keep set numbering contiguous so they can still bind set 2 for transforms.
		m_UsedDescSetLayouts.push_back(m_Scene->GetEmptyPassLayout());
		m_UsedDescSets.push_back(m_Scene->GetEmptyPassDescriptorSet());
	}
	else
	{
		// Set 1: Material-owned resources (layout held by VansTransparentMaterial)
		VansTransparentMaterial* trans = static_cast<VansTransparentMaterial*>(m_Material);
		if (trans->m_TransparentOwnedLayout == VK_NULL_HANDLE)
		{
			// Build layout, allocate set, and write texture bindings from shader slot order
			trans->BuildTransparentTextureDescriptors();
		}
		if (trans->m_TransparentOwnedLayout != VK_NULL_HANDLE && !trans->m_TransparentOwnedDescSets.empty())
		{
			m_UsedDescSetLayouts.push_back(trans->m_TransparentOwnedLayout);
			m_UsedDescSets.push_back(trans->m_TransparentOwnedDescSets[0]);
		}
		else
		{
			VANS_LOG_ERROR("[VansTransparentRenderNode] " << m_NodeName << ": transparent material descriptors are not ready.");
		}
	}

	// Set 2: Object Transforms SSBO (accessed via objectIndex push constant)
	m_UsedDescSetLayouts.push_back(m_Scene->GetObjectDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetObjectDescriptorSet());

	// Set 3: Vertex deformation. Static transparent nodes bind the shared dummy set.
	m_UsedDescSetLayouts.push_back(m_Scene->GetVertexDeformationDescriptorSetLayout());
	if (HasValidSkeletalSkinningResources())
	{
		if (!EnsureAnimationDescriptorSets())
			throw std::runtime_error("Failed to allocate frame-local animation descriptor sets");
		m_UsedDescSets.push_back(modelBufferDescriptorSets[0]);
	}
	else
	{
		m_UsedDescSets.push_back(m_Scene->GetVertexDeformationDescriptorSet());
	}
}

void VansGraphics::VansTransparentRenderNode::UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera)
{
	UpdateDescriptorSets(materialManager);
}

void VansGraphics::VansTransparentRenderNode::BindFrameDescriptorSets(
	VkDescriptorSet globalSet, VkDescriptorSet objectSet, std::uint32_t slot)
{
	VansRenderNode::BindFrameDescriptorSets(globalSet, objectSet, slot);
	if (slot < modelBufferDescriptorSets.size() && m_UsedDescSets.size() > 3)
		m_UsedDescSets[3] = modelBufferDescriptorSets[slot];
	if (m_Material == nullptr ||
		m_Material->m_MaterialType != VansMaterialType::VAN_PBR_TRANSMISSION ||
		m_UsedDescSets.size() < 2 || m_UsedDescSetLayouts.size() < 2)
		return;
	VansVKDevice* device = m_Scene->GetRuntimeResourceDevice();
	if (device != nullptr && m_UsedDescSetLayouts[1] == device->GetTransmissionGlassPassLayout())
		m_UsedDescSets[1] = device->GetTransmissionGlassPassDescriptorSet(slot);
}

void VansGraphics::VansTransparentRenderNode::UpdateDescriptorSets(VansMaterialManager& materialManager)
{
	if (m_DescriptorsetsDirty)
	{
		m_AnimationDescriptorDirtySlots.fill(true);
		m_DescriptorsetsDirty = false;
	}
	if (HasValidSkeletalSkinningResources())
	{
		if (!EnsureAnimationDescriptorSets() || m_Scene == nullptr)
			return;
		const auto* device = m_Scene->GetRuntimeResourceDevice();
		const std::uint32_t slot = device ? device->GetFrameResourceSlot() : 0u;
		if (slot < modelBufferDescriptorSets.size() && m_UsedDescSets.size() > 3)
			m_UsedDescSets[3] = modelBufferDescriptorSets[slot];
		if (slot < m_AnimationDescriptorDirtySlots.size() &&
			m_AnimationDescriptorDirtySlots[slot])
			UpdateAnimationDescriptorSetForSlot(slot);
	}
}

void VansGraphics::VansTransparentRenderNode::MarkAnimationDescriptorDirty()
{
	m_AnimationDescriptorDirtySlots.fill(true);
	m_DescriptorsetsDirty = true;
}

void VansGraphics::VansPostProcessRenderNode::CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager)
{
	// Set 0: Global
	m_UsedDescSetLayouts.push_back(m_Scene->GetGlobalDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetGlobalDescriptorSet());

	// Set 1: Per-Pass display conversion resources.
	VansDescriptorSetLayoutFactory::CreateAndAllocate_PostProcess(
		frameBufferInputLayout, frameBufferInputDescriptorSets,
		VansCommandRecordingConfig::MaximumFramesInFlight);

	m_UsedDescSetLayouts.push_back(frameBufferInputLayout);
	m_UsedDescSets.push_back(frameBufferInputDescriptorSets[0]);
	MarkDescriptorSetsDirty();
}

void VansGraphics::VansPostProcessRenderNode::UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera)
{
	UpdateDescriptorSets(materialManager);
}

void VansGraphics::VansPostProcessRenderNode::Draw(
	VansVKCommandBuffer& cmd, GlobalStateData& globalState)
{
	const VansVKDevice* device = m_Scene->GetRuntimeResourceDevice();
	const std::uint32_t slot = device != nullptr ? device->GetFrameResourceSlot() : 0u;
	m_UsedDescSets[1] = frameBufferInputDescriptorSets.at(slot);
	VansRenderNode::Draw(cmd, globalState);
}

void VansGraphics::VansPostProcessRenderNode::MarkDescriptorSetsDirty()
{
	m_FrameInputSetDirty.fill(true);
	m_DescriptorsetsDirty = true;
}

void VansGraphics::VansPostProcessRenderNode::UpdateDescriptorSets(VansMaterialManager& materialManager)
{
	if (!m_DescriptorsetsDirty)
	{
		return;
	}
	const VansVKDevice* device = m_Scene->GetRuntimeResourceDevice();
	const std::uint32_t slot = device != nullptr ? device->GetFrameResourceSlot() : 0u;
	if (slot >= frameBufferInputDescriptorSets.size() || !m_FrameInputSetDirty[slot])
		return;
	const VkDescriptorSet passSet = frameBufferInputDescriptorSets[slot];
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	VansVKImage* colorInput = VansRenderPassManager::GetInstance()->GetDisplayPostProcessInput();
	if (colorInput == nullptr)
		return;
	descMgr->BeginDescriptorUpdate();
	descMgr->WriteImageDescriptor(
		passSet,
		POSTPROCESS_BINDING_COLOR_INPUT,
		VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ {
			colorInput->GetSampler(),
			colorInput->GetImageView(),
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
		} });

	// 绑定 Bloom 结果贴图
	VansTexture* bloomResult = materialManager.GetRuntimeRenderTexture(VansMaterialManager::RT_BLOOM_RESULT);
	if (bloomResult)
	{
		descMgr->WriteImageDescriptor(
			passSet,
			POSTPROCESS_BINDING_BLOOM_RESULT,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{ {
				bloomResult->GetImage().GetSampler(),
				bloomResult->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_GENERAL
			} });
	}

	VansTexture* exposureCurrent = materialManager.GetRuntimeRenderTexture(VansMaterialManager::RT_EXPOSURE_CURRENT);
	if (exposureCurrent)
	{
		descMgr->WriteImageDescriptor(
			passSet,
			POSTPROCESS_BINDING_EXPOSURE_VAL,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{ {
				exposureCurrent->GetImage().GetSampler(),
				exposureCurrent->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_GENERAL
			} });
	}

	// 绑定后处理参数 UBO
	const VansVKBuffer& paramsBuffer = materialManager.m_PostProcessParamsCBBuffer[slot];
	if (paramsBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
	{
		descMgr->WriteBufferDescriptor(
			passSet,
			POSTPROCESS_BINDING_PP_PARAMS,
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			{{ paramsBuffer.GetNativeBuffer(), 0, paramsBuffer.GetBufferSize() }});
	}

	descMgr->CommitDescriptorUpdates();
	m_FrameInputSetDirty[slot] = false;
	m_DescriptorsetsDirty = std::any_of(m_FrameInputSetDirty.begin(), m_FrameInputSetDirty.end(),
		[](bool dirty) { return dirty; });
}

void VansGraphics::VansDeferredRenderNode::CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager)
{
	// Set 0: Global (Camera + Lights + Materials + IBL + Bindless)
	m_UsedDescSetLayouts.push_back(m_Scene->GetGlobalDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetGlobalDescriptorSet());

	// Set 1: Per-Pass (GBuffer inputs + screen-space effect textures merged)
	VansDescriptorSetLayoutFactory::CreateAndAllocate_DeferredLighting(frameBufferInputLayout, frameBufferInputDescriptorSets,
		2u * VansCommandRecordingConfig::MaximumFramesInFlight);

	m_UsedDescSetLayouts.push_back(frameBufferInputLayout);
	m_UsedDescSets.push_back(frameBufferInputDescriptorSets[0]);
	MarkDescriptorSetsDirty();
}

void VansGraphics::VansDeferredRenderNode::UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera)
{
	UpdateDescriptorSets(materialManager);
}

void VansGraphics::VansDeferredRenderNode::MarkDescriptorSetsDirty()
{
	auto* renderPassManager = VansRenderPassManager::GetInstance();
	const std::uint32_t targetCount = renderPassManager != nullptr
		? renderPassManager->GetDecalFrameTargetCount() : 1u;
	for (std::uint32_t slot = 0; slot < m_FrameInputSetDirty.size(); ++slot)
		m_FrameInputSetDirty[slot] = slot < targetCount;
	m_DescriptorsetsDirty = true;
}

void VansGraphics::VansDeferredRenderNode::UpdateDescriptorSets(VansMaterialManager& materialManager)
{
	if (!m_DescriptorsetsDirty)
	{
		return;
	}
	const VansVKDevice* frameDevice = m_Scene->GetRuntimeResourceDevice();
	const std::uint32_t activeSlot = frameDevice != nullptr ? frameDevice->GetFrameResourceSlot() : 0u;
	if (!m_FrameInputSetDirty[activeSlot])
		return;

	VansTexture* gtaoResult = materialManager.GetRuntimeRenderTexture(VansMaterialManager::RT_GTAO_RESULT);
	VansTexture* ssgiFilterResult = materialManager.GetRuntimeRenderTexture(VansVKSSGI::TextureFilterResult);
	VansTexture* ssrAaResult = materialManager.GetRuntimeRenderTexture(VansMaterialManager::RT_SSRAA_RESULT);
	VansTexture* screenSpaceShadow = materialManager.GetRuntimeRenderTexture(VansMaterialManager::RT_SCREEN_SPACE_SHADOW_RESULT);
	VansTexture* screenSpaceShadowHZB = materialManager.GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_RESULT);
	VansTexture* rectLightEmissive = materialManager.GetRuntimeRenderTexture(VansMaterialManager::RT_RECT_LIGHT_EMISSIVE);
	VansTexture* ambientSkyCacheX = materialManager.GetRuntimeRenderTexture(VansVKAmbientSkyCache::TextureX);
	VansTexture* ambientSkyCacheY = materialManager.GetRuntimeRenderTexture(VansVKAmbientSkyCache::TextureY);
	VansTexture* ambientSkyCacheZ = materialManager.GetRuntimeRenderTexture(VansVKAmbientSkyCache::TextureZ);
	VansVKDevice* runtimeDevice = m_Scene->GetRuntimeResourceDevice();

	if (gtaoResult == nullptr || ssgiFilterResult == nullptr || ssrAaResult == nullptr ||
		screenSpaceShadow == nullptr || screenSpaceShadowHZB == nullptr || rectLightEmissive == nullptr ||
		ambientSkyCacheX == nullptr || ambientSkyCacheY == nullptr || ambientSkyCacheZ == nullptr ||
		runtimeDevice == nullptr ||
		materialManager.m_SSGI.params.GetNativeBuffer() == VK_NULL_HANDLE ||
		materialManager.m_AmbientSkyCache.info[activeSlot].GetNativeBuffer() == VK_NULL_HANDLE ||
		!m_Scene->GetIESProfileManager()->IsGPUResourcesCreated())
	{
		// 不清除 dirty 标记，下帧重试（运行时纹理尚未就绪）
		m_DescriptorsetsDirty = true;
		return;
	}

    const auto giDescriptors = runtimeDevice->GetRayTracingContext().BuildGIConsumerDescriptors();
    if (!giDescriptors)
        return;

	auto* descMgr = VansVKDescriptorManager::GetInstance();
	auto* rp = VansRenderPassManager::GetInstance();
	const std::uint32_t gbufferTargetSlot = runtimeDevice->GetCurrentGBufferTargetSlot();
	descMgr->BeginDescriptorUpdate();
    // 每个 frame slot 有贴花/无贴花各一套；录制中的另一槽不会被 descriptor 更新覆盖。
    for (size_t setIndex = 2u * activeSlot; setIndex < 2u * (activeSlot + 1u); ++setIndex)
    {
	const std::uint32_t frameSlot = static_cast<std::uint32_t>(setIndex / 2u);
	const bool hasDecalTarget = setIndex % 2u == 0u && frameSlot < rp->GetDecalFrameTargetCount();

	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GBUFFER_0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { rp->GetNormal(gbufferTargetSlot).GetSampler(), rp->GetNormal(gbufferTargetSlot).GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GBUFFER_1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { rp->GetGbuffer0(gbufferTargetSlot).GetSampler(), rp->GetGbuffer0(gbufferTargetSlot).GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GBUFFER_2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { rp->GetGbuffer1(gbufferTargetSlot).GetSampler(), rp->GetGbuffer1(gbufferTargetSlot).GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GBUFFER_3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { rp->GetGbuffer2(gbufferTargetSlot).GetSampler(), rp->GetGbuffer2(gbufferTargetSlot).GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
    auto& treeVisibility=rp->GetTreeLocalVisibility(gbufferTargetSlot);
    descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex],DEFERRED_BINDING_TREE_LOCAL_VISIBILITY,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{treeVisibility.GetSampler(),treeVisibility.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { rp->GetDepth(gbufferTargetSlot).GetSampler(), rp->GetDepth(gbufferTargetSlot).GetImageView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GTAO, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{ { gtaoResult->GetImage().GetSampler(), gtaoResult->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SSGI, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { ssgiFilterResult->GetImage().GetSampler(), ssgiFilterResult->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SSR, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{ { ssrAaResult->GetImage().GetSampler(), ssrAaResult->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SHADOW_MAP, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { rp->GetCascadeShadowSampler(), rp->GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_PUNCTUAL_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		rp->GetPunctualShadowDescriptorInfos());
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SCREEN_SPACE_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { screenSpaceShadow->GetImage().GetSampler(), screenSpaceShadow->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_RECT_LIGHT_EMISSIVE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { rectLightEmissive->GetImage().GetSampler(), rectLightEmissive->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_IES_PROFILES, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { m_Scene->GetIESProfileManager()->GetIESProfileTexture().GetSampler(), m_Scene->GetIESProfileManager()->GetIESProfileArrayView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SCREEN_SPACE_SHADOW_HIZ, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { screenSpaceShadowHZB->GetImage().GetSampler(), screenSpaceShadowHZB->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_AMBIENT_SKY_CACHE_X, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { ambientSkyCacheX->GetImage().GetSampler(), ambientSkyCacheX->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_AMBIENT_SKY_CACHE_Y, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { ambientSkyCacheY->GetImage().GetSampler(), ambientSkyCacheY->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_AMBIENT_SKY_CACHE_Z, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { ambientSkyCacheZ->GetImage().GetSampler(), ambientSkyCacheZ->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_AMBIENT_SKY_CACHE_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{ { materialManager.m_AmbientSkyCache.info[frameSlot].GetNativeBuffer(), 0,
			materialManager.m_AmbientSkyCache.info[frameSlot].GetBufferSize() } });
	descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SCREEN_SPACE_SHADOW_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{ { materialManager.m_ScreenSpaceShadowParamsCBBuffer.GetNativeBuffer(), 0, materialManager.m_ScreenSpaceShadowParamsCBBuffer.GetBufferSize() } });
	descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_INFO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{ { materialManager.m_SSGI.params.GetNativeBuffer(), 0, materialManager.m_SSGI.params.GetBufferSize() } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_VISIBILITY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		giDescriptors->visibility);
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_IRRADIANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		giDescriptors->irradiance);
    const auto& receiverVisibility = materialManager.m_GIReceiverVisibility.current;
    descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_RECEIVER_VISIBILITY, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{receiverVisibility.GetNativeBuffer(), 0, receiverVisibility.GetBufferSize()}});
    descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_PROBE_LAYOUT, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {giDescriptors->layout});
    descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex],
        DEFERRED_BINDING_GI_PROBE_STATE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, giDescriptors->probeState);
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            VansVKImage& image = !hasDecalTarget ? rp->GetEmptyDecal()
                : channel == 0 ? rp->GetDecalColor(frameSlot)
                : channel == 1 ? rp->GetDecalNormal(frameSlot)
                : rp->GetDecalRoughness(frameSlot);
            descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex],
                DEFERRED_BINDING_DECAL_COLOR + channel, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        }
    }
	descMgr->CommitDescriptorUpdates();
	m_FrameInputSetDirty[activeSlot] = false;
	m_DescriptorsetsDirty = std::any_of(m_FrameInputSetDirty.begin(), m_FrameInputSetDirty.end(),
		[](bool dirty) { return dirty; });
}

void VansGraphics::VansDeferredRenderNode::Draw(VansVKCommandBuffer& cmd, GlobalStateData& globalState)
{
    const auto* device = m_Scene->GetRuntimeResourceDevice();
    const bool hasDecal = device && device->GetCurrentRenderSceneSnapshot().features.hasDecal;
    const std::uint32_t frameSlot = device ? device->GetFrameResourceSlot() : 0u;
    m_UsedDescSets[1] = frameBufferInputDescriptorSets[2u * frameSlot + (hasDecal ? 0u : 1u)];
    VansRenderNode::Draw(cmd, globalState);
}







// VansShadowRenderNode removed – shadow pass now uses DrawWithPassShader() on opaque nodes

// ===========================================================================
// VansWaterRenderNode — 水面渲染节点（复用 Common GBuffer 管线绘制水面平面）
// ===========================================================================
#include "WaterCore/VansWaterMaterial.h"

void VansGraphics::VansWaterRenderNode::CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager)
{
	// Set 0: Global（Camera + Lights + Materials + IBL + Bindless）
	m_UsedDescSetLayouts.push_back(m_Scene->GetGlobalDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetGlobalDescriptorSet());

	// Set 1: Per-Pass（empty，水面暂用空集占位）
	m_UsedDescSetLayouts.push_back(m_Scene->GetEmptyPassLayout());
	m_UsedDescSets.push_back(m_Scene->GetEmptyPassDescriptorSet());

	// Set 2: Per-Object（Transform SSBO）
	m_UsedDescSetLayouts.push_back(m_Scene->GetObjectDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetObjectDescriptorSet());

	// Set 3: Animation（水面为静态，绑定共享 dummy set）
	m_UsedDescSetLayouts.push_back(m_Scene->GetVertexDeformationDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetVertexDeformationDescriptorSet());
}

void VansGraphics::VansWaterRenderNode::UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera)
{
	UpdateDescriptorSets(materialManager);
}

void VansGraphics::VansWaterRenderNode::UpdateDescriptorSets(VansMaterialManager& materialManager)
{
	if (!m_DescriptorsetsDirty)
		return;
	m_DescriptorsetsDirty = false;
}

void VansGraphics::VansWaterRenderNode::Draw(VansVKCommandBuffer& cmd, GlobalStateData& global_state)
{
	// 复用基类 Common Draw（使用 m_Material 中记录的 PBR/Water shader）
	VansRenderNode::Draw(cmd, global_state);
}

// ===========================================================================

VansGraphics::VansTerrainRenderNode::VansTerrainRenderNode(VansVKDevice* device, const TerrainConfig& config, RenderNodeType type) : VansRenderNode(device->GetLogicDevice(), TERRAIN_NODE)
{
	m_Terrain = new VansTerrain();
	m_Terrain->Init(device, config);
}

VansGraphics::VansTerrainRenderNode::~VansTerrainRenderNode()
{
	delete m_Terrain;
	m_Terrain = nullptr;
}

void VansGraphics::VansTerrainRenderNode::CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager)
{
	// Set 0: Global (Camera + Lights + Materials + IBL + Bindless)
	m_UsedDescSetLayouts.push_back(m_Scene->GetGlobalDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetGlobalDescriptorSet());

	// Set 1: Per-Pass (terrain-specific: heightmap + albedo)
	m_UsedDescSetLayouts.push_back(m_Terrain->m_DescriptorSetLayout);
	m_UsedDescSets.push_back(m_Terrain->m_DescriptorSets[0]);
}

void VansGraphics::VansTerrainRenderNode::UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera)
{
	UpdateDescriptorSets(materialManager);
}

void VansGraphics::VansTerrainRenderNode::UpdateDescriptorSets(VansMaterialManager& materialManager)
{
	if (!m_DescriptorsetsDirty)
	{
		return;
	}
	m_DescriptorsetsDirty = false;


}

void VansGraphics::VansTerrainRenderNode::Draw(VansVKCommandBuffer& cmd, GlobalStateData& global_state)
{
	auto layouts=m_UsedDescSetLayouts;auto sets=m_UsedDescSets;
	if (const auto* fields=m_Scene->GetSplineFieldResources())
	{layouts.push_back(fields->Layout());sets.push_back(fields->DescriptorSet());}
	m_Terrain->Draw(cmd, global_state, layouts, sets);
}

void VansGraphics::VansTerrainRenderNode::DrawShadow(VansVKCommandBuffer& cmd, GlobalStateData& global_state)
{
	auto layouts=m_UsedDescSetLayouts;auto sets=m_UsedDescSets;
	if (const auto* fields=m_Scene->GetSplineFieldResources())
	{layouts.push_back(fields->Layout());sets.push_back(fields->DescriptorSet());}
	m_Terrain->DrawShadow(cmd, global_state, layouts, sets);
}

// ═══════════════════════════════════════════════════════════════════════════════
// VansVegetationRenderNode — GPU-driven grass (indirect draw)
// ═══════════════════════════════════════════════════════════════════════════════
#include "VegetationCore/VansVegetationSystem.h"
#include "VegetationCore/VansVegetationCollection.h"

void VansGraphics::VansVegetationRenderNode::CreateDescriptorSets(VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager)
{
	if (!m_VegetationCollection)
	{
		VANS_LOG_WARN("[VegetationRenderNode] Missing vegetation collection.");
		return;
	}

	// Set 0: Global (Camera + Lights + Materials + IBL + Bindless)
	m_UsedDescSetLayouts.push_back(m_Scene->GetGlobalDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetGlobalDescriptorSet());

	// Set 1: Per-Pass (empty — vegetation has no pass-specific uniforms)
	m_UsedDescSetLayouts.push_back(m_Scene->GetEmptyPassLayout());
	m_UsedDescSets.push_back(m_Scene->GetEmptyPassDescriptorSet());

	// Set 2: Per-Object — shared Transform SSBO
	m_UsedDescSetLayouts.push_back(m_Scene->GetObjectDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetObjectDescriptorSet());

	// Set 3+ (draw desc + grass textures) are bound per-config inside
	// VansVegetationSystem::Draw() and are NOT stored here.

	m_VegetationCollection->ForEach([&](VansVegetationSystem& system) {
	system.SetGlobalDescriptorSet(
		m_Scene->GetGlobalDescriptorSetLayout(),
		m_Scene->GetGlobalDescriptorSet());

	// Ensure grass texture descriptors are built for every material in configs
	for (auto& cfg : system.GetRenderConfigsGPU())
	{
		if (cfg.material && cfg.material->m_MaterialType == VansMaterialType::VAN_GRASS)
		{
			VansGrassMaterial* grass = static_cast<VansGrassMaterial*>(cfg.material);
			if (grass->m_GrassOwnedLayout == VK_NULL_HANDLE)
				grass->BuildGrassTextureDescriptors();
		}
	}

	});
	m_DescriptorsetsSetDone = true;
}

void VansGraphics::VansVegetationRenderNode::UpdateRenderData(VansVKDevice* device, VansMaterialManager& materialManager, VansLightManager& lightManager, VansCamera* camera)
{
	// GPU-driven — no per-frame CPU data upload needed
	UpdateDescriptorSets(materialManager);
}

void VansGraphics::VansVegetationRenderNode::UpdateDescriptorSets(VansMaterialManager& materialManager)
{
	if (!m_DescriptorsetsDirty)
		return;
	m_DescriptorsetsDirty = false;
}

void VansGraphics::VansVegetationRenderNode::Draw(VansVKCommandBuffer& cmd, GlobalStateData& global_state)
{
    if (!m_VegetationCollection) return;
	const auto* frameDevice = m_Scene->GetRuntimeResourceDevice();
	const uint32_t frameSlot = frameDevice ? frameDevice->GetFrameResourceSlot() : 0u;
    {
    VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(), "Vegetation Grass GBuffer");
    m_VegetationCollection->ForEachViewRelevant([&](VansVegetationSystem& system) {
		system.Draw(cmd,global_state,m_UsedDescSetLayouts,m_UsedDescSets,m_TransfromIndex);
    });
    }
    {
    VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(), "Vegetation Tree GBuffer");
    m_VegetationCollection->ForEach([&](VansVegetationSystem& system) {
        system.DrawTrees(cmd,global_state,m_UsedDescSetLayouts,m_UsedDescSets,m_TransfromIndex,frameSlot);
    });
    }
}
void VansGraphics::VansVegetationRenderNode::DrawShadow(VansVKCommandBuffer& cmd, GlobalStateData& global_state)
{
    if (!m_VegetationCollection) return;
	const auto* frameDevice = m_Scene->GetRuntimeResourceDevice();
	const uint32_t frameSlot = frameDevice ? frameDevice->GetFrameResourceSlot() : 0u;
    const int cascade = global_state.cascadeIndex;
    if (cascade < 0) return;
    if (cascade < static_cast<int>(VansVegetationSystem::GrassShadowCascadeCount))
    {
        VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(), "Vegetation Grass Cascade Shadow");
        m_VegetationCollection->ForEachViewRelevant([&](VansVegetationSystem& system) {
            system.DrawGrassCascadeShadow(cmd,global_state,m_UsedDescSetLayouts,m_UsedDescSets,cascade);
        });
    }
    constexpr int firstFar = static_cast<int>(VansVegetationSystem::MeshTreeShadowCascadeCount);
    const VansDirectionalLight* light = nullptr;
    if (frameDevice && cascade < static_cast<int>(VansVegetationSystem::TreeShadowCascadeCount))
    {
        const auto& lights = frameDevice->GetCurrentRenderSceneSnapshot().light.directionalLights;
        if (!lights.empty()) light = &lights.front();
    }
    const bool sharesMeshCasters = light && cascade == firstFar;
    if (cascade < firstFar || sharesMeshCasters)
    {
        const float alphaFootprintScale = sharesMeshCasters
            ? light->m_CascadeTexelSize[firstFar - 1] / light->m_CascadeTexelSize[firstFar]
            : 1.0f;
        std::optional<VansRenderClipFrustum> visibilityFrustum;
        if (light) visibilityFrustum.emplace(light->m_ShadowMatrix[(std::min)(cascade, firstFar - 1)]);
        const char* scope = cascade < firstFar ? "Vegetation Tree Cascade Shadow" :
            "Vegetation Tree Cascade Overlap Shadow";
        VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(), scope);
        m_VegetationCollection->ForEach([&](VansVegetationSystem& system) {
            system.DrawTreeCascadeShadow(cmd,global_state,m_UsedDescSetLayouts,m_UsedDescSets,
                m_TransfromIndex,frameSlot,alphaFootprintScale,visibilityFrustum ? &*visibilityFrustum : nullptr);
        });
    }
    if (light && cascade >= firstFar)
    {
        VANS_PROFILE_SCOPE("Vegetation::FarTreeShadow", Vans::ProfileCategory::CommandRecord);
        const VansRenderClipFrustum frustum(light->m_ShadowMatrix[cascade]);
        VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(), "Vegetation Tree Cascade 3 Billboard Shadow");
        m_VegetationCollection->ForEach([&](VansVegetationSystem& system) {
            system.DrawFarTreeCascadeShadow(cmd,global_state,m_UsedDescSetLayouts,m_UsedDescSets,frustum,frameSlot);
        });
    }
}
// ── VansDecalRenderNode ────────────────────────────────────────────────────
void VansGraphics::VansDecalRenderNode::CreateDescriptorSets(
	VansCamera* camera, VansLightManager& lightManager, VansMaterialManager& materialManager)
{
	// Set 0: Global（Camera / Lights / 材质 payload / Bindless 纹理）
	m_UsedDescSetLayouts.push_back(m_Scene->GetGlobalDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetGlobalDescriptorSet());

	// Set 1: DecalPass（GBuffer2 重建世界坐标，GBuffer1 判定接收材质）
	m_UsedDescSetLayouts.push_back(m_Scene->GetDecalPassLayout());
	const VansVKDevice* frameDevice = m_Scene->GetRuntimeResourceDevice();
	const std::uint32_t frameSlot = frameDevice ? frameDevice->GetFrameResourceSlot() : 0u;
	m_UsedDescSets.push_back(m_Scene->GetDecalPassDescriptorSet(frameSlot));

	// Set 2: Object（变换 SSBO）
	m_UsedDescSetLayouts.push_back(m_Scene->GetObjectDescriptorSetLayout());
	m_UsedDescSets.push_back(m_Scene->GetObjectDescriptorSet());
}

void VansGraphics::VansDecalRenderNode::BindFrameDescriptorSets(
	VkDescriptorSet globalSet, VkDescriptorSet objectSet, std::uint32_t slot)
{
	VansRenderNode::BindFrameDescriptorSets(globalSet, objectSet, slot);
	if (m_UsedDescSets.size() > 1)
		m_UsedDescSets[1] = m_Scene->GetDecalPassDescriptorSet(slot);
}
