#pragma once

#include "../../../EngineAssets/Shaders/Lights/LightCapacity.h"
#include <array>
#include <cstdint>

namespace VansGraphics
{

// Project-level capability switches shared by cook, device setup and scene construction.
struct VansSceneFeatures
{
    bool terrain = true;
    bool vegetation = true;
    bool pcg = true;
    bool water = true;
    bool hair = true;
    bool decals = true;
    bool clouds = true;
    bool weather = true;
    bool punctualShadows = true;
    bool occlusion = true;
    bool NeedsOcclusionDepth() const { return occlusion || vegetation; }
    bool temporalUpscaling = true;
    bool ssgi = true;
    bool ssr = true;
    bool capture = true; // Derived from transparency.enabled for cooked targets.
    bool physicalSky = true;
    bool HasSkyCaptureSource() const { return physicalSky || clouds; }
};

// Independent material and lighting capabilities for a cooked project.
// Neither skeletal animation nor cloth simulation is a lighting capability.
struct VansLightingFeatures
{
    bool skin = true;
    bool cloth = true;
    bool subsurface = true;
    bool foliageTransmission = true;
    bool rectLight = true;
    bool localReflectionProbe = true;
};

// Process-wide immutable defaults required before project render settings are
// available. Cascade count is shared with the directional light shader layout.
struct VansRenderBootstrapSettings
{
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
