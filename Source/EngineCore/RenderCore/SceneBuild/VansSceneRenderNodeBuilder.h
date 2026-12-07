#pragma once

#include "../VansScene.h"

#include "../../SceneCore/VansSceneRenderNodeConfig.h"
#include <functional>

namespace VansGraphics
{
	struct VansRenderNodeBuildResult
	{
		bool success = false;
		std::vector<VansRenderNode*> nodes;
		std::vector<VansMesh*> registeredSubMeshes;
		std::string error;

		VansRenderNode* GetPrimaryNode() const
		{
			return nodes.empty() ? nullptr : nodes.front();
		}
	};

	class VansSceneRenderNodeBuilder
	{
	public:
		static VansRenderNodeBuildResult BuildRenderNode(
			VansScene& scene,
			VkDevice& device,
			const Vans::VansSceneRenderNodeConfig& config);
		static bool BuildRenderNodes(
			VansScene& scene,
			VkDevice& device,
			const Vans::VansSceneRenderNodeConfigs& renderNodes,
			std::string& error);
		static bool BuildScreenPassNodes(VansScene& scene, VkDevice& device, std::string& error);
        static std::function<bool(std::string&)> PrepareMaterialOverride(
            VansScene& scene, const Vans::VansSceneRenderNodeConfig& before,
            const Vans::VansSceneRenderNodeConfig& after);

	private:
        static bool ApplyMaterialOverride(VansScene& scene, const Vans::VansSceneRenderNodeConfig& before,
            const Vans::VansSceneRenderNodeConfig& after, std::string& error);

		static VansRenderNodeBuildResult ExpandMultiMeshToRenderNodes(
			VansScene& scene,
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
			const Vans::VansSceneModelMaterialBindings& materials);
	};
}
