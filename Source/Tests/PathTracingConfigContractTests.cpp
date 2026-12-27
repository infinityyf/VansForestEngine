#include "../EngineCore/RenderCore/PathTracingCore/VansPathTracingConfig.h"
#include "../EngineCore/RenderCore/PathTracingCore/VansPathGrassBuild.h"
#include "../EngineCore/RenderCore/PathTracingCore/VansPathFrameGeometry.h"
#include "../EngineCore/RenderCore/PathTracingCore/VansPathSkinRange.h"
#include "../EngineCore/RenderCore/PathTracingCore/VansPathTracingLights.h"
#include "../EngineCore/RenderCore/RayTracingCore/VansRayTracingInstances.h"
#include "../EngineCore/RenderCore/RayTracingCore/VansRayTracingBuildRange.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderPassCatalog.h"
#include "../EngineCore/RenderCore/BRDFData/VansLight.h"
#include <vulkan/vulkan.h>
#include "../EngineCore/ProjectSystem/VansProjectSettings.h"
#include "../EngineCore/ProjectSystem/Serialization/VansProjectSettingsJsonCodec.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
void CheckSkinDispatchRange()
{
    using VansGraphics::VansPathSkinRange;
    constexpr VansPathSkinRange exact{64, 8}, tail{65, 12}, empty{0, 8}, badStride{1, 10};
    static_assert(exact.Groups() == 1 && tail.Groups() == 2);
    static_assert(exact.Fits(64,1024,1024,1024,1024,1024,1));
    static_assert(tail.Fits(65,1560,1040,1040,1560,1560,2));
    static_assert(!empty.Fits(0,64,64,64,64,4096,1));
    static_assert(!badStride.Fits(1,64,64,64,64,4096,1));
    static_assert(!VansPathSkinRange{1,8}.Fits(0,16,64,64,16,4096,1));
    static_assert(!VansPathSkinRange{UINT32_MAX,12}.Fits(UINT32_MAX,UINT32_MAX,UINT32_MAX,
        UINT32_MAX,UINT32_MAX,UINT32_MAX,UINT32_MAX));
    if (tail.Fits(64,1560,1040,1040,1560,2048,2) || tail.Fits(65,1559,1040,1040,1560,2048,2) ||
        tail.Fits(65,1560,1039,1040,1560,2048,2) || tail.Fits(65,1560,1040,1039,1560,2048,2) ||
        tail.Fits(65,1560,1040,1040,1559,2048,2) || tail.Fits(65,1560,1040,1040,1560,1559,2) ||
        tail.Fits(65,1560,1040,1040,1560,2048,1))
        throw std::runtime_error("PT skin dispatch accepted incomplete streams or exceeded a device limit");
}

void CheckStaticGrassBuild()
{
    using namespace VansGraphics;
    const auto check = [](bool ok, const char* message) { if (!ok) throw std::runtime_error(message); };
    for (std::uint32_t initial : {0u, 1u})
    {
        VansPathGrassBuild build;
        build.Resolve(initial, false, false);
        build.Resolve(initial, true, false);
        build.Resolve(initial, false, true);
        check(!build.Ready() && !build.RetireScratch(initial), "Unexecuted grass build published");
        build.Resolve(initial, true, true);
        check(build.Ready() && !build.RetireScratch(1 - initial), "Other slot retired grass scratch");
        build.Resolve(1 - initial, true, true);
        build.Resolve(initial, false, false);
        check(build.Ready() && build.RetireScratch(initial) && !build.RetireScratch(initial),
            "Static grass scratch must retire once on its original slot");
        build.Resolve(initial, true, true);
        check(build.Ready() && !build.RetireScratch(initial), "Static grass rebuilt after retirement");
    }
    // 五个已记录批次的源顶点数、索引数和实例数。推送常量没有风动或相机输入。
    constexpr VansPathGrassRange batches[] = {
        {908,1926,6,1176,1,1}, {639,1068,6,3201,1,1}, {168,252,6,990,1,1},
        {168,252,6,619,1,1}, {242,378,6,1160,1,1}};
    std::size_t vertices = 0, indices = 0;
    for (const auto& range : batches)
    {
        vertices += range.Vertices();
        indices += range.Indices();
        const auto n = std::max(range.Vertices(),range.Indices());
        check(range.Groups()*64 >= n && range.Groups()*64 - n < 64 && range.Indices()%3 == 0, "Grass range truncated");
    }
    check(vertices == 3664279 && indices == 6527592, "Grass expansion dropped geometry");
    const VansPathGrassRange procedural{8,6,8,9,3,2};
    check(procedural.Groups() == 2 && procedural.Vertices() == 72, "Grass dispatch omitted unindexed vertices");
    std::cout << "PT_GRASS_BUILD vertices=" << vertices << " indices=" << indices << " retry=pass retired_slot=pass\n";
}

