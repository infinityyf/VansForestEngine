#pragma once

#include "../VansScene.h"
#include "../VulkanCore/VansGpuCommands.h"

#include "../../SceneCore/VansSceneMaterialConfig.h"

#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace Vans { struct VansSceneModelMaterialBindings; }

namespace VansGraphics
{
	class IVansRenderThreadTransaction;
	class VansSceneMaterialBuilder
	{
	public:
		static std::unique_ptr<IVansRenderThreadTransaction> PrepareRendererMaterialBindings(
			VansScene& scene, std::string entityGuid,
			Vans::VansSceneModelMaterialBindings before, Vans::VansSceneModelMaterialBindings after);
        static bool ValidateRayUse(const VansRenderNode& node, const Vans::VansSceneMaterialConfig& config,
            const Vans::VansSerializedValue& parameters, std::string& error);
        static bool EditSession(VansScene& scene, VansMaterial& material, const Vans::VansSerializedValue& changes,
            const std::unordered_map<std::string, VansGpuHandle>& textures, std::string& error);
        static bool ApplySharedParameters(VansScene& scene, const Vans::VansSceneMaterialConfig& before,
            const Vans::VansSceneMaterialConfig& after, std::string& error);
        static std::unique_ptr<IVansRenderThreadTransaction> PrepareTextureBindings(VansScene& scene,
            const Vans::VansSceneMaterialConfig& before, const Vans::VansSceneMaterialConfig& after,
            std::unordered_set<std::string>& textureGuids, std::string& error);
        static bool PopulateMaterial(VansScene& scene, VansMaterial& material,
            const Vans::VansSceneMaterialConfig& config, std::string& error);
		static bool LoadMaterials(VansScene& scene, const Vans::VansSceneMaterialConfigs& materialData,
			const Vans::VansSceneProjectContext& project, std::string& error);
	};
}
