#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace Vans
{
struct VansSceneLightShadowConfig
{
	std::optional<bool> castShadows;
	std::optional<std::string> policy;
	std::optional<int> priority;
	std::optional<std::string> resolution;
	std::optional<std::string> updateMode;
	std::optional<std::string> fallback;
	std::optional<float> maxShadowDistance;
	std::optional<float> nearPlaneOverride;
	std::optional<float> depthBiasTexels;
	std::optional<float> normalBiasTexels;
	std::optional<float> sourceRadius;
	std::optional<bool> affectsVolumetricFog;
	std::optional<bool> affectsGI;
	std::optional<uint32_t> shadowCasterMask;
};

struct VansSceneLightCookieConfig
{
    bool enabled = false;
    std::string textureGuid;
    float strength = 1, sizeX = 10, sizeY = 10, scaleX = 1, scaleY = 1;
    float offsetX = 0, offsetY = 0, rotationDegrees = 0;
    bool repeat = false, useAlpha = false;
};

struct VansSceneDirectionalLightComponentConfig
{
    VansSceneLightCookieConfig cookie;
	std::optional<std::array<float, 3>> color;
	std::optional<float> intensity;
};

struct VansScenePointLightComponentConfig
{
    bool enabled = true;
    VansSceneLightCookieConfig cookie;
	std::optional<std::array<float, 3>> color;
	std::optional<float> intensity;
	std::optional<float> radius;
	std::optional<std::string> iesProfileGuid;
	VansSceneLightShadowConfig shadow;
};

struct VansSceneSpotLightComponentConfig
{
    bool enabled = true;
    VansSceneLightCookieConfig cookie;
	std::optional<std::array<float, 3>> color;
	std::optional<float> intensity;
	std::optional<float> radius;
	std::optional<float> innerCutoffDegrees;
	std::optional<float> outerCutoffDegrees;
	std::optional<std::string> iesProfileGuid;
	std::optional<float> iesIntensityScale;
	VansSceneLightShadowConfig shadow;
};

struct VansSceneRectLightComponentConfig
{
    VansSceneLightCookieConfig cookie;
	std::optional<std::array<float, 3>> color;
	std::optional<float> intensity;
	std::optional<float> width;
	std::optional<float> height;
	std::optional<float> range;
	std::optional<bool> twoSided;
	std::optional<float> attenuationExp;
	std::optional<float> textureLodBias;
	std::optional<std::string> emissiveTextureGuid;
	VansSceneLightShadowConfig shadow;
};

struct VansSceneLightComponentConfig
{
	std::optional<VansSceneDirectionalLightComponentConfig> directionalLight;
	std::optional<VansScenePointLightComponentConfig> pointLight;
	std::optional<VansSceneSpotLightComponentConfig> spotLight;
	std::optional<VansSceneRectLightComponentConfig> rectLight;
};
}
