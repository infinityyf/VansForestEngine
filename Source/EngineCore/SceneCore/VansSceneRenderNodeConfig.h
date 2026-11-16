#pragma once
#include "VansSceneImpactDecalConfig.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Vans
{
struct VansSceneTransformConfig
{
	std::array<float, 3> position{ 0.0f, 0.0f, 0.0f };
	std::array<float, 3> rotation{ 0.0f, 0.0f, 0.0f };
	std::array<float, 3> scale{ 1.0f, 1.0f, 1.0f };
};

struct VansSceneModelMaterialBindings
{
    std::string material;
    std::unordered_map<std::string, std::string> submeshMaterialOverrides;

    const std::string* FindSubmeshOverride(std::uint32_t index) const
    {
        const auto found = submeshMaterialOverrides.find(std::to_string(index));
        return found == submeshMaterialOverrides.end() ? nullptr : &found->second;
    }

    const std::string& Resolve(std::uint32_t index, bool expanded) const
    {
        const auto* slot = expanded ? FindSubmeshOverride(index) : nullptr;
        return slot ? *slot : material;
    }
};

struct VansSceneRenderNodeConfig
{
	std::string name;
	std::string type;
	std::string mesh;
	VansSceneModelMaterialBindings materials;
	std::string entityGuid;
	std::string parentEntityGuid;
	std::string submeshSlotName;
	std::string rayTracingMode = "auto";
	std::string renderLayer = "Default";
	std::optional<VansSceneImpactDecalConfig> impactPool;
	std::optional<int> decalSortPriority;
	std::optional<uint32_t> submesh;
	std::optional<VansSceneTransformConfig> transform;
	bool supportShadow = false;
	uint32_t shadowCasterMask = 0xffffffffu;
};

using VansSceneRenderNodeConfigs = std::vector<VansSceneRenderNodeConfig>;
}
