#include "VansVKDevice.h"
#include "../PathTracingCore/VansPathTracer.h"
#include "../VansScene.h"
#include "../VansRenderNode.h"
#include "../VansMaterial.h"
#include "../PcgCore/VansPcgSplineFieldResources.h"
#include "../WaterCore/VansWaterFFT.h"
#include "../WaterCore/VansWaterSystem.h"
#include "VansFramePassSelection.h"
#include "VansRenderPass.h"
#include "VansVKSSGI.h"
#include <iterator>
#include "../TerrainCore/VansTerrain.h"
#include "../../RuntimeCore/VansThreadContract.h"

namespace VansGraphics
{
void VansVKDevice::RefreshRuntimeRenderTextureCatalog(bool publishBrowserMetadata)
{
    VANS_ASSERT_RENDER_THREAD();
    const auto diagnosticGroups = publishBrowserMetadata
        ? m_RenderTextureCatalogRequested.exchange(0, std::memory_order_acq_rel) & ~RenderTextureCatalogRequested : 0;
    using Source = VansRuntimeRenderTextureCatalog::Source;
    using Slots = VansRenderTextureSlotBinding;
    std::vector<Source> sources;
    const auto project = m_ProjectRenderPassRuntime.CaptureSnapshot();
    for (const auto& target : project.targets)
    {
        std::vector<VansVKImage*> images;
        for (std::uint32_t i = 0; i < target.frameSlots; ++i) images.push_back(m_ProjectRenderPassRuntime.ResolveTarget(target.resourceKey,target.generation,i,false));
        Source source{target.resourceKey,target.passId+" / "+target.targetName,"project",target.passId,std::move(images),Slots::FrameContext};
        source.history = target.history; source.initialized = target.hasContents; source.ownerGeneration = target.generation;
        source.previousSlot = target.previousSlot;
        source.currentSlot = target.currentSlot;
        source.worldRect = target.worldRect;
        sources.push_back(std::move(source));
    }
    if (m_Scene)
    {
        const auto addTerrainSource = [&](const char* key, const char* name, VansVKImage* image)
        {
            if (image)
                sources.push_back({key, name, "terrain", "Terrain RVT", {image}});
        };
        const auto* terrainNode = static_cast<const VansTerrainRenderNode*>(m_Scene->GetTerrainRenderNode());
        if (auto* terrain = terrainNode ? terrainNode->GetTerrain() : nullptr)
        {
            addTerrainSource("terrain.rvt.baseColor", "Terrain RVT Physical Base Color / AO",
                terrain->GetRvtPhysicalImage(false));
            addTerrainSource("terrain.rvt.baseSurface", "Terrain RVT Physical Base Normal / Roughness",
                terrain->GetRvtPhysicalImage(true));
        }
        addTerrainSource("terrain.rvt.pcgAtlas", "Terrain RVT Physical PCG Atlas",
            m_Scene->GetTerrainRvtDecalPhysicalImage());
        auto feedback = m_Scene->GetTerrainRvtFeedbackImages();
        if (!feedback.empty())
            sources.push_back({"terrain.rvt.feedback", "Terrain RVT Screen Mip and Tile ID", "terrain",
                "Terrain RVT", std::move(feedback), Slots::FrameContext});
    }
#ifndef FOREST_SHIPPING
    using Group = VansRenderTextureDiagnosticGroup;
    if (m_PathTracer && m_PathTracer->Statistics().accumulatedSamples)
    {
        const auto views = m_PathTracer->GetDiagnosticViews();
        const auto addPT = [&](const char* key, const char* name, VansVKImage* image, Group group = Group::RenderDebug) {
            if (!image || !image->GetImage()) return;
            Source source{key,name,"path_tracing","Path Tracing",{image}};
            source.diagnosticGroup = group;
            source.displayOpaque = true;
            source.displayOrder = static_cast<std::uint32_t>(sources.size());
            sources.push_back(std::move(source));
        };
        addPT("pt.normalDepth",u8"世界法线",&views.normalDepth,Group::GBuffer);
        addPT("pt.distance",u8"主射线距离 · 0–50 m",&views.normalDepth,Group::GBuffer);
        addPT("pt.albedoRoughness",u8"表面底色",&views.albedoRoughness,Group::GBuffer);
        addPT("pt.roughness",u8"粗糙度",&views.albedoRoughness,Group::GBuffer);
        addPT("pt.motion",u8"RELAX 运动 · 上帧 UV − 本帧 UV",views.motion,Group::GBuffer);
        addPT("pt.direct",u8"表面直接光 · 降噪前",views.direct);
        addPT("pt.indirect",u8"表面间接光 · 降噪前",views.indirect);
        addPT("pt.fog",u8"相机段体积光 · 滤波后",views.cameraFog);
        addPT("pt.diffuse",u8"RELAX 输入 · 漫反射（去材质）",views.split[0]);
        addPT("pt.specular",u8"RELAX 输入 · 镜面（去材质）",views.split[1]);
        addPT("pt.relaxDiffuse",u8"RELAX 输出 · 漫反射（去材质）",views.split[2]);
        addPT("pt.relaxSpecular",u8"RELAX 输出 · 镜面（去材质）",views.split[3]);
        if (m_PathTracingConfig.RequestsRR())
        {
            const auto rr = m_PathTracer->GetReconstructionGuides();
            addPT("pt.rrDiffuse",u8"RR 漫反射反照率",&rr.diffuse);
            addPT("pt.rrSpecular",u8"RR 镜面反照率",&rr.specular);
            addPT("pt.rrNormal",u8"RR 世界法线",&rr.normalRoughness);
            addPT("pt.rrHit",u8"RR 反射命中距离 · 0–50 m",&rr.hitDistance);
        }
        if (auto* passes = VansRenderPassManager::GetInstance())
            addPT("pt.color",u8"PT 场景色 · 内部分辨率",&passes->GetColor());
        if (m_DLSSEnabled)
            addPT("pt.reconstructed",m_PathTracingConfig.RequestsRR() ? u8"DLSS RR 重建" : u8"DLSS SR 重建",&m_UpscalerOutputImage);
        if (Detail::IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::ExposureBloom))
        {
            const auto& post = m_CurrentRenderSceneSnapshot.postProcess;
            if (post.enableAutoExposure)
                addPT("pt.luminance",u8"自动曝光 · 亮度",m_Exposure.Images().luminance);
            if (post.enableBloom)
                addPT("pt.bloom",u8"泛光",m_Bloom.Images()[static_cast<std::size_t>(VansVKBloom::Target::Result)].image);
        }
    }
    if (diagnosticGroups && !m_PathTracer)
    {
        const auto requested = [diagnosticGroups](Group group)
        {
            return (diagnosticGroups & static_cast<std::uint32_t>(group)) != 0;
        };
        auto add = [&](Group group, const char* category, const char* owner, const std::string& key,
                       const char* name, std::vector<VansVKImage*> images, Slots slots,
                       bool opaque = false, std::uint32_t layer = 0)
        {
            Source source{key, name, category, owner, std::move(images), slots};
            source.diagnosticGroup = group;
            source.displayOpaque = opaque;
            source.displayLayer = layer;
            source.displayOrder = static_cast<std::uint32_t>(sources.size());
            sources.push_back(std::move(source));
        };
        auto* passes = VansRenderPassManager::GetInstance();
        auto gbuffer = [&](Group group, const char* category, const char* key, const char* name,
                           auto getter, bool opaque = false)
        {
            if (!passes || !passes->GetGBufferFrameTargetCount())
                return;
            std::vector<VansVKImage*> images;
            images.reserve(passes->GetGBufferFrameTargetCount());
            for (std::uint32_t i = 0; i < passes->GetGBufferFrameTargetCount(); ++i)
                images.push_back(&(passes->*getter)(i));
            add(group, category, "GBuffer", key, name, std::move(images), Slots::GBuffer, opaque);
        };
        if (requested(Group::GBuffer))
        {
            gbuffer(Group::GBuffer, "gbuffer", "gbuffer.albedoRoughness", "GBuffer 0 (Albedo + Roughness)", &VansRenderPassManager::GetGbuffer0);
            gbuffer(Group::GBuffer, "gbuffer", "gbuffer.material", "GBuffer 1 (Metallic + AO + MatID)", &VansRenderPassManager::GetGbuffer1);
            gbuffer(Group::GBuffer, "gbuffer", "gbuffer.worldPositionDepth", "GBuffer 2 (WorldPos + LinearDepth)", &VansRenderPassManager::GetGbuffer2);
            gbuffer(Group::GBuffer, "gbuffer", "gbuffer.normal", "Normal", &VansRenderPassManager::GetNormal, true);
        }
        if (requested(Group::WaterGBuffer) && passes && passes->GetWaterGBufNormal().GetImage())
        {
            add(Group::WaterGBuffer, "water_gbuffer", "Water GBuffer", "water.gbuffer.normal",
                "WaterGBuf Normal", {&passes->GetWaterGBufNormal()}, Slots::Single);
            add(Group::WaterGBuffer, "water_gbuffer", "Water GBuffer", "water.gbuffer.worldPositionDepth",
                "WaterGBuf WorldPos+Depth (RGBA16F)", {&passes->GetWaterGBufLinearDepth()}, Slots::Single);
        }
        if (requested(Group::Water) && m_Scene && m_Scene->GetWaterSystem())
        {
            auto& water = *m_Scene->GetWaterSystem();
            auto addWater = [&](const char* key, const char* name, VansVKImage& image)
            {
                add(Group::Water, "water", "Water", key, name, {&image}, Slots::Single);
            };
            addWater("water.displacement", "Water Displacement", water.GetDisplacementImage());
            addWater("water.derivative", "Water Derivative / FFT Normal Source", water.GetDerivativeImage());
            addWater("water.flow_map", "Water Flow Map", water.GetFlowMapImage());
            addWater("water.reflection", "Reflection", water.GetReflectionImage());
            addWater("water.refraction", "Refraction", water.GetRefractionImage());
            addWater("water.thickness", "Thickness", water.GetThicknessImage());
            if (passes)
                addWater("water.background_pyramid", "Water Background Pyramid", passes->GetWaterBackgroundPyramid());
            if (auto* detail = water.GetDetailNormalTexture())
                addWater("water.detail_normal", "Water Detail Wave Normal", detail->GetImage());
            if (auto* fft = water.GetFFT())
            {
                addWater("water.fft_h0", "FFT H0 Spectrum", fft->GetH0SpectrumImage());
                addWater("water.fft_ping0", "FFT Ping-Pong 0", fft->GetPingPongImage(0));
                addWater("water.fft_ping1", "FFT Ping-Pong 1", fft->GetPingPongImage(1));
            }
        }
        if (requested(Group::Spline) && m_Scene && m_Scene->GetSplineFieldResources())
        {
            const auto& fields = *m_Scene->GetSplineFieldResources();
            static constexpr const char* keys[] = {"spline.height", "spline.velocity", "spline.coverage",
                "spline.riverCoordinates", "spline.riverJacobians", "spline.vegetationExclusion"};
            static constexpr const char* names[] = {"Height (road / river)", "Velocity (world X / Z)",
                "Coverage (R road / G river / B wetness / A terrain)", "River coordinates and weights",
                "River coordinate Jacobians", "Spline vegetation exclusion"};
            for (std::size_t i = 0; i < std::size(keys); ++i)
                if (auto* texture = fields.Texture(i))
                    add(Group::Spline, "pcg_splines", "PCG Spline", keys[i], names[i],
                        {&texture->GetImage()}, Slots::Single, true);
        }
        if (requested(Group::DirectionalShadow) && passes && m_Scene && m_Scene->IsSceneReady() &&
            Detail::IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::CascadeShadow))
        {
            auto& depth = passes->GetShadowMap();
            if (depth.GetImage() != VK_NULL_HANDLE)
                add(Group::DirectionalShadow, "shadow", "Directional Shadow", "shadow.csm", "CSM Depth",
                    {&depth}, Slots::Single, true);
        }
        if (requested(Group::RenderDebug))
        {
            gbuffer(Group::RenderDebug, "render_debug", "render.motion", "Motion Vector", &VansRenderPassManager::GetMotionVector);
            if (m_UpscalerManager.GetEffectiveConfig().backend == VansUpscalerBackend::FSR &&
                m_FSRController.GetDiagnostics().contextReady)
            {
                add(Group::RenderDebug, "render_debug", "FSR", "render.fsrReactive", "FSR Reactive Mask",
                    {&GetFSRReactiveMaskImage()}, Slots::Single);
                add(Group::RenderDebug, "render_debug", "FSR", "render.fsrTransparency", "FSR Transparency + Composition",
                    {&GetFSRTransparencyAndCompositionImage()}, Slots::Single);
            }
            const auto exposure = m_Exposure.Images();
            if (exposure.luminance)
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.luminance", "Exposure Luminance",
                    {exposure.luminance}, Slots::Single);
            if (exposure.currentEV)
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.currentExposure", "Exposure Current EV",
                    {exposure.currentEV}, Slots::Single);
            if (exposure.multiplier)
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.fsrExposure", "FSR Exposure Multiplier",
                    {exposure.multiplier}, Slots::Single);
            if (auto* dof = m_DepthOfField.Result())
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.dof", "Depth of Field Result",
                    {dof}, Slots::Single);
            const auto gtao = m_GTAO.GetImages();
            if (gtao.raw)
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.gtaoRaw", "GTAO Raw (Render Resolution)",
                    {gtao.raw}, Slots::Single);
            if (gtao.result)
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.gtaoDenoised", "GTAO Denoised (Deferred Input)",
                    {gtao.result}, Slots::Single);
            if (auto* ssr = GetSSRHistory())
            {
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.ssr", "SSR Filtered (Deferred Input)",
                    {m_SSR.History(0), m_SSR.History(1)}, Slots::FrameContext);
                sources.back().weightedKaris = true;
                sources.back().currentSlot = ssr == sources.back().images[0] ? 0u : 1u;
            }
            if (auto* image = m_SSGI.GetImage(VansVKSSGI::Image::Result))
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.ssgiRaw", "SSGI Reconstruct (Raw)",
                    {image}, Slots::Single, true);
            if (auto* image = m_SSGI.PublishedLightingImage())
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.ssgiFiltered", "SSGI Filtered (Deferred)",
                    {image}, Slots::Single, true);
            if (auto* shadow = GetScreenSpaceShadowResult())
                add(Group::RenderDebug, "render_debug", "Scene Render", "render.screenShadow", "Screen Space Shadow",
                    {shadow}, Slots::Single);
            const auto addBloom = [&](VansVKBloom::Target target, const char* key, const char* name)
            {
                if (auto* image = m_Bloom.Images()[static_cast<std::size_t>(target)].image)
                    add(Group::RenderDebug, "render_debug", "Scene Render", key, name, {image}, Slots::Single);
            };
            using Bloom = VansVKBloom::Target;
            addBloom(Bloom::Prefilter, "render.bloomPrefilter", "Bloom Prefilter");
            addBloom(Bloom::Mip0, "render.bloomMip0", "Bloom Mip 0");
            addBloom(Bloom::Mip1, "render.bloomMip1", "Bloom Mip 1");
            addBloom(Bloom::Mip2, "render.bloomMip2", "Bloom Mip 2");
            addBloom(Bloom::Mip3, "render.bloomMip3", "Bloom Mip 3");
            addBloom(Bloom::UpsampleMip2, "render.bloomUpMip2", "Bloom Upsample Mip 2");
            addBloom(Bloom::UpsampleMip1, "render.bloomUpMip1", "Bloom Upsample Mip 1");
            addBloom(Bloom::UpsampleMip0, "render.bloomUpMip0", "Bloom Upsample Mip 0");
            addBloom(Bloom::Base, "render.bloomBase", "Bloom Base");
            addBloom(Bloom::Result, "render.bloomResult", "Bloom Result");
        }
        if (requested(Group::Hair) && m_CurrentRenderSceneSnapshot.features.hasHair)
        {
            if (auto* image = m_Hair.DebugPreview())
            {
                static constexpr const char* keys[] = {"hair.coverage", "hair.opticalDepth", "hair.nearestDepth",
                    "hair.secondDepth", "hair.thirdDepth", "hair.nearWeight", "hair.radiance", "hair.color"};
                static constexpr const char* names[] = {"Coverage (all fragments)", "Optical depth / 16",
                    "Nearest depth (log distance)", "Second depth (log distance)", "Third depth (log distance)",
                    "Near-layer weight / (1 + weight)", "Normalized radiance (display mapped)",
                    "Premultiplied color (display mapped)"};
                for (std::uint32_t i = 0; i < std::size(keys); ++i)
                    add(Group::Hair, "hair_debug", "Hair", keys[i], names[i], {image}, Slots::Single, false, i);
            }
        }
    }
#endif
    m_RenderTextureCatalog.Publish(std::move(sources), m_CurrentRenderSceneSnapshot.sceneEpoch,
        publishBrowserMetadata);
}
}
