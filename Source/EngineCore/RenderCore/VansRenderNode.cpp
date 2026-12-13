#include "../SceneRuntime/Transform/VansTransformStore.h"
#include "VansRenderNode.h"
#include "Animation/VansAnimationRenderBinding.h"
#include "PcgCore/VansPcgSplineFieldResources.h"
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
}

VansGraphics::VansRenderNode::VansRenderNode(VkDevice& device, RenderNodeType typee)
{
	m_Device = device;
	m_NodeType = typee;

	// Allocate ECS Data
    m_TransformIDValue = Vans::VansTransformStore::Allocate();
    m_TransformBindingGeneration=Vans::VansTransformStore::GetGeneration(m_TransformIDValue);
	SetTransformData();
	// 公开 Prepare 可先于 BeforeDrawCall；构造时即建立完整模型与零运动历史。
	ComputeModelDataFromTransform();
	m_ModelDataValue.PrevModelMatrix = m_ModelDataValue.ModelMatrix;
	m_DescriptorsetsDirty = true;

	m_DescriptorsetsSetDone = false;
}

VansGraphics::VansRenderNode::~VansRenderNode()
{
	for(const auto& source:m_MeshSourceObservers)source.first->RemoveSourceChangeObserver(source.second);
	if(m_DependencyMaterial)m_DependencyMaterial->UnregisterRenderNodeDependent(*this);
	DestroyDescriptorSets();

	if (m_OwnsTransformValue && m_TransformBindingGeneration!=0 &&
        Vans::VansTransformStore::GetGeneration(m_TransformIDValue)==m_TransformBindingGeneration)
		Vans::VansTransformStore::Release(m_TransformIDValue);
	//m_RenderNodeDataBuffer.DestroyVulkanBuffer();
}

void VansGraphics::VansRenderNode::NotifySourceChanged(VansRenderNodeChange change)
{
    if(m_SourceChangeObserver)m_SourceChangeObserver(*this,change);
}

void VansGraphics::VansRenderNode::SetMaterial(VansMaterial* material)
{
    if(m_MaterialValue==material && m_DependencyMaterial==material)return;
    if(m_DependencyMaterial)m_DependencyMaterial->UnregisterRenderNodeDependent(*this);
    m_MaterialValue=material;m_DependencyMaterial=material;
    if(material)material->RegisterRenderNodeDependent(*this);
    ReleaseMaterialDrawBindings();
    NotifySourceChanged(VansRenderNodeChange::Resources);
}

void VansGraphics::VansRenderNode::SetMesh(VansMesh* mesh)
{
    if(m_MeshValue==mesh)return;
    m_MeshValue=mesh;
    RefreshMeshSourceObservers();
    if(m_PrimaryDescriptorsPublished)PublishMaterialDrawBindings();
    NotifySourceChanged(VansRenderNodeChange::Geometry);
}

void VansGraphics::VansRenderNode::SetDrawLodMeshes(std::vector<VansMesh*> meshes)
{
    if(m_DrawLodMeshesValue==meshes)return;
    m_DrawLodMeshesValue=std::move(meshes);
    RefreshMeshSourceObservers();
    if(m_PrimaryDescriptorsPublished)PublishMaterialDrawBindings();
    NotifySourceChanged(VansRenderNodeChange::Geometry);
}

void VansGraphics::VansRenderNode::SetGroundWeatherEffects(std::uint32_t effects)
{ if(m_GroundWeatherEffectsValue!=effects){m_GroundWeatherEffectsValue=effects;NotifySourceChanged(VansRenderNodeChange::DrawState);} }
void VansGraphics::VansRenderNode::SetRayTracingEnabled(bool enabled)
{ if(m_RayTracingEnabledValue!=enabled){m_RayTracingEnabledValue=enabled;NotifySourceChanged(VansRenderNodeChange::DrawState);} }
void VansGraphics::VansRenderNode::SetSkeletonBoneEnabled(bool enabled)
{ if(m_HasSkeletonBoneValue!=enabled){m_HasSkeletonBoneValue=enabled;NotifySourceChanged(VansRenderNodeChange::Resources);} }
void VansGraphics::VansRenderNode::SetAnimationEnabled(bool enabled)
{ if(m_AnimationEnabledValue!=enabled){m_AnimationEnabledValue=enabled;NotifySourceChanged(VansRenderNodeChange::DrawState);} }
void VansGraphics::VansRenderNode::SetTransformSlot(std::int32_t slot)
{ if(m_TransfromIndexValue!=slot){m_TransfromIndexValue=slot;NotifySourceChanged(VansRenderNodeChange::Resources);} }

