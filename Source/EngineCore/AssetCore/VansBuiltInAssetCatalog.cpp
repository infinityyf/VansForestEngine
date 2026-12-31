#include "VansBuiltInAssetCatalog.h"
#include <array>

namespace Vans
{
const std::vector<VansBuiltInAssetEntry>& VansBuiltInAssetCatalog::Entries(bool waterEnabled, bool skinEnabled, bool weatherEnabled)
{
	static const std::vector<VansBuiltInAssetEntry> entries = {
        {nullptr, LitShader, "EngineAssets/Shaders/Surfaces/Lit.vshader", VansAssetType::Shader},
        {nullptr, SkinShader, "EngineAssets/Shaders/Surfaces/Skin.vshader", VansAssetType::Shader},
        {nullptr, ClothShader, "EngineAssets/Shaders/Surfaces/Cloth.vshader", VansAssetType::Shader},
        {nullptr, HairShader, "EngineAssets/Shaders/Surfaces/Hair.vshader", VansAssetType::Shader},
        {nullptr, SubsurfaceShader, "EngineAssets/Shaders/Surfaces/Subsurface.vshader", VansAssetType::Shader},
        {nullptr, GlassShader, "EngineAssets/Shaders/Surfaces/Glass.vshader", VansAssetType::Shader},
        {nullptr, SimpleColorShader, "EngineAssets/Shaders/Surfaces/SimpleColor.vshader", VansAssetType::Shader},
        {nullptr, EmissiveShader, "EngineAssets/Shaders/Surfaces/Emissive.vshader", VansAssetType::Shader},
        {nullptr, PBREmissiveShader, "EngineAssets/Shaders/Surfaces/PBREmissive.vshader", VansAssetType::Shader},
        {nullptr, GrassShader, "EngineAssets/Shaders/Surfaces/Grass.vshader", VansAssetType::Shader},
        {nullptr, DecalShader, "EngineAssets/Shaders/Surfaces/Decal.vshader", VansAssetType::Shader},
        {
            "particleWhite",
            "34a4e372-93c5-44a1-a985-768a099c3c95",
            "EngineAssets/Textures/Default/particleWhite.png",
            VansAssetType::Texture
        },
		{
			"fullScreenQuad",
			"2c86c128-f3f0-4dbd-9e4e-0f0f0a61c9d1",
			"EngineAssets/Models/fullscreen.obj",
			VansAssetType::Model
		},
		{
			"plane",
			"92eb85ad-49ac-4f90-a8f9-9e30251c584b",
			"EngineAssets/Models/plane.obj",
			VansAssetType::Model
		},
		{
			"waterDetailWaveNormal",
			"6ba76755-170f-4915-8054-54699138937c",
			"EngineAssets/Textures/Water/DetailWaveTexture.png",
			VansAssetType::Texture, true
		},
		{
			"rainLayerTexture",
			"2ae873c5-332c-47ee-9806-c0b0ef2c5b18",
			"EngineAssets/Textures/Weather/RainLayerTexture.png",
			VansAssetType::Texture, false, false, true
		},
		{
			"rainSplashAtlas",
			"24ccbb4e-637d-4850-8c25-dbf67c8297f0",
			"EngineAssets/Textures/Weather/RainSplashAtlas.png",
			VansAssetType::Texture, false, false, true
		},
		{
			"rainRippleSeed",
			"15af6efd-d4a4-4d2b-93db-1157b889f691",
			"EngineAssets/Textures/Weather/RainRippleSeed.png",
			VansAssetType::Texture, false, false, true
		},
		{
			"defaultSkinCavity",
			"5f6d5237-1a6b-4b98-8b22-7cb738d88e09",
			"EngineAssets/Textures/Default/defaultSkinCavity.png",
			VansAssetType::Texture, false, true
		},
		{
			"defaultSkinMask",
			"b4b0a914-7e03-4b9a-92e9-fd6e73f32842",
			"EngineAssets/Textures/Default/defaultSkinMask.png",
			VansAssetType::Texture, false, true
		},
		{
			nullptr,
			BaseThemeGuid.data(),
			"EngineAssets/ui/Themes/BaseTheme.xaml",
			VansAssetType::UIXaml
		}
	};
	static const auto variants = [] {
		std::array<std::vector<VansBuiltInAssetEntry>, 8> selected;
		for (unsigned mask = 0; mask < selected.size(); ++mask)
			for (const auto& entry : entries)
				if ((!entry.requiresWater || (mask & 1)) && (!entry.requiresSkin || (mask & 2)) && (!entry.requiresWeather || (mask & 4)))
					selected[mask].push_back(entry);
		return selected;
	}();
	return variants[unsigned(waterEnabled) | (unsigned(skinEnabled) << 1) | (unsigned(weatherEnabled) << 2)];
}

bool VansBuiltInAssetCatalog::IsReservedRuntimeAlias(const std::string& alias)
{
	for (const VansBuiltInAssetEntry& entry : Entries())
	{
		if (entry.runtimeAlias != nullptr && alias == entry.runtimeAlias)
			return true;
	}
	return false;
}

bool VansBuiltInAssetCatalog::RegisterAssets(
	VansAssetDatabase& database,
	const std::filesystem::path& engineRoot,
	const VansAssetOperationPolicy& policy,
	std::vector<std::string>& errors,
	bool waterEnabled, bool skinEnabled, bool weatherEnabled)
{
	bool success = true;
	for (const VansBuiltInAssetEntry& entry : Entries(waterEnabled, skinEnabled, weatherEnabled))
	{
		std::string error;
		if (!database.RegisterOrRefresh(engineRoot / entry.sourcePath, policy, error))
		{
			success = false;
			errors.push_back(error.empty()
				? std::string("Cannot register built-in asset: ") + entry.sourcePath
				: std::move(error));
		}
	}
	return success;
}
}