void CheckRayTracingInstanceUploads()
{
    using namespace VansGraphics::RayBuild;
    static_assert(AddressRange(0x500000000ull, 64, 16));
    static_assert(!AddressRange(0, 64, 16) && !AddressRange(0x500000001ull, 64, 16));
    static_assert(!AddressRange(UINT64_MAX - 15, 17, 16) && AddressRange(UINT64_MAX - 15, 16, 16));
    static_assert(PaddedScratch(1024, 256) == 1279 && PaddedScratch(UINT64_MAX, 256) == 0);
    static_assert(!PaddedScratch(123, 0) && !PaddedScratch(123, 3));
    static_assert(ScratchAddress(0x500000001ull, 1279, 1024, 256) == 0x500000100ull);
    static_assert(!ScratchAddress(0x500000001ull, 1278, 1024, 256));
    static_assert(!ScratchAddress(0, 1279, 1024, 256) && !ScratchAddress(UINT64_MAX - 1, 2, 1, 256));
    using Row = VkAccelerationStructureInstanceKHR;
    constexpr std::size_t count = 2214;
    const auto check = [](bool ok, const char* message) { if (!ok) throw std::runtime_error(message); };
    VkAccelerationStructureGeometryKHR geometry{};
    geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    auto& triangles = geometry.geometry.triangles;
    triangles.vertexStride = 24;
    triangles.vertexFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    triangles.maxVertex = 87;
    triangles.indexType = VK_INDEX_TYPE_UINT16;
    const auto layout = DescribeLayout(geometry, 200, 9);
    triangles.vertexData.deviceAddress = 0x499000000ull;
    check(layout == DescribeLayout(geometry, 200, 9) && !(layout == DescribeLayout(geometry, 201, 9)) &&
        !(layout == DescribeLayout(geometry, 200, 8)), "BLAS refit shape or flag validation failed");
    triangles.maxVertex = 88;
    check(!(layout == DescribeLayout(geometry, 200, 9)), "BLAS accepted a different vertex limit");
    geometry.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
    geometry.geometry.aabbs = {};
    geometry.geometry.aabbs.stride = 24;
    check(!(layout == DescribeLayout(geometry, 200, 9)), "BLAS accepted a different geometry type");
    struct Buffer
    {
        std::vector<Row> rows;
        std::size_t calls{}, bytes{}, offset{};
        bool fail{};
        std::size_t GetBufferSize() const { return rows.size() * sizeof(Row); }
        bool SetBufferData(const void* data, std::size_t at, std::size_t size)
        {
            if (fail || at % sizeof(Row) || size % sizeof(Row) || at > GetBufferSize() || size > GetBufferSize() - at)
                return false;
            ++calls;
            bytes += size;
            offset = at;
            std::memcpy(rows.data() + at / sizeof(Row), data, size);
            return true;
        }
    };
    std::vector<Row> original(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        original[i].mask = 0xff;
        for (int k = 0; k < 3; ++k) original[i].transform.matrix[k][k] = 1.f;
        original[i].instanceCustomIndex = static_cast<uint32_t>(i);
        original[i].accelerationStructureReference = 256 * (i + 1);
    }
    VansGraphics::VansRayTracingInstances tables[2];
    Buffer buffers[2];
    for (unsigned slot = 0; slot < 2; ++slot)
    {
        auto& table = tables[slot];
        table.Assign(std::vector<Row>(original.begin(), original.end() - 1));
        table.Append(original.back());
        auto& buffer = buffers[slot];
        buffer.rows.resize(count);
        check(table.Upload(buffer, false) && buffer.bytes == buffer.GetBufferSize() &&
            !std::memcmp(buffer.rows.data(), original.data(), buffer.bytes), "Initial TLAS table incomplete");
        table.SetReference(14, original[14].accelerationStructureReference);
        check(table.Upload(buffer, true) && buffer.calls == 1, "Unchanged BLAS reference caused an upload");
    }
    VkTransformMatrixKHR matrix = original[7].transform;
    matrix.matrix[0][3] = -0.f;
    for (auto& table : tables) table.SetTransform(7, matrix);
    buffers[0].fail = true;
    check(!tables[0].Upload(buffers[0], true), "TLAS upload failure accepted");
    tables[0].SetReference(3, 0x123400);
    buffers[0].fail = false;
    check(tables[0].Upload(buffers[0], true) && buffers[0].offset == 3 * sizeof(Row) &&
        buffers[0].bytes == (count + 5) * sizeof(Row) && buffers[1].calls == 1, "TLAS dirty range lost on retry");
    check(tables[1].Upload(buffers[1], true) && buffers[1].offset == 7 * sizeof(Row) &&
        buffers[1].bytes == (count + 1) * sizeof(Row), "TLAS slots shared dirty state");
    tables[1].SetTransform(7, matrix);
    check(tables[1].Upload(buffers[1], true) && buffers[1].calls == 2, "Unchanged transform uploaded");
    for (unsigned slot = 0; slot < 2; ++slot)
    {
        auto expected = original;
        expected[7].transform = matrix;
        if (!slot) expected[3].accelerationStructureReference = 0x123400;
        auto& table = tables[slot];
        auto& buffer = buffers[slot];
        check(!std::memcmp(buffer.rows.data(), expected.data(), buffer.GetBufferSize()), "TLAS partial write changed rows");
        check(table.Upload(buffer, false) && buffer.calls == 3 && buffer.offset == 0, "TLAS build retry not refreshed");
        buffer.rows.pop_back();
        check(!table.Upload(buffer, true), "TLAS upload accepted an incompatible slot");
    }
    // A is already on the GPU. B can fail before the SSBO upload, at the
    // TLAS row upload, or after recording but before submission. Retry A or B.
    for (unsigned slots : {1u,2u}) for (unsigned failure : {0u,1u,2u}) for (bool retryB : {false,true})
    {
        VansGraphics::VansPathFrameGeometry versions;
        VansGraphics::VansRayTracingInstances rows[2];
        Buffer host[2], instances[2];
        auto a = original.front(), b = a;
        b.transform.matrix[0][3] += 4.f;
        versions.Prepare(true,true);
        for (unsigned i=0;i<slots;++i)
        {
            rows[i].Assign({a});
            host[i].rows.resize(1);
            instances[i].rows.resize(1);
            check(rows[i].Upload(host[i],false) && instances[i].SetBufferData(&a,0,sizeof(a)), "PT seed A");
            versions.uploadedInstances[i]=versions.instanceRevision;
            versions.Accept(i);
            rows[i].SetTransform(0,b.transform);
        }
        versions.Prepare(true,true);
        instances[0].fail = failure==0;
        host[0].fail = failure==1;
        if (instances[0].SetBufferData(&b,0,sizeof(b)))
        {
            versions.uploadedInstances[0]=versions.instanceRevision;
            check(rows[0].Upload(host[0],true)==(failure==2), "PT failed B phase");
        }
        versions.Discard();
        const auto& next=retryB ? b : a;
        check(versions.replay && !versions.uploadedInstances[0], "Discard retained a partial projection");
        for (unsigned i=0;i<slots;++i) rows[i].SetTransform(0,next.transform);
        versions.Prepare(false,false);
        for (unsigned i=0;i<slots;++i)
        {
            instances[i].fail=host[i].fail=false;
            check(versions.NeedsBuild(i) && versions.uploadedInstances[i]!=versions.instanceRevision &&
                instances[i].SetBufferData(&next,0,sizeof(next)) && rows[i].Upload(host[i],true), "Retry skipped slot");
            versions.uploadedInstances[i]=versions.instanceRevision;
            versions.Accept(i);
            check(!versions.NeedsBuild(i) && !versions.replay &&
                !std::memcmp(&host[i].rows[0],&next,sizeof(next)) && !std::memcmp(&instances[i].rows[0],&next,sizeof(next)),
                "Retry mixed TLAS and instance transforms");
        }
    }
    std::cout << "PT_PROJECTION_RETRY slots=1,2 cases=12\n";
    VansGraphics::VansRayTracingInstances guarded;
    Buffer test;
    test.rows.resize(count);
    guarded.Assign(original);
    const auto reject = [&](bool update) {
        const auto calls = test.calls;
        bool rejected = false;
        try { guarded.Upload(test, update); }
        catch (const std::runtime_error& e) { rejected = std::string(e.what()).find("row 2213") != std::string::npos; }
        check(rejected && test.calls == calls, "TLAS accepted or partially uploaded invalid rows");
    };
    guarded.SetReference(count-1, 0);
    reject(false);
    guarded.SetReference(count-1, 0x500000000ull);
    check(guarded.Upload(test, false), "TLAS rejected resolved high address");
    guarded.SetReference(count-1, 0x500000008ull);
    reject(true);
    guarded.SetReference(count-1, 0x500000100ull);
    auto bad = matrix;
    bad.matrix[1][1] = 0;
    guarded.SetTransform(count-1, bad);
    reject(true);
    bad = matrix;
    bad.matrix[2][3] = std::numeric_limits<float>::infinity();
    guarded.SetTransform(count-1, bad);
    reject(true);
    bad.matrix[2][3] = std::numeric_limits<float>::quiet_NaN();
    guarded.SetTransform(count-1, bad);
    reject(true);
    auto mirrored = matrix;
    mirrored.matrix[0][0] = -.00001f;
    mirrored.matrix[1][1] = mirrored.matrix[2][2] = .00001f;
    guarded.SetTransform(count-1, mirrored);
    check(guarded.Upload(test, true) && test.calls == 2 && test.offset == (count-1)*sizeof(Row) &&
        test.rows.back().accelerationStructureReference == 0x500000100ull, "TLAS failed dirty row retry");
    std::cout << "PT_AS_INPUT invalid=5 scratch=pass refit=pass dirty_retry=pass\n";
    std::cout << "PT_TLAS_UPLOAD rows=" << count << " slots=2 retry=pass unchanged=skip range=pass\n";
}
}

