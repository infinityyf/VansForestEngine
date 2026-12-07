#pragma once

#include "VansPcgPointGenerator.h"
#include "VansPlantTypeAsset.h"
#include "VansPcgInstanceTile.h"

namespace Vans
{
enum class VansPcgSourceMode { Density, Count, Fixed };
enum class VansPcgFixedFilter { Coverage, HardExclusions };
enum class VansPcgSurfaceKind { Unassigned, Plane, Terrain };
struct VansPcgLayer
{
	std::string id;
	std::string name;
	VansPlantCategory category = VansPlantCategory::Grass;
	bool enabled = false;
	bool locked = false;
	VansAssetGuid plant;
	VansAssetGuid densityMask;
	VansAssetGuid exclusionMask;
	std::uint32_t seed = 0;
	VansPcgSourceMode source = VansPcgSourceMode::Density;
    VansPcgFixedFilter fixedFilter = VansPcgFixedFilter::Coverage;
	VansPcgPlacementSettings placement;
	std::uint32_t targetCount = 0;
	VansPcgGenerationBudget budget;
	VansPcgInstanceTiles instanceTiles;
};

struct VansPcgSurfaceBinding
{
	VansPcgSurfaceKind kind = VansPcgSurfaceKind::Unassigned;
	float planeHeight = 0;
	VansAssetGuid terrain;
};

struct VansPcgRegion
{
	std::string id;
	std::string name;
	bool enabled = false;
	VansPcgBounds bounds;
	VansPcgSurfaceBinding surface;
	std::uint32_t seed = 0;
	float cellSize = 0;
	std::vector<VansPcgLayer> layers;
};

// 唯一的场景植被配方；空配方不创建区域、不绑定地表，也不生成任何植物。
struct VansPcgRecipeAsset
{
	std::string name;
	std::vector<VansPcgRegion> regions;
	std::vector<VansAssetGuid> Dependencies() const;
};

std::vector<std::string> ValidatePcgRecipe(const VansPcgRecipeAsset& recipe, bool requireReady);
bool BindPcgRecipeTiles(VansPcgRecipeAsset& recipe,const VansPcgRecipeAsset& published,std::string& error);
}
