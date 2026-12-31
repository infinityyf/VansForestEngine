#include "TransparencyContractTests.h"
#include "../EngineCore/RenderCore/TransparencyCore/VansTransparencyMath.h"
#include "../EngineCore/RenderCore/TransparencyCore/VansTransparencyCaptureLayout.h"
#include "../EngineCore/RenderCore/GeometryCore/VansRasterBounds.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include "../EngineCore/RenderCore/Particles/VansParticleSurfaceBounds.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderGraphVulkanSync.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderPassCatalog.h"
#include "../EngineCore/ProjectSystem/Serialization/VansProjectSettingsJsonCodec.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <stdexcept>
#include <vector>

namespace
{
    using namespace VansGraphics;
    void Check(bool value, const char* message)
    {
        if (!value) throw std::runtime_error(message);
    }
    void PackMeasuredPixels(VansTransparencyCaptureMeasurement& measurement,const std::vector<std::uint32_t>& rows)
    {
        Check(rows.size()==std::size_t(measurement.width)*measurement.height,"Invalid row-major measurement oracle");
        measurement.activeTiles.clear();measurement.pixelCounts.clear();
        const auto columns=(measurement.width+15u)/16u,lines=(measurement.height+15u)/16u;
        for(std::uint32_t ty=0u;ty<lines;++ty)for(std::uint32_t tx=0u;tx<columns;++tx)
        {
            std::array<std::uint32_t,256> tile{};bool occupied=false;
            for(std::uint32_t y=0u;y<16u && ty*16u+y<measurement.height;++y)
                for(std::uint32_t x=0u;x<16u && tx*16u+x<measurement.width;++x)
                {const auto count=rows[(ty*16u+y)*measurement.width+tx*16u+x];tile[y*16u+x]=count;occupied|=count!=0u;}
            if(!occupied)continue;
            measurement.activeTiles.push_back(ty*columns+tx);
            measurement.pixelCounts.insert(measurement.pixelCounts.end(),tile.begin(),tile.end());
        }
    }
    void Close(const glm::dvec3& a, const glm::dvec3& b, const char* message)
    {
        for (int c = 0; c < 3; ++c)
            Check(std::isfinite(a[c]) && std::isfinite(b[c]) &&
                std::abs(a[c] - b[c]) <= 2.0e-10 * std::max({1.0, std::abs(a[c]), std::abs(b[c])}), message);
    }
    VansTransparencyCaptureWorkload Workload(std::uint32_t width,std::uint32_t height,std::uint32_t count,
        std::optional<VansTransparencyCaptureWindow> region=std::nullopt)
    {
        std::string error;
        const auto r=region.value_or(VansTransparencyCaptureWindow{0u,0u,width,height});
        auto value=VansTransparencyCaptureWorkload::Build(width,height,count ?
            std::vector<VansTransparencyCaptureFootprint>{{r.x,r.y,r.width,r.height,count}} :
            std::vector<VansTransparencyCaptureFootprint>{},error);
        Check(value.has_value(),error.c_str()); return std::move(*value);
    }
    void TestParticleProbeReads()
    {
        for (bool capture : {false,true}) for (bool probes : {false,true}) for (bool sixWay : {false,true})
        {
            VansRenderFeatureFrameFlags flags{};
            flags.usesUnifiedTransparency = capture;
            flags.usesRayTracingGI = probes;
            flags.usesParticleGI = sixWay;
            VansRenderFramePlan plan;
            VansRenderPassCatalog::BuildCompatibilityFramePlan(plan,flags,1u,true);
            for (const auto* name : {VansRenderPassNames::TransparentPostProcess,
                VansRenderPassNames::TransparencyRawCapture,VansRenderPassNames::TransparencyCapture})
            {
                const auto* pass = plan.FindPass(name);
                if (!pass || !pass->enabled) continue;
                const auto reads = std::count_if(pass->reads.begin(),pass->reads.end(),[](const auto& read) {
                    return read.name == "RayTracingGI" && read.usage == VansRenderResourceUsage::SampledRead;
                });
                Check(reads == (probes && sixWay ? 1 : 0), "Particle probe reads must follow frame and material capabilities");
            }
        }
    }
    void TestRawCaptureOrder()
    {
        unsigned combinations=0u;
        for(bool unified:{false,true}) for(bool water:{false,true}) for(bool async:{false,true})
        {
            VansRenderFeatureFrameFlags flags{};
            flags.usesUnifiedTransparency=unified;flags.hasWater=water;
            flags.hasHair=true;flags.hasRainPrecipitation=true;
            VansRenderFramePlan plan;
            VansRenderPassCatalog::BuildCompatibilityFramePlan(plan,flags,1u,async);
            const auto* raw=plan.FindPass(VansRenderPassNames::TransparencyRawCapture);
            const auto* late=plan.FindPass(VansRenderPassNames::TransparencyCapture);
            if(!unified)
            {
                Check(!raw && !late,"Disabled raw/late capture remained in the current frame plan");
                ++combinations;continue;
            }
            Check(raw && late && raw->enabled && late->enabled,
                "Raw capture bypassed the existing render switch");
            const auto has=[](const auto& accesses,const char* name,VansRenderResourceUsage usage)
            { return std::any_of(accesses.begin(),accesses.end(),[&](const auto& a){return a.name==name && a.usage==usage;}); };
            Check(raw->queue==VansRenderQueueClass::Graphics &&
                has(raw->reads,"HairGeometry",VansRenderResourceUsage::SampledRead) &&
                has(raw->reads,"RawOpaqueSceneColor",VansRenderResourceUsage::TransferSrc) &&
                has(raw->writes,"OpaqueSceneColor",VansRenderResourceUsage::TransferDst) &&
                has(raw->reads,"OpaqueSceneColor",VansRenderResourceUsage::SampledRead) &&
                has(raw->writes,"TransparencyRecords",VansRenderResourceUsage::StorageWrite) &&
                has(raw->writes,"TransparencyKeys",VansRenderResourceUsage::StorageWrite) &&
                has(raw->writes,"TransparencyMetadata",VansRenderResourceUsage::StorageWrite),
                "Raw capture does not declare its actual background and complete record producer");
            Check(!std::any_of(raw->reads.begin(),raw->reads.end(),[](const auto& a){return a.name=="HairLighting" || a.name=="HairVisibilityData";}),
                "Raw capture depends on late Hair camera statistics");
            const auto index=[&](const char* name)
            {
                const auto& passes=plan.GetPasses();
                auto i=std::find_if(passes.begin(),passes.end(),[&](const auto& pass){return pass.name==name;});
                Check(i!=passes.end(),"Missing source lifecycle stage");return std::size_t(i-passes.begin());
            };
            Check(index(VansRenderPassNames::HairVisibility)<index(VansRenderPassNames::TransparencyRawCapture) &&
                index(VansRenderPassNames::TransparencyRawCapture)<index(VansRenderPassNames::HairDepthResolve) &&
                index(VansRenderPassNames::SceneMediaBackgroundResolve)<index(VansRenderPassNames::TransparencyRawCapture) &&
                index(VansRenderPassNames::HairLighting)<index(VansRenderPassNames::TransparencyResolve),
                "Glass background capture precedes background completion or final resolve precedes Hair statistics");
            if(water) Check(index(VansRenderPassNames::WaterSceneColorPyramidPrepare)<index(VansRenderPassNames::WaterPreCompute) &&
                index(VansRenderPassNames::WaterCompositePreAtmosphere)<index(VansRenderPassNames::TransparencyRawCapture),
                "Glass captured a background before independent Water completed");
            ++combinations;
        }
        std::cout<<"TRANSPARENCY_RAW_CAPTURE_ORDER_PASS combinations="<<combinations<<'\n';
    }
    void TestTransport()
    {
        const glm::dvec3 background(7.0, 3.0, 0.2);
        const VansTransmissionOperator identity;
        const VansTransmissionOperator optical{{2.0, 0.1, 0.3}, {0.9, 0.25, 0.01}};
        Close(VansApplyTransmission(identity, background), background, "Identity changed background");
        Close(VansApplyTransmission(VansCoveredTransmission(optical, 0.0), background), background,
            "Zero coverage was not identity");
        Close(VansApplyTransmission(VansCoveredTransmission(optical, 1.0), background),
            optical.radiance + optical.transmittance * background, "Coverage was applied twice");
        const VansTransmissionOperator emission{{12.0, 2.0, 1.0}, {1.0, 1.0, 1.0}};
        Close(VansApplyTransmission(emission, background), background + emission.radiance,
            "Additive surface attenuated background");
        const auto vacuum = VansIntegrateConstantMedium(glm::dvec3(0.0), glm::dvec3(0.0), 9.0);
        Check(vacuum.has_value(), "Vacuum integration failed");
        Close(vacuum->transmittance, glm::dvec3(1.0), "Vacuum attenuated background");
        const auto zeroExtinction = VansIntegrateConstantMedium(glm::dvec3(0.3), glm::dvec3(0.0), 7.0);
        Close(zeroExtinction->radiance, glm::dvec3(2.1), "Zero extinction lost source radiance");
        const auto tinyExtinction = VansIntegrateConstantMedium(glm::dvec3(0.3), glm::dvec3(1e-16), 7.0);
        Close(tinyExtinction->radiance, zeroExtinction->radiance, "Small optical depth lost precision");
        Check(!VansIntegrateConstantMedium(glm::dvec3(1.0), glm::dvec3(-1.0), 1.0),
            "Negative extinction accepted");
        Check(!VansIntegrateConstantMedium(glm::dvec3(1.0), glm::dvec3(1.0),
            std::numeric_limits<double>::infinity()), "Infinite medium length accepted");

        std::mt19937 generator(0x7183u);
        std::uniform_real_distribution<double> uniform(0.02, 0.9);
        for (unsigned trial = 0; trial < 1000; ++trial)
        {
            const glm::dvec3 sigma(uniform(generator), uniform(generator), uniform(generator));
            const glm::dvec3 source(uniform(generator), uniform(generator), uniform(generator));
            std::array<double, 4> depths{uniform(generator), 1.0 + uniform(generator),
                2.0 + uniform(generator), 4.0 + uniform(generator)};
            std::array<VansTransmissionOperator, 3> surfaces;
            for (auto& surface : surfaces)
                surface = VansCoveredTransmission(
                    {{4.0 * uniform(generator), uniform(generator), uniform(generator)},
                     {uniform(generator), uniform(generator), uniform(generator)}}, uniform(generator));
            if (trial % 3 == 0) surfaces[1].transmittance = glm::dvec3(1.0);

            auto allMedia = *VansIntegrateConstantMedium(source, sigma, depths.back());
            glm::dvec3 cameraFactored = VansApplyTransmission(allMedia, background);
            glm::dvec3 segmented = background;
            double nextDepth = depths.back();
            for (int layer = 2; layer >= 0; --layer)
            {
                const auto prefix = *VansIntegrateConstantMedium(source, sigma, depths[layer]);
                const auto segment = *VansIntegrateConstantMedium(source, sigma, nextDepth - depths[layer]);
                segmented = VansApplyTransmission(surfaces[layer], VansApplyTransmission(segment, segmented));
                cameraFactored = VansApplyTransmission(
                    VansSurfaceInCameraSpace(surfaces[layer], prefix, 0u), cameraFactored);
                nextDepth = depths[layer];
            }
            segmented = VansApplyTransmission(*VansIntegrateConstantMedium(source, sigma, depths[0]), segmented);
            Close(segmented, cameraFactored, "Prefix and segmented media differ for colored/additive layers");

            const auto prefixA = *VansIntegrateConstantMedium(source, sigma, depths[0]);
            const auto prefixB = *VansIntegrateConstantMedium(source, sigma, depths[3]);
            const auto extracted = VansExtractMediaSegment(prefixA.radiance, sigma * depths[0],
                prefixB.radiance, sigma * depths[3]);
            Check(extracted.status == VansMediaSegmentStatus::Valid, "Valid cumulative interval rejected");
            const auto direct = *VansIntegrateConstantMedium(source, sigma, depths[3] - depths[0]);
            Close(extracted.transport.radiance, direct.radiance, "Cumulative scattering extraction differs");
            Close(extracted.transport.transmittance, direct.transmittance, "Cumulative extinction extraction differs");
            Close(VansComposeTransmission(prefixA, extracted.transport).radiance, prefixB.radiance,
                "Split media did not recompose");
        }
        Check(VansExtractMediaSegment(glm::dvec3(1.0), glm::dvec3(20.0),
            glm::dvec3(1.0), glm::dvec3(21.0)).status == VansMediaSegmentStatus::RequiresLocalIntegration,
            "Opaque prefix silently used an epsilon inverse");
        Check(VansExtractMediaSegment(glm::dvec3(2.0), glm::dvec3(0.5),
            glm::dvec3(1.0), glm::dvec3(0.6)).status == VansMediaSegmentStatus::InvalidCumulativeInput,
            "Non-monotonic cumulative scattering accepted");
        Check(VansExtractMediaSegment(glm::dvec3(1.0), glm::dvec3(0.5),
            glm::dvec3(2.0), glm::dvec3(0.4)).status == VansMediaSegmentStatus::InvalidCumulativeInput,
            "Reversed cumulative optical depth accepted");
    }

