#pragma once

#include "../../AnimationCore/VansAnimationTypes.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../GeometryCore/VansRasterBounds.h"

#include <cstdint>
#include <string>
#include <vector>

namespace VansGraphics
{
	class VansAnimationNode;
	class VansRenderNode;
	class VansMesh;

	// Scene owns this association and its GPU data. Render nodes are borrowed;
	// their lifetime may end before this binding is destroyed.
	class VansAnimationRenderBinding
	{
	public:
		~VansAnimationRenderBinding();
		static bool ValidateSkinWeights(const std::vector<std::vector<VertexBoneData>>& perSubmeshBoneData,
			std::string& error);

		bool Initialize(
			VkDevice device,
			std::uint32_t framesInFlight,
			const BoneMatricesSSBO& initialPose,
			const std::string& debugName);
		bool UploadSkinWeights(
			const std::vector<std::vector<VertexBoneData>>& perSubmeshBoneData,
			const std::string& debugName, const std::vector<const VansMesh*>& lodMeshes = {});
		std::uint32_t FindLodSkinStream(const VansMesh* mesh) const;
        void UploadPose(std::uint32_t frameIndex, const BoneMatricesSSBO& pose, bool resetHistory);
        void ResolveRecordedFrame(bool accepted);
        std::optional<VansRasterSkinningBounds> CaptureRasterSkinningBounds(std::uint32_t frameIndex,
            std::uint32_t submeshIndex, std::uint32_t vertexCount) const;
        std::optional<VansRasterSkinningBounds> BuildRasterSkinningBounds(const BoneMatricesSSBO& pose,
            std::uint32_t submeshIndex, std::uint32_t vertexCount) const;
		void SetRenderNodes(const std::vector<VansRenderNode*>& nodes, VansAnimationNode& animation);
		void ReplaceRenderNode(VansRenderNode& previous, VansRenderNode& next) noexcept;
		const std::vector<VansRenderNode*>& GetRenderNodes() const { return m_RenderNodes; }
		void RebuildNodeTransformBindings(VansAnimationNode& animation);

		std::uint32_t GetSubmeshCount() const;
		std::size_t GetSkinVertexCount(std::uint32_t stream) const
		{
			return stream < m_SkinWeightSupport.size() ? m_SkinWeightSupport[stream].vertexCount : 0;
		}
		VansVKBuffer& GetCurrentPoseBuffer(std::uint32_t frameIndex);
		VansVKBuffer& GetPreviousPoseBuffer(std::uint32_t frameIndex);
		VansVKBuffer& GetBoneIdBuffer(std::uint32_t submeshIndex);
		VansVKBuffer& GetBoneWeightBuffer(std::uint32_t submeshIndex);

	private:
        std::optional<VansRasterSkinningBounds> BuildRasterSkinningBounds(const unsigned char* poseBytes,
            std::uint32_t submeshIndex, std::uint32_t vertexCount) const;
		void DestroyGpuResources();
		std::vector<VansRenderNode*> m_RenderNodes;
		VkDevice m_Device = VK_NULL_HANDLE;
		std::vector<VansVKBuffer> m_CurrentPoseBuffers;
		std::vector<VansVKBuffer> m_PreviousPoseBuffers;
		std::vector<VansVKBuffer> m_BoneIdBuffers;
		std::vector<VansVKBuffer> m_BoneWeightBuffers;
		std::vector<const VansMesh*> m_LodMeshes;
		BoneMatricesSSBO m_PreviousPose{};
        BoneMatricesSSBO m_PendingPose{};
		bool m_HasPreviousPose = false;
        bool m_HasPendingPose = false;
        // 仅标记本次 pending pose 实际成功上传的槽；不跨提交结果复用。
        std::uint32_t m_PendingPoseUploadSlot = UINT32_MAX;
        bool m_HistoryResetPending = false;
        struct SkinWeightSupport
        {
            std::size_t vertexCount = 0;
            std::vector<std::uint32_t> contributingBones;
            double minimumSum = 0.0, maximumSum = 0.0;
        };
        std::vector<SkinWeightSupport> m_SkinWeightSupport;
	};
}
