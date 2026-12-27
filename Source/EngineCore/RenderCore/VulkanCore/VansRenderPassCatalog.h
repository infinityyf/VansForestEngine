#pragma once

#include "VansRenderGraph.h"
#include "../VansRenderSceneSnapshot.h"

namespace VansGraphics
{
	enum class VansRenderPassCondition
	{
		Always,
		RayTracingGI, SSGI, SSR,
		HasPunctualShadowJobs,
		HasWater,
		TerrainEnabled,
		VegetationEnabled,
        HasHair,
		HasDecal,
		HasForwardOpaquePreAtmosphere,
		HasRainPrecipitation,
		UsesDirectTransparency,
		UsesUnifiedTransparency,
		PhysicalSky,
        HasSurfaceParticles
	};

	namespace VansRenderPassNames
	{
		constexpr const char* VideoTextureUpload = "Video Texture Upload";
		constexpr const char* ClothVertexUpload = "Cloth Vertex Upload";
		constexpr const char* VegetationCompute = "Vegetation Compute";
		constexpr const char* CascadeShadow = "Cascade Shadow";
		constexpr const char* PunctualShadow = "Punctual Shadow";
		constexpr const char* MainCameraHiZCull = "Main Camera HiZ Cull";
		constexpr const char* SurfaceWeatherRipple = "Surface Weather Ripple";
		constexpr const char* SkyMotionVector = "Sky Motion Vector";
		constexpr const char* GBuffer = "GBuffer";
		constexpr const char* TerrainRvtFeedback = "Terrain RVT Feedback";
		constexpr const char* WaterWaveCompute = "Water Wave Compute";
		constexpr const char* WaterGBuffer = "Water GBuffer";
		constexpr const char* WaterSceneColorPyramidPrepare = "Water SceneColor Pyramid Prepare";
		constexpr const char* Decal = "Decal";
		constexpr const char* TileLightBuild = "Tile Light Build";
		constexpr const char* HZB = "HZB";
		constexpr const char* PunctualShadowDebug = "Punctual Shadow Debug Preview";
        constexpr const char* WorldShadowCache = "World Shadow Cache";
        constexpr const char* PathTracing = "Path Tracing";
		constexpr const char* ScreenSpaceShadow = "Screen Space Shadow";
		constexpr const char* GTAODepth = "GTAO Depth";
        constexpr const char* GTAOMain = "GTAO Main";
		constexpr const char* GTAODenoise = "GTAO Denoise";
		constexpr const char* GIData = "GI Data";
		constexpr const char* SSR = "SSR";
		constexpr const char* GITrace = "GI Geometry Trace";
		constexpr const char* GIProbeUpdate = "GI Probe Update";
		constexpr const char* AmbientSkyCache = "Ambient Sky Cache";
		constexpr const char* AtmosphereStaticLuts = "Atmosphere Static LUTs";
		constexpr const char* CloudShadow = "Cloud Shadow";
		constexpr const char* AtmosphereViewLuts = "Atmosphere View LUTs";
		constexpr const char* LocalMedia = "Local Volumetric Media";
		constexpr const char* VolumetricCloud = "Volumetric Cloud";
		constexpr const char* DepthOfFieldPrepare = "Depth Of Field Prepare";
		constexpr const char* ExposureBloom = "Exposure Bloom";
		constexpr const char* RawOpaqueLighting = "Raw Opaque Lighting";
		constexpr const char* WaterPreCompute = "Water Pre Compute";
		constexpr const char* WaterCompositePreAtmosphere = "Water Composite Pre Atmosphere";
		constexpr const char* RainPrecipitation = "Rain Precipitation";
		constexpr const char* ForwardOpaquePreAtmosphere = "Forward Opaque Pre Atmosphere";
		constexpr const char* SceneMediaBackgroundResolve = "Scene Media Background Resolve";
		constexpr const char* HairVisibility = "Hair Visibility";
		constexpr const char* HairDebug = "HairDebug";
		constexpr const char* HairDepthResolve = "Hair Depth Resolve";
		constexpr const char* HairLighting = "Hair Lighting";
		constexpr const char* TransparentSceneColorPrepare = "Transparent SceneColor Prepare";
		constexpr const char* TransparentPostProcess = "Transparent PostProcess";
        constexpr const char* TransparencyRawCapture = "Transparency Raw Capture";
		constexpr const char* TransparencyCapture = "Transparency Capture";
		constexpr const char* TransparencyResolve = "Transparency Resolve";
		constexpr const char* TemporalUpscale = "Temporal Upscale";
		constexpr const char* DisplayPostProcess = "Display PostProcess";
		constexpr const char* RuntimeUI = "Runtime UI";
	}

	class VansRenderPassCatalog
	{
	public:
		static void BuildCompatibilityFramePlan(
			VansRenderFramePlan& outPlan,
			const VansRenderFeatureFrameFlags& features,
			uint64_t frameNumber,
			bool asyncComputeEnabled = false);

		static bool IsPassEnabled(
			VansRenderPassCondition condition,
			const VansRenderFeatureFrameFlags& features);

		static bool IsKnownPassName(const char* passName);
		static bool AuditAsyncMigrationContracts(std::vector<std::string>& outErrors);

		static void GetPreservedFeatureAuditList(
			const VansRenderFeatureFrameFlags& features,
			std::vector<std::string>& outRequiredFeatures,
			std::vector<std::string>& outConditionallyDisabledFeatures);
	};
}
