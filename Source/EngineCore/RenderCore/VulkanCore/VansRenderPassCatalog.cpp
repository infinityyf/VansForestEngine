#include "VansRenderPassCatalog.h"

#include <algorithm>
#include <cstring>

namespace VansGraphics
{
	namespace
	{
		struct VansPreservedRenderFeatureDesc
		{
			VansPreservedRenderFeatureDesc() = default;
			VansPreservedRenderFeatureDesc(const char* featureName)
				: name(featureName)
			{
			}
			VansPreservedRenderFeatureDesc(
				const char* featureName,
				VansRenderPassCondition featureCondition)
				: name(featureName)
				, condition(featureCondition)
			{
			}

			const char* name = "";
			VansRenderPassCondition condition = VansRenderPassCondition::Always;
		};

		struct VansRenderPassCatalogEntry
		{
			const char* name = "";
			VansRenderQueueClass queue = VansRenderQueueClass::Graphics;
			bool resizeDependent = false;
			bool allowAsyncCompute = false;
			VansRenderPassCondition condition = VansRenderPassCondition::Always;
			std::vector<VansRenderResourceAccess> reads;
			std::vector<VansRenderResourceAccess> writes;
			std::vector<VansPreservedRenderFeatureDesc> preservedFeatures;
		};

        // 早期完整驻留发布与晚期有界重放使用同一材质/几何依赖；没有第二套导出协议。
        VansRenderPassCatalogEntry MakeTransparencyCaptureEntry(const char* name,bool captureRawBackground)
        {
            VansRenderPassCatalogEntry entry{ name, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::UsesUnifiedTransparency,
					{ { "Depth", VansRenderResourceUsage::DepthStencilAttachmentSampledRead },
                          { "OpaqueSceneColor", VansRenderResourceUsage::SampledRead },
                          { "TransparencyParticleUpload", VansRenderResourceUsage::VertexInputStorageRead },
                          { "PreConvolvedDiffuseEnvironment", VansRenderResourceUsage::SampledRead },
                          { "PreConvolvedSpecularEnvironment", VansRenderResourceUsage::SampledRead },
                          { "TileLightLists", VansRenderResourceUsage::StorageRead },
                          { "CascadeShadowDepth", VansRenderResourceUsage::SampledRead },
                          { "WorldShadowDepth", VansRenderResourceUsage::SampledRead },
                          { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
                          { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead },
                          { "PunctualShadowMeta", VansRenderResourceUsage::StorageRead } },
					{ { "TransparencyMetadata", VansRenderResourceUsage::StorageWrite },
					  { "TransparencyKeys", VansRenderResourceUsage::StorageWrite },
					  { "TransparencyRecords", VansRenderResourceUsage::StorageWrite } },
					{ "Per-pixel transparent depth order" } };
            if(captureRawBackground)
            {
                entry.reads.push_back({"RawOpaqueSceneColor",VansRenderResourceUsage::TransferSrc});
                entry.writes.push_back({"OpaqueSceneColor",VansRenderResourceUsage::TransferDst});
            }
            if(!captureRawBackground)
            {
                entry.reads.push_back({"ViewBackground",VansRenderResourceUsage::SampledRead});
                entry.reads.push_back({"SceneColor",VansRenderResourceUsage::StorageRead});
                entry.writes.push_back({"SceneColor",VansRenderResourceUsage::ColorAttachmentWrite});
            }
            return entry;
        }

		// 实际迁移名单只有这一处；编译和审计共用，不能各自维护副本。
		constexpr const char* MigratedAsyncPasses[] = {
			VansRenderPassNames::VegetationCompute,
			VansRenderPassNames::MainCameraHiZCull,
			VansRenderPassNames::TileLightBuild,
			VansRenderPassNames::AtmosphereStaticLuts,
			VansRenderPassNames::CloudShadow,
			VansRenderPassNames::AtmosphereViewLuts,
			VansRenderPassNames::HZB,
			VansRenderPassNames::GTAODepth,
			VansRenderPassNames::GTAOMain,
			VansRenderPassNames::GTAODenoise,
			VansRenderPassNames::GITrace,
			VansRenderPassNames::GIProbeUpdate,
			VansRenderPassNames::AmbientSkyCache,
			VansRenderPassNames::GIData,
		};

		bool IsMigratedAsyncPass(const char* passName)
		{
			for (const auto* migrated : MigratedAsyncPasses)
				if (std::strcmp(passName, migrated) == 0)return true;
			return false;
		}

		VansRenderPassNodeDesc MakeNodeDesc(
			const VansRenderPassCatalogEntry& entry,
			const VansRenderFeatureFrameFlags& features,
			bool asyncComputeEnabled)
		{
			VansRenderPassNodeDesc desc{};
			desc.name = entry.name;
			desc.passId = VansRenderGraphIntern::InternName(entry.name);
			desc.queue = asyncComputeEnabled && IsMigratedAsyncPass(entry.name)
				? VansRenderQueueClass::AsyncCompute
				: VansRenderQueueClass::Graphics;
			desc.resizeDependent = entry.resizeDependent;
			desc.allowAsyncCompute = entry.allowAsyncCompute;
			desc.enabled = VansRenderPassCatalog::IsPassEnabled(entry.condition, features);
			desc.reads = entry.reads;
			desc.writes = entry.writes;
            const auto disabled = [&features](const auto& access) {
                return (!features.vegetationEnabled && (access.name == "TreeLocalVisibility" || access.name == "VegetationDrawData")) ||
                    (features.pathTracing && access.name == "OcclusionHZB") ||
                    (!features.ssgiEnabled && access.name == "GIData") ||
                    (!features.ssrEnabled && access.name == "SSR") ||
                    (!features.physicalSkyEnabled && access.name.rfind("Atmosphere", 0) == 0) ||
                    (!features.waterEnabled && access.name == "WaterGBuffer");
            };
            desc.reads.erase(std::remove_if(desc.reads.begin(), desc.reads.end(), disabled), desc.reads.end());
            desc.writes.erase(std::remove_if(desc.writes.begin(), desc.writes.end(), disabled), desc.writes.end());
            if (features.usesRayTracingGI && features.usesParticleGI && !features.pathTracing &&
                (std::strcmp(entry.name, VansRenderPassNames::TransparentPostProcess) == 0 ||
                 std::strcmp(entry.name, VansRenderPassNames::TransparencyRawCapture) == 0 ||
                 std::strcmp(entry.name, VansRenderPassNames::TransparencyCapture) == 0))
                desc.reads.push_back({"RayTracingGI", VansRenderResourceUsage::SampledRead});
            if (!features.usesRayTracingGI)
                desc.reads.erase(std::remove_if(desc.reads.begin(), desc.reads.end(), [](const auto& read) {
                    return read.name == "RayTracingGI";
                }), desc.reads.end());
            if(features.usesFixedWorldGI && std::strcmp(entry.name,VansRenderPassNames::GITrace)==0)
            {
                desc.reads.push_back({"GBuffer2",VansRenderResourceUsage::SampledRead});
                desc.reads.push_back({"Normal",VansRenderResourceUsage::SampledRead});
                desc.reads.push_back({"GBuffer1",VansRenderResourceUsage::SampledRead});
                desc.writes.push_back({"GIReceiverVisibilityBias",VansRenderResourceUsage::StorageWrite});
            }
            if(features.usesFixedWorldGI && std::strcmp(entry.name,VansRenderPassNames::GIData)==0)
                desc.reads.push_back({"GIReceiverVisibilityBias",VansRenderResourceUsage::StorageRead});
            if (features.pathTracing && features.hasRainPrecipitation &&
                std::strcmp(entry.name, VansRenderPassNames::TransparentPostProcess) == 0)
                for (const char* name : {"GBuffer","PreConvolvedSpecularEnvironment","ReflectionProbeSpecular"})
                    desc.reads.push_back({name,VansRenderResourceUsage::SampledRead});
            if (!features.pathTracing && features.hasHair && (std::strcmp(entry.name, VansRenderPassNames::TransparentPostProcess) == 0 ||
                std::strcmp(entry.name, VansRenderPassNames::TransparencyResolve) == 0))
            {
                desc.reads.push_back({ "HairLighting", VansRenderResourceUsage::SampledRead });
                desc.reads.push_back({ "HairOpticalDepth", VansRenderResourceUsage::StorageRead });
            }
            if (features.hasHair && (std::strcmp(entry.name,VansRenderPassNames::TransparencyCapture) == 0 ||
                std::strcmp(entry.name,VansRenderPassNames::TransparencyRawCapture) == 0))
                desc.reads.push_back({"HairGeometry",VansRenderResourceUsage::SampledRead});
            if (features.hasRainPrecipitation && (std::strcmp(entry.name,VansRenderPassNames::TransparencyCapture) == 0 ||
                std::strcmp(entry.name,VansRenderPassNames::TransparencyRawCapture) == 0))
            {
                desc.reads.push_back({"GBuffer",VansRenderResourceUsage::SampledRead});
                desc.reads.push_back({"ReflectionProbeSpecular",VansRenderResourceUsage::SampledRead});
            }
            if (features.hasRainPrecipitation && features.usesUnifiedTransparency &&
                std::strcmp(entry.name,VansRenderPassNames::RainPrecipitation)==0)
            {
                desc.reads.push_back({"TransparencyMetadata",VansRenderResourceUsage::StorageRead});
                desc.writes={{"SceneColor",VansRenderResourceUsage::StorageWrite},
                    {"TransparencyMetadata",VansRenderResourceUsage::StorageWrite}};
                for(auto& read:desc.reads) if(read.name=="Depth")
                    read.usage=VansRenderResourceUsage::DepthStencilAttachmentSampledRead;
            }

            if (features.hasHair && features.usesUnifiedTransparency && std::strcmp(entry.name,VansRenderPassNames::HairLighting)==0)
            {
                desc.reads.push_back({"HairVisibilityData",VansRenderResourceUsage::StorageRead});
                desc.reads.push_back({"Depth",VansRenderResourceUsage::DepthStencilAttachmentSampledRead});
                desc.reads.push_back({"CloudRadiance",VansRenderResourceUsage::SampledRead});
                desc.reads.push_back({"CloudDepth",VansRenderResourceUsage::SampledRead});
                desc.reads.push_back({"CloudOpticalDepth",VansRenderResourceUsage::SampledRead});
                desc.reads.push_back({"LocalMediaInjection",VansRenderResourceUsage::SampledRead});
                desc.writes.push_back({"TransparencyMetadata",VansRenderResourceUsage::StorageWrite});
            }
            if(features.usesResolvedTemporalSurfaces)
            {
                constexpr const char* outputs[]{"TemporalSurfaceDepth","TemporalSurfaceMotion","TemporalSurfaceCoverage","TemporalSurfaceReactive"};
                if(std::strcmp(entry.name,VansRenderPassNames::TransparencyResolve)==0)
                {
                    desc.reads.push_back({"MotionVector",VansRenderResourceUsage::SampledRead});
                    for(const char* output:outputs) desc.writes.push_back({output,VansRenderResourceUsage::StorageWrite});
                }
                if(std::strcmp(entry.name,VansRenderPassNames::TemporalUpscale)==0)
                    for(const char* output:outputs) desc.reads.push_back({output,VansRenderResourceUsage::SampledRead});
                if(std::strcmp(entry.name,VansRenderPassNames::DisplayPostProcess)==0)
                {
                    for(auto& input:desc.reads)
                    {
                        if(input.name=="Depth")input.name="TemporalSurfaceDepth";
                        else if(input.name=="MotionVector")input.name="TemporalSurfaceMotion";
                    }
                }
            }
			for (auto& read : desc.reads)
			{
				read.resourceId = VansRenderGraphIntern::InternName(read.name);
			}
			for (auto& write : desc.writes)
			{
				write.resourceId = VansRenderGraphIntern::InternName(write.name);
			}
			for (const auto& feature : entry.preservedFeatures)
			{
				if (VansRenderPassCatalog::IsPassEnabled(feature.condition, features))
				{
					desc.preservedFeatures.emplace_back(feature.name);
				}
			}
			return desc;
		}

		const std::vector<VansRenderPassCatalogEntry>& GetCompatibilityCatalog()
		{
			static const std::vector<VansRenderPassCatalogEntry> catalog =
			{
				{ VansRenderPassNames::VideoTextureUpload, VansRenderQueueClass::Graphics, false, true, VansRenderPassCondition::Always,
					{},
					{ { "VideoTextures", VansRenderResourceUsage::TransferDst } },
					{ "Video texture streaming" } },
				{ VansRenderPassNames::ClothVertexUpload, VansRenderQueueClass::Graphics, false, true, VansRenderPassCondition::Always,
					{ { "ClothStagingBuffers", VansRenderResourceUsage::TransferSrc } },
					{ { "ClothVertexBuffers", VansRenderResourceUsage::TransferDst } },
					{ "Cloth render vertex update" } },
				{ VansRenderPassNames::VegetationCompute, VansRenderQueueClass::Compute, false, true, VansRenderPassCondition::VegetationEnabled,
					{ { "VegetationInputs", VansRenderResourceUsage::StorageRead },
					  { "OcclusionHZB", VansRenderResourceUsage::SampledRead } },
					{ { "VegetationDrawData", VansRenderResourceUsage::StorageWrite },
					  { "VegetationIndirectArgs", VansRenderResourceUsage::StorageWrite },
					  { "VegetationVisibleIndices", VansRenderResourceUsage::StorageWrite },
					  { "VegetationBoneMatrices", VansRenderResourceUsage::StorageWrite } },
					{ "GPU vegetation wind/cull/indirect" } },
				{ VansRenderPassNames::CascadeShadow, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
					{ { "SceneGeometry", VansRenderResourceUsage::SampledRead },
					  { "VegetationDrawData", VansRenderResourceUsage::IndirectArgumentRead } },
					{ { "CascadeShadowDepth", VansRenderResourceUsage::DepthStencilAttachmentWrite } },
					{ "Cascaded directional shadows" } },
                { VansRenderPassNames::WorldShadowCache,VansRenderQueueClass::Graphics,false,false,VansRenderPassCondition::Always,
                    {{"SceneGeometry",VansRenderResourceUsage::SampledRead},{"VegetationDrawData",VansRenderResourceUsage::SampledRead}},
                    {{"WorldShadowDepth",VansRenderResourceUsage::DepthStencilAttachmentWrite}}, {"Cached world directional shadows"} },
				{ VansRenderPassNames::PunctualShadow, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasPunctualShadowJobs,
					{ { "SceneGeometry", VansRenderResourceUsage::SampledRead },
					  { "VegetationDrawData", VansRenderResourceUsage::IndirectArgumentRead } },
					{ { "PunctualShadowAtlas0", VansRenderResourceUsage::DepthStencilAttachmentWrite },
					  { "PunctualShadowAtlas1", VansRenderResourceUsage::DepthStencilAttachmentWrite } },
					{ "Point and spot shadows" } },

				{ VansRenderPassNames::MainCameraHiZCull, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::Always,
					{ { "OcclusionHZB", VansRenderResourceUsage::SampledRead },
					  { "MainCameraCullObjects", VansRenderResourceUsage::StorageRead } },
					{ { "MainCameraVisibilityReadback", VansRenderResourceUsage::StorageWrite } },
					{ "Main camera HiZ occlusion culling" } },
				{ VansRenderPassNames::SurfaceWeatherRipple, VansRenderQueueClass::Graphics, false, false, VansRenderPassCondition::Always,
					{ { "RainRippleSeed", VansRenderResourceUsage::SampledRead } },
					{ { "SurfaceWeatherRippleNormal", VansRenderResourceUsage::StorageWrite } },
					{ "Shared rain ripple normal field" } },
				{ VansRenderPassNames::GBuffer, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
					{ { "SceneGeometry", VansRenderResourceUsage::SampledRead },
					  { "SurfaceWeatherRippleNormal", VansRenderResourceUsage::SampledRead },
					  { "VegetationDrawData", VansRenderResourceUsage::IndirectArgumentRead } },
					{ { "Normal", VansRenderResourceUsage::ColorAttachmentWrite },
					  { "GBuffer", VansRenderResourceUsage::ColorAttachmentWrite },
					  { "MaterialBuffers", VansRenderResourceUsage::ColorAttachmentWrite },
                      { "GBuffer1", VansRenderResourceUsage::ColorAttachmentWrite },
                      { "GBuffer2", VansRenderResourceUsage::ColorAttachmentWrite },
					  { "TreeLocalVisibility",VansRenderResourceUsage::ColorAttachmentWrite },
					  { "MotionVector", VansRenderResourceUsage::ColorAttachmentWrite },
					  { "Depth", VansRenderResourceUsage::DepthStencilAttachmentWrite } },
					{ "Deferred GBuffer", "GBuffer normal", "GBuffer material buffers", "GBuffer depth",
					  "Existing material types and shader pass coverage" } },
				{ VansRenderPassNames::TerrainRvtFeedback, VansRenderQueueClass::Graphics, false, false, VansRenderPassCondition::TerrainEnabled,
					{ { "GBuffer1", VansRenderResourceUsage::SampledRead },
					  { "GBuffer2", VansRenderResourceUsage::SampledRead } },
					{ { "TerrainRvtFeedbackReadback", VansRenderResourceUsage::StorageWrite },
					  { "TerrainRvtFeedbackDisplay", VansRenderResourceUsage::StorageWrite } },
					{ "Visible Terrain virtual tile requests and mip preview" } },
				{ VansRenderPassNames::SkyMotionVector, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
					{ { "Depth", VansRenderResourceUsage::DepthStencilAttachmentRead } },
					{ { "MotionVector", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Sky motion vectors on uncovered background pixels" } },
				{ VansRenderPassNames::Decal, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasDecal,
					{ { "Depth", VansRenderResourceUsage::DepthStencilAttachmentRead },
                      { "Normal", VansRenderResourceUsage::SampledRead },
                      { "GBuffer1", VansRenderResourceUsage::SampledRead },
                      { "GBuffer2", VansRenderResourceUsage::SampledRead } },
                    { { "DecalColor", VansRenderResourceUsage::ColorAttachmentWrite },
                      { "DecalNormal", VansRenderResourceUsage::ColorAttachmentWrite },
                      { "DecalRoughness", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Decals" } },
				{ VansRenderPassNames::TileLightBuild, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::Always,
					{ { "LightBuffers", VansRenderResourceUsage::StorageRead },
					  { "PunctualShadowMeta", VansRenderResourceUsage::StorageRead } },
					{ { "TileLightLists", VansRenderResourceUsage::StorageWrite } },
					{ "Deferred lighting tiled light build" } },
				{ VansRenderPassNames::HZB, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::Always,
					{ { "Depth", VansRenderResourceUsage::SampledRead } },
					{ { "HZB", VansRenderResourceUsage::StorageWrite },
					  { "OcclusionHZB", VansRenderResourceUsage::StorageWrite } },
					{ "HZB" } },
#ifndef FOREST_SHIPPING
				{ VansRenderPassNames::PunctualShadowDebug, VansRenderQueueClass::Graphics, false, false, VansRenderPassCondition::Always,
					{ { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead } },
					{ { "PunctualShadowDebugPreview", VansRenderResourceUsage::StorageWrite } },
					{} },
#endif
				{ VansRenderPassNames::ScreenSpaceShadow, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
					{ { "Depth", VansRenderResourceUsage::SampledRead },
					  { "GBuffer", VansRenderResourceUsage::SampledRead },
                      { "Normal", VansRenderResourceUsage::SampledRead },
                      { "CascadeShadowDepth", VansRenderResourceUsage::SampledRead },
                      { "WorldShadowDepth", VansRenderResourceUsage::SampledRead } },
					{ { "MaterialTiles", VansRenderResourceUsage::StorageWrite },
                      { "CascadeShadowMinMax", VansRenderResourceUsage::StorageWrite },
					  { "ScreenSpaceShadow", VansRenderResourceUsage::StorageWrite } },
					{ "Screen-space shadows" } },
                { VansRenderPassNames::GTAODepth, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::Always,
                    { { "GBuffer2", VansRenderResourceUsage::SampledRead } },
                    { { "GTAODepth", VansRenderResourceUsage::StorageWrite } }, { "GTAO depth prefilter" } },
                { VansRenderPassNames::GTAOMain, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::Always,
                    { { "Normal", VansRenderResourceUsage::SampledRead },
                      { "GBuffer1", VansRenderResourceUsage::SampledRead },
                      { "GBuffer2", VansRenderResourceUsage::SampledRead },
                      { "GTAODepth", VansRenderResourceUsage::SampledRead } },
                    { { "GTAORaw", VansRenderResourceUsage::StorageWrite },
                      { "GTAOEdges", VansRenderResourceUsage::StorageWrite } }, { "GTAO horizon integration" } },
                { VansRenderPassNames::GTAODenoise, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::Always,
                    { { "GTAORaw", VansRenderResourceUsage::SampledRead },
                      { "GTAOEdges", VansRenderResourceUsage::SampledRead },
                      { "Normal", VansRenderResourceUsage::SampledRead },
                      { "GBuffer1", VansRenderResourceUsage::SampledRead },
                      { "GBuffer2", VansRenderResourceUsage::SampledRead } },
                    { { "GTAO", VansRenderResourceUsage::StorageWrite } }, { "GTAO edge-aware denoise" } },
				{ VansRenderPassNames::GITrace, VansRenderQueueClass::Compute, false, true, VansRenderPassCondition::RayTracingGI,
					{ { "TLAS", VansRenderResourceUsage::AccelerationStructureBuildRead },
                      { "VideoTextures", VansRenderResourceUsage::SampledRead } },
					{ { "GITraceHits", VansRenderResourceUsage::StorageWrite },
					  { "GIWorldGeometry", VansRenderResourceUsage::StorageWrite } },
					{ "BLAS/TLAS", "Ray tracing dispatch" } },
				{ VansRenderPassNames::AmbientSkyCache, VansRenderQueueClass::Compute, false, true, VansRenderPassCondition::RayTracingGI,
					{ { "GIWorldGeometry", VansRenderResourceUsage::StorageRead } },
					{ { "AmbientSkyCacheX", VansRenderResourceUsage::StorageWrite },
					  { "AmbientSkyCacheY", VansRenderResourceUsage::StorageWrite },
					  { "AmbientSkyCacheZ", VansRenderResourceUsage::StorageWrite } },
					{ "Sky transmittance from current world geometry" } },
                { VansRenderPassNames::GIProbeUpdate, VansRenderQueueClass::Compute, false, true, VansRenderPassCondition::RayTracingGI,
                    { { "GITraceHits", VansRenderResourceUsage::StorageRead },
                      { "CascadeShadowDepth", VansRenderResourceUsage::SampledRead },
                      { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
                      { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead },
                      { "VideoTextures", VansRenderResourceUsage::SampledRead } },
                    { { "RayTracingGI", VansRenderResourceUsage::StorageWrite } },
                    { "GI/probe integration" } },
				{ VansRenderPassNames::AtmosphereStaticLuts, VansRenderQueueClass::Compute, false, true, VansRenderPassCondition::PhysicalSky,
					{},
					{ { "AtmosphereTransmittance", VansRenderResourceUsage::StorageWrite },
					  { "AtmosphereMultiScattering", VansRenderResourceUsage::StorageWrite } },
					{ "Physical-atmosphere transmittance and multiple-scattering LUTs" } },
				{ VansRenderPassNames::CloudShadow, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::Always,
					{},
					{ { "CloudShadow", VansRenderResourceUsage::StorageWrite } },
					{ "Current-frame cloud shadow clipmaps" } },
				{ VansRenderPassNames::AtmosphereViewLuts, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::PhysicalSky,
					{ { "AtmosphereTransmittance", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereMultiScattering", VansRenderResourceUsage::SampledRead },
					  { "CloudShadow", VansRenderResourceUsage::SampledRead } },
					{ { "AtmosphereSkyView", VansRenderResourceUsage::StorageWrite },
					  { "AtmosphereAerialScattering", VansRenderResourceUsage::StorageWrite },
					  { "AtmosphereAerialClearScattering", VansRenderResourceUsage::StorageWrite },
					  { "AtmosphereAerialOpticalDepth", VansRenderResourceUsage::StorageWrite } },
					{ "Physical sky and aerial perspective" } },
				{ VansRenderPassNames::GIData, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::SSGI,
					{ { "GBuffer", VansRenderResourceUsage::SampledRead },
					  { "HZB", VansRenderResourceUsage::SampledRead },
					  { "RayTracingGI", VansRenderResourceUsage::SampledRead },
					  { "CascadeShadowDepth", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowMeta", VansRenderResourceUsage::StorageRead },
					  { "PreConvolvedDiffuseEnvironment", VansRenderResourceUsage::SampledRead } },
					{ { "GIData", VansRenderResourceUsage::StorageWrite } },
					{ "SSGI", "GI SH paths" } },
				{ VansRenderPassNames::SSR, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::SSR,
					{ { "HZB", VansRenderResourceUsage::SampledRead },
					  { "SceneColor", VansRenderResourceUsage::SampledRead } },
					{ { "SSR", VansRenderResourceUsage::StorageWrite } },
					{ "SSR" } },
				{ VansRenderPassNames::LocalMedia, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
					{ { "Depth", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereTransmittance", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereMultiScattering", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereSkyView", VansRenderResourceUsage::SampledRead },
					  { "CloudShadow", VansRenderResourceUsage::SampledRead },
					  { "LightBuffers", VansRenderResourceUsage::StorageRead },
					  { "WorldShadowDepth", VansRenderResourceUsage::SampledRead },
					  { "TileLightLists", VansRenderResourceUsage::StorageRead },
					  { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowMeta", VansRenderResourceUsage::StorageRead } },
					{ { "LocalMediaInjection", VansRenderResourceUsage::StorageWrite },
					  { "LocalMediaScattering", VansRenderResourceUsage::StorageWrite },
					  { "LocalMediaOpticalDepth", VansRenderResourceUsage::StorageWrite } },
					{ "Local volumetric media RGB interval data" } },
				{ VansRenderPassNames::RawOpaqueLighting, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
                    { { "MaterialTiles", VansRenderResourceUsage::VertexInputStorageRead },
                      { "TreeLocalVisibility",VansRenderResourceUsage::SampledRead },
                      { "GBuffer", VansRenderResourceUsage::SampledRead },
                      { "Normal", VansRenderResourceUsage::SampledRead },
                      { "DecalColor", VansRenderResourceUsage::SampledRead },
                      { "DecalNormal", VansRenderResourceUsage::SampledRead },
                      { "DecalRoughness", VansRenderResourceUsage::SampledRead },
					  { "PreConvolvedDiffuseEnvironment", VansRenderResourceUsage::SampledRead },
					  { "PreConvolvedSpecularEnvironment", VansRenderResourceUsage::SampledRead },
					  { "SkySHCoefficients", VansRenderResourceUsage::StorageRead },
					  { "HZB", VansRenderResourceUsage::SampledRead },
					  { "GTAO", VansRenderResourceUsage::StorageRead },
					  { "ScreenSpaceShadow", VansRenderResourceUsage::SampledRead },
					  { "GIData", VansRenderResourceUsage::SampledRead },
					  { "AmbientSkyCacheX", VansRenderResourceUsage::SampledRead },
					  { "AmbientSkyCacheY", VansRenderResourceUsage::SampledRead },
					  { "AmbientSkyCacheZ", VansRenderResourceUsage::SampledRead },
					  { "SSR", VansRenderResourceUsage::SampledRead },
					  { "TileLightLists", VansRenderResourceUsage::StorageRead },
					  { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowMeta", VansRenderResourceUsage::StorageRead } },
					{ { "RawOpaqueSceneColor", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Deferred raw surface lighting" } },
				{ VansRenderPassNames::ForwardOpaquePreAtmosphere, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasForwardOpaquePreAtmosphere,
					{ { "RawOpaqueSceneColor", VansRenderResourceUsage::ColorAttachmentWrite },
					  { "PreConvolvedDiffuseEnvironment", VansRenderResourceUsage::SampledRead },
					  { "PreConvolvedSpecularEnvironment", VansRenderResourceUsage::SampledRead },
					  { "SkySHCoefficients", VansRenderResourceUsage::StorageRead },
					  { "Depth", VansRenderResourceUsage::DepthStencilAttachmentRead },
					  { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowMeta", VansRenderResourceUsage::StorageRead } },
					{ { "RawOpaqueSceneColor", VansRenderResourceUsage::ColorAttachmentWrite },
					  { "Depth", VansRenderResourceUsage::DepthStencilAttachmentWrite } },
					{ "Forward raw surface lighting before atmosphere" } },
				{ VansRenderPassNames::VolumetricCloud, VansRenderQueueClass::Compute, true, false, VansRenderPassCondition::Always,
					{ { "AtmosphereTransmittance", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereMultiScattering", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereSkyView", VansRenderResourceUsage::SampledRead },
					  { "CloudShadow", VansRenderResourceUsage::SampledRead },
					  { "LocalMediaInjection", VansRenderResourceUsage::SampledRead },
					  { "Depth", VansRenderResourceUsage::SampledRead } },
					{ { "CloudRadiance", VansRenderResourceUsage::StorageWrite },
					  { "CloudDepth", VansRenderResourceUsage::StorageWrite },
					  { "CloudOpticalDepth", VansRenderResourceUsage::StorageWrite } },
					{ "Depth-clamped cloud and overlapping Froxel media ray marching" } },
				{ VansRenderPassNames::WaterWaveCompute, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::HasWater,
					{ { "WaterWaveInputs", VansRenderResourceUsage::StorageRead } },
					{ { "WaterWaveSpectrum", VansRenderResourceUsage::StorageWrite },
					  { "WaterWaveDerivatives", VansRenderResourceUsage::StorageWrite },
					  { "WaterFlowMap", VansRenderResourceUsage::StorageWrite } },
					{ "Water FFT/wave compute", "Water flow map" } },
				{ VansRenderPassNames::WaterGBuffer, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasWater,
					{ { "Depth", VansRenderResourceUsage::DepthStencilAttachmentRead },
					  { "WaterWaveSpectrum", VansRenderResourceUsage::SampledRead },
					  { "WaterWaveDerivatives", VansRenderResourceUsage::SampledRead },
					  { "WaterFlowMap", VansRenderResourceUsage::SampledRead } },
					{ { "WaterGBuffer", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Water GBuffer tested against main scene depth" } },
				{ VansRenderPassNames::WaterSceneColorPyramidPrepare, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasWater,
					{ { "RawOpaqueSceneColor", VansRenderResourceUsage::TransferSrc } },
					{ { "WaterBackgroundPyramid", VansRenderResourceUsage::TransferDst } },
					{ "Capture pre-water scene color and build its mip pyramid" } },
				{ VansRenderPassNames::WaterPreCompute, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::HasWater,
					{ { "AtmosphereTransmittance", VansRenderResourceUsage::SampledRead },
                      { "AtmosphereMultiScattering", VansRenderResourceUsage::SampledRead },
                      { "CloudShadow", VansRenderResourceUsage::SampledRead },
                      { "WaterBackgroundPyramid", VansRenderResourceUsage::SampledRead },
					  { "HZB", VansRenderResourceUsage::SampledRead },
					  { "WaterGBuffer", VansRenderResourceUsage::SampledRead } },
					{ { "WaterThickness", VansRenderResourceUsage::StorageWrite },
					  { "WaterSSR", VansRenderResourceUsage::StorageWrite },
					  { "WaterRefractionData", VansRenderResourceUsage::StorageWrite },
					  { "WaterVolumeRaw", VansRenderResourceUsage::StorageWrite },
					  { "WaterVolumeFiltered", VansRenderResourceUsage::StorageWrite } },
					{ "PBRWater refraction data, volume integration/filter, SSR" } },
				{ VansRenderPassNames::WaterCompositePreAtmosphere, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasWater,
					{ { "WaterGBuffer", VansRenderResourceUsage::SampledRead },
					  { "GBuffer", VansRenderResourceUsage::SampledRead },
					  { "WaterBackgroundPyramid", VansRenderResourceUsage::SampledRead },
					  { "WorldShadowDepth", VansRenderResourceUsage::SampledRead },
					  { "WaterSSR", VansRenderResourceUsage::SampledRead },
					  { "WaterRefractionData", VansRenderResourceUsage::SampledRead },
					  { "WaterVolumeFiltered", VansRenderResourceUsage::SampledRead },
					  { "CascadeShadowDepth", VansRenderResourceUsage::SampledRead },
					  { "WorldShadowDepth", VansRenderResourceUsage::SampledRead },
					  { "Depth", VansRenderResourceUsage::DepthStencilAttachmentRead } },
					{ { "RawOpaqueSceneColor", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Resolve water using shared sky lighting before participating-media composition" } },
				{ VansRenderPassNames::SceneMediaBackgroundResolve, VansRenderQueueClass::Compute, true, false, VansRenderPassCondition::Always,
					{ { "RawOpaqueSceneColor", VansRenderResourceUsage::SampledRead },
					  { "Depth", VansRenderResourceUsage::SampledRead },
					  { "WaterGBuffer", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereSkyView", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereAerialScattering", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereAerialClearScattering", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereAerialOpticalDepth", VansRenderResourceUsage::SampledRead },
					  { "CloudRadiance", VansRenderResourceUsage::SampledRead },
					  { "CloudDepth", VansRenderResourceUsage::SampledRead },
					  { "CloudOpticalDepth", VansRenderResourceUsage::SampledRead },
					  { "LocalMediaScattering", VansRenderResourceUsage::SampledRead },
					  { "LocalMediaOpticalDepth", VansRenderResourceUsage::SampledRead } },
					{ { "SceneColor", VansRenderResourceUsage::StorageWrite } },
					{ "Physical sky and participating media over opaque and water surfaces" } },
				{ VansRenderPassNames::HairVisibility, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasHair,
					{ { "HairGeometry", VansRenderResourceUsage::SampledRead },
                      { "Depth", VansRenderResourceUsage::DepthStencilAttachmentRead } },
					{ { "HairVisibilityData", VansRenderResourceUsage::StorageWrite },
                      { "HairOpticalDepth", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Hair visibility", "Hair bounded depth layers" } },
                MakeTransparencyCaptureEntry(VansRenderPassNames::TransparencyRawCapture,true),
				{ VansRenderPassNames::RainPrecipitation, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasRainPrecipitation,
					{ { "GBuffer", VansRenderResourceUsage::SampledRead },
					  { "PreConvolvedDiffuseEnvironment", VansRenderResourceUsage::SampledRead },
					  { "PreConvolvedSpecularEnvironment", VansRenderResourceUsage::SampledRead },
					  { "ReflectionProbeSpecular", VansRenderResourceUsage::SampledRead },
					  { "TileLightLists", VansRenderResourceUsage::StorageRead },
					  { "CascadeShadowDepth", VansRenderResourceUsage::SampledRead },
					  { "WorldShadowDepth", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowMeta", VansRenderResourceUsage::StorageRead },
					  { "Depth", VansRenderResourceUsage::DepthStencilAttachmentRead } },
					{ { "SceneColor", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Probe/sky and shadowed direct-lit rain streaks plus atlas splashes after atmosphere composition" } },
				{ VansRenderPassNames::HairDepthResolve, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasHair,
                    { { "HairVisibilityData", VansRenderResourceUsage::StorageRead },
                      { "Depth", VansRenderResourceUsage::DepthStencilAttachmentSampledRead } },
                    { { "HairLayerDepth", VansRenderResourceUsage::DepthStencilAttachmentWrite } },
                    { "Hair kth layer depth for early fragment rejection" } },
                { VansRenderPassNames::HairLighting, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasHair,
					{ { "CascadeShadowMap", VansRenderResourceUsage::SampledRead },
                      { "WorldShadowDepth", VansRenderResourceUsage::SampledRead },
                      { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
                      { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead },
                      { "TileLightLists", VansRenderResourceUsage::StorageRead },
					  { "HairLayerDepth", VansRenderResourceUsage::DepthStencilAttachmentRead },
					  { "PreConvolvedSpecularEnvironment", VansRenderResourceUsage::SampledRead },
                      { "RayTracingGI", VansRenderResourceUsage::SampledRead },
                      { "PreConvolvedDiffuseEnvironment", VansRenderResourceUsage::SampledRead },
                      { "ReflectionProbeSpecular", VansRenderResourceUsage::SampledRead },
                      { "AmbientSkyCacheX", VansRenderResourceUsage::SampledRead },
                      { "AmbientSkyCacheY", VansRenderResourceUsage::SampledRead },
                      { "AmbientSkyCacheZ", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereAerialScattering", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereAerialOpticalDepth", VansRenderResourceUsage::SampledRead },
					  { "LocalMediaScattering", VansRenderResourceUsage::SampledRead },
					  { "LocalMediaOpticalDepth", VansRenderResourceUsage::SampledRead } },
					{ { "HairLighting", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Hair lighting" } },
#ifndef FOREST_SHIPPING
                { VansRenderPassNames::HairDebug, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::HasHair,
                    { { "HairVisibilityData", VansRenderResourceUsage::StorageRead },
                      { "HairOpticalDepth", VansRenderResourceUsage::StorageRead },
                      { "HairLighting", VansRenderResourceUsage::SampledRead } },
                    { { "HairDebugPreview", VansRenderResourceUsage::StorageWrite } },
                    { "On-demand Hair intermediate previews" } },
#endif
				{ VansRenderPassNames::DepthOfFieldPrepare, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::Always,
					{ { "SceneColor", VansRenderResourceUsage::SampledRead },
                      { "GBuffer2", VansRenderResourceUsage::SampledRead } },
					{ { "DepthOfField", VansRenderResourceUsage::StorageWrite } },
					{ "Depth of field" } },
				{ VansRenderPassNames::TransparentSceneColorPrepare, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
					{ { "SceneColor", VansRenderResourceUsage::TransferSrc },
					  { "RawOpaqueSceneColor", VansRenderResourceUsage::TransferSrc },
					  { "DepthOfField", VansRenderResourceUsage::TransferSrc } },
					{ { "SceneColor", VansRenderResourceUsage::TransferDst },
					  { "OpaqueSceneColor", VansRenderResourceUsage::TransferDst },
                      { "ViewBackground", VansRenderResourceUsage::TransferDst } },
					{ "Resolve opaque DOF into SceneColor", "Refresh transmission/refraction snapshot" } },
				{ VansRenderPassNames::TransparentPostProcess, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::UsesDirectTransparency,
					{ { "SceneColor", VansRenderResourceUsage::SampledRead },
                      { "ViewBackground", VansRenderResourceUsage::SampledRead },
					  { "OpaqueSceneColor", VansRenderResourceUsage::SampledRead },
					  { "WaterBackgroundPyramid", VansRenderResourceUsage::SampledRead },
					  { "WorldShadowDepth", VansRenderResourceUsage::SampledRead },
					  { "PreConvolvedDiffuseEnvironment", VansRenderResourceUsage::SampledRead },
					  { "PreConvolvedSpecularEnvironment", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereAerialScattering", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereAerialOpticalDepth", VansRenderResourceUsage::SampledRead },
					  { "LocalMediaScattering", VansRenderResourceUsage::SampledRead },
					  { "LocalMediaOpticalDepth", VansRenderResourceUsage::SampledRead },
					  { "TileLightLists", VansRenderResourceUsage::StorageRead },
					  { "Depth", VansRenderResourceUsage::DepthStencilAttachmentSampledRead },
					  { "PunctualShadowAtlas0", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowAtlas1", VansRenderResourceUsage::SampledRead },
					  { "PunctualShadowMeta", VansRenderResourceUsage::StorageRead } },
					{ { "SceneColor", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Hair composite", "Transparent rendering", "Particle rendering", "Transmission/refraction" } },
				MakeTransparencyCaptureEntry(VansRenderPassNames::TransparencyCapture,false),
				{ VansRenderPassNames::TransparencyResolve, VansRenderQueueClass::Compute, true, false, VansRenderPassCondition::UsesUnifiedTransparency,
					{ { "TransparencyMetadata", VansRenderResourceUsage::StorageRead },
                          { "Depth", VansRenderResourceUsage::SampledRead },
                          { "LocalMediaInjection", VansRenderResourceUsage::SampledRead },
					  { "TransparencyKeys", VansRenderResourceUsage::StorageRead },
					  { "TransparencyRecords", VansRenderResourceUsage::StorageRead },
					  { "SceneColor", VansRenderResourceUsage::StorageRead },
					  { "AtmosphereAerialScattering", VansRenderResourceUsage::SampledRead },
					  { "AtmosphereAerialOpticalDepth", VansRenderResourceUsage::SampledRead },
					  { "LocalMediaScattering", VansRenderResourceUsage::SampledRead },
					  { "LocalMediaOpticalDepth", VansRenderResourceUsage::SampledRead },
					  { "CloudRadiance", VansRenderResourceUsage::SampledRead },
					  { "CloudDepth", VansRenderResourceUsage::SampledRead },
					  { "CloudOpticalDepth", VansRenderResourceUsage::SampledRead } },
					{ { "SceneColor", VansRenderResourceUsage::StorageWrite },
                          { "TransparencyRecords", VansRenderResourceUsage::StorageWrite },
                          { "TransparencyMetadata", VansRenderResourceUsage::StorageWrite } },
					{ "Transparent rendering" } },
				{ VansRenderPassNames::ExposureBloom, VansRenderQueueClass::Compute, true, true, VansRenderPassCondition::Always,
					{ { "SceneColor", VansRenderResourceUsage::SampledRead } },
					{ { "Exposure", VansRenderResourceUsage::StorageWrite },
					  { "UpscalerExposure", VansRenderResourceUsage::StorageWrite },
					  { "Bloom", VansRenderResourceUsage::StorageWrite } },
					{ "Exposure", "Bloom" } },
				{ VansRenderPassNames::TemporalUpscale, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
					{ { "SceneColor", VansRenderResourceUsage::SampledRead },
					  { "OpaqueSceneColor", VansRenderResourceUsage::SampledRead },
					  { "Depth", VansRenderResourceUsage::SampledRead },
					  { "MotionVector", VansRenderResourceUsage::SampledRead },
					  { "UpscalerExposure", VansRenderResourceUsage::SampledRead } },
					{ { "FSRReactiveMask", VansRenderResourceUsage::StorageWrite },
					  { "FSRTransparencyCompositionMask", VansRenderResourceUsage::StorageWrite },
					  { "UpscalerHDRColor", VansRenderResourceUsage::StorageWrite } },
					{ "Temporal upscaler auxiliary masks", "Temporal upscale dispatch" } },
				{ VansRenderPassNames::DisplayPostProcess, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
					{ { "UpscalerHDRColor", VansRenderResourceUsage::SampledRead },
					  { "Exposure", VansRenderResourceUsage::SampledRead },
					  { "Bloom", VansRenderResourceUsage::SampledRead },
                      { "Normal", VansRenderResourceUsage::SampledRead },
                      { "Depth", VansRenderResourceUsage::SampledRead },
                      { "MotionVector", VansRenderResourceUsage::SampledRead } },
					{ { "FinalDisplayColor", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Exposure", "Bloom composite", "Tone mapping", "Color grading" } },
				{ VansRenderPassNames::RuntimeUI, VansRenderQueueClass::Graphics, true, false, VansRenderPassCondition::Always,
					{ { "FinalDisplayColor", VansRenderResourceUsage::SampledRead } },
					{ { "FinalDisplayColor", VansRenderResourceUsage::ColorAttachmentWrite } },
					{ "Scene UI rendering" } },
			};
			return catalog;
		}
	}

    namespace
    {
        const std::vector<VansRenderPassCatalogEntry>& ActiveCatalog(const VansRenderFeatureFrameFlags& features)
        {
            if (!features.pathTracing) return GetCompatibilityCatalog();
            const auto build = [](bool upscale, bool rrBloom) {
                std::vector<VansRenderPassCatalogEntry> result;
                for (const auto& entry : GetCompatibilityCatalog())
                {
                    const std::string name = entry.name;
                    if (rrBloom && name == VansRenderPassNames::ExposureBloom)
                    {
                        // Keep exposure ahead of RR. The same graphics step that reconstructs HDR
                        // now also produces Bloom for the display pass.
                        result.push_back({entry.name, entry.queue, entry.resizeDependent, entry.allowAsyncCompute,
                            entry.condition, entry.reads, {{"Exposure", VansRenderResourceUsage::StorageWrite},
                            {"UpscalerExposure", VansRenderResourceUsage::StorageWrite}}, {"Exposure"}});
                        continue;
                    }
                    if (upscale && name == VansRenderPassNames::TemporalUpscale)
                    {
                        // PT produces linear SceneColor directly. Raster's pre-transparency
                        // snapshot and FSR masks do not exist on this path.
                        result.push_back({VansRenderPassNames::TemporalUpscale, VansRenderQueueClass::Graphics, true, false,
                            VansRenderPassCondition::Always,
                            {{"SceneColor", VansRenderResourceUsage::SampledRead},
                             {"Depth", VansRenderResourceUsage::SampledRead},
                             {"MotionVector", VansRenderResourceUsage::SampledRead},
                             {"UpscalerExposure", VansRenderResourceUsage::SampledRead}},
                            {{"UpscalerHDRColor", VansRenderResourceUsage::StorageWrite}}, {"Path tracing reconstruction"}});
                        if (rrBloom)
                        {
                            result.back().writes.push_back({"Bloom", VansRenderResourceUsage::StorageWrite});
                            result.back().preservedFeatures.emplace_back("Bloom");
                        }
                        continue;
                    }
                    if (upscale && name == VansRenderPassNames::SkyMotionVector) result.push_back(entry);
                    if (name != VansRenderPassNames::VideoTextureUpload && name != VansRenderPassNames::ClothVertexUpload &&
                        name != VansRenderPassNames::VegetationCompute && name != VansRenderPassNames::SurfaceWeatherRipple &&
                        name != VansRenderPassNames::GBuffer && name != VansRenderPassNames::ExposureBloom &&
                        name != VansRenderPassNames::DisplayPostProcess && name != VansRenderPassNames::RuntimeUI) continue;
                    result.push_back(entry);
                    if (!upscale && name == VansRenderPassNames::DisplayPostProcess)
                        for (auto& read : result.back().reads) if (read.name == "UpscalerHDRColor") read.name = "SceneColor";
                    if (name == VansRenderPassNames::GBuffer)
                    {
                        result.push_back({VansRenderPassNames::PathTracing, VansRenderQueueClass::Graphics, true, false,
                            VansRenderPassCondition::Always,
                            {{"PathTracingAS", VansRenderResourceUsage::RayQueryRead},
                             {"GBuffer1", VansRenderResourceUsage::SampledRead},
                             {"GBuffer2", VansRenderResourceUsage::SampledRead},
                             {"SurfaceWeatherRippleNormal", VansRenderResourceUsage::SampledRead},
                             {"PathTracingScene", VansRenderResourceUsage::StorageRead},
                             {"ClothVertexBuffers", VansRenderResourceUsage::TransferSrc},
                             {"VegetationBoneMatrices", VansRenderResourceUsage::StorageRead},
                             {"VideoTextures", VansRenderResourceUsage::SampledRead},
                             {"PathTracingLightCDF", VansRenderResourceUsage::StorageRead},
                             {"SkyRadiance", VansRenderResourceUsage::SampledRead},
                             {"PathTracingAccumulation", VansRenderResourceUsage::StorageRead}},
                            {{"SceneColor", VansRenderResourceUsage::StorageWrite},
                             {"PathTracingAccumulation", VansRenderResourceUsage::StorageWrite},
                             {"PathTracingLightCDF", VansRenderResourceUsage::StorageWrite},
                             {"PathTracingNormalDepth", VansRenderResourceUsage::StorageWrite},
                             {"PathTracingAlbedoRoughness", VansRenderResourceUsage::StorageWrite}},
                            {"Path traced radiance"}});
                        result.push_back({VansRenderPassNames::TransparentPostProcess, VansRenderQueueClass::Graphics, true, false,
                            VansRenderPassCondition::HasSurfaceParticles,
                            {{"SceneColor", VansRenderResourceUsage::SampledRead},
                             {"Depth", VansRenderResourceUsage::DepthStencilAttachmentSampledRead},
                             {"TransparencyParticleUpload", VansRenderResourceUsage::VertexInputStorageRead}},
                            {{"SceneColor", VansRenderResourceUsage::ColorAttachmentWrite}}, {"Particle rendering"}});
                    }
                }
                return result;
            };
            static const auto native = build(false, false), reconstructed = build(true, false), rr = build(true, true);
            if (!features.pathUpscaling) return native;
            return features.pathRRBloom ? rr : reconstructed;
        }
    }

	bool VansRenderPassCatalog::IsPassEnabled(
		VansRenderPassCondition condition,
		const VansRenderFeatureFrameFlags& features)
	{
		switch (condition)
		{
		case VansRenderPassCondition::SSGI: return features.ssgiEnabled;
		case VansRenderPassCondition::SSR: return features.ssrEnabled;
		case VansRenderPassCondition::PhysicalSky: return features.physicalSkyEnabled;
		case VansRenderPassCondition::RayTracingGI: return features.usesRayTracingGI;
		case VansRenderPassCondition::Always:
			return true;
		case VansRenderPassCondition::HasPunctualShadowJobs:
			return features.hasPunctualShadowJobs;
		case VansRenderPassCondition::HasHair:
            return features.hasHair;
        case VansRenderPassCondition::TerrainEnabled:
            return features.terrainEnabled;
        case VansRenderPassCondition::VegetationEnabled:
            return features.vegetationEnabled;
        case VansRenderPassCondition::HasWater:
			return features.waterEnabled && features.hasWater;
		case VansRenderPassCondition::HasDecal:
			return features.hasDecal;
		case VansRenderPassCondition::HasForwardOpaquePreAtmosphere:
			return features.hasForwardOpaquePreAtmosphere;
		case VansRenderPassCondition::HasRainPrecipitation:
			return features.hasRainPrecipitation;
        case VansRenderPassCondition::HasSurfaceParticles:
            return features.hasSurfaceParticles || features.hasRainPrecipitation;
		case VansRenderPassCondition::UsesDirectTransparency:
			return !features.usesUnifiedTransparency;
		case VansRenderPassCondition::UsesUnifiedTransparency:
			return features.usesUnifiedTransparency;
		}

		return true;
	}

	bool VansRenderPassCatalog::IsKnownPassName(const char* passName)
	{
		if (passName && std::strcmp(passName, VansRenderPassNames::PathTracing) == 0) return true;
		if (passName == nullptr)
		{
			return false;
		}

		const auto& catalog = GetCompatibilityCatalog();
		for (const auto& entry : catalog)
		{
			if (std::strcmp(entry.name, passName) == 0)
			{
				return true;
			}
		}

		return false;
	}

	bool VansRenderPassCatalog::AuditAsyncMigrationContracts(std::vector<std::string>& outErrors)
	{
		outErrors.clear();
		const auto& catalog = GetCompatibilityCatalog();
		auto findPass = [&](const char* passName) -> const VansRenderPassCatalogEntry*
		{
			for (const auto& entry : catalog)
			{
				if (std::strcmp(entry.name, passName) == 0)
					return &entry;
			}
			return nullptr;
		};
		auto requireAccess = [&](const char* passName, const char* resourceName, bool write)
		{
			const VansRenderPassCatalogEntry* pass = findPass(passName);
			if (pass == nullptr)
			{
				outErrors.emplace_back(std::string("missing pass: ") + passName);
				return;
			}
			const auto& accesses = write ? pass->writes : pass->reads;
			for (const auto& access : accesses)
			{
				if (access.name == resourceName)
					return;
			}
			outErrors.emplace_back(std::string(passName) + (write ? " missing write: " : " missing read: ") + resourceName);
		};

		for (const char* passName : MigratedAsyncPasses)
		{
			const VansRenderPassCatalogEntry* pass = findPass(passName);
			if (pass == nullptr || !pass->allowAsyncCompute)
				outErrors.emplace_back(std::string("async pass is not marked allowAsyncCompute: ") + passName);
		}

		const VansRenderPassCatalogEntry* temporalUpscale =
			findPass(VansRenderPassNames::TemporalUpscale);
		if (temporalUpscale == nullptr)
		{
			outErrors.emplace_back("missing pass: Temporal Upscale");
		}
		else
		{
			if (temporalUpscale->queue != VansRenderQueueClass::Graphics)
				outErrors.emplace_back("Temporal Upscale must remain on the graphics queue");
			if (temporalUpscale->allowAsyncCompute)
				outErrors.emplace_back("Temporal Upscale must not be migrated to async compute");
		}

		auto findPassIndex = [&](const char* passName)
		{
			for (std::size_t index = 0; index < catalog.size(); ++index)
			{
				if (std::strcmp(catalog[index].name, passName) == 0)
					return index;
			}
			return catalog.size();
		};
		const std::size_t transparentIndex =
			findPassIndex(VansRenderPassNames::TransparentPostProcess);
		const std::size_t exposureIndex = findPassIndex(VansRenderPassNames::ExposureBloom);
		const std::size_t temporalIndex = findPassIndex(VansRenderPassNames::TemporalUpscale);
		const std::size_t displayIndex = findPassIndex(VansRenderPassNames::DisplayPostProcess);
		if (!(transparentIndex < exposureIndex && exposureIndex < temporalIndex &&
			temporalIndex < displayIndex))
		{
			outErrors.emplace_back(
				"Temporal Upscale must execute after transparent/exposure work and before display post-process");
		}
		const std::size_t waterPreComputeIndex =
			findPassIndex(VansRenderPassNames::WaterPreCompute);
		const std::size_t waterCompositeIndex =
			findPassIndex(VansRenderPassNames::WaterCompositePreAtmosphere);
		const std::size_t atmosphereCompositeIndex =
			findPassIndex(VansRenderPassNames::SceneMediaBackgroundResolve);
		const std::size_t rainPrecipitationIndex =
			findPassIndex(VansRenderPassNames::RainPrecipitation);
		if (!(waterPreComputeIndex < waterCompositeIndex &&
			waterCompositeIndex < atmosphereCompositeIndex &&
			atmosphereCompositeIndex < rainPrecipitationIndex &&
			rainPrecipitationIndex < transparentIndex))
		{
			outErrors.emplace_back(
				"Water must resolve before atmosphere media while rain and ordinary transparent rendering remain after atmosphere");
		}

		requireAccess(VansRenderPassNames::VegetationCompute, "VegetationDrawData", true);
        if (!(findPassIndex(VansRenderPassNames::HairVisibility) < findPassIndex(VansRenderPassNames::HairDepthResolve) &&
            findPassIndex(VansRenderPassNames::HairDepthResolve) < findPassIndex(VansRenderPassNames::HairLighting) &&
            findPassIndex(VansRenderPassNames::HairLighting) < transparentIndex))
            outErrors.emplace_back("Hair must resolve kth-layer depth before lighting and composite after lighting");
        requireAccess(VansRenderPassNames::HairDepthResolve, "Depth", false);
        requireAccess(VansRenderPassNames::HairDepthResolve, "HairVisibilityData", false);
        requireAccess(VansRenderPassNames::HairDepthResolve, "HairLayerDepth", true);
        requireAccess(VansRenderPassNames::HairLighting, "HairLayerDepth", false);
        requireAccess(VansRenderPassNames::HairLighting, "RayTracingGI", false);
		requireAccess(VansRenderPassNames::VegetationCompute, "OcclusionHZB", false);
		requireAccess(VansRenderPassNames::CascadeShadow, "VegetationDrawData", false);
		requireAccess(VansRenderPassNames::GBuffer, "VegetationDrawData", false);
		requireAccess(VansRenderPassNames::GBuffer, "MotionVector", true);
		requireAccess(VansRenderPassNames::SkyMotionVector, "Depth", false);
		requireAccess(VansRenderPassNames::SkyMotionVector, "MotionVector", true);
		requireAccess(VansRenderPassNames::MainCameraHiZCull, "OcclusionHZB", false);
		requireAccess(VansRenderPassNames::MainCameraHiZCull, "MainCameraVisibilityReadback", true);
		requireAccess(VansRenderPassNames::TileLightBuild, "TileLightLists", true);
		requireAccess(VansRenderPassNames::LocalMedia, "TileLightLists", false);
		requireAccess(VansRenderPassNames::LocalMedia, "AtmosphereTransmittance", false);
		requireAccess(VansRenderPassNames::LocalMedia, "CloudShadow", false);
		requireAccess(VansRenderPassNames::LocalMedia, "LocalMediaInjection", true);
		requireAccess(VansRenderPassNames::AtmosphereStaticLuts, "AtmosphereTransmittance", true);
		requireAccess(VansRenderPassNames::CloudShadow, "CloudShadow", true);
		requireAccess(VansRenderPassNames::AtmosphereViewLuts, "CloudShadow", false);
		requireAccess(VansRenderPassNames::RawOpaqueLighting, "PreConvolvedDiffuseEnvironment", false);
		requireAccess(VansRenderPassNames::RawOpaqueLighting, "PreConvolvedSpecularEnvironment", false);
		requireAccess(VansRenderPassNames::RawOpaqueLighting, "TileLightLists", false);
		requireAccess(VansRenderPassNames::TransparentPostProcess, "TileLightLists", false);
		requireAccess(VansRenderPassNames::VolumetricCloud, "CloudRadiance", true);
		requireAccess(VansRenderPassNames::VolumetricCloud, "CloudOpticalDepth", true);
		requireAccess(VansRenderPassNames::VolumetricCloud, "LocalMediaInjection", false);
		requireAccess(VansRenderPassNames::VolumetricCloud, "Depth", false);
		requireAccess(VansRenderPassNames::WaterCompositePreAtmosphere, "WaterGBuffer", false);
		requireAccess(VansRenderPassNames::WaterCompositePreAtmosphere, "RawOpaqueSceneColor", true);
		requireAccess(VansRenderPassNames::RainPrecipitation, "GBuffer", false);
		requireAccess(VansRenderPassNames::RainPrecipitation, "PreConvolvedDiffuseEnvironment", false);
		requireAccess(VansRenderPassNames::RainPrecipitation, "PreConvolvedSpecularEnvironment", false);
		requireAccess(VansRenderPassNames::RainPrecipitation, "ReflectionProbeSpecular", false);
		requireAccess(VansRenderPassNames::RainPrecipitation, "TileLightLists", false);
		requireAccess(VansRenderPassNames::RainPrecipitation, "CascadeShadowDepth", false);
		requireAccess(VansRenderPassNames::RainPrecipitation, "PunctualShadowAtlas0", false);
		requireAccess(VansRenderPassNames::RainPrecipitation, "PunctualShadowAtlas1", false);
		requireAccess(VansRenderPassNames::RainPrecipitation, "Depth", false);
		requireAccess(VansRenderPassNames::RainPrecipitation, "SceneColor", true);
		requireAccess(VansRenderPassNames::SceneMediaBackgroundResolve, "CloudRadiance", false);
		requireAccess(VansRenderPassNames::SceneMediaBackgroundResolve, "CloudOpticalDepth", false);
		requireAccess(VansRenderPassNames::SceneMediaBackgroundResolve, "LocalMediaScattering", false);
		requireAccess(VansRenderPassNames::SceneMediaBackgroundResolve, "LocalMediaOpticalDepth", false);
		requireAccess(VansRenderPassNames::SceneMediaBackgroundResolve, "Depth", false);
		requireAccess(VansRenderPassNames::SceneMediaBackgroundResolve, "WaterGBuffer", false);
		requireAccess(VansRenderPassNames::GTAODepth, "GBuffer2", false);
        requireAccess(VansRenderPassNames::GTAODepth, "GTAODepth", true);
        requireAccess(VansRenderPassNames::GTAOMain, "GTAODepth", false);
        requireAccess(VansRenderPassNames::GTAOMain, "GTAORaw", true);
        requireAccess(VansRenderPassNames::GTAOMain, "GTAOEdges", true);
        requireAccess(VansRenderPassNames::GTAODenoise, "GTAOEdges", false);
		requireAccess(VansRenderPassNames::GTAODenoise, "GTAORaw", false);
		requireAccess(VansRenderPassNames::GTAODenoise, "GTAO", true);
		requireAccess(VansRenderPassNames::RawOpaqueLighting, "GTAO", false);
		requireAccess(VansRenderPassNames::ScreenSpaceShadow, "CascadeShadowMinMax", true);
		requireAccess(VansRenderPassNames::GIData, "HZB", false);
		requireAccess(VansRenderPassNames::GIData, "GIData", true);
		requireAccess(VansRenderPassNames::RawOpaqueLighting, "GIData", false);
		requireAccess(VansRenderPassNames::GITrace, "GIWorldGeometry", true);
		requireAccess(VansRenderPassNames::AmbientSkyCache, "GIWorldGeometry", false);
		for (const char* cache : { "AmbientSkyCacheX", "AmbientSkyCacheY", "AmbientSkyCacheZ" })
		{
			requireAccess(VansRenderPassNames::AmbientSkyCache, cache, true);
			requireAccess(VansRenderPassNames::RawOpaqueLighting, cache, false);
		}
		requireAccess(VansRenderPassNames::TemporalUpscale, "SceneColor", false);
		requireAccess(VansRenderPassNames::TemporalUpscale, "Depth", false);
		requireAccess(VansRenderPassNames::TemporalUpscale, "MotionVector", false);
		requireAccess(VansRenderPassNames::TemporalUpscale, "UpscalerExposure", false);
		requireAccess(VansRenderPassNames::TemporalUpscale, "UpscalerHDRColor", true);
		requireAccess(VansRenderPassNames::DisplayPostProcess, "UpscalerHDRColor", false);
		return outErrors.empty();
	}

	void VansRenderPassCatalog::GetPreservedFeatureAuditList(
		const VansRenderFeatureFrameFlags& features,
		std::vector<std::string>& outRequiredFeatures,
		std::vector<std::string>& outConditionallyDisabledFeatures)
	{
		outRequiredFeatures.clear();
		outConditionallyDisabledFeatures.clear();

		const auto& catalog = ActiveCatalog(features);
		for (const auto& entry : catalog)
		{
			const bool passEnabled = IsPassEnabled(entry.condition, features);
			for (const auto& feature : entry.preservedFeatures)
			{
				if (passEnabled && IsPassEnabled(feature.condition, features))
				{
					outRequiredFeatures.emplace_back(feature.name);
				}
				else
				{
					outConditionallyDisabledFeatures.emplace_back(feature.name);
				}
			}
		}
	}

	void VansRenderPassCatalog::BuildCompatibilityFramePlan(
		VansRenderFramePlan& outPlan,
		const VansRenderFeatureFrameFlags& features,
		uint64_t frameNumber,
		bool asyncComputeEnabled)
	{
		outPlan.Begin(frameNumber);

		const auto& catalog = ActiveCatalog(features);

		for (const auto& entry : catalog)
		{
			outPlan.AddPass(MakeNodeDesc(entry, features, asyncComputeEnabled));
		}
	}
}