void VansGraphics::VansRenderNode::ShareTransform(const VansRenderNode& source)
{
    if(source.m_TransformBindingGeneration==0 || !Vans::VansTransformStore::IsAllocated(source.m_TransformIDValue) ||
        Vans::VansTransformStore::GetGeneration(source.m_TransformIDValue)!=source.m_TransformBindingGeneration)
        throw std::invalid_argument("Replacement source no longer owns its registered transform generation");
    ShareTransform(source.m_TransformIDValue);
    m_ModelDataValue=source.m_ModelDataValue;m_ModelDataInitialized=source.m_ModelDataInitialized;
    m_ModelTransformId=source.m_ModelTransformId;m_ModelTransformRevision=source.m_ModelTransformRevision;
}

void VansGraphics::VansRenderNode::TakeTransformOwnershipFrom(VansRenderNode& previous)
{
    if(m_TransformIDValue!=previous.m_TransformIDValue || m_TransformBindingGeneration==0 ||
        m_TransformBindingGeneration!=previous.m_TransformBindingGeneration ||
        !Vans::VansTransformStore::IsAllocated(m_TransformIDValue) ||
        Vans::VansTransformStore::GetGeneration(m_TransformIDValue)!=m_TransformBindingGeneration)
        throw std::invalid_argument("Transform ownership commit requires the same live prepared binding");
    if(this==&previous || !previous.m_OwnsTransformValue)return;
    if(m_OwnsTransformValue)throw std::logic_error("Transform ownership commit target must be a borrower");
    m_OwnsTransformValue=true;previous.m_OwnsTransformValue=false;
}
void VansGraphics::VansRenderNode::SetClothWorldBounds(std::optional<VansRenderBounds> bounds)
{ m_ClothWorldBoundsValue=std::move(bounds);NotifySourceChanged(VansRenderNodeChange::Geometry); }
void VansGraphics::VansRenderNode::SetClothRenderBinding(VansClothRenderBinding* binding)
{ if(m_ClothRenderBindingValue!=binding){m_ClothRenderBindingValue=binding;NotifySourceChanged(VansRenderNodeChange::Resources);} }
void VansGraphics::VansRenderNode::SetDecalReceiverId(std::uint32_t receiver)
{ if(m_DecalReceiverIdValue!=receiver){m_DecalReceiverIdValue=receiver;NotifySourceChanged(VansRenderNodeChange::DrawState);} }
void VansGraphics::VansRenderNode::SetDecalMinimumNormalDot(float value)
{ if(m_DecalMinimumNormalDotValue!=value){m_DecalMinimumNormalDotValue=value;NotifySourceChanged(VansRenderNodeChange::DrawState);} }
void VansGraphics::VansRenderNode::SetVertexDeformationState(VansVertexDeformationState state)
{
    const auto& old=m_VertexDeformationStateValue;
    if(old.featureMask==state.featureMask && old.poseSource==state.poseSource && old.gpuBinding==state.gpuBinding &&
       old.submeshIndex==state.submeshIndex && old.boneIDBuffer==state.boneIDBuffer && old.boneWeightBuffer==state.boneWeightBuffer)return;
    m_VertexDeformationStateValue=state;NotifySourceChanged(VansRenderNodeChange::Resources);
}

void VansGraphics::VansRenderNode::PublishMaterialDrawBindings()
{
    RefreshMeshSourceObservers();
    if(m_DependencyMaterial!=m_MaterialValue)
    {
        if(m_DependencyMaterial)m_DependencyMaterial->UnregisterRenderNodeDependent(*this);
        m_DependencyMaterial=m_MaterialValue;
        if(m_DependencyMaterial)m_DependencyMaterial->RegisterRenderNodeDependent(*this);
    }
    if(m_NodeType!=OPAQUE_NODE && m_NodeType!=HAIR_NODE)return;
    MaterialDrawBindings prepared;
    CollectMaterialDrawBindings(prepared);
    for(const auto& entry:prepared)entry.binding->passBinding->shader->RetainDrawBinding(*entry.binding);
    ReleaseMaterialDrawBindings();m_MaterialDrawBindings.swap(prepared);m_PrimaryDescriptorsPublished=true;
}

void VansGraphics::VansRenderNode::ReleaseMaterialDrawBindings()
{
    for(const auto& entry:m_MaterialDrawBindings)entry.binding->passBinding->shader->ReleaseDrawBinding(*entry.binding);
    m_MaterialDrawBindings.clear();
}

void VansGraphics::VansRenderNode::AppendMaterialDrawBinding(MaterialDrawBindings& prepared,
    VansMesh* mesh,std::string_view passName,const VansMaterialPassBinding* pass,
    const std::vector<VkDescriptorSetLayout>& layouts)
{
    if(!mesh || !pass || layouts.empty() || std::any_of(prepared.begin(),prepared.end(),
        [&](const auto& entry){return entry.mesh==mesh && entry.pass==passName;}))return;
    const auto geometry=mesh->GetDrawGeometry();
    if(!geometry.vertexBuffer || !geometry.indexBuffer)throw std::runtime_error("Material draw mesh buffers are not published");
    prepared.push_back({mesh,passName,&pass->shader->PublishDrawBinding(*mesh,layouts)});
}