    void TestArtisticBlendMedia()
    {
        std::mt19937 random(0x5417u);
        std::uniform_real_distribution<double> unit(0.01, 0.99);
        for (unsigned trial = 0; trial < 1000; ++trial)
        {
            const auto alpha = unit(random);
            const glm::dvec3 color(12.0*unit(random), unit(random)-0.5, 3.0*unit(random));
            const glm::dvec3 background(4.0*unit(random), 3.0*unit(random), unit(random));
            const VansTransmissionOperator prefix{{unit(random), unit(random), unit(random)},
                {unit(random), unit(random), unit(random)}};
            const double alphaFactors[]{1.0, 0.0, 0.5, -1.0};
            for (unsigned mode = 0; mode < 4; ++mode)
            {
                const auto blendAlpha = alphaFactors[mode]*alpha;
                const VansTransmissionOperator blend{color*alpha, glm::dvec3(1.0-blendAlpha)};
                const auto flags = VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND |
                    (mode ? VANS_TRANSPARENCY_FLAG_ATTENUATION_ONLY : 0u);
                // Independent reference: current fragment output + current Vulkan blend factors.
                const auto fragmentColor = mode ? prefix.transmittance*color*alpha :
                    (prefix.transmittance*color+prefix.radiance)*alpha;
                const auto expected = fragmentColor + (1.0-blendAlpha)*background;
                Close(VansApplyTransmission(VansSurfaceInCameraSpace(blend, prefix, flags), background), expected,
                    "Artist blend changed its existing fog or gain behavior");
                if (mode == 3) Check(!VansIsValidTransmission(blend), "A gain blend was mislabeled as physical transmission");
            }
        }
        std::cout << "TRANSPARENCY_ARTISTIC_BLEND_CONTRACT_PASS trials=1000 modes=4 physicalMediaDomainPreserved=1\n";
    }



    void TestRainSourceBudget()
    {
        constexpr std::uint64_t range=128ull<<20u;
        std::string error;
        for(const auto sources:{1u,VANS_TRANSPARENCY_RAIN_KERNEL_SOURCES})
        for(const auto extent:std::array<std::array<std::uint32_t,2>,2>{{{{320u,180u}},{{3840u,2160u}}}})
        {
            const auto width=extent[0],height=extent[1];
            const auto budget=width==320u ? 64ull<<20u : 512ull<<20u;
            const auto workload=VansTransparencyCaptureWorkload::Build(width,height,{{0u,0u,width,height,4u}},error,false,false,sources);
            Check(workload.has_value(),"Rain workload was not published");
            const auto request = VansChooseBoundedTransparencyWorkspace(*workload, 2u, range, budget, error);
            Check(request.has_value(), "Rain source budget did not admit a bounded workspace");
            const auto layout = VansBuildTransparencyCaptureLayout(width, height, request->activeTileCapacity,
                request->protectedRecordCapacity, 2u, range, budget, error, false, request->queries,
                request->residentQueries);
            Check(layout && layout->workspaceBytes <= budget && layout->keyBytes <= range && layout->metadataBytes <= range,
                "Rain source cache was excluded from all-slot or individual-buffer accounting");
            Check(layout->rainStreakKeyOffset*8u==layout->frontKeyBytes+layout->protectedKeyBytes &&
                layout->rainStreakKeyBytes==std::uint64_t(width)*height*16u,"Rain source keys overlap world selection");
            Check(layout->rainInverseNodeCapacity==layout->activePixelCapacity*sources &&
                layout->rainScratchWordCount>=layout->rainInverseNodeCapacity*3u,
                "Rain pressure queries lost complete inverse-kernel support");
        }
        const VansTransparencyQueryCapacity rainCloud{0u,0u,true,65u};
        const auto combined=VansBuildTransparencyCaptureLayout(320u,180u,1u,0u,2u,range,64ull<<20u,error,true,rainCloud);
        Check(combined && combined->mediaStatusOffsetWords+1u==combined->metadataBytes/4u &&
            combined->mediaStatusOffsetWords*4u>=combined->captureMetadataBytes,
            "Rain source allocation moved or cleared the persistent Cloud error status");
        const auto empty=VansTransparencyCaptureWorkload::Build(320u,180u,{},error,false,false,65u);
        Check(empty && !empty->HasRasterCoverage() &&
            VansChooseBoundedTransparencyWorkspace(*empty, 2u, range, 64ull << 20u, error),
            "Rain-only workspace depended on visible world surfaces");
        Check(!VansChooseBoundedTransparencyWorkspace(*empty, 2u, range, 1ull << 20u, error),
            "Insufficient source budget silently omitted Rain");
        std::cout<<"TRANSPARENCY_RAIN_SOURCE_BUDGET_PASS extents=320x180,3840x2160 kernels=1,65 physicalPools=3\n";
    }

    void TestFilteredRainTransport()
    {
        struct Event { VansTransparencyDepthKey key; VansTransmissionOperator op; };
        std::mt19937 random(0x7a81u);
        std::uniform_real_distribution<double> unit(0.01,0.99);
        unsigned covarianceCases=0;
        for(unsigned trial=0;trial<1000u;++trial)
        {
            std::vector<Event> worlds;
            for(unsigned i=0;i<1u+trial%37u;++i)
                worlds.push_back({*VansMakeTransparencyDepthKey(static_cast<float>(unit(random)),i),
                    {{unit(random)-0.2,unit(random),unit(random)},
                     {0.5+0.6*unit(random),0.5+0.6*unit(random),0.5+0.6*unit(random)}}});
            std::sort(worlds.begin(),worlds.end(),[](const auto& a,const auto& b){return a.key<b.key;});
            const unsigned samples=trial%17u==0u ? 1u : 65u;
            std::vector<glm::dvec3> prefixC(worlds.size(),glm::dvec3(0));
            std::vector<double> prefixT(worlds.size(),0.0);
            glm::dvec3 baseline(0),direct(0),meanC(0),meanB(0);double meanT=0.0;
            for(unsigned q=0;q<samples;++q)
            {
                const double weight=1.0/samples;
                const glm::dvec3 background(unit(random),unit(random),unit(random));
                const bool rain=trial%13u!=0u;
                const auto streakKey=*VansMakeTransparencyDepthKey(static_cast<float>(unit(random)),0x80000000u);
                const double transmission=rain ? 1.0-0.75*unit(random) : 1.0;
                const glm::dvec3 streak=rain ? glm::dvec3(unit(random),unit(random),unit(random)) : glm::dvec3(0);
                std::vector<Event> sources{{streakKey,{streak,glm::dvec3(1)}}};
                for(unsigned j=0;j<3u;++j)
                    sources.push_back({*VansMakeTransparencyDepthKey(static_cast<float>(unit(random)),0x80000001u+j),
                        {rain?glm::dvec3(unit(random),unit(random),unit(random)):glm::dvec3(0),glm::dvec3(1)}});
                glm::dvec3 sourceC(0),worldT(1),sample(0);
                for(const auto& source:sources) sourceC+=source.op.radiance;
                baseline+=weight*(sourceC+transmission*background);
                meanC+=weight*sourceC;meanB+=weight*background;meanT+=weight*transmission;
                for(std::size_t i=0;i<worlds.size();++i)
                {
                    const auto& world=worlds[i];
                    const double visibility=streakKey<world.key ? transmission : 1.0;
                    sample+=worldT*world.op.radiance*visibility;
                    worldT*=world.op.transmittance;
                    prefixT[i]+=weight*visibility;
                    for(const auto& source:sources) if(source.key<world.key) prefixC[i]+=weight*source.op.radiance;
                }
                sample+=worldT*transmission*background;
                for(const auto& source:sources)
                {
                    glm::dvec3 visibility(1);
                    for(const auto& world:worlds) if(world.key<source.key) visibility*=world.op.transmittance;
                    sample+=visibility*source.op.radiance;
                }
                direct+=weight*sample;
            }
            auto factored=baseline;
            for(std::size_t i=worlds.size();i-->0;)
            {
                const auto& op=worlds[i].op;
                factored=op.radiance*prefixT[i]+(glm::dvec3(1)-op.transmittance)*prefixC[i]+op.transmittance*factored;
            }
            Close(factored,direct,"Filtered Rain prefix changed joint source/background or world visibility");
            covarianceCases+=glm::length(baseline-(meanC+meanT*meanB))>1e-5;
        }
        Check(covarianceCases>800u,"Rain correlation test did not exercise independent-filter counterexamples");
        std::cout<<"TRANSPARENCY_FILTERED_RAIN_CONTRACT_PASS trials=1000 kernelSources=1..65 worldLayers=1..37 covarianceCases="<<covarianceCases<<"\n";
    }

    void TestRenderConfiguration()
    {
        Vans::VansProjectSettings project;
        project.SetDefaults();
        Check(!project.GetRenderRuntimeConfig().transparency.enabled, "Transparency changed the default render strategy");
        auto encoded = Vans::VansProjectSettingsJsonCodec::EncodeRenderSettings(project.BuildRenderSettingsData());
        Check(encoded.at("schemaVersion") == 2, "Transparency introduced a persistent schema generation");
        encoded["transparency"] = {{"enabled", true}, {"captureBudgetMiB", 64u}};
        Vans::VansProjectRenderSettingsData decoded;
        std::vector<std::string> warnings;
        std::string error;
        Check(Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(encoded, decoded, warnings, error) &&
            project.ApplyRenderSettingsData(decoded, error), "Transparency render settings round trip failed");
        Check(project.GetRenderRuntimeConfig().transparency.enabled && project.GetRenderRuntimeConfig().transparency.captureBudgetMiB == 64u,
            "Typed project settings did not reach the renderer-owned configuration");
        const auto saved = Vans::VansProjectSettingsJsonCodec::EncodeRenderSettings(project.BuildRenderSettingsData());
        Check(saved.at("transparency") == encoded.at("transparency"), "Current transparency settings were not preserved by serialization");
        for (const auto& value : std::vector<nlohmann::json>{0, -1, 1.5, "64", std::uint64_t(UINT32_MAX)+1u})
        {
            auto invalid = encoded; invalid["transparency"]["captureBudgetMiB"] = value;
            Check(!Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(invalid, decoded, warnings, error), "Invalid transparency budget was accepted");
        }
        auto invalidSettings = project.BuildRenderSettingsData();
        invalidSettings.transparencySettings = {false, 0u};
        Check(!project.ApplyRenderSettingsData(invalidSettings, error) && project.GetTransparencySettings().enabled &&
            project.GetTransparencySettings().captureBudgetMiB == 64u, "Rejected settings changed the published configuration");
        encoded.erase("transparency");
        Check(Vans::VansProjectSettingsJsonCodec::DecodeRenderSettings(encoded, decoded, warnings, error) &&
            !decoded.transparencySettings.enabled, "An omitted optional feature changed existing project rendering");
    }

    void TestParticleUploadSync()
    {
        VansRenderFramePlan frame;
        frame.Begin(7u);
        VansRenderPassNodeDesc upload;
        upload.name = "ParticleUpload";
        upload.writes = {{"ParticleBuffer", VansRenderResourceUsage::TransferDst}};
        frame.AddPass(upload);
        VansRenderPassNodeDesc capture;
        capture.name = "ParticleCapture";
        capture.reads = {{"ParticleBuffer", VansRenderResourceUsage::VertexInputRead}};
        frame.AddPass(capture);
        upload.name = "NextParticleUpload";
        frame.AddPass(upload);
        const auto compiled = VansRenderGraphCompiler::CompileFramePlan(frame);
        Check(compiled.IsValid(), "Particle upload/capture graph did not compile");
        const auto barriers = VansRenderGraphBarrierPlanner::BuildBarrierPlan(compiled);
        const auto sync = VansRenderGraphVulkanSyncMapper::BuildSyncPlan(barriers);
        bool sawRead = false, sawReuse = false;
        for (const auto& edge : sync.dependencies)
        {
            if (edge.dependency.type == VansRenderDependencyType::ReadAfterWrite &&
                edge.dependency.srcPassIndex == 0u && edge.dependency.dstPassIndex == 1u)
            {
                Check(edge.srcStageMask == VK_PIPELINE_STAGE_TRANSFER_BIT &&
                    edge.srcAccessMask == VK_ACCESS_TRANSFER_WRITE_BIT &&
                    edge.dstStageMask == VK_PIPELINE_STAGE_VERTEX_INPUT_BIT &&
                    edge.dstAccessMask == (VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT) &&
                    !edge.imageLayoutTransition && !edge.queueOwnershipTransfer,
                    "Particle upload was not visible to vertex/index fetch");
                sawRead = true;
            }
            if (edge.dependency.type == VansRenderDependencyType::WriteAfterRead &&
                edge.dependency.srcPassIndex == 1u && edge.dependency.dstPassIndex == 2u)
            {
                Check(edge.srcStageMask == VK_PIPELINE_STAGE_VERTEX_INPUT_BIT &&
                    edge.dstStageMask == VK_PIPELINE_STAGE_TRANSFER_BIT &&
                    edge.dstAccessMask == VK_ACCESS_TRANSFER_WRITE_BIT && !edge.imageLayoutTransition,
                    "Particle buffer reuse did not wait for capture vertex/index fetch");
                sawReuse = true;
            }
        }
        Check(sawRead && sawReuse, "Particle upload/capture lifetime dependency was omitted");
        Check(VansRenderGraphVulkanSyncMapper::MapImageUsage(VansRenderResourceUsage::VertexInputRead) == 0u,
            "Vertex input buffer access introduced image usage");
    }

