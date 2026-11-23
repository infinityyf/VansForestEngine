#pragma once

#include "../ShadowCore/VansPunctualShadowTypes.h"
#include "../../../../EngineAssets/Shaders/Lights/LightCapacity.h"

#include <cstdint>
#include <cstddef>
#include <vector>
#include <glm/glm.hpp>

namespace VansGraphics
{
	inline constexpr uint32_t VANS_MAX_DIRECTION_LIGHTS = LIGHT_MAX_DIRECTION_COUNT;
	inline constexpr uint32_t VANS_MAX_POINT_LIGHTS = LIGHT_MAX_POINT_COUNT;
	inline constexpr uint32_t VANS_MAX_SPOT_LIGHTS = LIGHT_MAX_SPOT_COUNT;
	inline constexpr uint32_t VANS_MAX_RECT_LIGHTS = LIGHT_MAX_RECT_COUNT;
	inline constexpr uint32_t VANS_MAX_RECT_EMISSION_TEXTURES = LIGHT_MAX_RECT_EMISSION_TEXTURE_COUNT;

	enum class VansLightType
	{
		DIRECTIONAL = 0,
		POINT = 1,
		SPOT = 2,
		RECT = 3
	};

	// 光源参数只在灯光准备边界转换，不把场景贡献系数传给 GPU 消费者。
	struct VansDirectionalLight
	{
		glm::vec3 m_Direction{0.0f, 1.0f, 0.0f};
		glm::vec3 m_Color{1.0f};
		float m_Intensity = 1.0f;
		float m_SceneDirectScale = 1.0f;
	};

	struct alignas(16) VansDirectionalLightGPU
	{
		glm::vec3 m_Direction;
		alignas(16) glm::vec3 m_Color;
		alignas(16) float m_Intensity;
		float padding[3];
		glm::mat4x4 m_ShadowMatrix[LIGHT_CASCADE_COUNT];
		glm::vec4 m_CascadeSplits;
		glm::vec4 m_CascadeTexelSize;
		glm::vec4 m_CascadeDepthScale;
		glm::vec4 m_CascadeNormalBias;
		glm::vec4 m_CascadeFilterRadius;
	};

	struct VansCascadeCameraData
	{
		glm::vec3 position;
		glm::vec3 forward;
		glm::vec3 up;
		float verticalFovRadians;
		float aspectRatio;
		float nearPlane;
		float farPlane;
		uint32_t viewportWidth = 1920;
		uint32_t viewportHeight = 1080;
	};

	struct VansCelestialLightingState
	{
		glm::vec3 direction = glm::vec3(0.0f, 1.0f, 0.0f);
		glm::vec3 color = glm::vec3(1.0f);
		float intensity = 0.0f;
	};

	struct VansPreparedDirectionalLighting
	{
		VansCelestialLightingState mainCelestial;
		std::vector<VansDirectionalLightGPU> sceneLights;
		bool valid = false;
	};

	static_assert(offsetof(VansDirectionalLightGPU, m_Color) == 16);
	static_assert(offsetof(VansDirectionalLightGPU, m_Intensity) == 32);
	static_assert(offsetof(VansDirectionalLightGPU, m_ShadowMatrix) == 48);
	static_assert(sizeof(VansDirectionalLightGPU) == 48 + LIGHT_CASCADE_COUNT * 64 + 5 * 16);

	struct alignas(16) VansPointLight
	{
		glm::vec3 m_Position;
		alignas(16) glm::vec3 m_Color;
		alignas(16) float m_Intensity;
		float m_Radius;
		uint32_t m_ShadowMetaIndex;
		float m_IESProfileIndex;
	};

	struct alignas(16) VansSpotLight
	{
		glm::vec3 m_Position;
		alignas(16) glm::vec3 m_Direction;
		alignas(16) glm::vec3 m_Color;
		alignas(16) float m_Intensity;
		float m_Radius;
		float m_InnerCutOff;
		float m_OuterCutOff;
		uint32_t m_ShadowMetaIndex;
		float m_IESProfileIndex;
		float m_IESIntensityScale;
		float m_pad0;
	};

	// 作者流明只在 LightManager 构建 prepared frame 时换算，不能把 GPU 辐亮度回写作者值。
	struct VansRectLight
	{
		glm::vec3 m_Position{0.0f};
		float m_HalfWidth = 0.5f;
		glm::vec3 m_Normal{0.0f, 0.0f, 1.0f};
		float m_HalfHeight = 0.5f;
		glm::vec3 m_Right{1.0f, 0.0f, 0.0f};
		float m_Range = 10.0f;
		glm::vec3 m_Up{0.0f, 1.0f, 0.0f};
		float m_LuminousFluxLumens = 0.0f;
		glm::vec3 m_Color{1.0f};
		float m_TwoSided = 0.0f;
		float m_TextureSlot = -1.0f;
		float m_TexLodBias = 0.0f;
		glm::vec2 m_WorldScale{1.0f};
	};

	struct alignas(16) VansRectLightGPU
	{
		glm::vec3 m_Position;
		float m_HalfWidth;
		glm::vec3 m_Normal;
		float m_HalfHeight;
		glm::vec3 m_Right;
		float m_Range;
		glm::vec3 m_Up;
		float m_Intensity;
		glm::vec3 m_Color;
		float m_TwoSided;
		uint32_t m_ShadowMetaIndex;
		float m_pad0;
		float m_TextureSlot;
		float m_TexLodBias;
	};

	static_assert(sizeof(VansPointLight) == 48, "VansPointLight must match GLSL std430 layout");
	static_assert(sizeof(VansSpotLight) == 80, "VansSpotLight must match GLSL std430 layout");
	static_assert(sizeof(VansRectLightGPU) == 96, "VansRectLightGPU must match GLSL std430 layout");

	struct VansPunctualShadowRegistration
	{
		uint32_t stableLightId = 0;
		VansPunctualShadowSettings settings;
	};
}
