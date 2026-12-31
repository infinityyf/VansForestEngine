#pragma once

#include "UpscalingCore/VansUpscalerTypes.h"
#include "VansRenderBootstrapSettings.h"
#include "VolumeCore/VansVolumeQuality.h"
#include "../../../EngineAssets/Shaders/Lights/LightCapacity.h"
#include "PathTracingCore/VansPathTracingConfig.h"

#include <cstdint>
#include <tuple>

namespace VansGraphics
{
	struct VansSmokeShadowQuality
	{
		bool enabled = true;
		std::uint32_t mainResolution = 1024;
		std::uint32_t localResolution = 256;
		std::uint32_t pointLights = 1;
		std::uint32_t spotLights = 2;
		float coverageMeters = 32.f;

		bool Valid() const
		{
			const auto valid = [](std::uint32_t n) { return n && !(n & (n - 1)); };
			return valid(mainResolution) && mainResolution >= 256 && mainResolution <= 2048 &&
				valid(localResolution) && localResolution >= 64 && localResolution <= 512 &&
				localResolution <= mainResolution && pointLights <= LIGHT_SMOKE_MAX_POINTS &&
				spotLights <= LIGHT_SMOKE_MAX_SPOTS && coverageMeters >= 1.f && coverageMeters <= 4096.f;
		}
	};

	// Standalone resources fixed before the first render pass is created.
	struct VansRenderStartupResources
	{
		std::uint32_t cascadeResolution = kVansRenderBootstrapSettings.cascadeShadowMapSize;
		std::uint32_t punctualAtlasResolution = kVansRenderBootstrapSettings.punctualShadowAtlasWidth;
		std::uint32_t textureStreamingBudgetMiB = 0;
		std::uint32_t worldShadowResolution = 2048;
		VansSmokeShadowQuality smokeShadows;
		VansSparseVolumeQuality sparseVolume;
		std::uint32_t textureMipBias = 0;
		std::uint32_t uploadStagingMiB = 512;
		std::uint32_t maxSceneHeight = 0; // Off backend only. Display and UI keep the requested output extent.
		std::uint32_t heapBlockMiB = 64;
		bool minimumSwapchainImages = false;
		bool rayTracing = true;
        bool prepareNRC = false; // Derived from the launch render mode, never serialized.
		VansLightingFeatures lightingFeatures;
		bool depthOfField = true;
		bool debugPreviews = true;
		bool automaticMipBias = true;
		VansSceneFeatures features;
		// A standalone swapchain feature. The editor's GUI owns a separate surface.
		bool dlssFrameGeneration = false;

		bool Valid() const
		{
			const auto validSize = [](std::uint32_t n) { return n >= 256 && n <= 8192 && !(n & (n - 1)); };
			return validSize(cascadeResolution) && validSize(punctualAtlasResolution) &&
				validSize(worldShadowResolution) && smokeShadows.Valid() && sparseVolume.Valid() && textureMipBias <= 8 &&
				(!maxSceneHeight || (maxSceneHeight >= 144 && maxSceneHeight <= 16384)) &&
				heapBlockMiB >= 8 && heapBlockMiB <= 256 && !(heapBlockMiB & (heapBlockMiB - 1)) &&
				uploadStagingMiB >= 32 && uploadStagingMiB <= 1024 &&
				(textureStreamingBudgetMiB == 0 || (textureStreamingBudgetMiB >= 8 && textureStreamingBudgetMiB <= 65536));
		}
	};

	struct VansTransparencyConfig
	{
		bool enabled = false;
		std::uint32_t captureBudgetMiB = 256;
	};
	struct VansCommandRecordingConfig
	{
		static constexpr std::uint32_t MaximumFramesInFlight = 2;
		static constexpr bool ValidFramesInFlight(std::uint32_t count)
		{
			return count >= 1 && count <= MaximumFramesInFlight;
		}
		bool parallelEnabled = true;
		std::uint32_t framesInFlight = 1;
		bool asyncComputeEnabled = false;
	};

	// 最终渲染输出分辨率。0x0 在应用项目设置时取当前宿主窗口尺寸。
	struct VansRenderOutputConfig
	{
		std::uint32_t width = 0;
		std::uint32_t height = 0;

		bool UsesWindowExtent() const { return width == 0 && height == 0; }
		bool HasExplicitExtent() const { return width > 0 && height > 0; }
	};

	struct VansAtmosphereQualityConfig
	{
		std::uint32_t transmittanceWidth = 256;
		std::uint32_t transmittanceHeight = 64;
		std::uint32_t multiScatteringWidth = 32;
		std::uint32_t multiScatteringHeight = 32;
		std::uint32_t skyViewWidth = 192;
		std::uint32_t skyViewHeight = 108;
		std::uint32_t farAerialTileSize = 12;
		std::uint32_t farAerialSlices = 64;
		float farAerialMaxDistanceMeters = 100000.0f;
		std::uint32_t transmittanceSamples = 40;
		std::uint32_t multiScatteringSamples = 32;
		std::uint32_t skyViewSamples = 32;
		std::uint32_t farAerialSamplesPerSlice = 2;
		auto Key() const
		{
			return std::tie(transmittanceWidth, transmittanceHeight, multiScatteringWidth, multiScatteringHeight,
				skyViewWidth, skyViewHeight, farAerialTileSize, farAerialSlices,
				farAerialMaxDistanceMeters, transmittanceSamples, multiScatteringSamples, skyViewSamples,
				farAerialSamplesPerSlice);
		}
	};

	struct VansNearMediaQualityConfig
	{
		std::uint32_t tileSize = 8;
		std::uint32_t slices = 128;
		float nearDistanceMeters = 0.5f;
		float farDistanceMeters = 2000.0f;
		float sliceDistributionPower = 2.0f;
		bool temporalReprojection = true;
		float historyWeight = 0.9f;
		// 统一近场介质沿光线的 Beer-Lambert 采样质量。
		std::uint32_t lightTransmittanceSamples = 12;
		float lightTransmittanceMaxDistanceMeters = 32.0f;
		auto Key() const
		{
			return std::tie(tileSize, slices, nearDistanceMeters, farDistanceMeters,
				sliceDistributionPower, temporalReprojection, historyWeight, lightTransmittanceSamples,
				lightTransmittanceMaxDistanceMeters);
		}
	};

	struct VansCloudShadowQualityConfig
	{
		std::uint32_t clipmapCount = 2;
		std::uint32_t resolution = 512;
		float nearCoverageMeters = 10000.0f;
		float farCoverageMeters = 100000.0f;
		std::uint32_t rayMarchSamples = 32;
		float clipmapCrossFadeFraction = 0.1f;
		auto Key() const
		{
			return std::tie(clipmapCount, resolution, nearCoverageMeters, farCoverageMeters,
				rayMarchSamples, clipmapCrossFadeFraction);
		}
	};

	// Renderer-owned configuration boundary shared by editor and packaged runtime.
	// Project serialization maps to this value type; render backends never depend
	// on ProjectSystem or editor DTOs.
	struct VansRenderRuntimeConfig
	{
		VansUpscalerConfig upscaler;
		VansCommandRecordingConfig commandRecording;
		VansRenderOutputConfig output;
		VansAtmosphereQualityConfig atmosphere;
		VansNearMediaQualityConfig nearMedia;
		VansCloudShadowQualityConfig cloudShadow;
		VansTransparencyConfig transparency;
		VansPathTracingConfig pathTracing;
		VansRenderStartupResources startupResources;
	};
}