    void TestBoundedWorkspace()
    {
        constexpr std::uint32_t tile = VANS_TRANSPARENCY_TILE_SIZE;
        std::mt19937 random(0x74108u);
        std::string error;
        for (unsigned trial = 0; trial < 200; ++trial)
        {
            const std::uint32_t width = 1u + random() % 97u, height = 1u + random() % 81u;
            const std::uint32_t slots = 1u + random() % 2u;
            const std::uint64_t range = 20000u + random() % 2000000u;
            const std::uint64_t budget = 40000u + random() % 5000000u;
            const auto workload = VansTransparencyCaptureWorkload::Build(width, height,
                {{0u, 0u, width, height, 50u}}, error);
            Check(workload.has_value(), error.c_str());
            std::uint32_t expectedPages = 0u;
            const auto tileCount = ((width + tile - 1u) / tile) * ((height + tile - 1u) / tile);
            for (std::uint32_t pages = 1u; pages <= tileCount; ++pages)
                if (VansBuildTransparencyCaptureLayout(width, height, pages, pages * tile * tile,
                    slots, range, budget, error))
                    expectedPages = pages;

            const auto request = VansChooseBoundedTransparencyWorkspace(*workload, slots, range, budget, error);
            Check(request.has_value() == (expectedPages != 0u), "Bounded workspace feasibility differs from exhaustive allocation");
            if (request)
                Check(error.empty() && request->activeTileCapacity == expectedPages &&
                    request->protectedRecordCapacity == expectedPages * tile * tile,
                    "Bounded workspace did not reserve the maximum balanced tile count");
        }
    }

    bool ReferenceProjectionBeforeConsolidation(
	const VansRenderBounds& bounds,
	const glm::mat4& view,
	const glm::mat4& projection,
	const glm::vec2& viewportSize,
	float nearPlane,
	VansProjectedBounds& projected)
{
	projected = {};
	if (!bounds.IsValid() || viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
		return false;

	glm::vec2 uvMin(1.0f);
	glm::vec2 uvMax(0.0f);
	float nearestDepth = std::numeric_limits<float>::max();
	bool hasProjectedCorner = false;

	for (const glm::vec3& corner : bounds.corners)
	{
		const glm::vec4 viewPos = view * glm::vec4(corner, 1.0f);
		const float linearDepth = -viewPos.z;
		if (linearDepth <= std::max(nearPlane, 0.001f))
			return false;

		const glm::vec4 clip = projection * viewPos;
		if (clip.w <= 0.0001f)
			return false;

		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		const glm::vec2 uv(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
		uvMin = glm::min(uvMin, uv);
		uvMax = glm::max(uvMax, uv);
		nearestDepth = std::min(nearestDepth, linearDepth);
		hasProjectedCorner = true;
	}

	if (!hasProjectedCorner)
		return false;
	if (uvMax.x < 0.0f || uvMin.x > 1.0f || uvMax.y < 0.0f || uvMin.y > 1.0f)
		return false;

	projected.uvMin = glm::clamp(uvMin, glm::vec2(0.0f), glm::vec2(1.0f));
	projected.uvMax = glm::clamp(uvMax, glm::vec2(0.0f), glm::vec2(1.0f));
	projected.nearestLinearDepth = nearestDepth;
	projected.valid = projected.uvMax.x >= projected.uvMin.x && projected.uvMax.y >= projected.uvMin.y;
	return projected.valid;
}

    void TestProjectionEquivalence()
    {
        std::mt19937 random(0x5a371u);
        std::uniform_real_distribution<float> value(-1.0f, 1.0f);
        for (int trial = 0; trial < 4000; ++trial)
        {
            const auto model = glm::translate(glm::mat4(1.0f),
                glm::vec3(value(random) * 20.0f, value(random) * 12.0f, -0.2f - std::abs(value(random)) * 100.0f)) *
                glm::rotate(glm::mat4(1.0f), value(random) * 3.0f, glm::normalize(glm::vec3(1.0f, 2.0f, 0.3f)));
            const auto bounds = MakeRenderBoundsFromLocalAABB(glm::vec3(-0.5f), glm::vec3(0.5f), model);
            const auto view = glm::rotate(glm::mat4(1.0f), value(random) * 0.2f, glm::vec3(0.0f, 1.0f, 0.0f));
            const auto projection = glm::perspective(glm::radians(40.0f + std::abs(value(random)) * 60.0f),
                0.5f + std::abs(value(random)) * 2.0f, 0.1f, 1000.0f);
            VansProjectedBounds expected, actual;
            const auto oldValid = ReferenceProjectionBeforeConsolidation(bounds, view, projection, glm::vec2(1920,1080), 0.1f, expected);
            const auto newValid = ProjectRenderBoundsToScreen(bounds, view, projection, glm::vec2(1920,1080), 0.1f, actual);
            Check(oldValid == newValid, "Projection validity changed");
            Check(expected.valid == actual.valid && expected.uvMin == actual.uvMin && expected.uvMax == actual.uvMax &&
                expected.nearestLinearDepth == actual.nearestLinearDepth, "Projected bounds changed");
        }
        auto bounds = MakeRenderBoundsFromLocalAABB(glm::vec3(-0.5f), glm::vec3(0.5f),
            glm::translate(glm::mat4(1.0f),glm::vec3(0,0,-10)));
        VansProjectedBounds projected;
        auto view = glm::mat4(1.0f);
        view[2][2] = std::numeric_limits<float>::max();
        Check(!ProjectRenderBoundsToScreen(bounds, view, glm::mat4(1.0f),glm::vec2(640,360),0.1f,projected),
            "Overflowing view projection accepted");
        bounds.corners[0].x = std::numeric_limits<float>::quiet_NaN();
        Check(!ProjectRenderBoundsToScreen(bounds,glm::mat4(1.0f),glm::mat4(1.0f),glm::vec2(640,360),0.1f,projected),
            "Non-finite world corner accepted");
        std::cout << "TRANSPARENCY_PROJECTION_EQUIVALENCE_PASS trials=4000\n";
    }

    void TestRasterSkinningBounds()
    {
        std::mt19937 random(0x52ad1u);
        std::uniform_real_distribution<float> unit(-1.0f,1.0f),positive(.01f,1.0f);
        unsigned checked=0;
        for(unsigned trial=0;trial<4096;++trial)
        {
            std::vector<glm::mat4> bones;
            for(unsigned bone=0;bone<4;++bone)
            {
                auto matrix=glm::translate(glm::mat4(1),glm::vec3(unit(random),unit(random),unit(random))*10.0f);
                matrix=glm::rotate(matrix,unit(random)*3.0f,glm::normalize(glm::vec3(1,2,3)));
                matrix=glm::scale(matrix,glm::vec3(unit(random),unit(random),unit(random))*2.0f);
                matrix[1][0]+=.2f;
                matrix*=bone%2 ? std::nextafter(1.0f,0.0f) : .75f+positive(random);
                bones.push_back(matrix);
            }
            glm::vec4 weights(positive(random),positive(random),positive(random),positive(random));
            const double sum=double(weights.x)+weights.y+weights.z+weights.w;
            const auto support=VansRasterSkinningBounds::Build(bones,sum,sum);
            Check(support.has_value(),"Valid affine skinning was not bounded");
            const glm::vec3 center(unit(random)*10,unit(random)*10,unit(random)*10),extent(.5f,.7f,.3f);
            const bool half=trial%2;
            const auto bound=support->Deform({center-extent,center+extent,4u},half);
            Check(bound && bound->primitiveCount==4u,"Skin bound lost primitive identities");
            for(unsigned vertex=0;vertex<16;++vertex)
            {
                auto position=center+extent*glm::vec3(unit(random),unit(random),unit(random));
                if(half)
                    for(int axis=0;axis<3;++axis) position[axis]=glm::unpackHalf1x16(glm::packHalf1x16(position[axis]));
                glm::mat4 matrix(0);
                for(unsigned bone=0;bone<4;++bone) matrix+=weights[bone]*bones[bone];
                const auto deformed=matrix*glm::vec4(position,1.0f);
                const auto actual=glm::vec3(deformed)/deformed.w;
                Check(glm::all(glm::greaterThanEqual(actual,bound->minimum)) && glm::all(glm::lessThanEqual(actual,bound->maximum)),
                    "Actual float skinning escaped its conservative local bound");++checked;
            }
        }
        const std::vector<glm::mat4> identity{glm::mat4(1)};
        Check(!VansRasterSkinningBounds::Build({},1,1) && !VansRasterSkinningBounds::Build(identity,0,1) &&
            !VansRasterSkinningBounds::Build(identity,-1,1) && !VansRasterSkinningBounds::Build(identity,2,1),"Invalid weight support supplied a proof");
        auto invalid=identity;invalid[0][0][3]=.1f;
        Check(!VansRasterSkinningBounds::Build(invalid,1,1),"Projective bone supplied an affine proof");
        invalid=identity;invalid[0][0][0]=std::numeric_limits<float>::infinity();
        Check(!VansRasterSkinningBounds::Build(invalid,1,1),"Infinite bone supplied a proof");
        invalid=identity;invalid[0][0][0]=std::numeric_limits<float>::min()*.5f;
        Check(!VansRasterSkinningBounds::Build(invalid,1,1),"Subnormal bone supplied a proof");
        const auto support=VansRasterSkinningBounds::Build(identity,1,1);
        Check(!support->Deform({glm::vec3(-70000),glm::vec3(70000),1u},true),"Half overflow supplied a skin proof");
        const auto projection=glm::perspective(glm::radians(60.0f),2.0f,.1f,100.0f);
        const VansRasterPrimitiveCluster cube{glm::vec3(-.5f),glm::vec3(.5f),12u};
        Check(!VansRasterBoundsProjector(glm::mat4(1),glm::mat4(1),projection,64,32,.1f,false).Project(cube),"Near-plane skin control unexpectedly obtained a proof");
        std::cout<<"TRANSPARENCY_SKIN_BOUNDS_PASS trials=4096 actualVertices="<<checked<<" nonUnitWeightSums=1 invalidInputs=unknown\n";
    }

    void TestRasterCoverage()
    {
        VansRenderOBB local;
        local.center = {0.4f, -0.2f, 0.1f}; local.halfExtent = {0.7f, 0.3f, 0.5f}; local.valid = true;
        const auto projection = glm::perspective(glm::radians(63.0f), 1.7f, 0.1f, 100.0f);
        const auto view = glm::mat4(1.0f);
        std::mt19937 random(0x79c2u);
        std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
        unsigned projectedSamples = 0u;
        for (unsigned trial = 0; trial < 400u; ++trial)
        {
            const auto basis = glm::mat3(glm::rotate(glm::mat4(1.0f), unit(random)*3.0f,
                glm::normalize(glm::vec3(2.0f, 1.0f, 4.0f))));
            local.axisX = basis[0]; local.axisY = basis[1]; local.axisZ = basis[2];
            const auto model = glm::translate(glm::mat4(1.0f), glm::vec3(3.0f*unit(random), 2.0f*unit(random), -5.0f-5.0f*std::abs(unit(random)))) *
                glm::rotate(glm::mat4(1.0f), unit(random)*3.0f, glm::normalize(glm::vec3(1.0f, 2.0f, 3.0f))) *
                glm::scale(glm::mat4(1.0f), glm::vec3(trial % 2u ? -1.3f : 1.3f, 0.8f, 1.1f));
            auto jittered = projection;
            jittered[2][0] += unit(random) / 641.0f; jittered[2][1] += unit(random) / 377.0f;
            const auto coverage = VansRasterBoundsProjector(model, view, jittered, 641u, 377u, 0.1f, true).Project(local);
            Check(coverage.has_value(), "Finite static geometry lost its raster bound");
            for (unsigned sample = 0; sample < 100u; ++sample)
            {
                auto position = local.center + local.axisX*local.halfExtent.x*unit(random) +
                    local.axisY*local.halfExtent.y*unit(random) + local.axisZ*local.halfExtent.z*unit(random);
                for (int c = 0; c < 3; ++c) position[c] = glm::unpackHalf1x16(glm::packHalf1x16(position[c]));
                const auto clip = jittered * view * model * glm::vec4(position, 1.0f);
                const auto ndc = glm::vec3(clip) / clip.w;
                const double x = (double(ndc.x)*0.5+0.5)*641.0, y = (0.5-double(ndc.y)*0.5)*377.0;
                if (x < 0.0 || x >= 641.0 || y < 0.0 || y >= 377.0) continue;
                Check(x >= coverage->x && x < coverage->x + coverage->width &&
                    y >= coverage->y && y < coverage->y + coverage->height, "Quantized/jittered vertex escaped the raster bound");
                ++projectedSamples;
            }
        }
        // 投影器只拥有当前输入值，不借用随后可能被改写的 Camera/Transform 矩阵。
        auto frozenModel = glm::translate(glm::mat4(1.0f),glm::vec3(0.0f,0.0f,-8.0f));
        const VansRasterBoundsProjector frozen(frozenModel,view,projection,641u,377u,0.1f,true);
        const auto original = frozen.Project(local);
        Check(original.has_value(),"Frozen projection has no proof");
        frozenModel[0][0] = std::numeric_limits<float>::quiet_NaN();
        const auto reused = frozen.Project(local);
        Check(reused && reused->x==original->x && reused->y==original->y &&
            reused->width==original->width && reused->height==original->height,
            "Projection snapshot borrowed mutable input matrices");
        const auto above = VansRasterBoundsProjector(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.0f, -8.0f)), view, projection, 641u, 377u, 0.1f, false).Project(local);
        Check(above && above->y + above->height < 188u, "Coverage used the wrong viewport Y convention");
        Check(!VansRasterBoundsProjector(glm::mat4(1.0f), view, projection, 641u, 377u, 0.1f, true).Project(local),
            "Near-plane intersection was mistaken for bounded coverage");
        auto invalid = view; invalid[1][0] = std::numeric_limits<float>::quiet_NaN();
        Check(!VansRasterBoundsProjector(view, invalid, projection, 641u, 377u, 0.1f, false).Project(local),
            "Nonfinite camera supplied a coverage proof");
        auto projective = view; projective[0][3] = 0.1f;
        Check(!VansRasterBoundsProjector(projective, view, projection, 641u, 377u, 0.1f, false).Project(local),
            "Projective model supplied an affine coverage proof");
        const VansRasterBoundsProjector clusterProjector(glm::translate(view,glm::vec3(0,0,-8)),view,projection,641u,377u,.1f,true);
        Check(!clusterProjector.Project(VansRasterPrimitiveCluster{{1,1,1},{-1,-1,-1},1u}),
            "Inverted cluster supplied a projection proof");
        auto overflow=view;overflow[0][0]=std::numeric_limits<float>::max();overflow[3][0]=std::numeric_limits<float>::max();
        Check(!VansRasterBoundsProjector(overflow,view,projection,641u,377u,.1f,false).Project(local),
            "Potential float overflow supplied a projection proof");

        std::string error;
        const VansTransparencyCaptureWindow region{144u, 80u, 32u, 32u};
        VansRenderOBB cube;cube.center=glm::vec3(0);cube.halfExtent=glm::vec3(.5f);cube.valid=true;
        for(const auto size:{1u,2u,3u,641u,UINT32_MAX})
        {
            const auto rectangle=VansRasterBoundsProjector(glm::translate(view,glm::vec3(0,0,-8)),view,projection,size,size,.1f,false).Project(cube);
            Check(rectangle && rectangle->width && rectangle->height &&
                std::uint64_t(rectangle->x)+rectangle->width<=size && std::uint64_t(rectangle->y)+rectangle->height<=size &&
                double(rectangle->x)<=double(size)*.5 && double(rectangle->x)+rectangle->width>double(size)*.5 &&
                double(rectangle->y)<=double(size)*.5 && double(rectangle->y)+rectangle->height>double(size)*.5,
                "Outward projection rounding lost the center or overflowed a viewport edge");
        }
        for(const auto translation:std::array<glm::vec3,7>{{{100,0,-5},{-100,0,-5},{0,100,-5},
            {0,-100,-5},{0,0,5},{0,0,-200},{0,0,-.02f}}})
        {
            auto bound=cube;
            if(translation.z==-.02f) bound.halfExtent=glm::vec3(.001f);
            const auto empty=VansRasterBoundsProjector(glm::translate(view,translation),view,projection,
                641u,377u,.1f,true).Project(bound);
            Check(empty && !empty->x && !empty->y && !empty->width && !empty->height,
                ("Fully clipped geometry still consumed full-view raster capacity at "+std::to_string(translation.x)+","+
                    std::to_string(translation.y)+","+std::to_string(translation.z)).c_str());
        }
        const auto invisible=VansTransparencyCaptureWorkload::Build(320u,180u,{{0,0,0,0,900000u,true}},error);
        Check(invisible && invisible->PrimitiveCount()==900000u && !invisible->HasRasterCoverage() &&
            !invisible->RequiresRadianceQueries() && !invisible->MaximumPixelPrimitiveCount() &&
            !invisible->RecordCountUpperBound(),"Clipped workload lost identities or retained capacity");
        const auto mixed=VansTransparencyCaptureWorkload::Build(320u,180u,
            {{0,0,0,0,900000u,true},{144,80,32,32,3u}},error);
        const auto changed=VansTransparencyCaptureWorkload::Build(320u,180u,
            {{0,0,0,0,800000u,true},{144,80,32,32,3u}},error,false,false,0u);
        Check(mixed && changed && mixed->PrimitiveCount()==900003u && changed->PrimitiveCount()==800003u &&
            !(*mixed==*changed) && mixed->MaximumPixelPrimitiveCount()==3u && mixed->Footprints().size()==1u &&
            !mixed->RequiresRadianceQueries(),"Clipped primitive count escaped workload cache invalidation");
        const auto rain=VansTransparencyCaptureWorkload::Build(320u,180u,{{0,0,0,0,900000u}},error,false,false,1u);
        Check(rain && !rain->HasRasterCoverage() && rain->QueryCapacity().rainKernelSources == 1u,
            "Clipped surfaces removed independent Rain background work");
        for(const auto invalid:std::array<VansTransparencyCaptureFootprint,4>{{
            {0,0,0,1,1},{0,0,1,0,1},{1,0,0,0,1},{0,1,0,0,1}}})
            Check(!VansTransparencyCaptureWorkload::Build(320u,180u,{invalid},error),
                "Malformed empty coverage was accepted as a clipping proof");
        const auto cropped = Workload(320u, 180u, 73u, region).Coverage();
        Check(cropped.x == region.x && cropped.y == region.y &&
            cropped.width == region.width && cropped.height == region.height,
            "Proven geometry crop changed the capture scissor");
        Check(!VansTransparencyCaptureWorkload::Build(320u,180u,{{304u,80u,UINT32_MAX,32u,73u}},error),
            "Overflowing coverage was accepted");
        std::cout << "TRANSPARENCY_RASTER_COVERAGE_PASS quantizedSamples=" << projectedSamples <<
             " jitteredTrials=400 negativeScale=1 nearPlaneUnproved=1 cropScissor=1\n";
    }

