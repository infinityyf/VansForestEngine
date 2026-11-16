#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include "../CameraCore/VansCameraCore.h"
#include "../AssetCore/VansAssetGuid.h"
#include "../AssetCore/VansTextureStreamingPolicy.h"
#include "../NavigationCore/VansNavigationTypes.h"
#include "../PhysicsCore/VansPhysicsTiming.h"
#include "../RenderCore/VansRenderRuntimeConfig.h"

namespace Vans
{
	struct VansProjectConfig;
	struct VansProjectRenderSettingsData;
	struct VansProjectPhysicsSettingsData;

	using VansProjectUpscalerSettings = VansGraphics::VansUpscalerConfig;
	using VansProjectCommandRecordingSettings = VansGraphics::VansCommandRecordingConfig;
	using VansProjectRenderOutputSettings = VansGraphics::VansRenderOutputConfig;
	using VansProjectAtmosphereQualitySettings = VansGraphics::VansAtmosphereQualityConfig;
	using VansProjectNearMediaQualitySettings = VansGraphics::VansNearMediaQualityConfig;
	using VansProjectCloudShadowQualitySettings = VansGraphics::VansCloudShadowQualityConfig;
	using VansProjectTransparencySettings = VansGraphics::VansTransparencyConfig;

	struct VansProjectMainCameraHiZCullSettings
	{
		bool enabled = true;
		bool enableOpaque = true;
		bool enableHair = true;
		bool enableTransparent = false;
		bool enableDecal = true;
		bool enableForwardOpaquePreAtmosphere = true;
		float depthBiasMeters = 0.35f;
		float cameraMotionDisableDistance = 1.0f;
		float cameraMotionDisableAngleRadians = 0.13962634f;
		std::uint32_t forceVisibleFramesAfterChange = 1;
		std::uint32_t refreshCulledEveryNFrames = 30;
		float maxScreenCoverageForCull = 0.65f;
	};

	class VansProjectSettings
	{
	public:
		void SetDefaults();
		bool ApplyRenderSettingsData(
			const VansProjectRenderSettingsData& settings,
			std::string& error);
		bool ApplyPhysicsSettingsData(
			const VansProjectPhysicsSettingsData& settings,
			std::string& error);
		VansProjectRenderSettingsData BuildRenderSettingsData() const;
		VansProjectPhysicsSettingsData BuildPhysicsSettingsData() const;
		bool SetNavigationSettings(
			const VansNavigationSettings& settings,
			std::string* error = nullptr);
		const VansNavigationSettings& GetNavigationSettings() const
		{
			return m_NavigationSettings;
		}

		const VansEngine::VansPhysicsTiming& GetPhysicsTiming() const { return m_PhysicsTiming; }
		bool SetPhysicsTiming(const VansEngine::VansPhysicsTiming& timing, std::string& error);
		bool ResolvePhysicsQueryProfile(
			const std::string& profile,
			std::uint32_t& collisionMask,
			std::string& error) const;
		const VansProjectUpscalerSettings& GetUpscalerSettings() const
		{
			return m_UpscalerSettings;
		}
		bool SetUpscalerSettings(
			const VansProjectUpscalerSettings& settings,
			std::string* error = nullptr);
		const VansProjectCommandRecordingSettings& GetCommandRecordingSettings() const { return m_CommandRecordingSettings; }
		const VansProjectRenderOutputSettings& GetRenderOutputSettings() const { return m_RenderOutputSettings; }
		const std::vector<VansAssetGuid>& GetProjectRenderPasses() const { return m_ProjectRenderPasses; }
		VansTextureStreamingMode GetTextureStreamingMode() const { return m_TextureStreaming; }
		bool SetRenderResourceSettings(VansTextureStreamingMode mode, std::vector<VansAssetGuid> passes, std::string& error);
		const VansProjectAtmosphereQualitySettings& GetAtmosphereQualitySettings() const { return m_AtmosphereQualitySettings; }
		const VansProjectNearMediaQualitySettings& GetNearMediaQualitySettings() const { return m_NearMediaQualitySettings; }
		const VansProjectCloudShadowQualitySettings& GetCloudShadowQualitySettings() const { return m_CloudShadowQualitySettings; }
		const VansProjectTransparencySettings& GetTransparencySettings() const { return m_TransparencySettings; }
		bool SetTransparencySettings(const VansProjectTransparencySettings& settings, std::string& error);
		bool SetRenderOutputSettings(
			const VansProjectRenderOutputSettings& settings,
			std::string* error = nullptr);
		VansGraphics::VansRenderRuntimeConfig GetRenderRuntimeConfig() const
		{
			return {
				m_UpscalerSettings,
				m_CommandRecordingSettings,
				m_RenderOutputSettings,
				m_AtmosphereQualitySettings,
				m_NearMediaQualitySettings,
				m_CloudShadowQualitySettings,
				m_TransparencySettings
			};
		}
		bool SetCommandRecordingSettings(
			bool parallelEnabled,
			std::uint32_t framesInFlight,
			bool asyncComputeEnabled);
		const VansProjectMainCameraHiZCullSettings& GetMainCameraHiZCullSettings() const { return m_MainCameraHiZCullSettings; }
		void SetMainCameraHiZCullSettings(const VansProjectMainCameraHiZCullSettings& settings);
		const VansCameraLensLimits& GetCameraLensLimits() const { return m_CameraLensLimits; }
		bool SetCameraLensLimits(const VansCameraLensLimits& limits, std::string& error);

private:
		VansEngine::VansPhysicsTiming m_PhysicsTiming;
		std::unordered_map<std::string, std::vector<std::string>> m_PhysicsQueryProfiles;
		VansProjectUpscalerSettings m_UpscalerSettings;
		VansProjectCommandRecordingSettings m_CommandRecordingSettings;
		VansProjectRenderOutputSettings m_RenderOutputSettings;
		std::vector<VansAssetGuid> m_ProjectRenderPasses;
		VansTextureStreamingMode m_TextureStreaming = VansTextureStreamingMode::Disabled;
		VansProjectAtmosphereQualitySettings m_AtmosphereQualitySettings;
		VansProjectNearMediaQualitySettings m_NearMediaQualitySettings;
		VansProjectCloudShadowQualitySettings m_CloudShadowQualitySettings;
		VansProjectTransparencySettings m_TransparencySettings;
		VansProjectMainCameraHiZCullSettings m_MainCameraHiZCullSettings;
		VansCameraLensLimits m_CameraLensLimits;
		VansNavigationSettings m_NavigationSettings;
	};
}
