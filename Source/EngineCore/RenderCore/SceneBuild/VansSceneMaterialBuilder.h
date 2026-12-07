#pragma once

#include "../VansScene.h"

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
		static VansMaterialType ParseMaterialType(const std::string& typeValue, const std::string& materialName);
		static VansMaterial* CreateMaterialForType(VansMaterialType materialType);
		static const std::unordered_map<std::string, std::string>& GetDefaultMaterialPasses(VansMaterialType materialType);
		static void PopulateMaterialPassShaders(VansMaterial* material, VansMaterialType materialType);
		static std::unique_ptr<IVansRenderThreadTransaction> PrepareRendererMaterialBindings(
			VansScene& scene, std::string entityGuid,
			Vans::VansSceneModelMaterialBindings before, Vans::VansSceneModelMaterialBindings after);
		static std::unique_ptr<IVansRenderThreadTransaction> PreparePbrTextureBindings(
			VansScene& scene, const std::string& materialGuid,
			const Vans::VansSceneMaterialConfig& before, const Vans::VansSceneMaterialConfig& after,
			std::unordered_set<std::string>& textureGuids);
		static bool ApplyShaderBindings(VansScene& scene, const std::string& guid,
			const Vans::VansSceneMaterialConfig& before, const Vans::VansSceneMaterialConfig& after, std::string& error);
		static bool PopulateMaterial(VansScene& scene, VansMaterial* material, VansMaterialType materialType, const Vans::VansSceneMaterialConfig& sceneMaterial,
			const Vans::VansSceneProjectContext& project, std::string& error);
		static bool LoadMaterials(VansScene& scene, const Vans::VansSceneMaterialConfigs& materialData,
			const Vans::VansSceneProjectContext& project, std::string& error);
	};
}
