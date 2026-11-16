#include "VansTerrainAsset.h"
#include "../Util/VansFileFingerprint.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace Vans
{
namespace
{
bool FinitePositive(float value)
{
	return std::isfinite(value) && value > 0.0f;
}

}

bool VansTerrainAsset::HasPixelData() const
{
	if (width < 2 || height < 2)
		return false;
	const std::size_t pixelCount = static_cast<std::size_t>(width) * height;
	return heights.size() == pixelCount &&
		splatPixels[0].size() == pixelCount * 4u &&
		splatPixels[1].size() == pixelCount * 4u;
}

bool ValidateTerrainRvtSettings(const VansTerrainRvtSettings& settings)
{
	return std::isfinite(settings.texelsPerMeter) &&
		settings.texelsPerMeter >= 4.0f && settings.texelsPerMeter <= 64.0f;
}

std::vector<VansAssetGuid> VansTerrainAsset::Dependencies() const
{
	std::vector<VansAssetGuid> dependencies;
	dependencies.reserve(3 + layers.size() * 3);
	const auto append = [&dependencies](VansAssetGuid guid)
	{
		if (guid.IsValid() && std::find(dependencies.begin(), dependencies.end(), guid) == dependencies.end())
			dependencies.push_back(guid);
	};
	append(heightmap);
	append(splatmaps[0]);
	append(splatmaps[1]);
	for (const VansTerrainLayerAsset& layer : layers)
	{
		append(layer.albedo);
		append(layer.normal);
		append(layer.roughness);
	}
	return dependencies;
}

std::vector<std::string> ValidateTerrainAsset(const VansTerrainAsset& asset, bool requirePixelData)
{
	std::vector<std::string> diagnostics;
	if (!asset.heightmap.IsValid() || !asset.splatmaps[0].IsValid() || !asset.splatmaps[1].IsValid())
		diagnostics.emplace_back("Terrain requires one heightmap and exactly two splatmap asset references");
	if (!FinitePositive(asset.settings.terrainSize) || !FinitePositive(asset.settings.maxHeight) ||
		!std::isfinite(asset.settings.heightOffset))
		diagnostics.emplace_back("Terrain dimensions and height range are invalid");
	if (!FinitePositive(asset.settings.lodBaseDistance) || asset.settings.lodRangeRatio < 2.0f ||
		asset.settings.morphStartRatio <= 0.0f || asset.settings.morphStartRatio >= 1.0f)
		diagnostics.emplace_back("Terrain CDLOD settings are invalid");
	if (!FinitePositive(asset.settings.tessellationDistance) ||
		!FinitePositive(asset.settings.maxTessellationLevel) ||
		asset.settings.maxTessellationLevel > 64.0f ||
		!FinitePositive(asset.settings.tessellationTargetPixels))
		diagnostics.emplace_back("Terrain tessellation settings are invalid");
	if (!std::isfinite(asset.settings.heightDetailStrength) || asset.settings.heightDetailStrength < 0.0f ||
		!std::isfinite(asset.settings.heightDetailFadeStart) ||
		asset.settings.heightDetailFadeStart < 0.0f || asset.settings.heightDetailFadeStart >= 1.0f)
		diagnostics.emplace_back("Terrain material height detail settings are invalid");
	if (!std::isfinite(asset.settings.ambientOcclusionFloor) ||
		asset.settings.ambientOcclusionFloor < 0.0f || asset.settings.ambientOcclusionFloor > 1.0f)
		diagnostics.emplace_back("Terrain material ambient occlusion floor must be in [0,1]");
	if (!ValidateTerrainRvtSettings(asset.settings.rvt))
		diagnostics.emplace_back("Terrain RVT density must be between 4 and 64 texels per meter");
	const auto& wetness = asset.settings.wetSurface;
	if (!std::isfinite(wetness.albedoScale) || wetness.albedoScale < 0.0f || wetness.albedoScale > 1.0f ||
		!std::isfinite(wetness.roughness) || wetness.roughness < 0.0f || wetness.roughness > 1.0f)
		diagnostics.emplace_back("Terrain wet-surface material settings are invalid");
	const auto& puddle = asset.settings.puddle;
	if (!FinitePositive(puddle.scaleMeters) || !std::isfinite(puddle.detailScale) ||
		puddle.detailScale <= 1.0f ||
		!std::isfinite(puddle.threshold) || puddle.threshold < 0.0f || puddle.threshold > 1.0f ||
		!std::isfinite(puddle.softness) || puddle.softness <= 0.0f || puddle.softness > 0.5f ||
		!std::isfinite(puddle.strength) || puddle.strength < 0.0f || puddle.strength > 1.0f ||
		!std::isfinite(puddle.seed))
	{
		diagnostics.emplace_back("Terrain puddle-noise mask settings are invalid");
	}
	if (asset.layers.empty() || asset.layers.size() > VANS_TERRAIN_LAYER_COUNT)
		diagnostics.emplace_back("Terrain requires between one and eight material layers");
	std::unordered_set<std::string> layerIds;
	for (const VansTerrainLayerAsset& layer : asset.layers)
	{
		if (layer.id.empty() || !layerIds.insert(layer.id).second)
			diagnostics.emplace_back("Terrain layer ids must be non-empty and unique");
		if (!layer.albedo.IsValid() || !layer.normal.IsValid() || !layer.roughness.IsValid() ||
			!FinitePositive(layer.tiling))
			diagnostics.emplace_back("Each terrain layer requires complete texture references and positive tiling");
	}
	if (requirePixelData && !asset.HasPixelData())
		diagnostics.emplace_back("Terrain pixel buffers are missing or have inconsistent dimensions");
	return diagnostics;
}

std::uint64_t HashTerrainAssetContent(const VansTerrainAsset& asset)
{
	std::uint64_t hash = VANS_FNV1A64_OFFSET_BASIS;
	hash = ContinueMemoryFnv1a64(hash, &asset.width, sizeof(asset.width));
	hash = ContinueMemoryFnv1a64(hash, &asset.height, sizeof(asset.height));
	if (!asset.heights.empty())
		hash = ContinueMemoryFnv1a64(hash, asset.heights.data(), asset.heights.size() * sizeof(std::uint16_t));
	for (const auto& splat : asset.splatPixels)
		if (!splat.empty()) hash = ContinueMemoryFnv1a64(hash, splat.data(), splat.size());
	return hash == 0 ? 1 : hash;
}
}