void VansGraphics::VansRenderNode::CollectMaterialDrawBindings(MaterialDrawBindings& prepared)
{
    const auto* gbuffer=m_MaterialValue?m_MaterialValue->GetGBufferPassBinding():nullptr;
    if(m_NodeType!=OPAQUE_NODE || !gbuffer || m_UsedDescSets.empty())return;
    if(!gbuffer->instancedDrawEligible)
        throw std::invalid_argument("Opaque GBuffer resource requires descriptor-backed zero-push instance ABI");
    if(!ValidateDescriptorBindings(VansPass::GBUFFER,m_UsedDescSetLayouts,m_UsedDescSets))
        throw std::runtime_error("GBuffer descriptor resource publication failed");
    AppendMaterialDrawBinding(prepared,m_MeshValue,VansPass::GBUFFER,gbuffer,m_UsedDescSetLayouts);
    for(auto* mesh:m_DrawLodMeshesValue)AppendMaterialDrawBinding(prepared,mesh,VansPass::GBUFFER,gbuffer,m_UsedDescSetLayouts);
}

void VansGraphics::VansCommonRenderNode::CollectMaterialDrawBindings(MaterialDrawBindings& prepared)
{
    VansRenderNode::CollectMaterialDrawBindings(prepared);
    if(!m_Material)return;
    AppendMaterialDrawBinding(prepared,m_Mesh,VansPass::SHADOW,m_Material->GetShadowPassBinding(),m_ShadowDescSetLayouts);
    AppendMaterialDrawBinding(prepared,m_Mesh,VansPass::PUNCTUAL_SHADOW,m_Material->GetPunctualShadowPassBinding(),m_ShadowDescSetLayouts);
    for(auto* mesh:m_DrawLodMeshes)
    {
        AppendMaterialDrawBinding(prepared,mesh,VansPass::SHADOW,m_Material->GetShadowPassBinding(),m_ShadowDescSetLayouts);
        AppendMaterialDrawBinding(prepared,mesh,VansPass::PUNCTUAL_SHADOW,m_Material->GetPunctualShadowPassBinding(),m_ShadowDescSetLayouts);
    }
}

void VansGraphics::VansRenderNode::RefreshMeshSourceObservers()
{
    std::vector<VansMesh*> meshes;
    if(m_MeshValue)meshes.push_back(m_MeshValue);
    for(auto* mesh:m_DrawLodMeshesValue)
        if(mesh && std::find(meshes.begin(),meshes.end(),mesh)==meshes.end())meshes.push_back(mesh);
    for(auto it=m_MeshSourceObservers.begin();it!=m_MeshSourceObservers.end();)
    {
        if(std::find(meshes.begin(),meshes.end(),it->first)!=meshes.end()){++it;continue;}
        it->first->RemoveSourceChangeObserver(it->second);it=m_MeshSourceObservers.erase(it);
    }
    for(auto* mesh:meshes)
    {
        if(std::any_of(m_MeshSourceObservers.begin(),m_MeshSourceObservers.end(),
            [mesh](const auto& entry){return entry.first==mesh;}))continue;
        const auto token=mesh->AddSourceChangeObserver([this,mesh](VansMesh::SourceChange change)
        {
            if(change==VansMesh::SourceChange::Destroyed)
            {
                m_MeshSourceObservers.erase(std::remove_if(m_MeshSourceObservers.begin(),m_MeshSourceObservers.end(),
                    [mesh](const auto& entry){return entry.first==mesh;}),m_MeshSourceObservers.end());
                if(m_MeshValue==mesh)m_MeshValue=nullptr;if(m_DrawMeshValue==mesh)m_DrawMeshValue=nullptr;
                for(auto& lod:m_DrawLodMeshesValue)if(lod==mesh)lod=nullptr;
                ReleaseMaterialDrawBindings();NotifySourceChanged(VansRenderNodeChange::Resources);return;
            }
            if(change==VansMesh::SourceChange::GpuGeometry && m_PrimaryDescriptorsPublished)PublishMaterialDrawBindings();
            NotifySourceChanged(VansRenderNodeChange::Geometry);
        });
        m_MeshSourceObservers.push_back({mesh,token});
    }
}

const VansGraphics::VansGraphicsDrawBinding* VansGraphics::VansRenderNode::GetPublishedDrawBinding(const VansMesh* mesh,std::string_view pass) const
{
    const auto found=std::find_if(m_MaterialDrawBindings.begin(),m_MaterialDrawBindings.end(),
        [mesh,pass](const auto& entry){return entry.mesh==mesh && entry.pass==pass;});
    return found!=m_MaterialDrawBindings.end()?found->binding:nullptr;
}

