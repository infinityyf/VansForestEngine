#include "VansAnimationRenderBinding.h"

#include "../../Util/VansLog.h"
#include "../../AnimationCore/VansAnimationNode.h"
#include "../VansRenderNode.h"
#include "../VulkanCore/VansMesh.h"
#include <unordered_set>
#include <algorithm>
#include <cstddef>
#include <cmath>
#include <array>
#include <cstring>
#include <limits>

namespace VansGraphics
{
	VansAnimationRenderBinding::~VansAnimationRenderBinding()
	{
		DestroyGpuResources();
	}

	bool VansAnimationRenderBinding::Initialize(
		VkDevice device,
		std::uint32_t framesInFlight,
		const BoneMatricesSSBO& initialPose,
		const std::string& debugName)
	{
		DestroyGpuResources();
		if (device == VK_NULL_HANDLE || framesInFlight == 0)
			return false;

		m_Device = device;
		m_CurrentPoseBuffers.resize(framesInFlight);
		m_PreviousPoseBuffers.resize(framesInFlight);
		const VkDeviceSize bufferSize = sizeof(BoneMatricesSSBO);
		for (std::uint32_t frameIndex = 0; frameIndex < framesInFlight; ++frameIndex)
		{
			if (!m_CurrentPoseBuffers[frameIndex].CreatVulkanBuffer(
				m_Device, bufferSize, VK_FORMAT_R32_SFLOAT,
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
				!m_PreviousPoseBuffers[frameIndex].CreatVulkanBuffer(
					m_Device, bufferSize, VK_FORMAT_R32_SFLOAT,
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
			{
				VANS_LOG_ERROR("[AnimationGpuBinding] " << debugName
					<< ": failed to create pose buffers for frame " << frameIndex);
				DestroyGpuResources();
				return false;
			}
			m_CurrentPoseBuffers[frameIndex].SetBufferData(
				&initialPose, 0, static_cast<int>(bufferSize));
			m_PreviousPoseBuffers[frameIndex].SetBufferData(
				&initialPose, 0, static_cast<int>(bufferSize));
		}
		m_HasPreviousPose = false;
		return true;
	}

	bool VansAnimationRenderBinding::ValidateSkinWeights(const std::vector<std::vector<VertexBoneData>>& perSubmeshBoneData,std::string& error)
	{
		for(const auto& submesh:perSubmeshBoneData)for(const auto& vertex:submesh)for(std::uint32_t influence=0;influence<MAX_BONE_INFLUENCE;++influence)
		{
			const float weight=vertex.weights[influence];const int bone=vertex.boneIDs[influence];
			if(!std::isfinite(weight) || weight<0 || (weight>0 && (bone<0 || bone>=static_cast<int>(MAX_BONES))))
			{error="Skinned vertex has invalid weights or references a bone outside the GPU palette";return false;}
		}
		return true;
	}

	bool VansAnimationRenderBinding::UploadSkinWeights(
		const std::vector<std::vector<VertexBoneData>>& perSubmeshBoneData,
		const std::string& debugName, const std::vector<const VansMesh*>& lodMeshes)
	{
		if (m_Device == VK_NULL_HANDLE)
			return false;
		if (perSubmeshBoneData.empty())
			return true;
		std::string error;
		if(!ValidateSkinWeights(perSubmeshBoneData,error))
		{VANS_LOG_ERROR("[AnimationGpuBinding] " << debugName << ": " << error);return false;}

		m_LodMeshes=lodMeshes;
		const size_t streamCount=perSubmeshBoneData.size()+lodMeshes.size();
		m_BoneIdBuffers.resize(streamCount);
		m_BoneWeightBuffers.resize(streamCount);
        m_SkinWeightSupport.resize(streamCount);
		for (std::uint32_t submeshIndex = 0;
			submeshIndex < streamCount;
			++submeshIndex)
		{
			const auto& boneData = submeshIndex<perSubmeshBoneData.size() ? perSubmeshBoneData[submeshIndex]
				: lodMeshes[submeshIndex-perSubmeshBoneData.size()]->GetLodSkin().vertices;
            auto& support=m_SkinWeightSupport[submeshIndex];support={};
            support.vertexCount=boneData.size();support.minimumSum=std::numeric_limits<double>::infinity();
            std::array<bool,MAX_BONES> contributing{},sampled{};
            for (const auto& vertex:boneData)
            {
                double sum=0.0;
                for (std::uint32_t influence=0;influence<MAX_BONE_INFLUENCE;++influence)
                {
                    const auto sourceId=vertex.boneIDs[influence];const auto weight=vertex.weights[influence];sum+=weight;
                    const auto id=sourceId>=0 && sourceId<static_cast<int>(MAX_BONES) ? sourceId : 0;
                    sampled[id]=true;contributing[id]=contributing[id] || weight>0.0f;
                }
                support.minimumSum=std::min(support.minimumSum,sum);support.maximumSum=std::max(support.maximumSum,sum);
            }
            for (std::uint32_t bone=0;bone<MAX_BONES;++bone)
            {
                if (contributing[bone]) support.contributingBones.push_back(bone);
                if (sampled[bone]) support.sampledBones.push_back(bone);
            }
			const VkDeviceSize idBufferSize = boneData.empty()
				? 64
				: sizeof(VertexBoneID) * boneData.size();
			const VkDeviceSize weightBufferSize = boneData.empty()
				? 64
				: sizeof(VertexBoneWeight) * boneData.size();
			if (!m_BoneIdBuffers[submeshIndex].CreatVulkanBuffer(
				m_Device, idBufferSize, VK_FORMAT_R32_SFLOAT,
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
				!m_BoneWeightBuffers[submeshIndex].CreatVulkanBuffer(
					m_Device, weightBufferSize, VK_FORMAT_R32_SFLOAT,
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
			{
				VANS_LOG_ERROR("[AnimationGpuBinding] " << debugName
					<< ": failed to create skin buffers for submesh " << submeshIndex);
				DestroyGpuResources();
				return false;
			}

			if (boneData.empty())
				continue;
			std::vector<VertexBoneID> boneIds(boneData.size());
			std::vector<VertexBoneWeight> boneWeights(boneData.size());
			for (std::size_t vertexIndex = 0; vertexIndex < boneData.size(); ++vertexIndex)
			{
				for (std::uint32_t influenceIndex = 0;
					influenceIndex < MAX_BONE_INFLUENCE;
					++influenceIndex)
				{
                    const int sourceId=boneData[vertexIndex].boneIDs[influenceIndex];
                    // 生产着色器会读取全部四项；零权重的空 ID 也必须指向合法矩阵。
                    // 正权重非法 ID 已由 ValidateSkinWeights 拒绝，权重和有效 ID 保持原值。
                    boneIds[vertexIndex].boneIDs[influenceIndex] =
                        sourceId>=0 && sourceId<static_cast<int>(MAX_BONES) ? sourceId : 0;
					boneWeights[vertexIndex].weights[influenceIndex] =
						boneData[vertexIndex].weights[influenceIndex];
				}
			}
			if (!m_BoneIdBuffers[submeshIndex].SetBufferData(boneIds.data(), 0, idBufferSize) ||
				!m_BoneWeightBuffers[submeshIndex].SetBufferData(boneWeights.data(), 0, weightBufferSize))
			{
				VANS_LOG_ERROR("[AnimationGpuBinding] " << debugName << ": failed to upload skin stream " << submeshIndex);
				DestroyGpuResources();
				return false;
			}
		}
		return true;
	}

	void VansAnimationRenderBinding::UploadPose(
        std::uint32_t frameIndex, const BoneMatricesSSBO& pose, bool resetHistory)
	{
		if (frameIndex >= m_CurrentPoseBuffers.size() ||
			frameIndex >= m_PreviousPoseBuffers.size())
		{
			return;
		}

        m_HistoryResetPending |= resetHistory;
        const BoneMatricesSSBO& previous = m_HasPreviousPose && !m_HistoryResetPending ? m_PreviousPose : pose;
		m_PreviousPoseBuffers[frameIndex].SetBufferData(
			&previous, 0, sizeof(BoneMatricesSSBO));
        const bool currentPoseUploaded = m_CurrentPoseBuffers[frameIndex].SetBufferData(
			&pose, 0, sizeof(BoneMatricesSSBO));
        m_PendingPose = pose;
        m_HasPendingPose = true;
        m_PendingPoseUploadSlot = currentPoseUploaded ? frameIndex : UINT32_MAX;
    }

    void VansAnimationRenderBinding::ResolveRecordedFrame(bool accepted)
    {
        if (accepted && m_HasPendingPose)
        {
            m_PreviousPose = m_PendingPose;
            m_HasPreviousPose = true;
            m_HistoryResetPending = false;
        }
        m_HasPendingPose = false;
        m_PendingPoseUploadSlot = UINT32_MAX;
	}

    std::optional<VansRasterSkinningBounds> VansAnimationRenderBinding::CaptureRasterSkinningBounds(
        std::uint32_t frameIndex,std::uint32_t submeshIndex,std::uint32_t vertexCount) const
    {
        if (frameIndex >= m_CurrentPoseBuffers.size()) return std::nullopt;
        const auto& buffer = m_CurrentPoseBuffers[frameIndex];
        if (buffer.GetBufferSize() < sizeof(BoneMatricesSSBO)) return std::nullopt;
        // 与本槽成功上传的 CPU payload 相同；其它槽、初始化和已决帧仍读原映射。
        if (m_HasPendingPose && m_PendingPoseUploadSlot == frameIndex && buffer.GetMappedPtr())
            return BuildRasterSkinningBounds(m_PendingPose, submeshIndex, vertexCount);
        return BuildRasterSkinningBounds(static_cast<const unsigned char*>(buffer.GetMappedPtr()),
            submeshIndex, vertexCount);
    }

    std::optional<VansRasterSkinningBounds> VansAnimationRenderBinding::BuildRasterSkinningBounds(
        const BoneMatricesSSBO& pose, std::uint32_t submeshIndex, std::uint32_t vertexCount) const
    {
        return BuildRasterSkinningBounds(reinterpret_cast<const unsigned char*>(&pose), submeshIndex, vertexCount);
    }

    std::optional<VansRasterSkinningBounds> VansAnimationRenderBinding::BuildRasterSkinningBounds(
        const unsigned char* bytes, std::uint32_t submeshIndex, std::uint32_t vertexCount) const
    {
        if (!bytes || submeshIndex >= m_SkinWeightSupport.size()) return std::nullopt;
        const auto& support = m_SkinWeightSupport[submeshIndex];
        if (support.vertexCount != vertexCount) return std::nullopt;
        const auto read=[&](std::uint32_t bone)
        { glm::mat4 matrix;std::memcpy(&matrix,bytes+offsetof(BoneMatricesSSBO,boneMatrices)+bone*sizeof(matrix),sizeof(matrix));return matrix; };
        // 零权重项仍被生产着色器采样，不能忽略它们引用矩阵中的 NaN/Inf。
        for (const auto bone:support.sampledBones)
        {
            const auto matrix=read(bone);
            for (int column=0;column<4;++column) for (int row=0;row<4;++row)
                if (!std::isfinite(matrix[column][row])) return std::nullopt;
        }
        std::vector<glm::mat4> transforms;transforms.reserve(support.contributingBones.size());
        for (const auto bone:support.contributingBones) transforms.push_back(read(bone));
        return VansRasterSkinningBounds::Build(transforms,support.minimumSum,support.maximumSum);
    }

	void VansAnimationRenderBinding::DestroyGpuResources()
	{
		if (m_Device != VK_NULL_HANDLE)
		{
			for (auto& buffer : m_CurrentPoseBuffers)
				buffer.DestroyVulkanBuffer(m_Device);
			for (auto& buffer : m_PreviousPoseBuffers)
				buffer.DestroyVulkanBuffer(m_Device);
			for (auto& buffer : m_BoneIdBuffers)
				buffer.DestroyVulkanBuffer(m_Device);
			for (auto& buffer : m_BoneWeightBuffers)
				buffer.DestroyVulkanBuffer(m_Device);
		}
		m_CurrentPoseBuffers.clear();
		m_PreviousPoseBuffers.clear();
		m_BoneIdBuffers.clear();
		m_BoneWeightBuffers.clear();
        m_SkinWeightSupport.clear();
		m_HasPreviousPose = false;
		m_Device = VK_NULL_HANDLE;
		m_LodMeshes.clear();
        m_HasPendingPose = false;
        m_PendingPoseUploadSlot = UINT32_MAX;
        m_HistoryResetPending = false;
	}

	std::uint32_t VansAnimationRenderBinding::GetSubmeshCount() const
	{
		return static_cast<std::uint32_t>(m_BoneIdBuffers.size()-m_LodMeshes.size());
	}

	std::uint32_t VansAnimationRenderBinding::FindLodSkinStream(const VansMesh* mesh) const
	{
		const auto it=std::find(m_LodMeshes.begin(),m_LodMeshes.end(),mesh);
		return it==m_LodMeshes.end()?UINT32_MAX:GetSubmeshCount()+uint32_t(it-m_LodMeshes.begin());
	}

	VansVKBuffer& VansAnimationRenderBinding::GetCurrentPoseBuffer(std::uint32_t frameIndex)
	{
		return m_CurrentPoseBuffers.at(frameIndex);
	}

	VansVKBuffer& VansAnimationRenderBinding::GetPreviousPoseBuffer(std::uint32_t frameIndex)
	{
		return m_PreviousPoseBuffers.at(frameIndex);
	}

	VansVKBuffer& VansAnimationRenderBinding::GetBoneIdBuffer(std::uint32_t submeshIndex)
	{
		return m_BoneIdBuffers.at(submeshIndex);
	}

	VansVKBuffer& VansAnimationRenderBinding::GetBoneWeightBuffer(std::uint32_t submeshIndex)
	{
		return m_BoneWeightBuffers.at(submeshIndex);
	}

	void VansAnimationRenderBinding::SetRenderNodes(
		const std::vector<VansRenderNode*>& nodes, VansAnimationNode& animation)
	{
		m_RenderNodes = nodes;
		RebuildNodeTransformBindings(animation);
	}

	void VansAnimationRenderBinding::ReplaceRenderNode(VansRenderNode& previous, VansRenderNode& next) noexcept
	{
		std::replace(m_RenderNodes.begin(), m_RenderNodes.end(), &previous, &next);
	}

	void VansAnimationRenderBinding::RebuildNodeTransformBindings(VansAnimationNode& animation)
	{
		animation.SetNodeTransformBindings({});
		std::vector<VansAnimationNodeTransformBinding> bindings;
		const auto* controller = animation.GetController();
		if (!controller || m_RenderNodes.empty())
			return;

		std::unordered_set<std::string> animatedPaths;
		std::unordered_set<std::string> animatedNames;
		for (const auto& [clipName, clip] : controller->GetClipsMap())
		{
			for (const NodeTransformChannel& channel : clip.nodeTransformChannels)
			{
				if (!channel.nodePath.empty())
					animatedPaths.insert(channel.nodePath);
				if (!channel.nodeName.empty())
					animatedNames.insert(channel.nodeName);
			}
		}
		if (animatedPaths.empty() && animatedNames.empty())
			return;

		for (VansRenderNode* renderNode : m_RenderNodes)
		{
			if (!renderNode || renderNode->m_TransformID == UINT32_MAX)
				continue;

			const VansMesh* mesh = renderNode->m_Mesh;
			const std::string nodePath = mesh ? mesh->m_SourceNodePath : std::string();
			const std::string nodeName = mesh ? mesh->m_SourceNodeName : std::string();
			const bool matchesPath = !nodePath.empty() && animatedPaths.count(nodePath) > 0;
			const bool matchesName = !nodeName.empty() && animatedNames.count(nodeName) > 0;
			if (!matchesPath && !matchesName)
				continue;

			VansAnimationNodeTransformBinding binding;
			binding.nodeName = nodeName;
			binding.nodePath = nodePath;
			binding.transformID = renderNode->m_TransformID;
			bindings.push_back(binding);

			renderNode->SetSkeletonBoneEnabled(false);
			renderNode->SetAnimationEnabled(false);
			renderNode->SetVertexDeformationState(VansVertexDeformationState{});
			renderNode->MarkAnimationDescriptorDirty();
		}

		if (!bindings.empty())
		{
			VANS_LOG("[VansAnimationNode] " << animation.GetName() << ": bound "
				<< bindings.size() << " node transform channel(s)");
		}
		animation.SetNodeTransformBindings(std::move(bindings));
	}
}