    void TestLocalWorkload()
    {
        std::mt19937 random(0x86c4u);
        std::string error;
        // 复用只能省去相同输入的派生计算；每个影响容量的输入变化必须与冷构建完全一致。
        const std::vector<VansTransparencyCaptureFootprint> reuseInputs{{0u,0u,16u,16u,9u,true},{32u,16u,16u,16u,4u}};
        const auto previous = VansTransparencyCaptureWorkload::Build(64u,48u,reuseInputs,error,true,true,1u);
        Check(previous.has_value(),error.c_str());
        const auto checkReuse = [&](std::uint32_t width, std::uint32_t height,
            std::vector<VansTransparencyCaptureFootprint> inputs, bool media, bool hair, std::uint32_t rain)
        {
            const auto cold = VansTransparencyCaptureWorkload::Build(width,height,inputs,error,media,hair,rain);
            const auto reused = VansTransparencyCaptureWorkload::Build(width,height,std::move(inputs),error,media,hair,rain);
            Check(cold.has_value()==reused.has_value(),"Reused workload changed admission/rejection");
            if (!cold) return;
            Check(*cold==*reused && cold->MaximumPixelPrimitiveCount()==reused->MaximumPixelPrimitiveCount() &&
                cold->RecordCountUpperBound()==reused->RecordCountUpperBound() &&
                cold->ProtectedRecordCountUpperBound()==reused->ProtectedRecordCountUpperBound() &&
                cold->SuffixPages()==reused->SuffixPages(),"Reused workload retained stale derived coverage");
            const auto coldRequest = VansChooseBoundedTransparencyWorkspace(*cold, 2u, UINT32_MAX, 3u << 20u, error);
            const auto reusedRequest = VansChooseBoundedTransparencyWorkspace(*reused, 2u, UINT32_MAX, 3u << 20u, error);
            Check(coldRequest == reusedRequest, "Reused workload changed its bounded physical reservation");
        };
        checkReuse(64u,48u,reuseInputs,true,true,1u);
        checkReuse(80u,64u,reuseInputs,true,true,1u);
        checkReuse(64u,48u,reuseInputs,false,false,1u);
        checkReuse(64u,48u,reuseInputs,true,false,1u);
        checkReuse(64u,48u,reuseInputs,true,true,0u);
        checkReuse(64u,48u,reuseInputs,true,true,VANS_TRANSPARENCY_RAIN_KERNEL_SOURCES);
        checkReuse(64u,48u,{},true,true,1u);
        checkReuse(0u,48u,reuseInputs,true,true,1u);
        for (unsigned field=0u;field<6u;++field)
        {
            auto changed=reuseInputs;
            if (field==0u) ++changed[0].x;
            if (field==1u) ++changed[0].y;
            if (field==2u) --changed[0].width;
            if (field==3u) --changed[0].height;
            if (field==4u) ++changed[0].primitiveCount;
            if (field==5u) changed[0].radianceQueries=false;
            checkReuse(64u,48u,std::move(changed),true,true,1u);
        }
        for (unsigned trial=0; trial<200u; ++trial)
        {
            std::vector<VansTransparencyCaptureFootprint> inputs;
            for (unsigned i=0; i<20u; ++i)
            {
                const auto x=static_cast<std::uint32_t>(random()%64u),y=static_cast<std::uint32_t>(random()%48u);
                inputs.push_back({x,y,1u+static_cast<std::uint32_t>(random()%(64u-x)),
                    1u+static_cast<std::uint32_t>(random()%(48u-y)),1u+static_cast<std::uint32_t>(random()%37u),trial%2u && i%3u==0u});
            }
            const auto workload=VansTransparencyCaptureWorkload::Build(64u,48u,inputs,error);
            Check(workload.has_value(),error.c_str());
            Check(workload->Footprints()==inputs,"Pixel coverage was expanded into tile-wide primitive overlap");
            std::vector<unsigned> reference(64u*48u),glassReference(reference.size()),frontLower(reference.size());
            for (const auto& f : workload->Footprints())
                for (unsigned y=f.y; y<f.y+f.height; ++y) for (unsigned x=f.x; x<f.x+f.width; ++x)
                {
                    reference[y*64u+x]+=f.primitiveCount;
                    if (f.radianceQueries) glassReference[y*64u+x]+=f.primitiveCount;
                    frontLower[y*64u+x]=std::max(frontLower[y*64u+x],std::min(3u,f.primitiveCount));
                }
            Check(workload->MaximumPixelPrimitiveCount()==*std::max_element(reference.begin(),reference.end()),
                "Compressed workload sweep differs from the pixel oracle");
            Check(workload->QueryCapacity().maximumQueryPrimitives==*std::max_element(glassReference.begin(),glassReference.end()),
                "Glass payload bound differs from the independent pixel oracle");
            std::uint64_t totalRecords=0u,totalProtected=0u,protectedBound=0u;
            for (std::size_t i=0u;i<reference.size();++i)
            { const auto n=reference[i];totalRecords+=n;totalProtected+=n>3u ? n-3u : 0u;protectedBound+=n-frontLower[i]; }
            Check(workload->RecordCountUpperBound()==totalRecords &&
                workload->ProtectedRecordCountUpperBound()==protectedBound &&
                workload->ProtectedRecordCountUpperBound()>=totalProtected &&
                workload->ProtectedRecordCountUpperBound()<=totalRecords,
                "Sparse record integral underestimated the independent per-pixel oracle");
            if (workload->RequiresRadianceQueries())
            {
                std::uint32_t pages=0u;
                for (unsigned y=0u;y<3u;++y) for (unsigned x=0u;x<4u;++x)
                {
                    bool covered=false;
                    for (unsigned py=y*16u;py<(y+1u)*16u;++py) for (unsigned px=x*16u;px<(x+1u)*16u;++px)
                        covered|=reference[py*64u+px]!=0u;
                    const auto expected=covered ? pages++ : VANS_TRANSPARENCY_EMPTY_KEY;
                    Check(workload->SuffixPages()[y*4u+x]==expected,"Sparse suffix page omitted, aliased or reordered a covered tile");
                }
                Check(pages==workload->QueryCapacity().suffixTileCapacity,"Sparse suffix capacity does not cover its pages");
            }
            else Check(workload->SuffixPages().empty(),"Ordinary surfaces acquired a global suffix map");
            for (unsigned query=0u;query<8u;++query)
            {
                const auto first=(trial*43u+query*19u)%workload->PrimitiveCount();
                const auto count=1u+(trial*71u+query*37u)%(workload->PrimitiveCount()-first);
                const auto bounds=workload->PrimitiveCoverage(first,count);
                Check(bounds.has_value(),"Valid primitive identity interval lost its coverage proof");
                std::vector<bool> covered(reference.size());
                std::uint64_t primitive=0u;
                for (const auto& f:inputs)
                {
                    if (primitive<std::uint64_t(first)+count && first<primitive+f.primitiveCount)
                        for (unsigned y=f.y;y<f.y+f.height;++y) for (unsigned x=f.x;x<f.x+f.width;++x)
                            covered[y*64u+x]=true;
                    primitive+=f.primitiveCount;
                }
                unsigned left=64u,top=48u,right=0u,bottom=0u;
                for (unsigned y=0u;y<48u;++y) for (unsigned x=0u;x<64u;++x)
                    if (covered[y*64u+x])
                    { left=std::min(left,x);top=std::min(top,y);right=std::max(right,x+1u);bottom=std::max(bottom,y+1u); }
                Check(right ? bounds->x==left && bounds->y==top && bounds->width==right-left && bounds->height==bottom-top :
                    !bounds->width && !bounds->height,"Primitive coverage differs from the independent token/pixel oracle");
            }
            Check(workload->QueryCapacity().maximumSuffixRecords==(workload->RequiresRadianceQueries()?totalRecords:0u),
                "Complete query capacity differs from the independent per-pixel integral");
        }
        std::vector<VansTransparencyCaptureFootprint> disjoint;
        for (unsigned y=0; y<512u; y+=16u) for (unsigned x=0; x<512u; x+=16u) disjoint.push_back({x,y,16u,16u,2u});
        const auto spread=VansTransparencyCaptureWorkload::Build(512u,512u,std::move(disjoint),error);
        Check(spread && spread->PrimitiveCount() == 2048u && spread->MaximumPixelPrimitiveCount() == 2u,
            "Separated geometry was charged as 2048 layers per pixel");
        Check(!VansTransparencyCaptureWorkload::Build(16u,16u,{{0u,0u,16u,16u,UINT32_MAX},{0u,0u,1u,1u,1u}},error),
            "Global primitive identities wrapped while local bounds fit");
        const auto subTile=VansTransparencyCaptureWorkload::Build(16u,16u,
            {{0u,0u,1u,1u,4u},{15u,15u,1u,1u,4u}},error);
        Check(subTile && subTile->PrimitiveCount() == 8u && subTile->MaximumPixelPrimitiveCount() == 4u &&
            subTile->RecordCountUpperBound() == 8u && subTile->ProtectedRecordCountUpperBound() == 2u,
            "Two disjoint pixels were charged as eight full-tile layers");
        const auto edge=VansTransparencyCaptureWorkload::Build(17u,17u,{{16u,16u,1u,1u,4u}},error);
        Check(edge && edge->RecordCountUpperBound() == 4u && edge->ProtectedRecordCountUpperBound() == 1u,
            "Partial edge tile enlarged its exact source pixels");
        const auto huge=VansTransparencyCaptureWorkload::Build(16u,16u,{{0u,0u,16u,16u,UINT32_MAX}},error);
        Check(huge && huge->RecordCountUpperBound()>UINT32_MAX && huge->ProtectedRecordCountUpperBound()>UINT32_MAX,
            "Capture count bound wrapped instead of retaining the statistics-overflow sentinel");
        const auto identities=VansTransparencyCaptureWorkload::Build(16u,16u,
            {{0u,0u,0u,0u,4u},{2u,3u,4u,5u,2u},{0u,0u,0u,0u,6u}},error);
        Check(identities.has_value(),error.c_str());
        const auto movedIdentities=VansTransparencyCaptureWorkload::Build(16u,16u,
            {{0u,0u,0u,0u,6u},{2u,3u,4u,5u,2u},{0u,0u,0u,0u,4u}},error,false,false,0u);
        Check(identities && movedIdentities && !(*identities==*movedIdentities) &&
            identities->PrimitiveCoverage(4u,2u)->width==4u && !movedIdentities->PrimitiveCoverage(4u,2u)->width &&
            !identities->PrimitiveCoverage(0u,4u)->width && !identities->PrimitiveCoverage(8u,4u)->width &&
            !identities->PrimitiveCoverage(12u,1u) && !identities->PrimitiveCoverage(11u,2u) &&
            !identities->PrimitiveCoverage(0u,0u) && huge->PrimitiveCoverage(UINT32_MAX-1u,1u) &&
            !huge->PrimitiveCoverage(UINT32_MAX-1u,2u),
            "Clipped identities were compressed, reused across token changes, or overflowed their range");
        std::cout << "TRANSPARENCY_PRIMITIVE_COVERAGE_PASS tokenPixelOracles=1600 clippedIdentityReuse=1 rangeBoundary=5\n";
        std::cout << "TRANSPARENCY_LOCAL_WORKLOAD_PASS sweepTrials=200 disjointGlobal=2048 localBound=2\n";
    }

