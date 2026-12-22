#pragma once
#include "../../Util/VansCommonUtils.h"
#include "VansLightFrameTypes.h"
#include "VansGIWorldLightIndex.h"
#include "VansLightCookie.h"
#include "../VansRenderSceneSnapshot.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
using namespace VansGraphics;

namespace VansGraphics
{
	class VansLightManager
	{
		friend class VansRenderNode;
	private:
		std::vector<VansDirectionalLight> m_DirectionalLights;
		std::vector<VansPointLight> m_PointLights;
		std::vector<VansSpotLight> m_SpotLights;
		std::vector<VansRectLight> m_RectLights;
		std::array<bool, VANS_MAX_RECT_EMISSION_TEXTURES> m_RectLightTextureSlots{};
		std::vector<VansPunctualShadowRegistration> m_PointShadowRegistrations;
		std::vector<VansPunctualShadowRegistration> m_SpotShadowRegistrations;
		std::vector<VansPunctualShadowRegistration> m_RectShadowRegistrations;
		uint32_t m_NextStableLightId = 1;

        std::array<std::vector<VansLightCookieSettings>, 4> m_Cookies{};
        std::array<std::vector<glm::mat4>, 4> m_CookieTransforms{};

		float m_LightFrameSequence = 0.0f;
		WorldLightIndex::Publication m_WorldLightIndex;


	public:
        VansLightCookieSettings& Cookie(unsigned kind, unsigned index) { return m_Cookies.at(kind).at(index); }
        void SetCookieTransform(unsigned kind, unsigned index, const glm::mat4& rigidWorld) { m_CookieTransforms.at(kind).at(index) = rigidWorld; }
        void BuildCookieFrame(VansRenderLightFrameData& frame) const;
		static std::size_t GetLightBufferPayloadSize();
		static bool BuildRenderLightBufferPayload(
			const VansRenderLightFrameData& frameData,
			const std::vector<VansPunctualShadowGPU>& shadowData,
			const std::vector<VansPunctualShadowViewGPU>& shadowViews,
			void* destination, std::size_t size);

		bool AddDirectionalLight(const VansDirectionalLight& light);

		bool AddPointLight(const VansPointLight& light, const VansPunctualShadowSettings& shadowSettings = {});

		bool AddSpotLight(const VansSpotLight& light, const VansPunctualShadowSettings& shadowSettings = {});

		bool AddRectLight(const VansRectLight& light, const VansPunctualShadowSettings& shadowSettings = {});
		bool ValidateCapacity(std::string* error = nullptr) const;
		static bool BuildPreparedRectLight(const VansRectLight& source, VansRectLightGPU& output);

		bool RemoveDirectionalLight(uint32_t index);

		bool RemovePointLight(uint32_t index);

		bool RemoveSpotLight(uint32_t index);

		bool RemoveRectLight(uint32_t index);

		int AcquireRectLightTextureSlot(uint32_t lightIndex);

		bool ReleaseRectLightTextureSlot(uint32_t lightIndex);

		VansPreparedDirectionalLighting PrepareDirectionalLighting() const;
		static void UpdateLightShadowMatrixData(const VansPunctualShadowCameraData& cameraData,
			VansPreparedDirectionalLighting& prepared, int cascadeMapSize = kVansRenderBootstrapSettings.cascadeShadowMapSize);
		// Main 只构建结构化值快照；shadow meta 与 GPU ABI 打包归 backend。
		VansRenderLightFrameData BuildRenderLightFrameData(VansPreparedDirectionalLighting prepared,
			VansRenderPunctualShadowFrameInput* shadows = nullptr,
			uint32_t atlasSize = kVansRenderBootstrapSettings.punctualShadowAtlasWidth);

		static glm::vec3 ComputeAtmosphereSunColor(
			const glm::vec3& sunDir,
			const glm::vec3& baseColor);
		static VansCelestialLightingState ComputeCelestialLightingState(
			const VansDirectionalLight& light);

		std::vector<VansDirectionalLight>& GetDirectionLights() { return m_DirectionalLights; }
        const std::vector<VansDirectionalLight>& GetDirectionLights() const { return m_DirectionalLights; }

		std::vector<VansPointLight>& GetPointLights() { return m_PointLights; }

		std::vector<VansSpotLight>& GetSpotLight() { return m_SpotLights; }

		std::vector<VansRectLight>& GetRectLights() { return m_RectLights; }

		std::vector<VansPunctualShadowRegistration>& GetPointShadowRegistrations() { return m_PointShadowRegistrations; }

		std::vector<VansPunctualShadowRegistration>& GetSpotShadowRegistrations() { return m_SpotShadowRegistrations; }

		std::vector<VansPunctualShadowRegistration>& GetRectShadowRegistrations() { return m_RectShadowRegistrations; }

		uint32_t GetMaxPointLightCount() const { return VANS_MAX_POINT_LIGHTS; }

		uint32_t GetMaxSpotLightCount() const { return VANS_MAX_SPOT_LIGHTS; }

		uint32_t GetMaxRectLightCount() const { return VANS_MAX_RECT_LIGHTS; }

		// 场景切换只清空 Main-owned 灯光状态；backend frame resource 跨场景复用。
		void ClearLights();
	};
}
