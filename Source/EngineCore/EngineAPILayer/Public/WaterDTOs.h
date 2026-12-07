#pragma once

#include "EditorMathDTOs.h"

#include <array>
#include <cstdint>
#include <string>

namespace Vans::EditorAPI
{
	struct WaterMediumSettings
	{
		Vec3 absorptionCoeff = { 0.25f, 0.08f, 0.02f };
        Vec3 scatteringCoeff = { 0.02f, 0.04f, 0.06f };
		float ior = 1.33f;
		float anisotropy = 0.85f;
        float waterRoughness = 0.02f;
	};

	struct WaterSpectrumSettings
	{
		int mode = 2;
		int cascadeCount = 4;
		float baseCoverage = 48.0f;
		float cascadeScale = 2.63f;
		Vec2 windDirection = { 0.7071f, 0.7071f };
		float windSpeed = 16.0f;
		float swellAmplitude = 0.35f;
		float choppiness = 0.70f;
		int gerstnerWaveCount = 32;
		float spectrumAmplitude = 0.001f;
		float minWavelength = 1.0f;
		float smallWaveDamping = 0.003f;
		float windDependency = 0.07f;
		float depth = 10000.0f;
		float repeatPeriod = 0.0f;
		std::uint32_t randomSeed = 1337u;
	};

	struct RiverWaterSettings
	{
		float maxHeight=.14f;
		float wavelength=2.2f;
		float lifetime=8.f;
		float flowGridSize=2.f;
        float fineDetailStrength=1.f;
	};

	struct WaterWaveParticleSettings
	{
		int particlesPerCascade = 1024;
		float rmsAmplitude = 0.18f;
		float packetWidth = 1.75f;
		float dispersionScale = 1.0f;
		float directionSpread = 0.85f;
		float cascadeAmplitudeFalloff = 0.82f;
		float foamThreshold = 0.28f;
		float foamSoftness = 0.25f;
		std::uint32_t randomSeed = 20260724u;
	};

	struct WaterFlowMapSettings
	{
		bool enabled = false;
		float strength = 10.0f;
		float speed = 0.65f;
		float phaseLength = 1.0f;
		float noiseAmount = 0.5f;
		Vec2 worldOrigin = { -256.0f, -256.0f };
		Vec2 worldSize = { 512.0f, 512.0f };
		Vec2 fallbackDirection = { 1.0f, 0.0f };
	};

	struct WaterGeometrySettings
	{
		int lodCount = 10;
		float basePatchSize = 16.0f;
		float morphStartRatio = 0.5f;
	};

	struct WaterOpticsSettings
	{
		float maxCrossDistance = 40.0f;
		float maxRefractionCrossDistance = 20.0f;
		float multiScatterScale = 1.0f;
		float waterDispersionStrength = 0.2f;
		float sssPathScale = 20.0f;
		float sssNonlinearStrength = 0.5f;
		float sssScatterBoost = 2.0f;
		float backlitPathScale = 20.0f;
		float backlitPhaseG = 0.9998f;
	};

	struct WaterVolumeSettings
	{
		float resolutionScale = 0.5f;
		int sampleCount = 12;
		int spatialFilterIterations = 2;
		float spatialDepthSensitivity = 2.0f;
	};

	struct WaterDetailNormalLayerSettings
	{
		bool enabled = false;
		float tileSizeMeters = 1.0f;
		Vec2 direction = { 1.0f, 0.0f };
		float speedMetersPerSecond = 0.05f;
		float phase = 0.0f;
		float strength = 0.2f;
		float fadeStartMeters = 0.0f;
		float fadeEndMeters = 80.0f;
	};

	struct WaterDetailNormalSettings
	{
		bool enabled = true;
		int decodeMode = 0;
		bool flipGreen = false;
		float globalStrength = 0.35f;
		float maxSlope = 0.20f;
		float mipBias = 0.0f;
		float anisotropy = 8.0f;
		std::uint32_t layerCount = 4;
		std::array<WaterDetailNormalLayerSettings, 4> layers{};
	};

	struct WaterEffectiveRoughnessSettings
	{
		int mode = 0;
		float distanceStartMeters = 25.0f;
		float distanceEndMeters = 180.0f;
		float distanceStrength = 0.08f;
	};

	struct WaterColorMipSettings
	{
		float refractionScatterScale = 0.35f;
		float refractionRoughnessScale = 0.10f;
		float forwardScatterMipScale = 0.30f;
		float backgroundScatterScale = 0.25f;
		float lodBias = 0.0f;
	};

	struct WaterShadowSettings
	{
		bool enabled = true;
		int quality = 1;
		float depthBias = 0.0005f;
		float normalBias = 0.02f;
		int volumeStepStride = 2;
	};

	struct WaterSettingsSnapshot
	{
		bool available = false;
        int maxParticlesPerCascade = 0;
		float waterLevel = 3.4f;
		float specularIntensity = 1.0f;
		WaterMediumSettings medium;
		WaterGeometrySettings geometry;
		WaterSpectrumSettings spectrum;
		WaterWaveParticleSettings waveParticle;
        RiverWaterSettings river;
		WaterFlowMapSettings flowMap;
		WaterOpticsSettings optics;
		WaterVolumeSettings volume;
		WaterDetailNormalSettings detailNormal;
		WaterEffectiveRoughnessSettings effectiveRoughness;
		WaterColorMipSettings colorMip;
		WaterShadowSettings shadow;
		bool thinSSSEnabled = true;
		float maxThicknessDistance = 15.0f;
		float deepWaterThicknessFallback = 0.8f;
		bool refractionEnabled = true;
		float refractionDistortionStrength = 0.025f;
		bool ssrEnabled = true;
		float ssrMaxDistance = 500.0f;
		float ssrMaxRoughness = 0.3f;
		float ssrRoughnessFadeStart = 0.18f;
		float ssrColorMipConeScale = 0.35f;
		float ssrColorMipBias = 0.0f;
		float ssrEdgeFadePixels = 12.0f;
	};

	struct WaterRuntimeStats
	{
		bool available = false;
		bool systemInitialized = false;
		bool fftAvailable = false;
		std::uint32_t patchCount = 0;
		int meshDim = 0;
		float basePatchSize = 0.0f;
		std::uint32_t indexCount = 0;
		int lodLevels = 0;
		float geometryLodRatio = 2.0f;
		int maxSpectrumCascade = 0;
		int fftFieldCount = 0;
		bool detailNormalAssetAvailable = false;
		std::string detailNormalRuntimeAlias = "waterDetailWaveNormal";
		std::uint32_t detailNormalMipCount = 0;
		float detailNormalAnisotropyActive = 1.0f;
		std::uint32_t waterBackgroundPyramidMipCount = 0;
		std::uint32_t waterBackgroundPyramidWidth = 0;
		std::uint32_t waterBackgroundPyramidHeight = 0;
		int effectiveRoughnessMode = 0;
		bool shadowCascadeAvailable = false;
	};

}