    void TestDenseCaptureCoverage()
    {
        constexpr std::uint32_t width=193u,height=117u,count=10000u,scale=32u;
        std::mt19937 random(0x731A24u);
        std::string error;
        for (unsigned trial=0u;trial<6u;++trial)
        {
            std::vector<VansTransparencyCaptureFootprint> inputs,scaled;
            std::vector<std::uint32_t> records(width*height),glass(width*height),front(width*height);
            for (unsigned i=0u;i<count;++i)
            {
                const auto x=random()%width,y=random()%height;
                const auto w=1u+random()%std::min(9u,width-x),h=1u+random()%std::min(7u,height-y);
                const auto primitives=trial%3u+1u;
                const bool queries=trial>=3u && i%3u==0u;
                inputs.push_back({x,y,w,h,primitives,queries});
                scaled.push_back({x*scale,y*scale,w*scale,h*scale,primitives,queries});
                for (auto py=y;py<y+h;++py) for (auto px=x;px<x+w;++px)
                {
                    const auto pixel=py*width+px;
                    records[pixel]+=primitives;glass[pixel]+=queries ? primitives : 0u;
                    front[pixel]=std::max(front[pixel],std::min(3u,primitives));
                }
            }
            // 放大后的面积超过索引/密集扫描上限，强制使用独立稀疏树。
            const auto dense=VansTransparencyCaptureWorkload::Build(width,height,std::move(inputs),error);
            const auto sparse=VansTransparencyCaptureWorkload::Build(width*scale,height*scale,std::move(scaled),error);
            std::uint64_t total=0u,protectedTotal=0u;
            for (std::size_t i=0u;i<records.size();++i) { total+=records[i];protectedTotal+=records[i]-front[i]; }
            Check(dense && sparse && dense->MaximumPixelPrimitiveCount()==*std::max_element(records.begin(),records.end()) &&
                dense->QueryCapacity().maximumQueryPrimitives==*std::max_element(glass.begin(),glass.end()) &&
                dense->RecordCountUpperBound()==total && dense->ProtectedRecordCountUpperBound()==protectedTotal &&
                sparse->MaximumPixelPrimitiveCount()==dense->MaximumPixelPrimitiveCount() &&
                sparse->QueryCapacity().maximumQueryPrimitives==dense->QueryCapacity().maximumQueryPrimitives &&
                sparse->RecordCountUpperBound()==total*scale*scale &&
                sparse->ProtectedRecordCountUpperBound()==protectedTotal*scale*scale,
                "Dense coverage sweep differs from the independent pixel or sparse-tree oracle");
        }
        std::cout << "TRANSPARENCY_DENSE_COVERAGE_PASS cases=6 primitives=10000 pixelOracle=1 sparseTreeOracle=1\n";
    }

    void TestCompressedCoverageIndex()
    {
        std::string error;
        constexpr std::uint32_t width=321u,height=181u;
        std::vector<VansTransparencyCaptureFootprint> input;
        std::vector<std::uint32_t> density(width*height),front(density.size()),glass(density.size());
        const std::array<std::uint32_t,5> xs{5u,41u,113u,231u,307u},ys{3u,29u,75u,131u,166u};
        for(unsigned i=0u;i<4097u;++i)
        {
            const auto x=xs[i%xs.size()],y=ys[(i/xs.size())%ys.size()],count=1u+i%7u;
            input.push_back({x,y,13u,12u,count,i%3u==0u});
            for(auto py=y;py<y+12u;++py) for(auto px=x;px<x+13u;++px)
            { const auto p=py*width+px;density[p]+=count;front[p]=std::max(front[p],std::min(3u,count));glass[p]+=i%3u==0u ? count : 0u; }
        }
        const auto indexed=VansTransparencyCaptureWorkload::Build(width,height,input,error);
        Check(indexed.has_value(),error.c_str());
        std::uint64_t records=0u,protectedRecords=0u;
        for(std::size_t p=0u;p<density.size();++p){records+=density[p];protectedRecords+=density[p]-front[p];}
        Check(indexed->RecordCountUpperBound()==records && indexed->ProtectedRecordCountUpperBound()==protectedRecords &&
            indexed->MaximumPixelPrimitiveCount()==*std::max_element(density.begin(),density.end()) &&
            indexed->QueryCapacity().maximumQueryPrimitives==*std::max_element(glass.begin(),glass.end()),
            "Compressed unequal cells changed global statistics");
        auto reused=VansTransparencyCaptureWorkload::Build(width,height,input,error,false,false,0u);
        Check(reused && *reused==*indexed,"Immutable indexed statistics changed during exact reuse");
        std::vector<VansTransparencyCaptureFootprint> overflow(4096u,{0u,0u,16u,16u,1048575u,false});
        const auto huge=VansTransparencyCaptureWorkload::Build(16u,16u,std::move(overflow),error);
        Check(huge && huge->MaximumPixelPrimitiveCount()==4096u*1048575u && huge->RecordCountUpperBound()>UINT32_MAX &&
            huge->ProtectedRecordCountUpperBound()>UINT32_MAX,"Compressed integral wrapped the explicit overflow sentinel");
        std::vector<VansTransparencyCaptureFootprint> local{{0u,0u,0u,0u,17u,false}};
        for(unsigned i=0u;i<8193u;++i)
        {
            const auto block=i/256u;
            local.push_back(i%257u==0u ? VansTransparencyCaptureFootprint{0u,0u,0u,0u,1u,false} :
                VansTransparencyCaptureFootprint{(block%8u)*32u+1u,(block/8u)*24u+1u,8u,8u,1u,false});
        }
        const auto spatial=VansTransparencyCaptureWorkload::Build(257u,145u,std::move(local),error);
        for(unsigned i=0u;i<8193u;++i)
        {
            const auto bounds=spatial->PrimitiveCoverage(17u+i,1u);
            Check(bounds && (bounds->width!=0u)==(i%257u!=0u),"Original primitive identity or clipped gap changed");
        }
        Check(!spatial->PrimitiveCoverage(8210u,1u) && !spatial->PrimitiveCoverage(0u,17u)->width,
            "Out-of-range primitive identities or clipped gaps were lost");
        std::cout<<"TRANSPARENCY_COVERAGE_INDEX_PASS unequalCells=1 partialCells=1 overflow=1 pixelVisits=1 immutableReuse=1 originalTokens=8193\n";
    }

