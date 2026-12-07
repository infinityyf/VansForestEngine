#include "VansLight.h"
#include "../VansRenderBootstrapSettings.h"
#include "../../SceneCore/VansSceneLightComponentConfig.h"
#include "../../Util/VansLog.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>

namespace
{
	constexpr float MIN_DIRECTION_LENGTH_SQ = 1e-6f;
	constexpr float MIN_SPOT_RADIUS = 0.01f;
	constexpr float MIN_SPOT_OUTER_CUTOFF = 0.00174532925f;
	constexpr float MAX_SPOT_OUTER_CUTOFF = 1.56206968f;

	bool IsFiniteFloat(float value)
	{
		return std::isfinite(value) != 0;
	}

	bool IsFiniteVec3(const glm::vec3& value)
	{
		return IsFiniteFloat(value.x) && IsFiniteFloat(value.y) && IsFiniteFloat(value.z);
	}

	glm::vec3 NormalizeLightDirectionSafe(const glm::vec3& direction, const glm::vec3& fallbackDirection)
	{
		if (IsFiniteVec3(direction) && glm::dot(direction, direction) > MIN_DIRECTION_LENGTH_SQ)
		{
			return glm::normalize(direction);
		}

		if (IsFiniteVec3(fallbackDirection) && glm::dot(fallbackDirection, fallbackDirection) > MIN_DIRECTION_LENGTH_SQ)
		{
			return glm::normalize(fallbackDirection);
		}

		return glm::vec3(0.0f, -1.0f, 0.0f);
	}

