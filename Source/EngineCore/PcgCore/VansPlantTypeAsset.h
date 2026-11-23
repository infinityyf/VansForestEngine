#pragma once

#include "../AssetCore/VansAssetGuid.h"
#include "../AssetCore/VansModelLod.h"
#include "VansPcgConfigurationField.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Vans
{
enum class VansPlantCategory { Grass, Tree };
enum class VansPlantGeometry { Unassigned, Mesh, ProceduralBlade };
enum class VansPlantPartKind { Surface, Trunk, Leaves };
inline VansModelLodSettings DefaultPlantModelLodSettings(VansPlantCategory category)
{
    return category==VansPlantCategory::Tree?VansModelLodSettings{{.18f},.04f}:VansModelLodSettings{{.5f,.18f},.04f};
}

struct VansPlantPart
{
	std::string id;
	VansPlantPartKind kind = VansPlantPartKind::Surface;
	VansAssetGuid mesh;
	std::int32_t submesh = -1;
	VansAssetGuid material;
};

// Explicit static collision geometry in the PCG point's local coordinates.
// Render calibration and LODs do not change this independently authored prototype.
struct VansPlantCollisionPrototype
{
	VansAssetGuid mesh;
	std::string layer;
};

// Published flat PBR terminal; absence denotes an unbaked authoring draft.
// Layout is azimuth count, interior elevation count, atlas columns, atlas rows.
struct VansPlantBillboardAsset
{
    std::string buildKey;
    VansAssetGuid model,material;
    VansAssetGuid visibilityPositive,visibilityNegative;
    std::uint32_t resolution=2048;
    std::array<std::uint32_t,4> layout{8,5,8,8};
    std::array<float,4> anchorRadius{};
};

struct VansPlantVariant
{
	std::string id;
	std::string name;
	VansPlantGeometry geometry = VansPlantGeometry::Unassigned;
	float weight = 0;
	float footprintRadius = 0;
	float cullingRadius = 0;
	float bladeWidth = 0;
	std::array<float, 3> offset{};
	std::array<float, 4> rotation{ 0, 0, 0, 1 };
	std::array<float, 3> scale{ 1, 1, 1 };
	std::vector<VansPlantPart> parts;
	VansModelLodSettings lodSettings;
	VansModelLodAsset lod;
    VansModelLodAsset shadowProxy;
    VansModelLodAsset giProxy;
	std::optional<VansPlantBillboardAsset> billboard;
	std::optional<VansPlantCollisionPrototype> collision;
};

struct VansPlantTreeRuntimeBounds
{
	std::array<float, 3> center{};
	float radius = 0;
};

bool ResolvePlantTreeRuntimeBounds(
	const VansPlantVariant& variant,
	VansPlantTreeRuntimeBounds& result,
	std::string& error);

struct VansPlantGrassSettings
{
	std::uint32_t boneCount = 0;
	std::uint32_t subBladeCount = 1;
	float bladeHeight = 0;
	float leanDeviation = 0;
	float restTipBendDegrees = 0;
	float restRootBendDegrees = 0;
	std::uint32_t scatterSeed = 0;
	float scatterRadiusMin = 0;
	float scatterRadiusMax = 0;
	float stiffness = 0;
	float damping = 0;
	float softness = 0;
	float simulationFullDistance = 0;
	float simulationFadeDistance = 0;
	float subBladeLodMidDistance = 0;
	float subBladeLodFarDistance = 0;
};

struct VansPlantRenderSettings
{
	bool cullingEnabled = false;
	bool hizEnabled = false;
	float cullDistance = 0;
    float maximumRenderDistance = 0; // Tree only; zero keeps canopy silhouettes across the terrain.
	float hizBias = 0;
	bool castShadows = false;
    bool giEnabled = true;
	std::vector<float> lodDistances{60.f, 180.f};
	float lodHysteresis = 0.1f;

};

inline const std::array<VansPcgConfigurationFieldDescriptor<VansPlantGrassSettings>, 16> VansPlantGrassConfigurationFields{
	VansPcgConfigurationFieldDescriptor<VansPlantGrassSettings>{ "boneCount", "Bones", "", &VansPlantGrassSettings::boneCount, .01f, 0, 64, true, true, false, 0, 0, 0,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"骨骼数" },
	{ "subBladeCount", "Blades per instance", "", &VansPlantGrassSettings::subBladeCount, .01f, 1, 32, true, true, false, 0, 0, 1,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"每实例草叶数" },
	{ "scatterSeed", "Sub-blade scatter seed", "", &VansPlantGrassSettings::scatterSeed, .01f, 0, 0, false, false, false, 0, 0, 7,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"草叶散布种子" },
	{ "bladeHeight", "Blade height (m)", "", &VansPlantGrassSettings::bladeHeight, .01f, 0, 0, true, false, false, 0, 0, 3,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"草叶高度 (m)" },
	{ "leanDeviation", "Lean deviation (degrees)", "", &VansPlantGrassSettings::leanDeviation, .01f, 0, 0, true, false, false, 0, 0, 4,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"倾斜偏差 (°)" },
	{ "restTipBendDegrees", "Rest tip bend (degrees)", "", &VansPlantGrassSettings::restTipBendDegrees, .01f, 0, 90, true, true, false, 0, 0, 5,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"静止叶尖弯曲 (°)" },
	{ "restRootBendDegrees", "Rest root bend (degrees)", "", &VansPlantGrassSettings::restRootBendDegrees, .01f, 0, 90, true, true, false, 0, 0, 6,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"静止根部弯曲 (°)" },
	{ "scatterRadiusMin", "Scatter radius minimum (m)", "", &VansPlantGrassSettings::scatterRadiusMin, .01f, 0, 0, true, false, false, 0, 0, 8,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"最小散布半径 (m)" },
	{ "scatterRadiusMax", "Scatter radius maximum (m)", "", &VansPlantGrassSettings::scatterRadiusMax, .01f, 0, 0, true, false, false, 0, 0, 9,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"最大散布半径 (m)" },
	{ "stiffness", "Stiffness", "", &VansPlantGrassSettings::stiffness, .01f, 0, 0, true, false, false, 0, 0, 14,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"刚度" },
	{ "damping", "Damping", "", &VansPlantGrassSettings::damping, .01f, 0, 1, true, true, false, 0, 0, 15,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"阻尼" },
	{ "softness", "Softness", "", &VansPlantGrassSettings::softness, .01f, 0, 1, true, true, false, 0, 0, 16,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"柔软度" },
	{ "simulationFullDistance", "Full simulation distance", "", &VansPlantGrassSettings::simulationFullDistance, .01f, 0, 0, true, false, false, 0, 0, 17,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"完整模拟距离" },
	{ "simulationFadeDistance", "Simulation fade distance", "", &VansPlantGrassSettings::simulationFadeDistance, .01f, 0, 0, true, false, false, 0, 0, 18,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"模拟淡出距离" },
	{ "subBladeLodMidDistance", "Sub-blade middle LOD distance", "", &VansPlantGrassSettings::subBladeLodMidDistance, .01f, 0, 0, true, false, false, 0, 0, 19,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"草叶中级 LOD 距离" },
	{ "subBladeLodFarDistance", "Sub-blade far LOD distance", "", &VansPlantGrassSettings::subBladeLodFarDistance, .01f, 0, 0, true, false, false, 0, 0, 20,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"草叶远级 LOD 距离" }
};

inline const std::array<VansPcgConfigurationFieldDescriptor<VansPlantRenderSettings>, 9> VansPlantRenderConfigurationFields{
	VansPcgConfigurationFieldDescriptor<VansPlantRenderSettings>{ "cullingEnabled", "Culling", "", &VansPlantRenderSettings::cullingEnabled, .01f, 0, 0, false, false, false, 0, 0, 0,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"启用剔除" },
	{ "hizEnabled", "Hi-Z", "", &VansPlantRenderSettings::hizEnabled, .01f, 0, 0, false, false, false, 0, 0, 4,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"Hi-Z 剔除" },
	{ "cullDistance", "Cull distance", "Shadow distance", &VansPlantRenderSettings::cullDistance, .01f, 0, 0, true, false, false, 0, 0, 1,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"剔除距离", u8"阴影距离" },
    {"maximumRenderDistance","Maximum render distance (0 = unlimited)","",&VansPlantRenderSettings::maximumRenderDistance,1.f,0,100000,true,true,false,0,0,7,VansPcgConfigurationFieldPersistence::TreeOnly,
        VansPcgConfigurationFieldVisibility::Always, u8"最大渲染距离 (0 = 不限)" },
    {"giEnabled","Contribute to near GI","",&VansPlantRenderSettings::giEnabled,.01f,0,0,false,false,false,0,0,8,VansPcgConfigurationFieldPersistence::TreeOnly,
        VansPcgConfigurationFieldVisibility::Always, u8"参与近场 GI" },
	{ "hizBias", "Hi-Z bias", "", &VansPlantRenderSettings::hizBias, .01f, 0, 0, true, false, false, 0, 0, 5,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"Hi-Z 偏移" },
	{ "castShadows", "Cast directional shadows (first 2 cascades)", "", &VansPlantRenderSettings::castShadows, .01f, 0, 0, false, false, false, 0, 0, 6,
        VansPcgConfigurationFieldPersistence::Always, VansPcgConfigurationFieldVisibility::Always, u8"投射平行光阴影 (前两级)" },
	{ "lodDistances", "LOD distance (m)", "", &VansPlantRenderSettings::lodDistances, 1.f, 1, 100000, true, true, true,
		2, 2, 2, VansPcgConfigurationFieldPersistence::TreeOnly,
        VansPcgConfigurationFieldVisibility::Always, u8"LOD 切换距离 (m)" },
	{ "lodHysteresis", "Tree LOD hysteresis", "", &VansPlantRenderSettings::lodHysteresis, .01f, 0, .3f, true, true, false,
		0, 0, 3, VansPcgConfigurationFieldPersistence::TreeOnly,
        VansPcgConfigurationFieldVisibility::Always, u8"树木 LOD 滞回" }
};

// 植物外观及显式碰撞原型是独立资产，不包含场景范围、分布点或 Mask。
struct VansPlantTypeAsset
{
	std::string name;
	VansPlantCategory category = VansPlantCategory::Grass;
	std::vector<VansPlantVariant> variants;
	VansPlantRenderSettings render;
	VansPlantGrassSettings grass;
	std::vector<VansAssetGuid> Dependencies() const;
};

// 草稿可以保存未绑定资源；生成前必须验证 ready，禁止用默认模型/材质补齐。
std::vector<std::string> ValidatePlantTypeAsset(const VansPlantTypeAsset& asset, bool requireReady);
}
