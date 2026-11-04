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
			const std::string& debugName);
        void UploadPose(std::uint32_t frameIndex, const BoneMatricesSSBO& pose, bool resetHistory);
        void ResolveRecordedFrame(bool accepted);
        std::optional<VansRasterSkinningBounds> CaptureRasterSkinningBounds(std::uint32_t frameIndex,
            std::uint32_t submeshIndex, std::uint32_t vertexCount) const;
        std::optional<VansRasterSkinningBounds> BuildRasterSkinningBounds(const BoneMatricesSSBO& pose,
            std::uint32_t submeshIndex, std::uint32_t vertexCount) const;
		void SetRenderNodes(const std::vector<VansRenderNode*>& nodes, VansAnimationNode& animation);
		const std::vector<VansRenderNode*>& GetRenderNodes() const { return m_RenderNodes; }
		void RebuildNodeTransformBindings(VansAnimationNode& animation);

		std::uint32_t GetSubmeshCount() const;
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
		BoneMatricesSSBO m_PreviousPose{};
        BoneMatricesSSBO m_PendingPose{};
		bool m_HasPreviousPose = false;
        bool m_HasPendingPose = false;
        bool m_HistoryResetPending = false;
        struct SkinWeightSupport
        {
            std::size_t vertexCount = 0;
            std::vector<std::uint32_t> contributingBones, sampledBones;
            double minimumSum = 0.0, maximumSum = 0.0;
        };
        std::vector<SkinWeightSupport> m_SkinWeightSupport;
	};
}
