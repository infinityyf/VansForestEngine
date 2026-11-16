#pragma once

#include "../../../EngineAssets/Shaders/Lights/LightCapacity.h"
#include <array>
#include <cstdint>

namespace VansGraphics
{

// Process-wide immutable defaults required before project render settings are
// available. Cascade count is shared with the directional light shader layout.
struct VansRenderBootstrapSettings
{
	bool requestRayTracing = true;
	std::uint32_t cascadeShadowMapSize = 2048;
	std::uint32_t cascadeCount = LIGHT_CASCADE_COUNT;
	std::array<float, LIGHT_CASCADE_COUNT> cascadeSplits = {10.0f, 35.0f, 120.0f};
	std::array<float, LIGHT_CASCADE_COUNT> cascadeFilterRadiusTexels = {24.0f, 20.0f, 16.0f};
	std::uint32_t punctualShadowAtlasWidth = 4096;
	std::uint32_t punctualShadowAtlasHeight = 4096;
};

inline constexpr VansRenderBootstrapSettings kVansRenderBootstrapSettings{};
static_assert(kVansRenderBootstrapSettings.cascadeCount ==
			  kVansRenderBootstrapSettings.cascadeSplits.size());

} // namespace VansGraphics
