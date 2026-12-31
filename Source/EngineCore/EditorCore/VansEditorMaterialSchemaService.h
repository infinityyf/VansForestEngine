#pragma once

#include "../AssetCore/VansMaterialAuthoringAsset.h"
#include "../AssetCore/VansShaderAuthoringAsset.h"

namespace Vans::EditorAPI { class IAssetEditorAPI; }

namespace Vans
{
std::vector<std::string> ChangeMaterialShader(VansMaterialAuthoringAsset& material, const VansShaderAuthoringAsset& source,
    const std::string& guid, const VansShaderAuthoringAsset& destination);
bool ValidateMaterialEdit(EditorAPI::IAssetEditorAPI& api, const VansMaterialAuthoringAsset& material,
    const VansShaderAuthoringAsset& shader, std::string& error);
}
