#pragma once

#include "../Public/EngineDTOs.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <unordered_set>
#include <string>

namespace Vans
{
enum class VansClothAlphaMode;
struct VansMaterialAuthoringAsset;
}

namespace VansGraphics
{
class VansScene;
class IVansRenderThreadTransaction;

class VansMaterialLiveEditService
{
public:
    static std::unique_ptr<IVansRenderThreadTransaction> PrepareFixedTextureBindings(
        VansScene& scene, const std::string& materialGuid,
        const Vans::VansMaterialAuthoringAsset& before, const Vans::VansMaterialAuthoringAsset& after,
        std::unordered_set<std::string>& textureGuids, std::string& error);

	bool ApplyMaterialPreviewChange(
		VansScene* scene,
		const std::filesystem::path& assetPath,
		const std::vector<Vans::EditorAPI::RuntimeMaterialParameterEdit>& parameterEdits,
		const std::vector<Vans::EditorAPI::RuntimeMaterialTextureEdit>& textureEdits,
		std::optional<Vans::VansClothAlphaMode> pendingClothAlphaMode = std::nullopt);
	bool ApplyMaterialParameter(
		VansScene* scene,
		const std::string& materialName,
		const std::string& parameterPath,
		const Vans::EditorAPI::PropertyValue& value);
};
}
