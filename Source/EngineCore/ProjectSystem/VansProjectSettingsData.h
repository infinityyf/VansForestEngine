#pragma once

#include "VansProjectSettings.h"

#include <unordered_map>
#include <vector>

namespace Vans
{
	// Standalone requests, independent of project documents and resolved device values.
	struct VansUserSettings
	{
		// An omitted mode inherits the project default. An explicit window size implies windowed.
		std::string mode;
		int width = 0, height = 0, refresh = 0;
		std::string upscaler, quality, present;
		int outputWidth = -1, outputHeight = -1;
		int fps = 0, backgroundFps = 30;
	};

	struct VansProjectRenderSettingsData
	{
		VansProjectUpscalerSettings upscalerSettings;
		VansProjectCommandRecordingSettings commandRecordingSettings;
		VansProjectRenderOutputSettings renderOutputSettings;
		std::vector<VansAssetGuid> projectRenderPasses;
		VansTextureStreamingMode textureStreaming = VansTextureStreamingMode::Disabled;
		VansProjectAtmosphereQualitySettings atmosphereQualitySettings;
		VansProjectNearMediaQualitySettings nearMediaQualitySettings;
		VansGraphics::VansRenderStartupResources startupResources;
		VansProjectCloudShadowQualitySettings cloudShadowQualitySettings;
		VansProjectTransparencySettings transparencySettings;
        VansGraphics::VansPathTracingConfig pathTracing;
		VansProjectMainCameraHiZCullSettings mainCameraHiZCullSettings;
		VansCameraLensLimits cameraLensLimits;
	};

	struct VansProjectPhysicsSettingsData
	{
		VansEngine::VansPhysicsTiming timing;
		std::unordered_map<std::string, std::vector<std::string>> queryProfiles;
	};
}