bool VansGraphics::VansRenderNode::CheckRenderNodeState()
{
	if (!m_MeshValue)
	{
		VANS_LOG_ERROR("[VansRenderNode] Skipping draw for node '" << m_NodeNameValue << "': missing mesh.");
		return false;
	}

	if (!m_MaterialValue)
	{
		VANS_LOG_ERROR("[VansRenderNode] Skipping draw for node '" << m_NodeNameValue << "': missing material.");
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
		VANS_LOG_ERROR("[VansRenderNode] Skipping draw for node '" << m_NodeNameValue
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
			VANS_LOG_ERROR("[VansRenderNode] Skipping draw for node '" << m_NodeNameValue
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
    m_PrimaryDescriptorsPublished=false;ReleaseMaterialDrawBindings();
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
	if (level==0 || level>m_DrawLodMeshesValue.size()) return m_MeshValue;
	auto* mesh=m_DrawLodMeshesValue[level-1];
	if (!mesh || mesh==m_MeshValue || m_ClothRenderBindingValue) return m_MeshValue;
	const auto& deformation=m_VertexDeformationStateValue;
	if (deformation.HasValidSkeletalSkinningResources())
	{
		if (BuildVertexFeatureMask()!=VANS_VERTEX_FEATURE_SKELETAL_SKINNING ||
			deformation.gpuBinding->FindLodSkinStream(mesh)==UINT32_MAX) return m_MeshValue;
	}
	else if (!mesh->GetLodSkin().vertices.empty()) return m_MeshValue;
	return mesh;
}

std::uint32_t VansGraphics::VansRenderNode::GetDrawSkinStream(const VansMesh* mesh) const
{
	const auto& deformation=m_VertexDeformationStateValue;
	return mesh!=m_MeshValue && deformation.gpuBinding ? deformation.gpuBinding->FindLodSkinStream(mesh)
		: deformation.submeshIndex;
}

void VansGraphics::VansRenderNode::SetDrawMesh(VansMesh* mesh)
{
	if (GetDrawMesh()==mesh) return;
	m_DrawMeshValue=mesh==m_MeshValue?nullptr:mesh;
	if (HasValidSkeletalSkinningResources()) MarkAnimationDescriptorDirty();
}

void VansGraphics::VansRenderNode::UpdateAnimationDescriptorSetForSlot(std::uint32_t slot)
{
	if (slot >= modelBufferDescriptorSets.size() || !HasValidSkeletalSkinningResources())
		return;
	auto* descriptors = VansVKDescriptorManager::GetInstance();
	const VkDescriptorSet set = modelBufferDescriptorSets[slot];
	const auto stream=GetDrawSkinStream(GetDrawMesh());
	const auto* ids=m_VertexDeformationStateValue.boneIDBuffer;
	const auto* weights=m_VertexDeformationStateValue.boneWeightBuffer;
	if (stream!=UINT32_MAX && stream!=m_VertexDeformationStateValue.submeshIndex)
	{
		ids=&m_VertexDeformationStateValue.gpuBinding->GetBoneIdBuffer(stream);
		weights=&m_VertexDeformationStateValue.gpuBinding->GetBoneWeightBuffer(stream);
	}
	descriptors->BeginDescriptorUpdate();
	descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_BONEID_SSBO,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ ids->GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
	descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_BONE_SSBO,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_VertexDeformationStateValue.gpuBinding->GetCurrentPoseBuffer(slot).GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
	descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_BONEWEIGHT_SSBO,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ weights->GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
	descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_PREVIOUS_BONE_SSBO,
		VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{ m_VertexDeformationStateValue.gpuBinding->GetPreviousPoseBuffer(slot).GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
    descriptors->WriteBufferDescriptor(set, VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ m_VertexDeformationStateValue.gpuBinding->GetCurrentPoseBuffer(slot).GetNativeBuffer(), 0, VK_WHOLE_SIZE }});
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

bool VansGraphics::VansRenderNode::ComputeModelDataFromTransform()
{
    if(m_TransformBindingGeneration==0 || Vans::VansTransformStore::GetGeneration(m_TransformIDValue)!=m_TransformBindingGeneration)return false;
	const auto revision = Vans::VansTransformStore::GetValueRevision(m_TransformIDValue);
	if (m_ModelTransformId != m_TransformIDValue || m_ModelTransformRevision != revision)
	{
        const bool initialized=m_ModelDataInitialized;
        ModelDataStruct previous;if(initialized)previous=m_ModelDataValue;
		const Vans::VansTransform& transform = Vans::VansTransformStore::Read(m_TransformIDValue);
		// Build model matrix
		m_ModelDataValue.ModelMatrix = glm::translate(glm::mat4x4(1.0f), transform.m_Position);
	
		glm::vec3 radians = glm::radians(transform.m_Rotation);
		glm::mat4 rotX = glm::rotate(glm::mat4(1.0f), radians.x, glm::vec3(1, 0, 0));
		glm::mat4 rotY = glm::rotate(glm::mat4(1.0f), radians.y, glm::vec3(0, 1, 0));
		glm::mat4 rotZ = glm::rotate(glm::mat4(1.0f), radians.z, glm::vec3(0, 0, 1));
	
		// XYZ order: first X, then Y, then Z
		glm::mat4 rotationMatrix = rotZ * rotY * rotX;
		m_ModelDataValue.ModelMatrix = m_ModelDataValue.ModelMatrix * rotationMatrix;
	
		m_ModelDataValue.ModelMatrix = glm::scale(m_ModelDataValue.ModelMatrix, transform.m_Scale);
		m_ModelDataValue.NormalMatrix = glm::transpose(glm::inverse(m_ModelDataValue.ModelMatrix));
		m_ModelTransformId = m_TransformIDValue;
		m_ModelTransformRevision = revision;
		m_ModelDataValue.Postion = glm::vec4(transform.m_Position, static_cast<float>(m_DecalReceiverIdValue));
		m_ModelDataValue.Scale = glm::vec4(transform.m_Scale, m_DecalMinimumNormalDotValue);
		m_ModelDataInitialized=true;
        return !initialized || std::memcmp(&previous,&m_ModelDataValue,sizeof(m_ModelDataValue))!=0;
	}
	// TRS 值版本命中时 XYZ 已准备；独立实例分量仍逐帧读取，只有位变化才回写。
	const float receiver = static_cast<float>(m_DecalReceiverIdValue);
    bool changed=false;
	if (std::memcmp(&m_ModelDataValue.Postion.w, &receiver, sizeof(receiver)) != 0)
		{m_ModelDataValue.Postion.w = receiver;changed=true;}
	if (std::memcmp(&m_ModelDataValue.Scale.w, &m_DecalMinimumNormalDotValue, sizeof(m_DecalMinimumNormalDotValue)) != 0)
		{m_ModelDataValue.Scale.w = m_DecalMinimumNormalDotValue;changed=true;}
    return changed;
}

void VansGraphics::VansRenderNode::UpdateWorldBoundsFromModelData()
{
	if (m_ClothWorldBoundsValue)
	{
		PublishWorldBounds(*m_ClothWorldBoundsValue);
		return;
	}
	if (m_MeshValue == nullptr || !m_MeshValue->HasLocalOBB() || m_HasSkeletonBoneValue)
	{
		PublishWorldBounds({});
		return;
	}
	const auto& local = m_MeshValue->GetLocalOBB();
	PublishWorldBounds(MakeRenderBoundsFromLocalOBB(
		local.center, local.axes, local.halfExtent, m_ModelDataValue.ModelMatrix));
}

void VansGraphics::VansRenderNode::PublishWorldBounds(const VansRenderBounds& bounds)
{
	m_WorldBounds = bounds;
	m_HasWorldBounds = bounds.IsValid();
	m_TransformBoundsPublished = false;
}

void VansGraphics::VansRenderNode::UpdateWorldBoundsFromTransform()
{
    if(m_TransformBindingGeneration==0 || !Vans::VansTransformStore::IsAllocated(m_TransformIDValue) ||
        Vans::VansTransformStore::GetGeneration(m_TransformIDValue)!=m_TransformBindingGeneration)
    {PublishWorldBounds({});return;}
	if (m_ClothWorldBoundsValue)
	{
		PublishWorldBounds(*m_ClothWorldBoundsValue);
		return;
	}
	const std::uint64_t localOBBRevision = m_MeshValue && !m_HasSkeletonBoneValue && m_MeshValue->HasLocalOBB()
		? m_MeshValue->GetLocalOBBRevision() : 0;
	const std::uint64_t transformRevision = localOBBRevision != 0
		? Vans::VansTransformStore::GetValueRevision(m_TransformIDValue) : 0;
	if (m_TransformBoundsPublished && m_BoundsLocalOBBRevision == localOBBRevision &&
		m_BoundsTransformId == m_TransformIDValue && m_BoundsTransformValueRevision == transformRevision)
		return;

	VansRenderBounds bounds;
	if (localOBBRevision != 0)
	{
		const auto& local = m_MeshValue->GetLocalOBB();
		const auto& transform = Vans::VansTransformStore::Read(m_TransformIDValue);
		bounds = MakeRenderBoundsFromLocalOBB(local.center, local.axes, local.halfExtent, transform.GetModelMatrix());
	}
	PublishWorldBounds(bounds);
	m_BoundsLocalOBBRevision = localOBBRevision;
	m_BoundsTransformId = m_TransformIDValue;
	m_BoundsTransformValueRevision = transformRevision;
	++m_TransformBoundsRevision;
	m_TransformBoundsPublished = true;
}

void VansGraphics::VansRenderNode::BeforeDrawCall()
{
	ComputeModelDataFromTransform();
	UpdateWorldBoundsFromModelData();
	// Initialize PrevModelMatrix to current so first frame has zero motion
	m_ModelDataValue.PrevModelMatrix = m_ModelDataValue.ModelMatrix;
}

bool VansGraphics::VansRenderNode::HasValidSkeletalSkinningResources() const
{
	return m_VertexDeformationStateValue.HasValidSkeletalSkinningResources();
}

std::uint32_t VansGraphics::VansRenderNode::BuildVertexFeatureMask() const
{
	std::uint32_t mask = m_VertexDeformationStateValue.BuildFeatureMask();
    if (m_ClothRenderBindingValue) return VANS_VERTEX_FEATURE_CLOTH;
	if (HasValidSkeletalSkinningResources())
		mask |= VANS_VERTEX_FEATURE_SKELETAL_SKINNING;
	return mask;
}

bool VansGraphics::VansRenderNode::PrepareModelDataForRenderFrame()
{
	// 变化帧保留此前模型；首个静止帧收敛到当前模型，重复准备不再写相等的 64 B。
	// 构造和 BeforeDrawCall 已建立初始化证明，比较不会读取未初始化的前值。
    const bool historyChanged=std::memcmp(&m_ModelDataValue.PrevModelMatrix,&m_ModelDataValue.ModelMatrix,sizeof(m_ModelDataValue.ModelMatrix))!=0;
	if (historyChanged)
		m_ModelDataValue.PrevModelMatrix = m_ModelDataValue.ModelMatrix;

	// 可见性和阴影的 bounds 已由提取阶段读取；此处只发布 Transform 帧值。
	const bool modelChanged=ComputeModelDataFromTransform();
    return historyChanged || modelChanged;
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
		VANS_LOG_ERROR("[VansRenderNode] Submission-managed node '" << m_NodeNameValue
			<< "' cannot be recorded through VansRenderNode::Draw.");
		return;
	}

	VansGraphicsShader* shader = m_MaterialValue->GetPassShader(GetPrimaryPassName(m_NodeType, m_UsesRoadDecalPass, m_UsesSplineDecalPass));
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
	if (m_MaterialValue == nullptr || passName == nullptr)
		return false;
	return BuildPassDrawPacket(
		device,
		globalState,
		passName,
		m_MaterialValue->GetPassShader(passName),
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
	if (GetDrawMesh() == nullptr || m_MaterialValue == nullptr)
		return true;

	VansGraphicsShader* shader = m_MaterialValue->GetPassShader(GetPrimaryPassName(m_NodeType, m_UsesRoadDecalPass, m_UsesSplineDecalPass));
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
//	cmd.BindMesh(*m_MeshValue, 0, global_state);
//
//	cmd.EnsureGraphicsShader(*(material->m_Shader), global_state, m_UsedDescSetLayouts);
//
//	cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *(material->m_Shader), 0, m_UsedDescSets, {});
//
//	cmd.DrawMesh(*m_MeshValue, *(material->m_Shader), 1);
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
    // 描述符创建/重建是资源发布边界；后续 slot 选择只替换同形状的已分配集合。
    if(!ValidateDescriptorBindings(VansPass::SHADOW,m_ShadowDescSetLayouts,m_ShadowDescSets))
        throw std::runtime_error("Shadow descriptor resource publication failed");
    PublishMaterialDrawBindings();
    NotifySourceChanged(VansRenderNodeChange::Resources);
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
		const auto binding = device ? device->GetTransmissionGlassBinding(0u) : VansTransmissionGlassBinding{};
		if (binding)
		{
			m_UsedDescSetLayouts.push_back(binding.layout);
			m_UsedDescSets.push_back(binding.set);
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
	const auto binding = device ? device->GetTransmissionGlassBinding(slot) : VansTransmissionGlassBinding{};
	if (binding && m_UsedDescSetLayouts[1] == binding.layout)
		m_UsedDescSets[1] = binding.set;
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

void VansGraphics::VansPostProcessRenderNode::UpdateRenderData(VansVKDevice* device, VansMaterialManager&, VansLightManager&, VansCamera*)
{
	if (!device || !m_DescriptorsetsDirty)
		return;
	const auto slot = device->GetFrameResourceSlot();
	UpdateFrameInputBindings(slot,*device);
}

void VansGraphics::VansPostProcessRenderNode::Draw(
	VansVKCommandBuffer& cmd, GlobalStateData& globalState)
{
	const VansVKDevice* device = m_Scene->GetRuntimeResourceDevice();
	const std::uint32_t slot = device != nullptr ? device->GetFrameResourceSlot() : 0u;
	if(device)UpdateFrameInputBindings(slot,*device);
	m_UsedDescSets[1] = frameBufferInputDescriptorSets.at(slot);
	VansRenderNode::Draw(cmd, globalState);
}

void VansGraphics::VansPostProcessRenderNode::MarkDescriptorSetsDirty()
{
	m_FrameInputSetDirty.fill(true);
	m_DescriptorsetsDirty = true;
}

void VansGraphics::VansPostProcessRenderNode::UpdateFrameInputBindings(
	std::uint32_t slot,const VansVKDevice& device)
{
    if(slot>=frameBufferInputDescriptorSets.size())return;
    auto* passes=VansRenderPassManager::GetInstance();
    const auto& temporal=device.GetTemporalSurface();
    auto* surface=temporal.Published()?&temporal.Images(slot):nullptr;
    auto& depth=surface?surface->depth:passes->GetDepth(device.GetCurrentGBufferTargetSlot());
    auto& motion=surface?surface->motion:passes->GetMotionVector(device.GetCurrentGBufferTargetSlot());
    const std::array<uint64_t,2> allocations{motion.GetAllocationRevision(),depth.GetAllocationRevision()};
    if(!m_FrameInputSetDirty[slot] && m_MotionAllocations[slot]==allocations)return;
    auto* bloomResult=device.GetBloomResult();
    auto* exposureCurrent=device.GetExposureImages().currentEV;
    auto* luminance=device.GetExposureImages().luminance;
    const auto params=device.GetPostProcessParamsBinding(slot);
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

	if (bloomResult)
	{
		descMgr->WriteImageDescriptor(
			passSet,
			POSTPROCESS_BINDING_BLOOM_RESULT,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{ {
				bloomResult->GetSampler(),
				bloomResult->GetImageView(),
				VK_IMAGE_LAYOUT_GENERAL
			} });
	}

	if (exposureCurrent)
	{
		descMgr->WriteImageDescriptor(
			passSet,
			POSTPROCESS_BINDING_EXPOSURE_VAL,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{ {
				exposureCurrent->GetSampler(),
				exposureCurrent->GetImageView(),
				VK_IMAGE_LAYOUT_GENERAL
			} });
	}

	// 绑定后处理参数 UBO
	if (params.buffer != VK_NULL_HANDLE)
	{
		descMgr->WriteBufferDescriptor(
			passSet,
			POSTPROCESS_BINDING_PP_PARAMS,
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			{ params });
	}

	descMgr->WriteImageDescriptor(passSet,POSTPROCESS_BINDING_MOTION_INPUT,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{motion.GetSampler(),motion.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    if(luminance)descMgr->WriteImageDescriptor(passSet,POSTPROCESS_BINDING_LUMINANCE_INPUT,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{luminance->GetSampler(),luminance->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    descMgr->WriteImageDescriptor(passSet,POSTPROCESS_BINDING_DEPTH_INPUT,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{depth.GetSampler(),depth.GetImageView(),surface?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
    descMgr->CommitDescriptorUpdates();
    m_MotionAllocations[slot]=allocations;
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
	auto* runtimeDevice = m_Scene->GetRuntimeResourceDevice();
	const std::uint32_t activeSlot = runtimeDevice ? runtimeDevice->GetFrameResourceSlot() : 0u;
	const auto* receiverVisibility = runtimeDevice ? &runtimeDevice->GetGIReceiverVisibility().WriteBuffer() : nullptr;
	const VkBuffer receiverVisibilityBuffer = receiverVisibility ? receiverVisibility->GetNativeBuffer() : VK_NULL_HANDLE;
    const auto* ssgi=runtimeDevice?&runtimeDevice->GetSSGI():nullptr;
    auto* ssgiFilterResult=ssgi?ssgi->RecordedLightingImage():nullptr;
    if(!ssgiFilterResult)return;
    auto* descMgr=VansVKDescriptorManager::GetInstance();
    const auto writeLighting=[&](size_t setIndex)
    {
        descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex],DEFERRED_BINDING_SSGI,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ssgiFilterResult->GetSampler(),ssgiFilterResult->GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
    };
    if(!m_FrameInputSetDirty[activeSlot] && m_ReceiverVisibilityWriteBuffer[activeSlot]==receiverVisibilityBuffer)
    {
        // 只更新已退休帧槽的真实变化输入，保留其它GBuffer/灯光绑定。
        if(m_SSGILightingView[activeSlot]!=ssgiFilterResult->GetImageView())
        {
            descMgr->BeginDescriptorUpdate();
            for(size_t set=2u*activeSlot;set<2u*(activeSlot+1u);++set)writeLighting(set);
            descMgr->CommitDescriptorUpdates();
            m_SSGILightingView[activeSlot]=ssgiFilterResult->GetImageView();
        }
        return;
    }

	auto* gtaoResult = runtimeDevice ? runtimeDevice->GetGTAOImages().result : nullptr;
	auto* ssrAaResult = runtimeDevice ? runtimeDevice->GetSSRResult() : nullptr;
	auto* screenSpaceShadow = runtimeDevice ? runtimeDevice->GetScreenSpaceShadowResult() : nullptr;
	auto* screenSpaceShadowHZB = runtimeDevice ? runtimeDevice->GetSceneDepthPyramid() : nullptr;
	VansTexture* rectLightEmissive = m_Scene->GetRectLightRenderResources().EmissiveArray();
	const auto* ambientSky = runtimeDevice ? &runtimeDevice->GetAmbientSkyCache() : nullptr;
	const auto [ambientSkyCacheX, ambientSkyCacheY, ambientSkyCacheZ] =
		ambientSky ? ambientSky->GetImages() : std::array<VansVKImage*, 3>{};
	if (gtaoResult == nullptr || ssgiFilterResult == nullptr || ssrAaResult == nullptr ||
		screenSpaceShadow == nullptr || screenSpaceShadowHZB == nullptr || rectLightEmissive == nullptr ||
		ambientSkyCacheX == nullptr || ambientSkyCacheY == nullptr || ambientSkyCacheZ == nullptr ||
		ssgi->params.GetNativeBuffer() == VK_NULL_HANDLE ||
		ambientSky->InfoBuffer(activeSlot).GetNativeBuffer() == VK_NULL_HANDLE ||
		!m_Scene->GetIESProfileManager()->IsGPUResourcesCreated())
	{
		// 不清除 dirty 标记，下帧重试（运行时纹理尚未就绪）
		m_DescriptorsetsDirty = true;
		return;
	}

    const auto giDescriptors = runtimeDevice->GetRayTracingContext().BuildGIConsumerDescriptors();
    if (!giDescriptors)
        return;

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
		{ { gtaoResult->GetSampler(), gtaoResult->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
    writeLighting(setIndex);
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SSR, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{ { ssrAaResult->GetSampler(), ssrAaResult->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SHADOW_MAP, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { rp->GetCascadeShadowSampler(), rp->GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_PUNCTUAL_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		rp->GetPunctualShadowDescriptorInfos());
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SCREEN_SPACE_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { screenSpaceShadow->GetSampler(), screenSpaceShadow->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_RECT_LIGHT_EMISSIVE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { rectLightEmissive->GetImage().GetSampler(), rectLightEmissive->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_IES_PROFILES, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { m_Scene->GetIESProfileManager()->GetIESProfileTexture().GetSampler(), m_Scene->GetIESProfileManager()->GetIESProfileArrayView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SCREEN_SPACE_SHADOW_HIZ, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { screenSpaceShadowHZB->GetSampler(), screenSpaceShadowHZB->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_AMBIENT_SKY_CACHE_X, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { ambientSkyCacheX->GetSampler(), ambientSkyCacheX->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_AMBIENT_SKY_CACHE_Y, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { ambientSkyCacheY->GetSampler(), ambientSkyCacheY->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_AMBIENT_SKY_CACHE_Z, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{ { ambientSkyCacheZ->GetSampler(), ambientSkyCacheZ->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
	descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_AMBIENT_SKY_CACHE_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{ { ambientSky->InfoBuffer(frameSlot).GetNativeBuffer(), 0,
			ambientSky->InfoBuffer(frameSlot).GetBufferSize() } });
	descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_SCREEN_SPACE_SHADOW_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{runtimeDevice->GetScreenSpaceShadowParamsBinding()});
	descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_INFO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{ { ssgi->params.GetNativeBuffer(), 0, ssgi->params.GetBufferSize() } });
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_VISIBILITY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		giDescriptors->visibility);
	descMgr->WriteImageDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_IRRADIANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		giDescriptors->irradiance);
    descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_RECEIVER_VISIBILITY, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{receiverVisibilityBuffer, 0, receiverVisibility->GetBufferSize()}});
    descMgr->WriteBufferDescriptor(frameBufferInputDescriptorSets[setIndex], DEFERRED_BINDING_GI_PROBE_LAYOUT, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        giDescriptors->layout);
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
    m_SSGILightingView[activeSlot]=ssgiFilterResult->GetImageView();
	m_ReceiverVisibilityWriteBuffer[activeSlot] = receiverVisibilityBuffer;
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
    {
    VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(), "Vegetation Grass Depth");
    m_VegetationCollection->ForEachViewRelevant([&](VansVegetationSystem& system) {
		system.DrawGrassDepth(cmd,global_state,m_UsedDescSetLayouts,m_UsedDescSets,m_TransfromIndex);
    });
    }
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
    const VansDirectionalLightGPU* light = nullptr;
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
	m_UsedDescSets.push_back(m_Scene->GetCurrentDecalPassDescriptorSet());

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