    void TestParticleGeometryBounds()
    {
        std::mt19937 random(0x71f4u);
        std::uniform_real_distribution<float> unit(-1.0f,1.0f);
        VansParticleRendererConfig config; config.m_Type=VansParticleRendererType::Billboard;
        unsigned corners=0u;
        for (unsigned trial=0; trial<1200u; ++trial)
        {
            config.m_LightingMode=static_cast<VansParticleLightingMode>(trial%3u);
            config.m_Card.orientation=static_cast<VansParticleCardOrientation>((trial/3u)%3u);
            config.m_Card.pivotY=unit(random)*2.0f; config.m_Card.aspectRatio=0.01f+std::abs(unit(random))*3.0f;
            VansParticleInstanceData instance{};
            instance.m_WorldPosition={unit(random)*2.0f,unit(random)*2.0f,-5.0f}; instance.m_Size=unit(random)*3.0f;
            instance.m_Rotation=unit(random)*3.0f; instance.m_Padding.x=glm::packSnorm2x16(glm::vec2(unit(random),unit(random)));
            const auto view=glm::rotate(glm::mat4(1.0f),unit(random)*2.0f,glm::normalize(glm::vec3(1.0f,2.0f,3.0f))) *
                glm::scale(glm::mat4(1.0f),glm::vec3(1.2f,0.8f,1.1f));
            const auto bounds=VansBuildParticleSurfaceBounds(config,&instance,1u,view);
            Check(bounds.IsValid(),"Finite particle has no geometry envelope");
            glm::vec3 right(view[0][0],view[1][0],view[2][0]),up(view[0][1],view[1][1],view[2][1]);
            if (config.m_LightingMode==VansParticleLightingMode::SixWayLit) { right=glm::normalize(right); up=glm::normalize(up); }
            if (config.m_LightingMode==VansParticleLightingMode::SpriteCard && config.m_Card.orientation!=VansParticleCardOrientation::Camera)
            {
                const auto oct=glm::unpackSnorm2x16(instance.m_Padding.x);
                glm::vec3 normal(oct,1.0f-std::abs(oct.x)-std::abs(oct.y));
                if (normal.z<0.0f)
                { const auto old=normal; normal.x=(1.0f-std::abs(old.y))*(old.x>=0.0f ? 1.0f : -1.0f);
                    normal.y=(1.0f-std::abs(old.x))*(old.y>=0.0f ? 1.0f : -1.0f); }
                normal=glm::normalize(normal);
                if (config.m_Card.orientation==VansParticleCardOrientation::Surface)
                {
                    up=glm::vec3(0,1,0)-normal*normal.y;
                    if (glm::dot(up,up)<0.00001f) up=glm::vec3(0,0,-1)+normal*normal.z;
                    up=glm::normalize(up); right=glm::normalize(glm::cross(up,normal));
                }
                else
                {
                    right=glm::cross(normal,-instance.m_WorldPosition);
                    if (glm::dot(right,right)<0.00001f) right=glm::cross(normal,std::abs(normal.z)<0.9f ? glm::vec3(0,0,1) : glm::vec3(1,0,0));
                    right=glm::normalize(right); up=normal;
                }
            }
            const auto c=std::cos(instance.m_Rotation),s=std::sin(instance.m_Rotation);
            for (unsigned corner=0; corner<4u; ++corner)
            {
                const float x=corner&1u ? 0.5f : -0.5f,y=corner&2u ? 0.5f : -0.5f;
                glm::vec2 local(c*x-s*y,s*x+c*y);
                if (config.m_LightingMode==VansParticleLightingMode::SpriteCard)
                    local.y=(local.y+config.m_Card.pivotY)/std::max(config.m_Card.aspectRatio,0.01f);
                const auto world=instance.m_WorldPosition+instance.m_Size*(right*local.x+up*local.y);
                Check(glm::all(glm::lessThanEqual(glm::abs(world-bounds.center),bounds.halfExtent+glm::vec3(1e-5f))),
                    "Particle pivot/aspect/orientation/rotation escaped its envelope");
                ++corners;
            }
        }
        VansParticleInstanceData invalid{}; invalid.m_Size=std::numeric_limits<float>::infinity();
        Check(!VansBuildParticleSurfaceBounds(config,&invalid,1u,glm::mat4(1.0f)).IsValid(),"Nonfinite particle provided a coverage proof");
        std::cout << "TRANSPARENCY_PARTICLE_BOUNDS_PASS cases=1200 corners=" << corners << " orientations=3 pivotAspect=1 negativeSize=1\n";

        // Dispersed quads must keep their primitive identities without making
        // each instance cover the empty space between every other instance.
        constexpr std::uint32_t width=640u,height=360u;
        const glm::mat4 view(1.0f);
        const auto projection=glm::perspective(glm::radians(60.0f),float(width)/float(height),0.1f,100.0f);
        const VansRasterBoundsProjector projector(glm::mat4(1.0f),view,projection,width,height,0.1f,false);
        config.m_LightingMode=VansParticleLightingMode::UnlitFlipbook;
        std::vector<VansParticleInstanceData> instances(1024u);
        std::vector<VansTransparencyCaptureFootprint> individual;
        for(std::uint32_t i=0;i<instances.size();++i)
        {
            auto& particle=instances[i];
            particle.m_WorldPosition={0.12f*(float(i%32u)-15.5f),0.12f*(float(i/32u)-15.5f),-5.0f};
            particle.m_Size=0.004f;
            const auto pixels=projector.Project(VansBuildParticleSurfaceBounds(config,&particle,1u,view));
            Check(pixels.has_value(),"Dispersed billboard has no conservative projection");
            individual.push_back({pixels->x,pixels->y,pixels->width,pixels->height,2u});
        }
        const auto aggregate=projector.Project(VansBuildParticleSurfaceBounds(config,instances.data(),
            static_cast<std::uint32_t>(instances.size()),view));
        Check(aggregate.has_value(),"Dispersed billboard union has no conservative projection");
        individual.push_back({312u,172u,16u,16u,2u,true});
        std::string error;
        const auto precise=VansTransparencyCaptureWorkload::Build(width,height,std::move(individual),error);
        Check(precise.has_value(),error.c_str());
        const auto united=VansTransparencyCaptureWorkload::Build(width,height,
            {{aggregate->x,aggregate->y,aggregate->width,aggregate->height,2048u},{312u,172u,16u,16u,2u,true}},error);
        Check(united.has_value(),error.c_str());
        Check(precise->PrimitiveCoverage(2048u,2u).has_value() && !precise->PrimitiveCoverage(2050u,1u) &&
            united->RecordCountUpperBound()>precise->RecordCountUpperBound()*32u,
            "Per-instance footprints lost a primitive identity or retained the whole emitter's empty-space bound");
        Check(VansChooseBoundedTransparencyWorkspace(*precise, 2u, UINT32_MAX, 64ull << 20u, error).has_value(), error.c_str());
        std::cout << "TRANSPARENCY_PARTICLE_INSTANCE_COVERAGE_PASS instances=1024 primitives=2050 queryBudgetMiB=64\n";
    }

    void TestCameraParticleCaptureAdmission()
    {
        VansParticleRendererConfig config;config.m_Type=VansParticleRendererType::Billboard;
        config.m_LightingMode=VansParticleLightingMode::SpriteCard;
        config.m_Card.orientation=VansParticleCardOrientation::Camera;
        config.m_Card.aspectRatio=1.0f;config.m_Card.pivotY=0.0f;
        VansParticleInstanceData instance{};instance.m_WorldPosition={0,0,-10};instance.m_Size=8.0f;
        constexpr std::uint32_t width=640u,height=360u;
        const auto projection=glm::perspective(glm::radians(63.0f),float(width)/float(height),0.1f,100.0f);
        const VansRasterBoundsProjector projector(glm::mat4(1),glm::mat4(1),projection,width,height,0.1f,false);
        const auto planar=VansBuildParticleSurfaceBounds(config,&instance,1u,glm::mat4(1));
        Check(planar.IsValid() && planar.halfExtent.z<0.001f,
            "Camera-facing cards gained unrelated depth extent");
        const auto precise=projector.Project(planar);
        Check(precise && precise->width && precise->width<width && precise->height<height,
            "Front-facing finite card still consumes the full view");
        VansRenderOBB sphere; sphere.center=instance.m_WorldPosition;
        sphere.halfExtent=glm::vec3(1.414214f*instance.m_Size);sphere.valid=true;
        Check(!projector.Project(sphere),"Spherical control no longer crosses the near plane");
        std::string error;
        const auto fine=VansTransparencyCaptureWorkload::Build(width,height,
            {{precise->x,precise->y,precise->width,precise->height,8u},{312u,172u,16u,16u,2u,true}},error);
        const auto coarse=VansTransparencyCaptureWorkload::Build(width,height,
            {{0u,0u,width,height,8u},{312u,172u,16u,16u,2u,true}},error);
        Check(fine && coarse && fine->PrimitiveCount()==10u && coarse->PrimitiveCount()==10u,
            "Camera particle proof changed primitive identities");
        Check(fine->RecordCountUpperBound() < coarse->RecordCountUpperBound(),
            "A proven planar particle bound did not reduce conservative coverage");
        std::cout << "TRANSPARENCY_CAMERA_PARTICLE_COVERAGE_PASS primitives=10\n";
    }

    void TestSourceQueryAdmission()
    {
        // Original frozen 1280x720 Hair/Glass/source-smoke pressure input.
        // Its complete rectangle bound exceeds actual alpha-covered demand.
        std::vector<VansTransparencyCaptureFootprint> footprints{
            {950,52,173,616,1,1},
            {950,52,173,616,1,1},
            {950,52,173,616,1,1},
            {950,52,173,616,1,1},
            {553,52,174,616,1,1},
            {553,52,174,616,1,1},
            {553,52,174,616,1,1},
            {553,52,174,616,1,1},
            {157,52,173,616,1,1},
            {157,52,173,616,1,1},
            {157,52,173,616,1,1},
            {157,52,173,616,1,1},
            {385,156,510,408,1,0},
            {385,156,510,408,1,0},
            {398,166,484,388,1,0},
            {398,166,484,388,1,0},
            {410,176,460,368,1,0},
            {410,176,460,368,1,0},
            {410,176,460,368,1,0},
            {410,176,460,368,1,0},
            {423,186,434,348,1,0},
            {423,186,434,348,1,0},
            {634,353,12,13,2,0},
            {634,353,12,13,2,0},
            {634,358,6,4,42,0},
            {513,202,267,267,2,0},
            {308,71,659,649,2,0},
            {273,8,712,712,2,0},
            {325,63,643,643,2,0},
            {327,57,622,622,2,0},
            {283,37,691,683,2,0},
            {325,63,647,648,2,0},
            {286,20,729,700,2,0},
            {303,58,680,662,2,0},
            {306,52,665,665,2,0},
            {315,56,655,654,2,0},
            {306,57,646,646,2,0},
            {310,51,667,667,2,0},
            {319,71,634,634,2,0},
            {312,73,659,647,2,0},
            {281,35,708,685,2,0},
            {288,39,693,681,2,0},
            {319,70,621,621,2,0},
            {337,67,629,629,2,0},
            {328,54,638,639,2,0},
            {312,38,677,676,2,0},
            {631,353,42,43,2,0},
            {624,373,46,45,2,0},
            {603,352,47,47,2,0},
            {622,371,43,44,2,0},
            {604,347,45,45,2,0},
            {619,365,44,44,2,0},
            {613,360,47,47,2,0},
            {624,362,43,44,2,0},
            {623,352,45,44,2,0},
            {619,356,44,44,2,0},
            {617,342,45,45,2,0},
            {605,348,45,45,2,0},
            {0,0,1280,720,2,0},
            {0,0,1280,720,2,0},
            {0,0,1280,720,2,0},
            {0,0,1280,720,2,0},
            {616,313,48,48,2,0},
            {652,299,43,44,2,0},
            {635,248,49,49,2,0},
            {590,322,42,43,2,0},
            {656,250,39,38,2,0},
            {582,245,43,43,2,0},
            {576,283,49,49,2,0},
            {628,308,44,43,2,0},
            {624,347,18,29,2,0},
            {628,348,17,27,2,0},
            {632,347,20,29,2,0},
            {609,286,90,91,2,0},
            {604,285,100,100,2,0},
            {609,304,96,95,2,0},
        };
        std::string error;
        const auto workload=VansTransparencyCaptureWorkload::Build(1280u,720u,std::move(footprints),error,
            true,true,0u,69050u);
        Check(workload && workload->PrimitiveCount()==170u && workload->RecordCountUpperBound()==28209614u,
            "Original source pressure fixture changed its immutable bound");
        const auto upper=workload->QueryCapacity().maximumSuffixRecords;
        const auto workspace = VansChooseBoundedTransparencyWorkspace(*workload, 2u, UINT32_MAX, 268297356ull, error);
        Check(workspace && workspace->residentQueries, "A conservative geometry bound prevented bounded GPU admission");
        // 显式合成的计数网格验证新合同；不是原源帧的 GPU 测量或性能证据。
        VansTransparencyCaptureMeasurement synthetic;synthetic.width=1280u;synthetic.height=720u;
        synthetic.frameNumber=37u;synthetic.frameSlot=1u;std::vector<std::uint32_t> syntheticRows(1280u*720u,1u);
        synthetic.primitiveCount=workload->PrimitiveCount();
        synthetic.queryTileCounts.assign(80u*45u,0u);synthetic.queryTileCounts[0]=1u;
        for(std::size_t i=0;i<263380u;++i)++syntheticRows[i];
        PackMeasuredPixels(synthetic,syntheticRows);
        const auto measured=workload->WithMeasurement(std::move(synthetic),37u,1u,error);
        Check(measured && measured->RecordCountUpperBound()==1184980u && measured->QueryCapacity().maximumQueryRecords==1u,
            "Synthetic current count grid did not replace the geometric reservation");
        const auto sameWorkspace = VansChooseBoundedTransparencyWorkspace(*measured, 2u, UINT32_MAX, 268297356ull, error);
        Check(sameWorkspace == workspace, "A per-frame CPU measurement changed the physical GPU workspace");
        Check(workload->QueryCapacity().maximumSuffixRecords==upper,"Measurement mutated its frozen geometry input");
        std::cout << "TRANSPARENCY_SOURCE_QUERY_ADMISSION_PASS boundedWorkspace=1 syntheticRecords=1184980\n";
    }

