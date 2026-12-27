#include "VansProjectSettings.h"
#include "VansProjectSettingsData.h"
#include "../PhysicsCore/VansCollisionLayerManager.h"
#include "../RenderCore/UpscalingCore/VansUpscaleResolutionPolicy.h"
#include "../Util/VansLog.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Vans
{
    bool VansProjectSettings::SetPathTracingConfig(const VansGraphics::VansPathTracingConfig& config, std::string& error)
    {
        if (!VansGraphics::ValidatePathTracingConfig(config, error)) return false;
        m_Render.pathTracing = config;
        return true;
    }

	void VansProjectSettings::SetDefaults()
	{
		*this = VansProjectSettings{};
	}

	bool VansProjectSettings::SetNavigationSettings(
		const VansNavigationSettings& settings,
		std::string* error)
	{
		std::string validationError;
		if (!ValidateNavigationSettings(settings, validationError))
		{
			if (error) *error = std::move(validationError);
			return false;
		}
		m_NavigationSettings = settings;
		if (error) error->clear();
		return true;
	}

	bool VansProjectSettings::SetPhysicsTiming(
		const VansEngine::VansPhysicsTiming& timing,
		std::string& error)
	{
		if (!timing.IsValid())
		{
			error = "Physics timing requires positive finite rigid/cloth steps and bounded substep counts";
			return false;
		}

		m_PhysicsTiming = timing;
		error.clear();
		return true;
	}

	bool VansProjectSettings::ResolvePhysicsQueryProfile(
		const std::string& profile,
		std::uint32_t& collisionMask,
		std::string& error) const
	{
		collisionMask = 0;
		error.clear();
		const auto found = m_PhysicsQueryProfiles.find(profile);
		if (found == m_PhysicsQueryProfiles.end())
		{
			error = "Unknown physics query profile '" + profile + "'";
			return false;
		}
		for (const std::string& layerName : found->second)
		{
			int layerIndex = -1;
			if (!VansEngine::VansCollisionLayerManager::Get().TryGetLayerIndex(layerName, layerIndex)
				|| layerIndex < 0 || layerIndex >= 32)
			{
				error = "Physics query profile '" + profile
					+ "' references unknown collision layer '" + layerName + "'";
				collisionMask = 0;
				return false;
			}
			collisionMask |= (1u << static_cast<std::uint32_t>(layerIndex));
		}
		if (collisionMask == 0)
		{
			error = "Physics query profile '" + profile + "' resolves to an empty mask";
			return false;
		}
		return true;
	}

	bool VansProjectSettings::SetUpscalerSettings(
		const VansProjectUpscalerSettings& settings,
		std::string* error)
	{
		std::string validationError;
		if (!VansGraphics::VansUpscaleResolutionPolicy::ValidateConfig(
			settings, validationError))
		{
			if (error) *error = std::move(validationError);
			return false;
		}
		m_Render.upscaler = settings;
		if (error)
			error->clear();
		return true;
	}

	bool VansProjectSettings::SetRenderOutputSettings(
		const VansProjectRenderOutputSettings& settings,
		std::string* error)
	{
		std::string validationError;
		if (!VansGraphics::VansUpscaleResolutionPolicy::ValidateOutputExtent(
			{ settings.width, settings.height }, true, 0u, validationError))
		{
			if (error) *error = std::move(validationError);
			return false;
		}
		m_Render.output = settings;
		if (error)
			error->clear();
		return true;
	}

	bool VansProjectSettings::SetCommandRecordingSettings(
		bool parallelEnabled,
		std::uint32_t framesInFlight,
		bool asyncComputeEnabled)
	{
		if (!VansProjectCommandRecordingSettings::ValidFramesInFlight(framesInFlight))
			return false;
		m_Render.commandRecording.parallelEnabled = parallelEnabled;
		m_Render.commandRecording.framesInFlight = framesInFlight;
		m_Render.commandRecording.asyncComputeEnabled = asyncComputeEnabled;
		return true;
	}

	void VansProjectMainCameraHiZCullSettings::Normalize()
	{
		depthBiasMeters = std::max(depthBiasMeters, 0.0f);
		cameraMotionDisableDistance = std::max(cameraMotionDisableDistance, 0.0f);
		cameraMotionDisableAngleRadians = std::max(cameraMotionDisableAngleRadians, 0.0f);
		forceVisibleFramesAfterChange = std::max(forceVisibleFramesAfterChange, 1u);
		refreshCulledEveryNFrames = std::max(refreshCulledEveryNFrames, 1u);
		maxScreenCoverageForCull = std::clamp(maxScreenCoverageForCull, 0.05f, 1.0f);
	}

	void VansProjectSettings::SetMainCameraHiZCullSettings(const VansProjectMainCameraHiZCullSettings& settings)
	{
		m_MainCameraHiZCullSettings = settings;
		m_MainCameraHiZCullSettings.Normalize();
	}

	bool VansProjectSettings::SetCameraLensLimits(
		const VansCameraLensLimits& limits,
		std::string& error)
	{
		if (!VansValidateCameraLensLimits(limits, error)) return false;
		m_CameraLensLimits = limits;
		error.clear();
		return true;
	}

	bool VansProjectSettings::SetTransparencySettings(const VansProjectTransparencySettings& settings, std::string& error)
	{
		if (settings.captureBudgetMiB == 0u)
		{
			error = "transparency.captureBudgetMiB must be positive";
			return false;
		}
		m_Render.transparency = settings;
		error.clear();
		return true;
	}

	bool VansProjectSettings::ApplyRenderSettingsData(
		const VansProjectRenderSettingsData& renderSettings,
		std::string& error)
	{
		VansProjectSettings candidate = *this;
		if (!candidate.SetUpscalerSettings(renderSettings.upscalerSettings, &error))
			return false;
		if (!candidate.SetCommandRecordingSettings(
			renderSettings.commandRecordingSettings.parallelEnabled,
			renderSettings.commandRecordingSettings.framesInFlight,
			renderSettings.commandRecordingSettings.asyncComputeEnabled))
		{
			error = "commandRecording.framesInFlight must be 1 or 2";
			return false;
		}
		if (!candidate.SetRenderOutputSettings(renderSettings.renderOutputSettings, &error))
			return false;
		if (!candidate.SetRenderResourceSettings(renderSettings.textureStreaming, renderSettings.projectRenderPasses, error))
			return false;
		candidate.m_Render.atmosphere = renderSettings.atmosphereQualitySettings;
		candidate.m_Render.nearMedia = renderSettings.nearMediaQualitySettings;
		candidate.m_Render.startupResources = renderSettings.startupResources;
		candidate.m_Render.cloudShadow = renderSettings.cloudShadowQualitySettings;
		if (!candidate.SetTransparencySettings(renderSettings.transparencySettings, error)) return false;
        if (!candidate.SetPathTracingConfig(renderSettings.pathTracing, error)) return false;
		candidate.SetMainCameraHiZCullSettings(renderSettings.mainCameraHiZCullSettings);
		if (!candidate.SetCameraLensLimits(renderSettings.cameraLensLimits, error))
			return false;
		*this = std::move(candidate);
		error.clear();
		return true;
	}

	bool VansProjectSettings::ApplyPhysicsSettingsData(
		const VansProjectPhysicsSettingsData& physicsSettings,
		std::string& error)
	{
		VansProjectSettings candidate = *this;
		if (!candidate.SetPhysicsTiming(physicsSettings.timing, error))
			return false;
		candidate.m_PhysicsQueryProfiles = physicsSettings.queryProfiles;
		*this = std::move(candidate);
		error.clear();
		return true;
	}

	VansProjectRenderSettingsData VansProjectSettings::BuildRenderSettingsData() const
	{
		VansProjectRenderSettingsData settings;
		settings.upscalerSettings = m_Render.upscaler;
		settings.commandRecordingSettings = m_Render.commandRecording;
		settings.renderOutputSettings = m_Render.output;
		settings.projectRenderPasses = m_ProjectRenderPasses;
		settings.textureStreaming = m_TextureStreaming;
		settings.atmosphereQualitySettings = m_Render.atmosphere;
		settings.nearMediaQualitySettings = m_Render.nearMedia;
		settings.startupResources = m_Render.startupResources;
		settings.cloudShadowQualitySettings = m_Render.cloudShadow;
		settings.transparencySettings = m_Render.transparency;
        settings.pathTracing = m_Render.pathTracing;
		settings.mainCameraHiZCullSettings = m_MainCameraHiZCullSettings;
		settings.cameraLensLimits = m_CameraLensLimits;
		return settings;
	}

	VansProjectPhysicsSettingsData VansProjectSettings::BuildPhysicsSettingsData() const
	{
		VansProjectPhysicsSettingsData settings;
		settings.timing = m_PhysicsTiming;
		settings.queryProfiles = m_PhysicsQueryProfiles;
		return settings;
	}

	bool VansProjectSettings::SetRenderResourceSettings(
        VansTextureStreamingMode mode, std::vector<VansAssetGuid> passes, std::string& error)
    {
        if (mode != VansTextureStreamingMode::Disabled && mode != VansTextureStreamingMode::ExplicitNodes &&
            mode != VansTextureStreamingMode::SupportedDomains)
        {
            error = "Unknown texture streaming mode";
            return false;
        }
		if (passes.size() > 64)
		{
			error = "projectRenderPasses supports at most 64 references";
			return false;
		}
		for (std::size_t i = 0; i < passes.size(); ++i)
		{
			if (!passes[i].IsValid() || std::find(passes.begin(), passes.begin() + i, passes[i]) != passes.begin() + i)
			{
				error = "projectRenderPasses contains an invalid or duplicate GUID";
				return false;
			}
		}
		m_ProjectRenderPasses = std::move(passes);
		m_TextureStreaming = mode;
		error.clear();
		return true;
	}

}