bool RunPathTracingConfigContractTests()
{
    using namespace VansGraphics;
    using Codec = Vans::VansProjectSettingsJsonCodec;
    try
    {
        const auto check = [](bool value, const char* message) { if (!value) throw std::runtime_error(message); };
        CheckRayTracingInstanceUploads();
        CheckStaticGrassBuild();
        CheckSkinDispatchRange();
        std::string error;
        Vans::VansProjectSettings settings;
        auto data = settings.BuildRenderSettingsData();
        check(data.pathTracing.mode == VansRenderMode::Raster && ValidatePathTracingConfig(data.pathTracing, error),
            "A new project must preserve the raster renderer");
        const auto checkVegetationHistory = [&](bool tracing, bool upscale, bool async)
        {
            VansRenderFeatureFrameFlags features{};
            features.vegetationEnabled = true;
            features.pathTracing = tracing;
            features.pathUpscaling = upscale;
            VansRenderFramePlan plan;
            VansRenderPassCatalog::BuildCompatibilityFramePlan(plan, features, 1u, async);
            const auto* vegetation = plan.FindPass(VansRenderPassNames::VegetationCompute);
            const auto* hzb = plan.FindPass(VansRenderPassNames::HZB);
            check(vegetation && vegetation->enabled, "Vegetation simulation missing from the frame plan");
            const auto occlusion = [](const auto& access) { return access.name == "OcclusionHZB"; };
            const bool reads = std::any_of(vegetation->reads.begin(), vegetation->reads.end(), occlusion);
            const bool writes = hzb && hzb->enabled && std::any_of(hzb->writes.begin(), hzb->writes.end(), occlusion);
            check(reads == writes && writes == !tracing, "Vegetation must sample only a produced occlusion pyramid");
        };
        for (bool async : {false, true})
        {
            checkVegetationHistory(false, false, async);
            checkVegetationHistory(true, false, async);
            checkVegetationHistory(true, true, async);
        }
        auto reference = data.pathTracing;
        reference.mode = VansRenderMode::PathTracingReference;
        reference.samplesPerPixel = 64;
        reference.maxBounces = 16;
        reference.rrStartBounce = 8;
        reference.targetSamples = 0;
        reference.seed = UINT32_MAX;
        reference.memoryBudgetMiB = 1024;
        check(settings.SetPathTracingConfig(reference, error), "Valid reference configuration rejected");
        data = settings.BuildRenderSettingsData();
        const auto original = Codec::EncodeRenderSettings(data);
        Vans::VansProjectRenderSettingsData decoded;
        std::vector<std::string> warnings;
        check(Codec::DecodeRenderSettings(original, decoded, warnings, error), error.c_str());
        check(Codec::EncodeRenderSettings(decoded) == original, "Path tracing configuration did not round-trip");
        check(!original.at("pathTracing").contains("realtime"), "Default realtime settings leaked into a reference project");
        auto realtime = data;
        auto& c = realtime.pathTracing;
        c.mode = VansRenderMode::PathTracing;
        c.samplesPerPixel = 1;
        c.realtime.cellSizeMeters = .25f;
        c.realtime.denoiser = VansPathDenoiser::Off;
        c.realtime.normalThresholdCos = .75f;
        c.realtime.spatialSamples = c.realtime.maxHistoryFrames = 0;
        const auto custom = Codec::EncodeRenderSettings(realtime);
        check(Codec::DecodeRenderSettings(custom, decoded, warnings, error) &&
            decoded.pathTracing.realtime.cellSizeMeters==.25f && decoded.pathTracing.realtime.maxHistoryFrames==0 &&
            Codec::EncodeRenderSettings(decoded)==custom, "Realtime sampling settings did not round-trip");
        auto rr = realtime;
        rr.pathTracing.realtime.denoiser = VansPathDenoiser::DLSSRR;
        const auto reconstruction = Codec::EncodeRenderSettings(rr);
        check(Codec::DecodeRenderSettings(reconstruction,decoded,warnings,error) && decoded.pathTracing.RequestsRR() &&
            Codec::EncodeRenderSettings(decoded)==reconstruction,"RR setting did not round-trip");
        auto generated = reconstruction;
        generated["startupResources"]["dlssFrameGeneration"] = true;
        check(Codec::DecodeRenderSettings(generated,decoded,warnings,error) && decoded.pathTracing.RequestsRR() &&
            decoded.startupResources.dlssFrameGeneration && Codec::EncodeRenderSettings(decoded)==generated,
            "Standalone frame generation must preserve the requested reconstruction mode");
        generated["startupResources"].erase("dlssFrameGeneration");
        check(Codec::DecodeRenderSettings(generated,decoded,warnings,error) && !decoded.startupResources.dlssFrameGeneration,
            "Existing projects must default to conventional presentation");
        generated["startupResources"]["dlssFrameGeneration"] = "true";
        check(!Codec::DecodeRenderSettings(generated,decoded,warnings,error),
            "Frame generation requires a boolean in startupResources");
        rr.pathTracing.samplesPerPixel = 2;
        check(!ValidatePathTracingConfig(rr.pathTracing,error),"RR mixed independent primary hits");
        auto unsupported = reference;
        unsupported.mode = VansRenderMode::PathTracing;
        check(!settings.SetPathTracingConfig(unsupported, error) &&
            Codec::EncodeRenderSettings(settings.BuildRenderSettingsData()) == original,
            "Rejected realtime sample budget partially changed project settings");
        unsupported = reference;
        unsupported.rrStartBounce = 17;
        check(!settings.SetPathTracingConfig(unsupported, error) &&
            Codec::EncodeRenderSettings(settings.BuildRenderSettingsData()) == original,
            "Rejected path depth changed the current configuration");
        const auto reject = [&](const nlohmann::json& fieldValue, const char* field)
        {
            auto candidate = original;
            candidate["pathTracing"][field] = fieldValue;
            check(!Codec::DecodeRenderSettings(candidate, decoded, warnings, error) && !error.empty(),
                "Invalid path tracing JSON was accepted");
        };
        reject(-1, "seed");
        reject(std::uint64_t(UINT32_MAX) + 1, "seed");
        reject(1.5, "samplesPerPixel");
        reject("PathTracingLegacy", "mode");
        reject(true, "enable");
        reject(0, "maxBounces");
        for (const auto& bad : {nlohmann::json{{"localSamples",0}}, nlohmann::json{{"spatialSamples",9}},
            nlohmann::json{{"maxHistoryFrames",255}}, nlohmann::json{{"relativeDepthTolerance",.25}},
            nlohmann::json{{"cellSizeMeters",false}}, nlohmann::json{{"denoiser","Legacy"}}, nlohmann::json{{"unknown",1}}})
        {
            auto group = custom.at("pathTracing").at("realtime");
            group.update(bad);
            reject(group,"realtime");
        }
        c.realtime.indirect = VansPathIndirect::NRC;
        c.realtime.trainingIterations = 2;
        c.realtime.terminationThreshold = .3f;
        const auto neural = Codec::EncodeRenderSettings(realtime);
        check(Codec::DecodeRenderSettings(neural, decoded, warnings, error) &&
            decoded.pathTracing.RequestsNRC() && Codec::EncodeRenderSettings(decoded)==neural, "NRC controls did not round-trip");
        for (const auto& bad : {nlohmann::json{{"trainingIterations",0}}, nlohmann::json{{"indirect","Bogus"}},
            nlohmann::json{{"trainingMaxBounces",33}}, nlohmann::json{{"terminationThreshold",0}}})
        {
            auto group = neural.at("pathTracing").at("realtime");
            if (bad.contains("indirect")) group.update(bad);
            else group["nrc"].update(bad);
            reject(group,"realtime");
        }
        c.realtime=VansPathTracingRealtime{};
        c.realtime.indirect=VansPathIndirect::SHaRC;
        c.realtime.sharcLog2Entries=19;
        c.realtime.sharcScale=24.f;
        const auto cached=Codec::EncodeRenderSettings(realtime);
        check(Codec::DecodeRenderSettings(cached,decoded,warnings,error) && decoded.pathTracing.RequestsSHaRC() &&
            !decoded.pathTracing.RequestsNRC() && Codec::EncodeRenderSettings(decoded)==cached,"SHaRC settings did not round-trip");
        for (auto name : {"log2Entries","scale","downscale","frames","stale"})
        {
            auto group=cached.at("pathTracing").at("realtime");
            group["sharc"][name]=0;
            reject(group,"realtime");
        }
        c.realtime=VansPathTracingRealtime{};
        c.realtime.indirect=VansPathIndirect::ReSTIRPT;
        const auto replay=Codec::EncodeRenderSettings(realtime);
        check(!replay.at("pathTracing").at("realtime").contains("nrc") &&
            Codec::DecodeRenderSettings(replay,decoded,warnings,error) && decoded.pathTracing.realtime.indirect==VansPathIndirect::ReSTIRPT &&
            Codec::EncodeRenderSettings(decoded)==replay,"ReSTIR PT changed independent NRC settings");
        auto partial = original;
        partial["pathTracing"].erase("seed");
        check(!Codec::DecodeRenderSettings(partial, decoded, warnings, error), "Partial parameter group was silently defaulted");
        auto noTracing = original;
        noTracing.erase("pathTracing");
        check(Codec::DecodeRenderSettings(noTracing, decoded, warnings, error) &&
            decoded.pathTracing.mode == VansRenderMode::Raster, "An omitted optional feature changed existing rendering");
        auto manager = std::make_unique<VansLightManager>();
        VansPointLight point{};
        point.m_Intensity = 1.f; point.m_Radius = 10.f; point.m_Color = glm::vec3(1.f);
        check(manager->AddPointLight(point) && manager->AddPointLight(point) &&
            manager->AddPointLight(point), "Point registration failed");
        VansSpotLight spot{};
        spot.m_Intensity = 1.f; spot.m_Radius = 10.f; spot.m_Direction = {0,-1,0};
        VansRectLight rect{};
        rect.m_LuminousFluxLumens = 120.f;
        check(manager->AddSpotLight(spot) && manager->AddRectLight(rect) &&
            manager->AddDirectionalLight({{0,1,0},{1,1,1},1.f}), "Mixed registration failed");
        const auto project = [&](bool publish = true) {
            VansRenderPunctualShadowFrameInput registrations;
            auto frame = manager->BuildRenderLightFrameData(manager->PrepareDirectionalLighting(),
                publish ? &registrations : nullptr);
            PTLightTable result;
            result.Project(frame,{},&registrations);
            return result;
        };
        const auto before = project();
        check(before.localBegin==1 && before.lights.size()==6, "Analytic light packing failed");
        // Move the last point light into a vacated slot without changing the
        // projected texture or its transform. Also detach the rect emitter map.
        const auto textured = [&](unsigned index, float rectSlot) {
            VansRenderPunctualShadowFrameInput registrations;
            auto frame = manager->BuildRenderLightFrameData(manager->PrepareDirectionalLighting(), &registrations);
            frame.cookies.data.at(index).options.x = 1.f;
            frame.rectLights.at(0).m_TextureSlot = rectSlot;
            std::vector<VkDescriptorImageInfo> views(VANS_LIGHT_COOKIE_COUNT);
            views[index].imageView = reinterpret_cast<VkImageView>(uintptr_t(401));
            views[index].sampler = reinterpret_cast<VkSampler>(uintptr_t(402));
            PTLightTable result;
            result.Project(frame,views,&registrations);
            return result;
        };
        const auto oldTextures = textured(LIGHT_COOKIE_POINT_OFFSET+2,1.f);
        check(manager->RemovePointLight(0), "Swap-removal failed");
        manager->GetPointLights()[0].m_Position.x = 5.f;
        manager->GetPointLights()[1].m_Intensity = 0.f;
        const auto after = project();
        std::vector<glm::ivec2> map;
        after.Remap(before,map);
        check(map == std::vector<glm::ivec2>{{0,0},{3,-1},{4,-1},{5,1},{-1,2},{-1,3}},
            "Moved, removed, disabled or compacted light retained wrong identity");
        const auto newTextures = textured(LIGHT_COOKIE_POINT_OFFSET,-1.f);
        check(newTextures.cookieRevision == oldTextures.cookieRevision &&
            oldTextures.rectLayers==2 && !newTextures.rectLayers &&
            oldTextures.lights[3].parameters.z != newTextures.lights[1].parameters.z,
            "Texture fixture did not exercise the same-content descriptor transition");
        newTextures.Remap(oldTextures,map);
        const bool cookieRejected = map[1].x==-1 && map[3].y==-1;
        const bool rectRejected = map[3].x==-1 && map[5].y==-1;
        const bool stable = map[0]==glm::ivec2(0) && map[2].x==4 && map[4].y==2;
        std::cout << "PT_LIGHT_TEXTURE cookieRejected=" << cookieRejected << " rectRejected=" << rectRejected
            << " stable=" << stable << '\n';
        check(cookieRejected && rectRejected && stable,"DI history references unavailable light textures");
        auto moved = newTextures;
        moved.lights[1].positionType.y += 1.f;
        moved.lights[2].directionOuter.w = .75f;
        moved.Remap(newTextures,map);
        check(map[1]==glm::ivec2(1) && map[3]==glm::ivec2(3), "Motion lost unchanged texture mappings");
        check(map[2]==glm::ivec2(2), "Spot angle was confused with a rect texture index");
        const auto sunTexture = textured(0,-1.f);
        newTextures.Remap(sunTexture,map);
        check(map[0]==glm::ivec2(-1) && map[1]==glm::ivec2(-1) && map[2]==glm::ivec2(2),
            "Directional cookie transfer retained a stale descriptor");
        const auto rectTexture = textured(LIGHT_COOKIE_POINT_OFFSET,0.f);
        textured(LIGHT_COOKIE_POINT_OFFSET,1.f).Remap(rectTexture,map);
        check(map[3]==glm::ivec2(-1) && map[1]==glm::ivec2(1), "Replaced rect layer retained old history");
        newTextures.Remap(newTextures,map);
        check(map[0]==glm::ivec2(0) && map[1]==glm::ivec2(1), "Identical texture table lost its identity");
        manager->GetPointLights()[1].m_Intensity = 1.f;
        check(manager->RemoveDirectionalLight(0) && manager->AddPointLight(point),"Replace light failed");
        const auto replaced = project();
        replaced.Remap(after,map);
        check(map == std::vector<glm::ivec2>{{1,-1},{-1,0},{-1,3},{2,4},{3,-1}},
            "Newly enabled light inherited a stale sample");
        const auto noIds = project(false);
        noIds.Remap(noIds,map);
        check(map[2]==glm::ivec2(2), "Static shadow-free profile lost correspondence");
        manager->GetPointLights()[0].m_Position.z = 1.f;
        project(false).Remap(noIds,map);
        check(map == std::vector<glm::ivec2>(5,glm::ivec2(-1)), "Missing light identity inferred from array slot");
        std::cout << "PT_LIGHT_MAP swap_remove=pass toggle=pass move=pass unregistered=reject\n";
        std::cout << "PATH_TRACING_CONFIG_PASS reference_roundtrip=exact rejected_write=atomic unsigned=checked "
            "unknown=reject optional_default=raster\n";
        return true;
    }
    catch (const std::exception& failure)
    {
        std::cerr << "PATH_TRACING_CONFIG_FAIL: " << failure.what() << '\n';
        return false;
    }
}