    void TestMeasuredCaptureCoverage()
    {
        std::string error;
        const auto scratch=VansBuildTransparencyMeasurementLayout(35u,19u,UINT32_MAX,1u<<20u,error);
        Check(scratch && scratch->tileCount==6u && scratch->pixelCapacity==1536u &&
            scratch->totalBytes==scratch->metadataBytes,"GPU measurement scratch budget included diagnostic feedback or omitted padded pixels");
        Check(!VansBuildTransparencyMeasurementLayout(35u,19u,UINT32_MAX,scratch->totalBytes-1u,error) &&
            !VansBuildTransparencyMeasurementLayout(UINT32_MAX,UINT32_MAX,UINT64_MAX,UINT64_MAX,error),"Measurement overflow or one-byte budget deficit was accepted");
        auto source=VansTransparencyCaptureWorkload::Build(35u,19u,{{0u,0u,35u,19u,4000u,true}},error,true,true);
        Check(source.has_value(),error.c_str());
        VansTransparencyCaptureMeasurement input;input.width=35u;input.height=19u;input.frameNumber=71u;input.frameSlot=1u;
        input.primitiveCount=source->PrimitiveCount();
        std::vector<std::uint32_t> rows(35u*19u);input.queryTileCounts.assign(6u,0u);
        std::uint64_t records=0u,protectedRecords=0u;std::uint32_t maximum=0u;
        for(std::uint32_t y=0u;y<19u;++y)for(std::uint32_t x=0u;x<35u;++x)
        {
            const auto count=((x*17u+y*31u)%11u==0u) ? (x+y)%17u : 0u;
            rows[y*35u+x]=count;records+=count;protectedRecords+=count>3u ? count-3u : 0u;maximum=std::max(maximum,count);
        }
        input.queryTileCounts[0]=1u;
        PackMeasuredPixels(input,rows);
        const auto measured=source->WithMeasurement(input,71u,1u,error);
        Check(measured && measured->RecordCountUpperBound()==records && measured->ProtectedRecordCountUpperBound()==protectedRecords &&
            measured->MaximumPixelPrimitiveCount()==maximum && measured->QueryCapacity().maximumQueryRecords==1u,"Measured grid lost exact integral/peak/Glass count");
        const auto layout=VansBuildTransparencyCaptureLayout(35u,19u,1u,32u,1u,UINT32_MAX,1u<<20u,error,false,{});
        Check(layout.has_value(),error.c_str());
        auto plain=VansTransparencyCaptureWorkload::Build(35u,19u,{{0u,0u,35u,19u,4000u}},error);
        input.queryTileCounts[0]=0u;
        // 同一冻结提交仍有 Glass primitive，但本帧全部无贡献；不能让 Hair 保留空查询管线。
        const auto noGlass=source->WithMeasurement(input,71u,1u,error);
        Check(noGlass && !noGlass->RequiresRadianceQueries() && noGlass->SuffixPages().empty() &&
            !noGlass->QueryCapacity().maximumQueryPrimitives && !noGlass->QueryCapacity().maximumSuffixRecords &&
            noGlass->RecordCountUpperBound()==records && noGlass->ProtectedRecordCountUpperBound()==protectedRecords &&
            noGlass->RequiresHairMediaLighting() && noGlass->QueryCapacity().viewMediaPrefixes,
            "All-discard Glass retained query work or changed actual Hair/media demand");
        const auto noGlassRequest = VansChooseBoundedTransparencyWorkspace(*noGlass, 1u, UINT32_MAX, 1u << 20u, error);
        Check(noGlassRequest && !noGlassRequest->residentQueries &&
            !noGlassRequest->queries.suffixTileCapacity && noGlassRequest->queries.viewMediaPrefixes,
            "No-query workspace discarded required media prefixes");
        auto visibleGlass=input;visibleGlass.queryTileCounts[0]=1u;
        const auto glassReturns=source->WithMeasurement(std::move(visibleGlass),71u,1u,error);
        Check(glassReturns && glassReturns->RequiresRadianceQueries() && glassReturns->QueryCapacity().maximumQueryRecords==1u &&
            glassReturns->QueryCapacity().maximumSuffixRecords==records,
            "A contributing Glass fragment failed to restore the complete same-frame query demand");
        auto genericQueryInput=input;genericQueryInput.queryTileCounts[0]=1u;
        const auto genericQueries=plain->WithMeasurement(std::move(genericQueryInput),71u,1u,error);
        Check(genericQueries && genericQueries->RequiresRadianceQueries() &&
            genericQueries->QueryCapacity().maximumQueryRecords==1u &&
            genericQueries->QueryCapacity().maximumSuffixRecords==records,
            "A generic producer query was rejected because the CPU footprint had no material declaration");
        Check(!source->WithMeasurement(input,72u,1u,error) && !source->WithMeasurement(input,71u,0u,error),"A previous frame or another slot supplied current capacity");
        auto wrongDomain=input;--wrongDomain.primitiveCount;
        Check(!source->WithMeasurement(wrongDomain,71u,1u,error),"Another primitive identity domain supplied measured capacity");
        auto invalid=input;invalid.pixelCounts[0]=4001u;
        Check(!source->WithMeasurement(invalid,71u,1u,error),"Measurement exceeded the frozen primitive count");
        invalid=input;invalid.queryTileCounts[0]=UINT32_MAX;
        Check(!source->WithMeasurement(invalid,71u,1u,error),"Glass count exceeded the same-tile surface demand");
        auto reset=VansTransparencyCaptureWorkload::Build(35u,19u,source->Footprints(),error,true,true,0u);
        Check(reset && reset->RecordCountUpperBound()==source->RecordCountUpperBound(),"A geometry cache retained stale measured counts");
        auto malformed=input;malformed.activeTiles[1]=malformed.activeTiles[0];
        Check(!source->WithMeasurement(malformed,71u,1u,error),"Duplicate sparse measurement tiles were admitted");
        malformed=input;malformed.pixelCounts.pop_back();
        Check(!source->WithMeasurement(malformed,71u,1u,error),"Truncated sparse measurement page was admitted");
        malformed=input;malformed.activeTiles.back()=6u;
        Check(!source->WithMeasurement(malformed,71u,1u,error),"Out-of-range sparse measurement page was admitted");
        malformed=input;malformed.pixelCounts.back()=1u;
        Check(!source->WithMeasurement(malformed,71u,1u,error),"Nonzero sparse measurement padding was admitted");
        input.activeTiles.clear();input.pixelCounts.clear();
        auto empty=plain->WithMeasurement(input,71u,1u,error);
        Check(empty && empty->HasRasterCoverage() && empty->RecordCountUpperBound() == 0u,
            "Zero contributions lost the original raster domain");
        auto glass=measured->QueryCapacity();
        const auto exactGlass=VansBuildTransparencyCaptureLayout(35u,19u,6u,static_cast<std::uint32_t>(protectedRecords),1u,UINT32_MAX,1u<<20u,error,false,glass,true);
        Check(exactGlass && exactGlass->queryPayloadWordCount==VANS_TRANSPARENCY_QUERY_PAYLOAD_WORDS,"Hair records consumed Glass payload reservation");
        auto hairSource=VansTransparencyCaptureWorkload::Build(64u,64u,{{0u,0u,64u,64u,4u}},error,true,true);
        Check(hairSource.has_value(),error.c_str());
        VansTransparencyCaptureMeasurement sparseHair;
        sparseHair.width=sparseHair.height=64u;sparseHair.frameNumber=72u;sparseHair.primitiveCount=4u;
        std::vector<std::uint32_t> sparseRows(64u*64u,0u);sparseHair.queryTileCounts.assign(16u,0u);
        for(const auto pixel:{0u,63u,63u*64u,64u*64u-1u})sparseRows[pixel]=1u;
        PackMeasuredPixels(sparseHair,sparseRows);
        Check(sparseHair.activeTiles.size()==4u && sparseHair.pixelCounts.size()==4u*256u,"Sparse measurement retained full-view empty pixels");
        const auto measuredHair=hairSource->WithMeasurement(std::move(sparseHair),72u,0u,error);
        Check(measuredHair.has_value(),error.c_str());
        const auto hairPages = measuredHair->MeasuredWindowPages({0u, 0u, 64u, 64u}, 4u, error);
        Check(hairPages && hairPages->records == 4u && hairPages->activeTiles.size() == 4u,
            "Sparse media count diagnostics lost Hair contributions");
        std::cout<<"TRANSPARENCY_MEASURED_COVERAGE_PASS sparse=1 boundaryTiles=1 staleFrameSlot=2 overflow=2 zeroContributions=1 glassIsolation=1 sparseHairPageMedia=1\n";
    }

    void TestCaptureWindows()
    {
        std::mt19937 random(0x7342u);
        std::string error;
        for (unsigned trial = 0; trial < 300u; ++trial)
        {
            const auto width = 1u + random() % 83u, height = 1u + random() % 71u;
            const auto tiles = ((width+15u)/16u)*((height+15u)/16u);
            const auto pages = 1u + random() % tiles;
            const auto primitives = random() % 33u;
            const auto capacity = 32u + random() % 8192u;
            const auto windows = VansBuildTransparencyCaptureWindows(width, height, pages, capacity, primitives, width*height, error);
            Check(windows.has_value(), "A one-pixel-capable scene could not be spatially batched");
            std::vector<unsigned> visits(width*height, 0u);
            for (const auto& region : *windows)
            {
                Check(region.width && region.height && region.x+region.width <= width && region.y+region.height <= height,
                    "Batch scissor escaped the view");
                const auto coveredTiles = ((region.x+region.width-1u)/16u-region.x/16u+1u) *
                    ((region.y+region.height-1u)/16u-region.y/16u+1u);
                const auto deeper = primitives > 3u ? primitives-3u : 0u;
                Check(coveredTiles <= pages && std::uint64_t(region.width)*region.height*deeper <= capacity,
                    "Batch permits a tile-page or protected-record overflow");
                for (auto y = region.y; y < region.y+region.height; ++y)
                    for (auto x = region.x; x < region.x+region.width; ++x) ++visits[y*width+x];
            }
            Check(std::all_of(visits.begin(), visits.end(), [](auto count) {return count == 1u;}),
                "Batch partition omitted or double-composited a pixel");
        }
        Check(!VansBuildTransparencyCaptureWindows(17u, 17u, 1u, 9u, 13u, 1024u, error),
            "An unretainable single-pixel depth bound was silently admitted");
        Check(!VansBuildTransparencyCaptureWindows(17u, 17u, 1u, 10u, 13u, 288u, error),
            "An excessive recording batch count was silently admitted");
        Check(VansBuildTransparencyCaptureWindows(17u, 17u, 1u, 10u, 13u, 289u, error)->size() == 289u,
            "The exact admitted batch boundary was rejected");
        const auto emptyProtected = VansBuildTransparencyCaptureWindows(17u, 17u, 4u, 0u, 3u, 1u, error);
        Check(emptyProtected && emptyProtected->size() == 1u, "Front-only content unnecessarily required protected records");
        std::cout << "TRANSPARENCY_CAPTURE_WINDOW_CONTRACT_PASS randomPartitions=300 exactCoverage=1 boundedPools=1\n";
    }