	float SmoothStep01(float edge0, float edge1, float value)
	{
		const float t = glm::clamp(
			(value - edge0) / (edge1 - edge0), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	// 为 glm::lookAt 选取与 forward 不共线的稳定 up 向量。
	// 修复：原来硬切阈值 0.99f（约 8°），在临界角度附近会引发每帧反复跳变。
	// 现改为从三个世界轴候选中选取与 forward 点积绝对值最小（最垂直）的轴，
	// 彻底消除单一阈值带来的不稳定区域。
	glm::vec3 ChooseStableUpVector(const glm::vec3& forward)
	{
		const glm::vec3 candidates[3] = {
			glm::vec3(0.0f, 1.0f, 0.0f),   // World Y
			glm::vec3(0.0f, 0.0f, 1.0f),   // World Z
			glm::vec3(1.0f, 0.0f, 0.0f),   // World X
		};
		glm::vec3 best = candidates[0];
		float bestDot  = std::abs(glm::dot(forward, candidates[0]));
		for (int k = 1; k < 3; ++k)
		{
			float d = std::abs(glm::dot(forward, candidates[k]));
			if (d < bestDot)
			{
				bestDot = d;
				best    = candidates[k];
			}
		}
		return best;
	}

	std::array<glm::vec3, 8> BuildFrustumSliceCornersWS(
		const VansGraphics::VansCascadeCameraData& camera,
		float splitNear,
		float splitFar)
	{
		glm::vec3 forward = NormalizeLightDirectionSafe(camera.forward, glm::vec3(0.0f, 0.0f, -1.0f));
		glm::vec3 up = NormalizeLightDirectionSafe(camera.up, glm::vec3(0.0f, 1.0f, 0.0f));
		glm::vec3 right = glm::cross(forward, up);
		if (glm::dot(right, right) <= MIN_DIRECTION_LENGTH_SQ)
		{
			up = ChooseStableUpVector(forward);
			right = glm::cross(forward, up);
		}
		right = glm::normalize(right);
		up = glm::normalize(glm::cross(right, forward));

		const float tanHalfFov = std::tan(camera.verticalFovRadians * 0.5f);
		const float nearHalfY = tanHalfFov * splitNear;
		const float nearHalfX = nearHalfY * camera.aspectRatio;
		const float farHalfY = tanHalfFov * splitFar;
		const float farHalfX = farHalfY * camera.aspectRatio;

		const glm::vec3 nearCenter = camera.position + forward * splitNear;
		const glm::vec3 farCenter = camera.position + forward * splitFar;

		return {
			nearCenter - right * nearHalfX - up * nearHalfY,
			nearCenter + right * nearHalfX - up * nearHalfY,
			nearCenter + right * nearHalfX + up * nearHalfY,
			nearCenter - right * nearHalfX + up * nearHalfY,
			farCenter - right * farHalfX - up * farHalfY,
			farCenter + right * farHalfX - up * farHalfY,
			farCenter + right * farHalfX + up * farHalfY,
			farCenter - right * farHalfX + up * farHalfY,
		};
	}

	float ComputeCascadeBlendBand(const float* cascadeSplits, int cascade, float nearPlane, float farPlane)
	{
		const float prevSplit = (cascade > 0) ? (std::max)(cascadeSplits[cascade - 1], nearPlane) : nearPlane;
		const float nextSplit = (std::min)(cascadeSplits[(std::min)(cascade + 1, LIGHT_CASCADE_COUNT - 1)], farPlane);
		const float cascadeSpan = (std::max)(nextSplit - prevSplit, 1.0f);
		return std::clamp(cascadeSpan * 0.12f, 1.5f, 35.0f);
	}

	bool UseFixedFarCascadeBasis(int cascadeIndex)
	{
		static const bool enabled = []
		{
			const char* value = std::getenv("FORESTENGINE_CASCADE_FIXED_FAR_BASIS");
			const bool fixedBasis = value && value[0] == '1' && value[1] == '\0';
			VANS_LOG("[CascadeFixedBasis] enabled=" << fixedBasis);
			return fixedBasis;
		}();
		return enabled && cascadeIndex >= 2;
	}

	struct CascadeBuildResult
	{
		glm::mat4 viewProj;
		float worldUnitsPerTexel;
		float lightDepthRange;
		float normalBias;
		float filterRadiusTexels;
	};

	CascadeBuildResult BuildStableCascade(
		const VansGraphics::VansCascadeCameraData& camera,
		const glm::vec3& lightDirection,
		float splitNear,
		float splitFar,
		int shadowMapSize,
		int cascadeIndex)
	{
		auto corners = BuildFrustumSliceCornersWS(camera, splitNear, splitFar);

		glm::vec3 center(0.0f);
		for (const glm::vec3& p : corners)
		{
			center += p;
		}
		center /= 8.0f;

		float radius = 0.0f;
		for (const glm::vec3& p : corners)
		{
			radius = (std::max)(radius, glm::length(p - center));
		}
		radius = (std::max)(std::ceil(radius * 16.0f) / 16.0f, 0.01f);
		const float receiverPadding = (std::max)(radius * 0.08f, 1.0f);
		radius += receiverPadding;

		glm::vec3 lightForward = NormalizeLightDirectionSafe(-lightDirection, glm::vec3(0.0f, -1.0f, 0.0f));
		glm::vec3 up = ChooseStableUpVector(lightForward);
		glm::vec3 lightRight = glm::normalize(glm::cross(up, lightForward));
		glm::vec3 lightUp = glm::normalize(glm::cross(lightForward, lightRight));

		float worldUnitsPerTexel = (2.0f * radius) / (std::max)(shadowMapSize, 1);

		// Snap in a fixed light-space basis.  Snapping center after a lookAt that
		// already targets center is a no-op because centerLS.xy is always zero.
		// Quantising the world-space projections onto lightRight/lightUp keeps the
		// orthographic projection locked to the shadow texel grid while the camera
		// translates.
		const float centerRight = glm::dot(center, lightRight);
		const float centerUp = glm::dot(center, lightUp);
		const float snappedRight = std::floor(centerRight / worldUnitsPerTexel + 0.5f) * worldUnitsPerTexel;
		const float snappedUp = std::floor(centerUp / worldUnitsPerTexel + 0.5f) * worldUnitsPerTexel;
		const bool fixedBasis = UseFixedFarCascadeBasis(cascadeIndex);
		glm::mat4 lightView;
		if (fixedBasis)
		{
			// This is the right-handed lookAt basis, built without subtracting
			// two camera-relative world positions. Depth uses a fixed origin.
			lightView = glm::transpose(glm::mat4(
				glm::vec4(-lightRight, snappedRight),
				glm::vec4(lightUp, -snappedUp),
				glm::vec4(-lightForward, 0.0f),
				glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)));
		}
		else
		{
			const glm::vec3 snappedCenter = center
				+ lightRight * (snappedRight - centerRight)
				+ lightUp * (snappedUp - centerUp);
			lightView = glm::lookAt(
				snappedCenter - lightForward * radius,
				snappedCenter,
				lightUp);
		}

		float minZ = (std::numeric_limits<float>::max)();
		float maxZ = -(std::numeric_limits<float>::max)();
		for (const glm::vec3& p : corners)
		{
			glm::vec3 pLS = glm::vec3(lightView * glm::vec4(p, 1.0f));
			minZ = (std::min)(minZ, pLS.z);
			maxZ = (std::max)(maxZ, pLS.z);
		}

		const float casterMargin = radius * 3.0f;
		minZ -= casterMargin;
		maxZ += casterMargin;
		if (fixedBasis)
		{
			const float depthStep = (std::max)(1.0f, worldUnitsPerTexel * 8.0f);
			// Round outward so depth snapping cannot trim the caster support.
			minZ = (std::min)(minZ, std::floor(minZ / depthStep) * depthStep);
			maxZ = (std::max)(maxZ, std::ceil(maxZ / depthStep) * depthStep);
		}

		glm::mat4 lightProj = glm::ortho(
			-radius,
			radius,
			-radius,
			radius,
			-maxZ,
			-minZ);

		CascadeBuildResult result{};
		result.viewProj = lightProj * lightView;
		result.worldUnitsPerTexel = worldUnitsPerTexel;
		result.lightDepthRange = (std::max)(maxZ - minZ, 0.001f);
		// 法线偏移统一为四分之一世界 texel，不随级联额外放大。
		result.normalBias = worldUnitsPerTexel * 0.25f;
		result.filterRadiusTexels = kVansRenderBootstrapSettings.cascadeFilterRadiusTexels[cascadeIndex];
		return result;
	}


	float ClampSpotOuterCutoff(float angle)
	{
		if (!IsFiniteFloat(angle))
		{
			return MAX_SPOT_OUTER_CUTOFF;
		}

		return std::clamp(angle, MIN_SPOT_OUTER_CUTOFF, MAX_SPOT_OUTER_CUTOFF);
	}

	void AppendFramePayloadBytes(
		std::vector<std::uint8_t>& payload,
		std::size_t& offset,
		const void* source,
		std::size_t byteCount)
	{
		assert(offset + byteCount <= payload.size());
		if (byteCount > 0)
			std::memcpy(payload.data() + offset, source, byteCount);
		offset += byteCount;
	}

	template<typename T>
	void AppendPaddedFramePayload(
		std::vector<std::uint8_t>& payload,
		std::size_t& offset,
		uint32_t maxCount,
		const std::vector<T>& values)
	{
		const std::size_t paddedByteCount = sizeof(T) * static_cast<std::size_t>(maxCount);
		assert(offset + paddedByteCount <= payload.size());
		assert(values.size() <= maxCount);
		const size_t copyCount = values.size();
		if (copyCount > 0)
			std::memcpy(payload.data() + offset, values.data(), sizeof(T) * copyCount);
		offset += paddedByteCount;
	}
}

bool VansGraphics::VansLightManager::AddDirectionalLight(const VansDirectionalLight& light)
{
	if (m_DirectionalLights.size() >= VANS_MAX_DIRECTION_LIGHTS)
	{
		VANS_LOG_ERROR("[LightAdmission] Directional capacity exceeded: " << VANS_MAX_DIRECTION_LIGHTS);
		return false;
	}
	float scale = 1.0f;
    if (!Vans::TryNormalizeSceneDirectScale(light.m_SceneDirectScale, scale))
        return false;
    auto source = light;
    source.m_SceneDirectScale = scale;
    m_DirectionalLights.push_back(source);
    m_Cookies[0].emplace_back();
    m_CookieTransforms[0].emplace_back(0.0f);
	return true;
}

bool VansGraphics::VansLightManager::AddPointLight(
	const VansPointLight& light,
	const VansPunctualShadowSettings& shadowSettings)
{
	if (m_PointLights.size() >= VANS_MAX_POINT_LIGHTS || m_NextStableLightId == 0)
	{
		VANS_LOG_ERROR("[LightAdmission] Point capacity or stable identity exhausted: " << VANS_MAX_POINT_LIGHTS);
		return false;
	}
	VansPointLight gpuLight = light;
	gpuLight.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
	m_PointLights.push_back(gpuLight);
    m_Cookies[1].emplace_back();
    m_CookieTransforms[1].emplace_back(0.0f);
	VansPunctualShadowSettings pointShadowSettings = shadowSettings;
	pointShadowSettings.updateMode = VansShadowUpdateMode::EveryFrame;
	m_PointShadowRegistrations.push_back({ m_NextStableLightId++, pointShadowSettings });
	return true;
}

bool VansGraphics::VansLightManager::AddSpotLight(
	const VansSpotLight& light,
	const VansPunctualShadowSettings& shadowSettings)
{
	if (m_SpotLights.size() >= VANS_MAX_SPOT_LIGHTS || m_NextStableLightId == 0)
	{
		VANS_LOG_ERROR("[LightAdmission] Spot capacity or stable identity exhausted: " << VANS_MAX_SPOT_LIGHTS);
		return false;
	}
	VansSpotLight gpuLight = light;
	gpuLight.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
	m_SpotLights.push_back(gpuLight);
    m_Cookies[2].emplace_back();
    m_CookieTransforms[2].emplace_back(0.0f);
	m_SpotShadowRegistrations.push_back({ m_NextStableLightId++, shadowSettings });
	return true;
}

bool VansGraphics::VansLightManager::AddRectLight(
	const VansRectLight& light,
	const VansPunctualShadowSettings& shadowSettings)
{
	VansRectLightGPU prepared{};
	if (m_RectLights.size() >= VANS_MAX_RECT_LIGHTS || m_NextStableLightId == 0 ||
		!BuildPreparedRectLight(light, prepared))
	{
		VANS_LOG_ERROR("[LightAdmission] Rect capacity exhausted or invalid author lighting: count=" << m_RectLights.size()
			<< " capacity=" << VANS_MAX_RECT_LIGHTS);
		return false;
	}
	VansRectLight authorLight = light;
	authorLight.m_TextureSlot = -1.0f;
	m_RectLights.push_back(authorLight);
    m_Cookies[3].emplace_back();
    m_CookieTransforms[3].emplace_back(0.0f);
	m_RectShadowRegistrations.push_back({ m_NextStableLightId++, shadowSettings });
	return true;
}

bool VansGraphics::VansLightManager::ValidateCapacity(std::string* error) const
{
	const auto reject = [&](const char* text) { if (error) *error = text; return false; };
	if (m_DirectionalLights.size() > VANS_MAX_DIRECTION_LIGHTS ||
		m_PointLights.size() > VANS_MAX_POINT_LIGHTS || m_SpotLights.size() > VANS_MAX_SPOT_LIGHTS ||
		m_RectLights.size() > VANS_MAX_RECT_LIGHTS)
		return reject("Light count exceeds the shared CPU/GPU capacity");
	if (m_PointShadowRegistrations.size() != m_PointLights.size() ||
		m_SpotShadowRegistrations.size() != m_SpotLights.size() ||
		m_RectShadowRegistrations.size() != m_RectLights.size())
		return reject("Light and stable shadow registration identities differ");
	const size_t counts[] = {m_DirectionalLights.size(),m_PointLights.size(),m_SpotLights.size(),m_RectLights.size()};
	for (size_t kind = 0; kind < 4; ++kind)
		if (m_Cookies[kind].size() != counts[kind] || m_CookieTransforms[kind].size() != counts[kind])
			return reject("Light and cookie identities differ");
	if (error) error->clear();
	return true;
}

bool VansGraphics::VansLightManager::BuildPreparedRectLight(const VansRectLight& source, VansRectLightGPU& output)
{
	if (!IsFiniteVec3(source.m_Position) || !IsFiniteVec3(source.m_Normal) ||
		!IsFiniteVec3(source.m_Right) || !IsFiniteVec3(source.m_Up) || !IsFiniteVec3(source.m_Color) ||
		!IsFiniteFloat(source.m_HalfWidth) || source.m_HalfWidth <= 0.0f ||
		!IsFiniteFloat(source.m_HalfHeight) || source.m_HalfHeight <= 0.0f ||
		!IsFiniteFloat(source.m_WorldScale.x) || source.m_WorldScale.x <= 0.0f ||
		!IsFiniteFloat(source.m_WorldScale.y) || source.m_WorldScale.y <= 0.0f ||
		!IsFiniteFloat(source.m_LuminousFluxLumens) || source.m_LuminousFluxLumens < 0.0f ||
		!IsFiniteFloat(source.m_Range) || source.m_Range <= 0.0f ||
		!IsFiniteFloat(source.m_TwoSided) || (source.m_TwoSided != 0.0f && source.m_TwoSided != 1.0f) ||
		!IsFiniteFloat(source.m_TextureSlot) || source.m_TextureSlot < -1.0f ||
		source.m_TextureSlot >= float(VANS_MAX_RECT_EMISSION_TEXTURES) ||
		source.m_TextureSlot != std::floor(source.m_TextureSlot) ||
		!IsFiniteFloat(source.m_TexLodBias) || glm::any(glm::lessThan(source.m_Color, glm::vec3(0.0f))) ||
		glm::dot(source.m_Normal, source.m_Normal) <= MIN_DIRECTION_LENGTH_SQ ||
		glm::dot(source.m_Right, source.m_Right) <= MIN_DIRECTION_LENGTH_SQ ||
		glm::dot(source.m_Up, source.m_Up) <= MIN_DIRECTION_LENGTH_SQ)
		return false;
	// 保留项目采用的scene-linear尺度；单双面共分同一份作者总流明。
	constexpr double photometricToSceneLinear = 0.01;
	constexpr double pi = 3.14159265358979323846;
	const double halfWidth = double(source.m_HalfWidth) * double(source.m_WorldScale.x);
	const double halfHeight = double(source.m_HalfHeight) * double(source.m_WorldScale.y);
	if (halfWidth > (std::numeric_limits<float>::max)() || halfHeight > (std::numeric_limits<float>::max)()) return false;
	const double area = 4.0 * halfWidth * halfHeight;
	const double le = photometricToSceneLinear * double(source.m_LuminousFluxLumens) /
		(pi * area * (source.m_TwoSided > 0.5f ? 2.0 : 1.0));
	if (!std::isfinite(le) || le > (std::numeric_limits<float>::max)()) return false;
	output = {};
	output.m_Position = source.m_Position;
	output.m_HalfWidth = static_cast<float>(halfWidth);
	output.m_Normal = glm::normalize(source.m_Normal);
	output.m_HalfHeight = static_cast<float>(halfHeight);
	output.m_Right = glm::normalize(source.m_Right);
	output.m_Range = source.m_Range;
	output.m_Up = glm::normalize(source.m_Up);
	output.m_Intensity = static_cast<float>(le);
	output.m_Color = source.m_Color;
	output.m_TwoSided = source.m_TwoSided;
	output.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
	output.m_TextureSlot = source.m_TextureSlot;
	output.m_TexLodBias = source.m_TexLodBias;
	return true;
}

bool VansGraphics::VansLightManager::RemoveDirectionalLight(uint32_t index)
{
	if (index >= m_DirectionalLights.size() ||
		index >= m_Cookies[0].size() ||
		index >= m_CookieTransforms[0].size())
	{
		return false;
	}

	if (index + 1u != m_DirectionalLights.size())
	{
		m_DirectionalLights[index] = m_DirectionalLights.back();
		m_Cookies[0][index] = std::move(m_Cookies[0].back());
		m_CookieTransforms[0][index] = m_CookieTransforms[0].back();
	}
	m_DirectionalLights.pop_back();
	m_Cookies[0].pop_back();
	m_CookieTransforms[0].pop_back();
	return true;
}

bool VansGraphics::VansLightManager::RemovePointLight(uint32_t index)
{
	if (index >= m_PointLights.size() ||
		index >= m_PointShadowRegistrations.size() ||
		index >= m_Cookies[1].size() ||
		index >= m_CookieTransforms[1].size())
		return false;
	if (index + 1u != m_PointLights.size())
	{
		m_PointLights[index] = m_PointLights.back();
		m_PointShadowRegistrations[index] = m_PointShadowRegistrations.back();
		m_Cookies[1][index] = std::move(m_Cookies[1].back());
		m_CookieTransforms[1][index] = m_CookieTransforms[1].back();
	}
    m_Cookies[1].pop_back();
    m_CookieTransforms[1].pop_back();
	m_PointLights.pop_back();
	m_PointShadowRegistrations.pop_back();
	return true;
}

bool VansGraphics::VansLightManager::RemoveSpotLight(uint32_t index)
{
	if (index >= m_SpotLights.size() ||
		index >= m_SpotShadowRegistrations.size() ||
		index >= m_Cookies[2].size() ||
		index >= m_CookieTransforms[2].size())
		return false;
	if (index + 1u != m_SpotLights.size())
	{
		m_SpotLights[index] = m_SpotLights.back();
		m_SpotShadowRegistrations[index] = m_SpotShadowRegistrations.back();
		m_Cookies[2][index] = std::move(m_Cookies[2].back());
		m_CookieTransforms[2][index] = m_CookieTransforms[2].back();
	}
    m_Cookies[2].pop_back();
    m_CookieTransforms[2].pop_back();
	m_SpotLights.pop_back();
	m_SpotShadowRegistrations.pop_back();
	return true;
}

bool VansGraphics::VansLightManager::RemoveRectLight(uint32_t index)
{
	if (index >= m_RectLights.size() ||
		index >= m_RectShadowRegistrations.size() ||
		index >= m_Cookies[3].size() ||
		index >= m_CookieTransforms[3].size())
		return false;

	const int removedTextureSlot = static_cast<int>(m_RectLights[index].m_TextureSlot);
	if (removedTextureSlot >= 0 &&
		removedTextureSlot < static_cast<int>(m_RectLightTextureSlots.size()))
	{
		m_RectLightTextureSlots[removedTextureSlot] = false;
	}

	if (index + 1u != m_RectLights.size())
	{
		m_RectLights[index] = m_RectLights.back();
		m_RectShadowRegistrations[index] = m_RectShadowRegistrations.back();
		m_Cookies[3][index] = std::move(m_Cookies[3].back());
		m_CookieTransforms[3][index] = m_CookieTransforms[3].back();
	}
    m_Cookies[3].pop_back();
    m_CookieTransforms[3].pop_back();
	m_RectLights.pop_back();
	m_RectShadowRegistrations.pop_back();
	return true;
}

int VansGraphics::VansLightManager::AcquireRectLightTextureSlot(uint32_t lightIndex)
{
	if (lightIndex >= m_RectLights.size())
	{
		VANS_LOG_ERROR("[LightAdmission] Rect emission slot requested for invalid light: " << lightIndex);
		return -1;
	}

	VansRectLight& light = m_RectLights[lightIndex];
	const int assignedSlot = static_cast<int>(light.m_TextureSlot);
	if (assignedSlot >= 0 && assignedSlot < static_cast<int>(m_RectLightTextureSlots.size()))
	{
		m_RectLightTextureSlots[assignedSlot] = true;
		return assignedSlot;
	}

	light.m_TextureSlot = -1.0f;
	for (uint32_t textureSlot = 0;
		textureSlot < static_cast<uint32_t>(m_RectLightTextureSlots.size());
		++textureSlot)
	{
		if (m_RectLightTextureSlots[textureSlot])
			continue;
		m_RectLightTextureSlots[textureSlot] = true;
		light.m_TextureSlot = static_cast<float>(textureSlot);
		return static_cast<int>(textureSlot);
	}
	VANS_LOG_ERROR("[LightAdmission] Rect emission texture capacity exceeded: " << VANS_MAX_RECT_EMISSION_TEXTURES);
	return -1;
}

bool VansGraphics::VansLightManager::ReleaseRectLightTextureSlot(uint32_t lightIndex)
{
	if (lightIndex >= m_RectLights.size())
		return false;

	VansRectLight& light = m_RectLights[lightIndex];
	const int textureSlot = static_cast<int>(light.m_TextureSlot);
	light.m_TextureSlot = -1.0f;
	if (textureSlot < 0)
		return true;
	if (textureSlot >= static_cast<int>(m_RectLightTextureSlots.size()))
		return false;
	m_RectLightTextureSlots[textureSlot] = false;
	return true;
}

glm::vec3 VansGraphics::VansLightManager::ComputeAtmosphereSunColor(
	const glm::vec3& sunDir,
	const glm::vec3& baseColor)
{
	static const glm::vec3 rayleigh(0.27e-5f, 0.5e-5f, 1.0e-5f);
	static const glm::vec3 mie(0.5e-6f);
	const float sineElevation = glm::dot(
		NormalizeLightDirectionSafe(sunDir, glm::vec3(0.0f, 1.0f, 0.0f)),
		glm::vec3(0.0f, 1.0f, 0.0f));
	const float opticalPathDenominator =
		(std::max)(sineElevation * 2.0f + 0.01f, 0.01f);
	const glm::vec3 exponent = -(rayleigh + mie) *
		(100000.0f / opticalPathDenominator);
	return baseColor * glm::vec3(
		std::pow(2.0f, exponent.x),
		std::pow(2.0f, exponent.y),
		std::pow(2.0f, exponent.z));
}

VansGraphics::VansCelestialLightingState
VansGraphics::VansLightManager::ComputeCelestialLightingState(
	const VansDirectionalLight& light)
{
	VansCelestialLightingState state{};
	const glm::vec3 sunDirection = NormalizeLightDirectionSafe(
		light.m_Direction, glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::vec3 moonDirection = -sunDirection;
	const float nightBlend = 1.0f - SmoothStep01(
		-0.08f, 0.12f, sunDirection.y);
	const bool useMoonKey = nightBlend > 0.5f;

	const glm::vec3 moonTint(0.42f, 0.48f, 0.70f);
	state.direction = useMoonKey ? moonDirection : sunDirection;
	state.color = useMoonKey
		? glm::max(light.m_Color * moonTint, glm::vec3(0.0f))
		: ComputeAtmosphereSunColor(sunDirection, light.m_Color);
	state.intensity = (std::max)(
		light.m_Intensity * (useMoonKey ? 0.035f : 1.0f), 0.0f);
	return state;
}

void VansGraphics::VansLightManager::UpdateLightShadowMatrixData(
    const VansCascadeCameraData& cameraData, VansPreparedDirectionalLighting& prepared)
{
	const int cascadeCount = static_cast<int>(kVansRenderBootstrapSettings.cascadeCount);
	const float* cascadeSplits = kVansRenderBootstrapSettings.cascadeSplits.data();
	const int cascadeMapSize = static_cast<int>(kVansRenderBootstrapSettings.cascadeShadowMapSize);

    for (auto& dirLight : prepared.sceneLights)
    {
        const auto lightDir = NormalizeLightDirectionSafe(
            dirLight.m_Direction, glm::vec3(0.0f, -1.0f, 0.0f));

		dirLight.m_CascadeSplits = glm::vec4(cascadeSplits[0], cascadeSplits[1], cascadeSplits[2], 0.0f);

		float splitNear = (std::max)(cameraData.nearPlane, 0.001f);
		for (int cascade = 0; cascade < cascadeCount; ++cascade)
		{
			float splitFar = (std::min)(cascadeSplits[cascade], cameraData.farPlane);
			splitFar = (std::max)(splitFar, splitNear + 0.01f);
			const float overlapBand = ComputeCascadeBlendBand(cascadeSplits, cascade, cameraData.nearPlane, cameraData.farPlane);
			const float buildNear = (std::max)(cameraData.nearPlane, splitNear - overlapBand);
			const float buildFar = (std::min)(cameraData.farPlane, splitFar + overlapBand);

			CascadeBuildResult cascadeData = BuildStableCascade(
				cameraData, lightDir, buildNear, buildFar, cascadeMapSize, cascade);

			dirLight.m_ShadowMatrix[cascade] = cascadeData.viewProj;
			dirLight.m_CascadeTexelSize[cascade] = cascadeData.worldUnitsPerTexel;
			dirLight.m_CascadeDepthScale[cascade] = 1.0f / cascadeData.lightDepthRange;
			dirLight.m_CascadeNormalBias[cascade] = cascadeData.normalBias;
			dirLight.m_CascadeFilterRadius[cascade] = cascadeData.filterRadiusTexels;

			splitNear = splitFar;
		}
	}

	// Punctual shadow allocation is intentionally not prepared here. Main only
	// resolves cascade matrices; backend consumes BuildPunctualShadowFrameInput.
}

VansGraphics::VansRenderPunctualShadowFrameInput
VansGraphics::VansLightManager::BuildPunctualShadowFrameInput(
	const VansCascadeCameraData& cameraData)
{
	VansRenderPunctualShadowFrameInput frameInput;
	if (!ValidateCapacity()) return frameInput;
	frameInput.lights.reserve(m_PointLights.size() + m_SpotLights.size() + m_RectLights.size());

	const uint32_t pointLightCount = static_cast<uint32_t>(m_PointLights.size());
	for (uint32_t lightIndex = 0; lightIndex < pointLightCount && lightIndex < m_PointShadowRegistrations.size(); ++lightIndex)
	{
		VansPointLight& light = m_PointLights[lightIndex];
		const VansPunctualShadowRegistration& registration = m_PointShadowRegistrations[lightIndex];
		VansPunctualShadowLightInput input;
		input.stableLightId = registration.stableLightId;
		input.type = VansPunctualShadowLightType::Point;
		input.gpuLightIndex = lightIndex;
		input.position = light.m_Position;
		input.color = light.m_Color;
		input.intensity = light.m_Intensity;
		input.radius = light.m_Radius;
		input.settings = registration.settings;
		// 点光没有缓存更新模式：只要投影，就固定每帧刷新完整六面。
		input.settings.updateMode = VansShadowUpdateMode::EveryFrame;
		frameInput.lights.push_back(input);
	}

	const uint32_t spotLightCount = static_cast<uint32_t>(m_SpotLights.size());
	for (uint32_t lightIndex = 0; lightIndex < spotLightCount && lightIndex < m_SpotShadowRegistrations.size(); ++lightIndex)
	{
		VansSpotLight& light = m_SpotLights[lightIndex];
		light.m_Direction = NormalizeLightDirectionSafe(light.m_Direction, glm::vec3(0.0f, -1.0f, 0.0f));
		light.m_OuterCutOff = ClampSpotOuterCutoff(light.m_OuterCutOff);
		light.m_Radius = (std::max)(light.m_Radius, MIN_SPOT_RADIUS);

		VansPunctualShadowLightInput input;
		input.stableLightId = m_SpotShadowRegistrations[lightIndex].stableLightId;
		input.type = VansPunctualShadowLightType::Spot;
		input.gpuLightIndex = lightIndex;
		input.position = light.m_Position;
		input.direction = light.m_Direction;
		input.color = light.m_Color;
		input.intensity = light.m_Intensity;
		input.radius = light.m_Radius;
		input.outerConeRadians = light.m_OuterCutOff;
		input.settings = m_SpotShadowRegistrations[lightIndex].settings;
		frameInput.lights.push_back(input);
	}

	const uint32_t rectLightCount = static_cast<uint32_t>(m_RectLights.size());
	for (uint32_t lightIndex = 0; lightIndex < rectLightCount && lightIndex < m_RectShadowRegistrations.size(); ++lightIndex)
	{
		VansRectLightGPU light{};
		if (!BuildPreparedRectLight(m_RectLights[lightIndex], light)) return {};

		VansPunctualShadowLightInput input;
		input.stableLightId = m_RectShadowRegistrations[lightIndex].stableLightId;
		input.type = VansPunctualShadowLightType::Rect;
		input.gpuLightIndex = lightIndex;
		input.position = light.m_Position;
		input.direction = light.m_Normal;
		input.color = light.m_Color;
		input.intensity = light.m_Intensity;
		input.radius = light.m_Range;
		input.halfWidth = light.m_HalfWidth;
		input.halfHeight = light.m_HalfHeight;
		input.settings = m_RectShadowRegistrations[lightIndex].settings;
		frameInput.lights.push_back(input);
	}

	frameInput.camera.position = cameraData.position;
	frameInput.camera.forward = cameraData.forward;
	frameInput.camera.up = cameraData.up;
	frameInput.camera.verticalFovRadians = cameraData.verticalFovRadians;
	frameInput.camera.aspectRatio = cameraData.aspectRatio;
	frameInput.camera.nearPlane = cameraData.nearPlane;
	frameInput.camera.farPlane = cameraData.farPlane;
	frameInput.camera.viewportWidth = cameraData.viewportWidth;
	frameInput.camera.viewportHeight = cameraData.viewportHeight;
	frameInput.prepared = true;
	return frameInput;
}

VansGraphics::VansPreparedDirectionalLighting
VansGraphics::VansLightManager::PrepareDirectionalLighting() const
{
    VansPreparedDirectionalLighting prepared;
    if (!ValidateCapacity()) return prepared;
    prepared.sceneLights.reserve(m_DirectionalLights.size());
    for (const auto& source : m_DirectionalLights)
    {
        float scale = 1.0f;
        if (!Vans::TryNormalizeSceneDirectScale(source.m_SceneDirectScale, scale)) return {};
        const auto celestial = ComputeCelestialLightingState(source);
        if (prepared.sceneLights.empty()) prepared.mainCelestial = celestial;
        VansDirectionalLightGPU light{};
        light.m_Direction = celestial.direction;
        light.m_Color = celestial.color;
        light.m_Intensity = celestial.intensity * scale;
        for (auto& matrix : light.m_ShadowMatrix) matrix = glm::mat4(1.0f);
        prepared.sceneLights.push_back(light);
    }
    prepared.valid = true;
    return prepared;
}

std::size_t VansGraphics::VansLightManager::GetLightBufferPayloadSize()
{
	return sizeof(uint32_t) * 4 + sizeof(float) * 4 +
		sizeof(VansDirectionalLightGPU) * VANS_MAX_DIRECTION_LIGHTS +
		sizeof(VansPointLight) * VANS_MAX_POINT_LIGHTS +
		sizeof(VansSpotLight) * VANS_MAX_SPOT_LIGHTS +
		sizeof(VansRectLightGPU) * VANS_MAX_RECT_LIGHTS +
		sizeof(VansPunctualShadowGPU) * VANS_MAX_PUNCTUAL_LIGHTS +
		sizeof(VansPunctualShadowViewGPU) * VANS_MAX_PUNCTUAL_SHADOW_VIEWS + sizeof(WorldLightIndex::Index);
}

bool VansGraphics::VansLightManager::BuildRenderLightBufferPayload(
	const VansRenderLightFrameData& frameData,
	const std::vector<VansPunctualShadowGPU>& shadowData,
	const std::vector<VansPunctualShadowViewGPU>& shadowViews,
	std::vector<std::uint8_t>& outPayload)
{
	if (!frameData.IsComplete() ||
		frameData.directionalLights.size() > VANS_MAX_DIRECTION_LIGHTS ||
		frameData.pointLights.size() > VANS_MAX_POINT_LIGHTS ||
		frameData.spotLights.size() > VANS_MAX_SPOT_LIGHTS ||
		frameData.rectLights.size() > VANS_MAX_RECT_LIGHTS ||
		shadowData.size() > VANS_MAX_PUNCTUAL_LIGHTS ||
		shadowViews.size() > VANS_MAX_PUNCTUAL_SHADOW_VIEWS)
	{
		return false;
	}

	const std::array<uint32_t, 4> lightCounts = {
		static_cast<uint32_t>(frameData.pointLights.size()),
		static_cast<uint32_t>(frameData.spotLights.size()),
		frameData.punctualShadowMapWidth,
		static_cast<uint32_t>(shadowViews.size())
	};
	const std::array<float, 4> softShadowParams = {
		frameData.frameSequence,
		0.3f,
		static_cast<float>(frameData.rectLights.size()),
		0.0f
	};

	outPayload.assign(GetLightBufferPayloadSize(), 0u);
	std::size_t offset = 0;
	AppendFramePayloadBytes(outPayload, offset, lightCounts.data(), sizeof(lightCounts));
	AppendFramePayloadBytes(outPayload, offset, softShadowParams.data(), sizeof(softShadowParams));
	AppendPaddedFramePayload(outPayload, offset, VANS_MAX_DIRECTION_LIGHTS, frameData.directionalLights);
	AppendPaddedFramePayload(outPayload, offset, VANS_MAX_POINT_LIGHTS, frameData.pointLights);
	AppendPaddedFramePayload(outPayload, offset, VANS_MAX_SPOT_LIGHTS, frameData.spotLights);
	AppendPaddedFramePayload(outPayload, offset, VANS_MAX_RECT_LIGHTS, frameData.rectLights);
	AppendPaddedFramePayload(outPayload, offset, VANS_MAX_PUNCTUAL_LIGHTS, shadowData);
	AppendPaddedFramePayload(outPayload, offset, VANS_MAX_PUNCTUAL_SHADOW_VIEWS, shadowViews);
	if (frameData.worldLightIndex)
		AppendFramePayloadBytes(outPayload, offset, frameData.worldLightIndex.get(), sizeof(WorldLightIndex::Index));
	else
		offset += sizeof(WorldLightIndex::Index);
	assert(offset == outPayload.size());
	return true;
}

VansGraphics::VansRenderLightFrameData
VansGraphics::VansLightManager::BuildRenderLightFrameData(VansPreparedDirectionalLighting prepared)
{
	VansRenderLightFrameData frameData;
	if (!prepared.valid || !ValidateCapacity()) return frameData;
	frameData.directionalLights = std::move(prepared.sceneLights);
	frameData.pointLights = m_PointLights;
	frameData.spotLights = m_SpotLights;
	frameData.rectLights.reserve(m_RectLights.size());
	for (const auto& source : m_RectLights)
	{
		VansRectLightGPU prepared{};
		if (!BuildPreparedRectLight(source, prepared)) return {};
		frameData.rectLights.push_back(prepared);
	}
	m_WorldLightIndex.Prepare({static_cast<uint32_t>(frameData.pointLights.size()),
		static_cast<uint32_t>(frameData.spotLights.size()), static_cast<uint32_t>(frameData.rectLights.size())});
	uint32_t index = 0;
	for (VansPointLight& light : frameData.pointLights)
	{
		light.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
		m_WorldLightIndex.Record(index++, light.m_Position, std::abs(light.m_Radius));
	}
	index = WorldLightIndex::PointSlots;
	for (VansSpotLight& light : frameData.spotLights)
	{
		light.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
		m_WorldLightIndex.Record(index++, light.m_Position, std::abs(light.m_Radius));
	}
	index = WorldLightIndex::PointSlots + WorldLightIndex::SpotSlots;
	for (VansRectLightGPU& light : frameData.rectLights)
	{
		light.m_ShadowMetaIndex = VANS_INVALID_SHADOW_INDEX;
		m_WorldLightIndex.Record(index++, light.m_Position, std::abs(light.m_Range));
	}
	frameData.worldLightIndex = m_WorldLightIndex.Finish();
	frameData.punctualShadowMapWidth =
		kVansRenderBootstrapSettings.punctualShadowAtlasWidth;
	frameData.frameSequence = m_LightFrameSequence += 1.0f;
	BuildCookieFrame(frameData);
	frameData.prepared = true;
	return frameData;
}

void VansGraphics::VansLightManager::ClearLights()
{
	m_Cookies = {};
	m_CookieTransforms = {};
	m_DirectionalLights.clear();
	m_PointLights.clear();
	m_SpotLights.clear();
	m_RectLights.clear();
	m_RectLightTextureSlots = {};
	m_PointShadowRegistrations.clear();
	m_SpotShadowRegistrations.clear();
	m_RectShadowRegistrations.clear();
	m_NextStableLightId = 1;
	m_LightFrameSequence = 0.0f;
	m_WorldLightIndex = {};
}


void VansGraphics::VansLightManager::BuildCookieFrame(VansRenderLightFrameData& frame) const
{
    for (auto& cookie : frame.cookies.data) cookie = VansLightCookieGPU{};
    for (auto& texture : frame.cookies.textures) texture.clear();
    const unsigned counts[] = {static_cast<unsigned>(frame.directionalLights.size()),
        static_cast<unsigned>(frame.pointLights.size()), static_cast<unsigned>(frame.spotLights.size()),
        static_cast<unsigned>(frame.rectLights.size())};
    for (unsigned kind = 0; kind < 4; ++kind)
    for (unsigned i = 0; i < counts[kind]; ++i)
    {
        const unsigned slot = VansLightCookieOffset(kind) + i;
        if (i >= m_Cookies[kind].size()) continue;
        const auto& c = m_Cookies[kind][i];
        if (!c.enabled || c.textureGuid.empty() || !std::isfinite(c.strength) || c.strength <= 0.0f) continue;
        auto& gpu = frame.cookies.data[slot];
        glm::mat4 world = m_CookieTransforms[kind][i];
        if (glm::abs(glm::determinant(world)) < 1e-6f)
        {
            world = glm::mat4(1.0f);
            if (kind == 1) world[3] = glm::vec4(frame.pointLights[i].m_Position, 1);
            if (kind == 2)
            {
                const auto& light = frame.spotLights[i];
                glm::vec3 z = light.m_Direction;
                if (glm::length(z) < 1e-5f) z = {0,0,1};
                z = glm::normalize(z);
                const glm::vec3 x = glm::normalize(glm::cross(ChooseStableUpVector(z), z));
                world[0] = glm::vec4(x,0); world[1] = glm::vec4(glm::cross(z,x),0);
                world[2] = glm::vec4(z,0); world[3] = glm::vec4(light.m_Position,1);
            }
            if (kind == 3)
            {
                const auto& light = frame.rectLights[i];
                if (glm::length(light.m_Right) > 1e-5f && glm::length(light.m_Up) > 1e-5f && glm::length(light.m_Normal) > 1e-5f)
                {
                    world[0] = glm::vec4(glm::normalize(light.m_Right),0);
                    world[1] = glm::vec4(glm::normalize(light.m_Up),0);
                    world[2] = glm::vec4(glm::normalize(light.m_Normal),0);
                }
                world[3] = glm::vec4(light.m_Position,1);
            }
        }
        // 最终天体方向可能与原始太阳方向不同；原点保持世界锚定。
        if (kind == 0)
        {
            const glm::vec3 forward = -frame.directionalLights[i].m_Direction;
            glm::vec3 up(world[1]);
            if (glm::length(glm::cross(forward, up)) < 1e-4f) up = ChooseStableUpVector(forward);
            const glm::vec3 right = glm::normalize(glm::cross(up, forward));
            world[0] = glm::vec4(right, 0); world[1] = glm::vec4(glm::cross(forward, right), 0);
            world[2] = glm::vec4(forward, 0);
        }
        gpu.worldToLight = glm::inverse(world);
        auto finite = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
        gpu.scaleOffset = {finite(c.scaleX, 1), finite(c.scaleY, 1), finite(c.offsetX, 0), finite(c.offsetY, 0)};
        const float angle = glm::radians(finite(c.rotationDegrees, 0));
        gpu.projection = {glm::max(finite(c.sizeX, 10), 0.001f), glm::max(finite(c.sizeY, 10), 0.001f), std::cos(angle), std::sin(angle)};
        if (kind == 2)
            gpu.projection.x = gpu.projection.y = 2.0f * std::tan(glm::clamp(frame.spotLights[i].m_OuterCutOff, 0.001f, 1.55334f));
        gpu.options = {glm::clamp(c.strength, 0.0f, 1.0f), float(kind), c.repeat ? 1.0f : 0.0f, c.useAlpha ? 1.0f : 0.0f};
        frame.cookies.textures[slot] = c.textureGuid;
    }
}