    void TestGlassCapturePlanning()
    {
        std::string error;
        constexpr auto unlimited = std::numeric_limits<std::uint64_t>::max();
        const VansTransparencyQueryCapacity query{4u,1u,false,0u,40960u};
        const auto layout=VansBuildTransparencyCaptureLayout(17u,17u,1u,7u,2u,unlimited,unlimited,error,false,query);
        Check(layout && layout->queryPayloadWordCount==256u*VANS_TRANSPARENCY_QUERY_PAYLOAD_WORDS &&
            layout->suffixEntryCount==query.maximumSuffixRecords && layout->suffixHeadWordCount==1024u*2u &&
            layout->suffixPageTableOffsetWords==layout->queryPayloadOffsetWords+layout->queryPayloadWordCount+VANS_TRANSPARENCY_SUFFIX_PARAMETER_WORDS &&
            layout->suffixOffsetWords==layout->suffixPageTableOffsetWords+4u+layout->suffixHeadWordCount &&
            layout->rainParametersOffsetWords==((layout->suffixOffsetWords+layout->suffixEntryCount*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS+63u)&~std::uint64_t(63u)),
            "Complete suffix nodes or sparse heads escaped the three-pool accounting");
        Check(!VansBuildTransparencyCaptureLayout(17u,17u,1u,7u,2u,unlimited,layout->workspaceBytes-1u,error,false,query),
            "Complete queries ignored an in-flight slot");
        auto invalid=query;invalid.maximumSuffixRecords=0u;
        Check(!VansBuildTransparencyCaptureLayout(17u,17u,1u,7u,2u,unlimited,unlimited,error,false,invalid),
            "A query pool without a proved complete record capacity was admitted");
        invalid.maximumSuffixRecords=std::uint64_t(UINT32_MAX)+1u;
        Check(!VansBuildTransparencyCaptureLayout(17u,17u,1u,7u,2u,unlimited,unlimited,error,false,invalid),
            "Complete query nodes exceeded the GPU index range");
        const auto deepWorkload=VansTransparencyCaptureWorkload::Build(32u,16u,{{0u,0u,32u,16u,40u,true}},error);
        Check(deepWorkload && deepWorkload->QueryCapacity().maximumSuffixRecords==512u*40u,
            "The query arena omitted the conservative full-record integral");
        const auto base=VansBuildTransparencyCaptureLayout(32u,16u,2u,512u*37u,2u,UINT32_MAX,unlimited,error,false,deepWorkload->QueryCapacity());
        const auto resident=VansBuildTransparencyCaptureLayout(32u,16u,2u,512u*37u,2u,UINT32_MAX,unlimited,error,false,deepWorkload->QueryCapacity(),true);
        constexpr std::uint64_t saved=512u*2u*4u+512u*40u*24u;
        Check(base && resident && base->suffixEntryCount==512u*40u && base->suffixHeadWordCount==512u*2u &&
            resident->residentQueries && resident->suffixEntryCount==512u && !resident->suffixHeadWordCount &&
            !resident->suffixPageTableOffsetWords &&
            resident->suffixOffsetWords == resident->queryPayloadOffsetWords + resident->queryPayloadWordCount &&
            resident->workspaceBytes+saved<=base->workspaceBytes &&
            base->workspaceBytes-(resident->workspaceBytes+saved)<=256u,
            "Resident queries should reserve a tile mask instead of copying every background pixel");
        const auto spare = VansBuildTransparencyCaptureLayout(32u, 32u, 3u, 0u, 2u, UINT32_MAX, unlimited,
            error, false, VansTransparencyQueryCapacity{1u, 1u, false}, true);
        Check(spare && spare->suffixPixelCapacity == spare->activePixelCapacity &&
            spare->suffixEntryCount == 3u * VANS_TRANSPARENCY_TILE_SIZE * VANS_TRANSPARENCY_TILE_SIZE &&
            spare->rainParametersOffsetWords == ((spare->suffixOffsetWords + 4u + 63u) & ~std::uint64_t(63u)),
            "Resident demand storage must fit one global and three per-page flags");
        const auto peeling=VansBuildTransparencyCaptureLayout(17u,17u,1u,0u,2u,unlimited,unlimited,error,true,query);
        Check(peeling && peeling->queryPayloadOffsetWords==peeling->resolveStateOffsetWords+peeling->resolveStateWordCount+1u,
            "Complete query storage aliases the peel accumulator");
        const auto bounded=VansTransparencyCaptureWorkload::Build(16u,16u,{{0u,0u,16u,16u,73u,true}},error);
        Check(bounded.has_value(),"Complete-depth workload construction failed");
        const auto nodeBytes=bounded->RecordCountUpperBound()*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS*4u;
        Check(!VansBuildTransparencyCaptureLayout(16u,16u,1u,0u,2u,UINT32_MAX,nodeBytes-1u,error,true,bounded->QueryCapacity()),
            "An insufficient full-node reservation exceeded the all-slot budget");
        const auto windowStorage=VansBuildTransparencyCaptureLayout(16u,16u,1u,16u*70u,2u,UINT32_MAX,unlimited,error,false,bounded->QueryCapacity());
        Check(windowStorage && windowStorage->suffixEntryCount==256u*73u,
            "The spatial fixture omitted its independent full-depth bound");
        const auto plain=VansTransparencyCaptureWorkload::Build(32u,16u,
            {{0u,0u,16u,16u,3u},{16u,0u,16u,16u,3u}},error);
        const auto glass=VansTransparencyCaptureWorkload::Build(32u,16u,
            {{0u,0u,16u,16u,3u},{16u,0u,16u,16u,3u,true}},error);
        Check(plain && glass && !plain->RequiresRadianceQueries() && glass->RequiresRadianceQueries() && !(*plain==*glass),
            "Glass requirements were omitted from the immutable workload");
        const auto large=VansTransparencyCaptureWorkload::Build(1920u,1080u,{{0u,0u,1920u,1080u,1u,true}},error);
        Check(large && VansChooseBoundedTransparencyWorkspace(*large, 2u, UINT32_MAX, 256ull << 20u, error),
            "FP32 RGB suffix does not fit the default 1080p two-slot budget");
        Check(!VansBuildTransparencyCaptureLayout(65536u,65536u,1u,0u,1u,unlimited,unlimited,error,false,{16777216u,1u,false,0u,4294967296ull}),
            "Glass suffix address overflow was accepted");
        const auto cloud=VansBuildTransparencyCaptureLayout(17u,17u,1u,7u,2u,unlimited,unlimited,error,false,{4u,1u,true,0u,40960u});
        const auto prefixWords=(256u*3u+7u)*VANS_TRANSPARENCY_MEDIA_QUERY_WORDS;
        Check(cloud && cloud->mediaPrefixOffsetWords &&
            cloud->captureMetadataBytes == layout->captureMetadataBytes+prefixWords*4u &&
            cloud->rainParametersOffsetWords == ((cloud->suffixOffsetWords+
                cloud->suffixEntryCount*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS+63u)&~std::uint64_t(63u)) &&
            cloud->mediaStatusOffsetWords == cloud->rainParametersOffsetWords+VANS_TRANSPARENCY_RAIN_PARAMETERS_WORDS &&
            cloud->metadataBytes == (cloud->mediaStatusOffsetWords+1u)*4u,
            "Cloud prefixes/scratch escaped the original three-pool budget");
        Check(!VansBuildTransparencyCaptureLayout(17u,17u,1u,7u,2u,unlimited,
            cloud->workspaceBytes-1u,error,false,{4u,1u,true,0u,40960u}),"Cloud prefixes ignored another in-flight slot");
        const auto cloudWork=VansTransparencyCaptureWorkload::Build(1920u,1080u,{{0u,0u,1920u,1080u,1u,true}},error,true);
        Check(cloudWork.has_value(),"Cloud workload construction failed");
        const auto cloudRequest = VansChooseBoundedTransparencyWorkspace(*cloudWork, 2u, UINT32_MAX, 256ull << 20u, error);
        Check(cloudRequest && cloudRequest->queries.viewMediaPrefixes && !(*large == *cloudWork),
            "Cloud prefix requirements were not carried into the bounded workspace");
        const auto hairMedia=VansTransparencyCaptureWorkload::Build(32u,16u,{{0u,0u,32u,16u,3u}},error,true,true);
        Check(hairMedia.has_value(),"Hair media workload construction failed");
        Check(hairMedia->RequiresHairMediaLighting(), "Hair media lighting was lost from the workload");
        Check(!VansTransparencyCaptureWorkload::Build(32u,16u,{{0u,0u,32u,16u,3u}},error,false,true),
            "Hair media lighting was admitted without a real prefix pool");
        auto sparseHair=VansTransparencyCaptureWorkload::Build(1024u,512u,{{0u,0u,1024u,512u,1u}},error,true,true);
        VansTransparencyCaptureMeasurement sparseHairMeasurement;
        sparseHairMeasurement.width=1024u;sparseHairMeasurement.height=512u;
        sparseHairMeasurement.frameNumber=1u;sparseHairMeasurement.frameSlot=0u;sparseHairMeasurement.primitiveCount=1u;
        sparseHairMeasurement.activeTiles={0u,2047u};sparseHairMeasurement.pixelCounts.assign(512u,1u);
        sparseHairMeasurement.queryTileCounts.assign(2048u,0u);
        Check(sparseHair.has_value(),"Sparse Hair source construction failed");
        sparseHair=sparseHair->WithMeasurement(std::move(sparseHairMeasurement),1u,0u,error);
        Check(sparseHair.has_value(),"Sparse Hair measurement failed");
        const auto sparseHairCounts = sparseHair->MeasuredWindowPages({0u, 0u, 1024u, 512u}, 2u, error);
        Check(sparseHairCounts && sparseHairCounts->records==512u && sparseHairCounts->activeTiles.size()==2u,
            "Sparse media planning changed the full record integral");
        std::cout << "TRANSPARENCY_CLOUD_PREFIX_LAYOUT_PASS prefixBytes=48 suffixLocalRadianceBytes=24 headerBytes=96 slots=2 default1080pBudget=1\n";
        std::cout << "TRANSPARENCY_GLASS_LAYOUT_PASS suffixEntryBytes=24 payloadBytes=64 phases=2 budgetAcrossSlots=1 sparse=1 compactPayload=1 overflow=1\n";
    }





    void TestKeysAndCaptureBudget()
    {
        const auto zero = VansMakeTransparencyDepthKey(0.0f, 1u);
        const auto negativeZero = VansMakeTransparencyDepthKey(-0.0f, 1u);
        Check(zero && negativeZero && *zero == *negativeZero, "Signed zero changed depth ordering");
        Check(!VansMakeTransparencyDepthKey(std::numeric_limits<float>::quiet_NaN(), 1u) &&
            !VansMakeTransparencyDepthKey(-0.1f, 1u) && !VansMakeTransparencyDepthKey(1.01f, 1u) &&
            !VansMakeTransparencyDepthKey(0.5f, VANS_TRANSPARENCY_EMPTY_KEY), "Invalid key accepted");
        std::vector<VansTransparencyDepthKey> reference{
            *VansMakeTransparencyDepthKey(0.25f, 2u), *VansMakeTransparencyDepthKey(0.25f, 3u),
            *VansMakeTransparencyDepthKey(std::nextafter(0.25f, 1.0f), 1u),
            *VansMakeTransparencyDepthKey(1.0f, 4u)};
        const auto expected = reference;
        std::mt19937 generator(17u);
        for (unsigned trial = 0; trial < 200; ++trial)
        {
            std::shuffle(reference.begin(), reference.end(), generator);
            std::sort(reference.begin(), reference.end());
            Check(reference == expected, "Full depth or same-depth stable identity was lost");
        }

        std::string error;
        constexpr std::uint64_t unlimited = std::numeric_limits<std::uint64_t>::max();
        const auto edge = VansBuildTransparencyCaptureLayout(17u, 17u, 4u, 9u, 2u, unlimited, unlimited, error);
        Check(edge && edge->tileCount == 4 && edge->activePixelCapacity == 1024 &&
            edge->frontRecordBytes == 1024u * 3u * 48u && edge->protectedRecordBytes == 9u * 48u &&
            edge->protectedCountOffsetWords == 40u && edge->scanScratchOffsetWords == 3112u && edge->scanScratchWordCount == 4u &&
            edge->captureMetadataBytes == 15404u * sizeof(std::uint32_t) &&
            edge->resolveStateOffsetWords == 3116u && edge->resolveStateWordCount == 12288u &&
            edge->rainParametersOffsetWords == 15424u && edge->metadataBytes == 15452u * sizeof(std::uint32_t) &&
            edge->workspaceBytes == edge->metadataBytes + edge->keyBytes + edge->recordBytes,
            "Edge tiles or shared GPU workspace budget incorrect");
        const auto singleSlot=VansBuildTransparencyCaptureLayout(17u,17u,4u,9u,1u,unlimited,unlimited,error);
        Check(singleSlot && singleSlot->workspaceBytes == edge->workspaceBytes,
            "Another CPU frame slot duplicated queue-local capture storage");
        const auto deepScan = VansBuildTransparencyCaptureLayout(4112u, 16u, 257u, 0u, 1u, unlimited, unlimited, error);
        Check(deepScan && deepScan->activePixelCapacity == 65792u && deepScan->scanScratchWordCount == 259u,
            "Multi-level protected prefix scratch was not included in the budget");
        Check(!VansBuildTransparencyCaptureLayout(17u, 17u, 4u, 9u, 2u, unlimited,
            edge->workspaceBytes - 1u, error) && !error.empty(), "In-flight byte budget was not enforced");
        Check(!VansBuildTransparencyCaptureLayout(17u, 17u, 4u, 0u, 1u, 48u, unlimited, error),
            "Individual storage range was not enforced");
        Check(!VansBuildTransparencyCaptureLayout(17u, 17u, 4u, 9u, 1u,
            edge->frontRecordBytes, unlimited, error), "Merged protected/front descriptor range was not enforced");
        Check(!VansBuildTransparencyCaptureLayout(17u, 17u, 5u, 0u, 1u, unlimited, unlimited, error),
            "Active tiles exceeded view capacity");
        Check(!VansBuildTransparencyCaptureLayout(0u, 17u, 0u, 0u, 1u, unlimited, unlimited, error),
            "Empty render extent accepted");
        Check(!VansBuildTransparencyCaptureLayout(UINT32_MAX, UINT32_MAX, 1u, 0u,
            1u, unlimited, unlimited, error), "Tile index overflow was not rejected");
        Check(!VansBuildTransparencyCaptureLayout(65536u, 65536u, 16777216u, 0u,
            1u, unlimited, unlimited, error), "Front-key shader index overflow was not rejected");
        const auto empty = VansBuildTransparencyCaptureLayout(1920u, 1080u, 0u, 0u,
            2u, unlimited, 0u, error);
        Check(empty && empty->workspaceBytes == 0 && empty->frontRecordBytes == 0,
            "Empty transparent view allocated a capture pool");
    }
}

bool RunTransparencyContractTests()
{
    try
    {
        {
            std::string error;
            const std::vector<VansGraphics::VansTransparencyCaptureFootprint> inputs{{0u,0u,16u,16u,3u}};
            auto first=VansGraphics::VansTransparencyCaptureWorkload::Build(64u,64u,inputs,error,false,false,0u,4096u);
            auto changed=VansGraphics::VansTransparencyCaptureWorkload::Build(64u,64u,inputs,error,false,false,0u,8192u);
            Check(first && changed && changed->ProducerMotionBytesPerSlot()==8192u && !(*changed==*first) &&
                changed->RecordCountUpperBound()==first->RecordCountUpperBound(),"Motion reservation reused a stale workload or changed geometry coverage");
            const auto mapped=VansGraphics::VansRenderGraphVulkanSyncMapper::MapResourceUsage(VansGraphics::VansRenderResourceUsage::VertexInputStorageRead);
            Check((mapped.stageMask&VK_PIPELINE_STAGE_VERTEX_SHADER_BIT)!=0u && (mapped.accessMask&VK_ACCESS_SHADER_READ_BIT)!=0u && !mapped.imageLayoutRelevant,
                "Particle history read is missing from the graph's vertex-stage storage contract");
        }
        TestParticleProbeReads();
        TestRawCaptureOrder();
        TestTransport();
        TestKeysAndCaptureBudget();
        TestGlassCapturePlanning();
        TestRenderConfiguration();
        TestArtisticBlendMedia();
        TestFilteredRainTransport();
        TestRainSourceBudget();
        TestCaptureWindows();
        TestBoundedWorkspace();
        TestLocalWorkload();
        TestDenseCaptureCoverage();
        TestCompressedCoverageIndex();
        TestParticleGeometryBounds();
        TestCameraParticleCaptureAdmission();
        TestSourceQueryAdmission();
        TestMeasuredCaptureCoverage();
        TestProjectionEquivalence();
        TestRasterCoverage();
        TestRasterSkinningBounds();
        TestParticleUploadSync();
        std::cout << "TRANSPARENCY_CONTRACT_PASS transportTrials=1000 keyPermutations=200 recordBytes=48\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "TRANSPARENCY_CONTRACT_FAIL " << error.what() << '\n';
        return false;
    }
}
