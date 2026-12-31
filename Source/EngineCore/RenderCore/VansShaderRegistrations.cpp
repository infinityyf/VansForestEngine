#include "VansShaderPrograms.h"
#include "PathTracingCore/VansPathPrimary.h"
#include "PathTracingCore/VansPathTracingConfig.h"
#include "VansRenderDiagnostics.h"
#include "VansShaderManager.h"
#include "../AssetCore/Importers/Shader/VansShaderArtifactCache.h"

#include <array>
#include <tuple>
#include "VansGBufferLayout.h"
#include "VansMaterialPassBinding.h"
#include "AmbientOcclusionCore/VansGTAO.h"
#include "GICore/VansSSGIParameters.h"
#include "SkyLightingCore/VansAmbientSkyCacheParameters.h"
#include "VansMainCameraVisibility.h"
#include "TransparencyCore/VansTransparencyCaptureLayout.h"
#include "VegetationCore/VansVegetationSystem.h"
#include "WaterCore/VansWaterGeometryClipmap.h"
#include "WaterCore/VansWaterFFT.h"
#include "SkyLightingCore/VansSkyLighting.h"
#include "ReflectionProbeCore/VansReflectionProbeSystem.h"
#include "RayTracingCore/VansRayTracing.h"
#include "../../../EngineAssets/Shaders/PathTracing/PathTracingDI.h"

namespace VansGraphics
{
namespace
{
    constexpr char GIWorldShaderDirectory[] = "GIWorld";
    constexpr char GIPointLightShaderDirectory[] = "EngineAssets/Shaders/GIPointLight";

    struct GIWorldShader
    {
        const char* sourceStem;
        int pushConstantSize;
    };

    constexpr std::array<GIWorldShader, static_cast<std::size_t>(VansGIWorldProgram::Count)> GIWorldShaders{{
        {"GIWorldTexture", 16},
        {"GIWorldGeometry", sizeof(VansGIProbeDispatchParameters)},
        {"GIWorldTrace", sizeof(VansGIProbeDispatchParameters)},
        {"GIWorldLighting", sizeof(VansGIProbeDispatchParameters)},
        {"GIWorldReceiverVisibility", 0},
        {"GIWorldReceiverBias", 0},
        {"GIWorldAtlas", sizeof(VansGIProbeDispatchParameters)},
        {"GIWorldState", sizeof(VansGIProbeDispatchParameters)},
    }};
}

void AddShaderIncludeRoots(Vans::VansShaderCompileRequest& request, const std::filesystem::path& root)
{
    request.includeRoots.push_back(root);
    if (request.programId == "GrassCullNoHiZ" || request.programId == "TreeCullNoHiZ")
        request.featureDefines.emplace_back("VANS_VEGETATION_NO_HIZ");
    if (request.programId.rfind("PathTracing/Particle",0) == 0 || request.programId.rfind("PathTracing/Rain",0) == 0)
        request.featureDefines.emplace_back("VANS_PT_PARTICLE");
    if (request.programId == "ParticleSixWayGI" || request.programId == "ParticleSixWayGICapture")
        request.featureDefines.emplace_back("VANS_PARTICLE_GI");
    if (request.programId == "ParticleFrameArrayHigh")
        request.featureDefines.emplace_back("VANS_FRAME_ARRAY_HIGH_PRECISION");
    if (request.programId.rfind("PathTracing/",0) == 0)
        request.includeRoots.push_back(root.parent_path().parent_path() / "External/RTXDI/Include");
}

VansShaderEntry MakePathGBufferEntry()
{
    VansShaderEntry entry{"PathTracing/GBuffer","EngineAssets/Shaders/PathTracing",
        VK_TRUE,VK_TRUE,VK_COMPARE_OP_LESS_OR_EQUAL,VK_CULL_MODE_BACK_BIT,0,false};
    entry.colorAttachmentCount = VansGBufferColorAttachmentCount;
    entry.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"../UnLit/Deferred/UnLit.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"GBuffer.frag"}};
    return MakeGraphicsShaderEntry("PathTracing/GBuffer",std::move(entry));
}

VansShaderEntry MakeGBufferIntegrator(bool cloth, bool queue)
{
    std::string name = queue ? "QueueRealtime" : "GBufferRealtime";
    if (cloth) name += "Cloth";
    return MakeComputeShaderEntry("PathTracing/"+name,"EngineAssets/Shaders/PathTracing",8,name+".comp.hlsl");
}

VansShaderEntry MakePathQueueStage(PTQueueStage stage, bool cloth)
{
    std::string name = stage == PTQueueStage::Resume ? "ResumeRealtime" : "ResolveRealtime";
    if (cloth) name += "Cloth";
    return MakeComputeShaderEntry("PathTracing/"+name,"EngineAssets/Shaders/PathTracing",8,name+".comp.hlsl");
}

VansShaderEntry MakePathPrimaryShaderEntry()
{
    VansShaderEntry entry{"PathTracing/Primary","EngineAssets/Shaders/PathTracing",
        VK_TRUE,VK_TRUE,VK_COMPARE_OP_GREATER,VK_CULL_MODE_NONE,96,false};
    entry.colorAttachmentCount = 1;
    entry.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"Primary.vert"},{VK_SHADER_STAGE_FRAGMENT_BIT,"Primary.frag"}};
    return MakeGraphicsShaderEntry("PathTracing/Primary",std::move(entry));
}

VansShaderEntry MakePrimaryIntegrator(bool cloth)
{
    const std::string name = cloth ? "PrimaryRealtimeCloth" : "PrimaryRealtime";
    return MakeComputeShaderEntry("PathTracing/"+name,"EngineAssets/Shaders/PathTracing",8,name+".comp.hlsl");
}

VansShaderEntry MakePathTracingShaderEntry(VansPathTracingProgram program)
{
    static constexpr const char* names[] = {"LightPower", "Reference", "Skin", "ReferenceCloth", "ReGIR",
        "LocalPower", "Realtime", "RealtimeCloth", "Neural", "NeuralCloth", "Replay", "ReplayCloth",
        "SharcUpdate", "SharcUpdateCloth", "SharcResolve", "SharcQuery", "SharcQueryCloth",
        "CameraVolume", "CameraVolumeCloth", "VisibleCameraVolume", "VisibleCameraVolumeCloth",
        "VisibleRealtime", "VisibleRealtimeCloth", "TreeWind", "Grass", "Terrain"};
    const std::string name = names[static_cast<std::size_t>(program)];
    const bool glsl = program >= VansPathTracingProgram::TreeWind;
    const auto size = program == VansPathTracingProgram::Terrain ? 36u :
        program == VansPathTracingProgram::TreeWind ? 128u : program == VansPathTracingProgram::Grass ? 24u :
        program == VansPathTracingProgram::Skin || program >= VansPathTracingProgram::Realtime ? 8u :
        program == VansPathTracingProgram::ReGIR ? 16u : 0u;
    const bool front = program >= VansPathTracingProgram::VisibleCameraVolume && !glsl;
    return MakeComputeShaderEntry("PathTracing/" + name + (front ? PTFrontProgramSuffix : ""), "EngineAssets/Shaders/PathTracing",
        size, name + (glsl ? ".comp" : ".comp.hlsl"));
}
VansShaderEntry MakeGIWorldShaderEntry(VansGIWorldProgram program)
{
    const auto& entry = GIWorldShaders.at(static_cast<std::size_t>(program));
    const std::string stem = entry.sourceStem;
    return MakeComputeShaderEntry(std::string(GIWorldShaderDirectory) + "/" + stem,
        std::string("EngineAssets/Shaders/") + GIWorldShaderDirectory,
        entry.pushConstantSize, stem + ".comp");
}

VansShaderEntry MakeGIOffscreenLightingShaderEntry(bool worldEnabled)
{
    const std::string name = worldEnabled ? "GIOffscreenWorldLighting" : "GIOffscreenLighting";
    return MakeComputeShaderEntry(name, GIPointLightShaderDirectory,
        sizeof(VansGIProbeDispatchParameters), name + ".comp");
}

void VisitBuiltInShaderPrograms(VansShaderTargetCapabilities target, VansBuiltInShaderSet set,
    const std::function<void(VansShaderEntry&&)>& visit)
{
    const auto RegisterGraphicsShader = [&](const std::string& name, VansShaderEntry entry,
        const char* materialPass = nullptr)
    {
        if (materialPass)
            entry.materialPasses.emplace_back(materialPass);
        visit(MakeGraphicsShaderEntry(name, std::move(entry)));
    };
    const auto RegisterComputeShader = [&](std::string name, std::string path, int pushConstantSize = 0)
    {
        visit(MakeComputeShaderEntry(std::move(name), std::move(path), pushConstantSize));
    };
    const auto RegisterComputeShaderFile = [&](std::string name, std::string path, std::string file,
        int pushConstantSize = 0)
    {
        visit(MakeComputeShaderEntry(std::move(name), std::move(path), pushConstantSize, std::move(file)));
    };
    const auto RegisterRayTracingShader = [&](std::string name, std::string path, int pushConstantSize = 0)
    {
        if (target.rayTracing) visit(MakeRayTracingShaderEntry(std::move(name), std::move(path), pushConstantSize));
    };

    if (target.features.terrain)
    {
        RegisterComputeShaderFile("TerrainRvtBake", "EngineAssets/Shaders/Terrain/Rvt", "TerrainRvtBake.comp", 16);
        RegisterComputeShaderFile("TerrainRvtFeedback", "EngineAssets/Shaders/TerrainRvtFeedback",
            "TerrainRvtFeedback.comp", 32);
        if (target.features.pcg && target.features.decals)
            RegisterComputeShaderFile("TerrainRvtDecalBake", "EngineAssets/Shaders/TerrainRvtDecalBake",
                "TerrainRvtDecalBake.comp", 32);
    }
    RegisterComputeShaderFile("ClothSurfaceFrames","EngineAssets/Shaders/ClothDeformation","ClothSurfaceFrames.comp");
    RegisterComputeShaderFile("ClothSkinCache","EngineAssets/Shaders/ClothDeformation","ClothSkinCache.comp");
    RegisterComputeShaderFile("ClothPackVertices","EngineAssets/Shaders/ClothDeformation","ClothPackVertices.comp",16);
    RegisterComputeShaderFile("CrowdPrepare", "EngineAssets/Shaders/Crowd", "CrowdPrepare.comp", 32);
    VansShaderEntry crowdSurface{
        "CrowdSurface", "EngineAssets/Shaders/Crowd", VK_TRUE, VK_TRUE,
        VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT, 12, false, false,
        VansGBufferColorAttachmentCount
    };
    crowdSurface.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "CrowdSurface.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "../UnLit/Deferred/UnLit.frag"},
    };
    RegisterGraphicsShader("CrowdSurface", std::move(crowdSurface));
    VansShaderEntry crowdShadow{
        "CrowdShadow", "EngineAssets/Shaders/Crowd", VK_TRUE, VK_TRUE,
        VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, 12, false, false, 0
    };
    crowdShadow.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "CrowdShadow.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "../Shadow/Shadow.frag"},
    };
    RegisterGraphicsShader("CrowdShadow", std::move(crowdShadow));

    // -----------------------------------------------------------------------
    // Step 1: Register all shaders by name (one entry per unique shader)
    // -----------------------------------------------------------------------

    RegisterGraphicsShader("Unlit", {
        "Unlit",
        "EngineAssets/Shaders/UnLit/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGBufferColorAttachmentCount
    }, VansPass::GBUFFER);

    VansShaderEntry unlitAlphaTest{
        "UnlitAlphaTest",
        "EngineAssets/Shaders/UnLit/AlphaTest",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGBufferColorAttachmentCount
    };
    unlitAlphaTest.explicitStageFiles = {
        { VK_SHADER_STAGE_VERTEX_BIT, "../Deferred/UnLit.vert" },
        { VK_SHADER_STAGE_FRAGMENT_BIT, "UnLitAlphaTest.frag" },
    };
    unlitAlphaTest.materialPasses = { VansPass::GBUFFER };
    RegisterGraphicsShader("UnlitAlphaTest", std::move(unlitAlphaTest));

    // Cascade shadows are depth-only. Punctual tiles have a positive viewport height.
    const auto shadowPass = [&](const std::string& name, const std::string& folder, bool punctual,
        VkCullModeFlags cull, const char* sharedVertex = nullptr) {
        if (punctual && !target.features.punctualShadows) return;
        VansShaderEntry shader{name, "EngineAssets/Shaders/" + folder, VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, cull};
        if (punctual) shader.frontFace = VK_FRONT_FACE_CLOCKWISE;
        else shader.colorAttachmentCount = 0;
        if (sharedVertex) shader.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, sharedVertex},
            {VK_SHADER_STAGE_FRAGMENT_BIT, name + ".frag"}};
        RegisterGraphicsShader(name, std::move(shader), punctual ? VansPass::PUNCTUAL_SHADOW : VansPass::SHADOW);
    };
    shadowPass("Shadow", "Shadow", false, VK_CULL_MODE_NONE);
    shadowPass("ShadowAlphaTest", "Shadow/AlphaTest", false, VK_CULL_MODE_NONE);
    shadowPass("PunctualShadow", "PunctualShadow", true, VK_CULL_MODE_BACK_BIT);
    shadowPass("PunctualShadowAlphaTest", "PunctualShadow/AlphaTest", true, VK_CULL_MODE_BACK_BIT);

    const auto materialSurface = [&](const std::string& name, const std::string& source) {
        VansShaderEntry shader{name, "EngineAssets/Shaders/" + source + "/Deferred",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
            0, false, false, VansGBufferColorAttachmentCount};
        shader.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, "../../Common/DeformedSurface.vert"},
            {VK_SHADER_STAGE_FRAGMENT_BIT, source + ".frag"}};
        RegisterGraphicsShader(name, std::move(shader), VansPass::GBUFFER);
    };
    if (target.lightingFeatures.skin) materialSurface("Skin", "UnlitSkin");
    if (target.lightingFeatures.subsurface) materialSurface("Subsurface", "Subsurface");
    if (target.lightingFeatures.cloth)
    {
        RegisterGraphicsShader("Cloth", {
            "Cloth",
            "EngineAssets/Shaders/Cloth/Deferred",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            0, false, false, VansGBufferColorAttachmentCount
        }, VansPass::GBUFFER);

        shadowPass("ClothShadow", "Cloth/Shadow", false, VK_CULL_MODE_NONE, "../../Shadow/AlphaTest/ShadowAlphaTest.vert");
        shadowPass("ClothPunctualShadow", "Cloth/PunctualShadow", true, VK_CULL_MODE_NONE,
            "../../PunctualShadow/AlphaTest/PunctualShadowAlphaTest.vert");
    }

    const auto captureSurface = [&](const std::string& name, const std::string& folder,
        const std::string& vertex, const char* pass, VkCullModeFlags cull = VK_CULL_MODE_NONE) {
        if (!target.features.capture) return;
        VansShaderEntry shader{name, "EngineAssets/Shaders/" + folder, VK_TRUE, VK_FALSE,
            VK_COMPARE_OP_LESS_OR_EQUAL, cull, 0, false, false, 0};
        shader.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, vertex + ".vert"},
            {VK_SHADER_STAGE_FRAGMENT_BIT, name + ".frag"}};
        RegisterGraphicsShader(name, std::move(shader), pass);
    };
    if (target.features.hair)
    {
        const auto hairPass = [&](const std::string& suffix, const char* pass) {
            const auto name = "Hair" + suffix;
            RegisterGraphicsShader(name, {name, "EngineAssets/Shaders/Hair/" + suffix, VK_TRUE, VK_FALSE,
                VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, 0, false, false, 1, true}, pass);
        };
        hairPass("Visibility", VansPass::HAIR_VISIBILITY);
        shadowPass("HairShadow", "Hair/Shadow", false, VK_CULL_MODE_NONE);
        if (target.features.punctualShadows)
        {
            RegisterGraphicsShader("HairPunctualShadow", {"HairPunctualShadow", "EngineAssets/Shaders/Hair/PunctualShadow",
                VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE}, VansPass::PUNCTUAL_SHADOW);
        }

        const auto hairResolve = [&](const std::string& name, int bytes, bool seed) {
            VansShaderEntry shader{name, "EngineAssets/Shaders/Hair/DepthResolve", !seed, !seed,
                seed ? VK_COMPARE_OP_NEVER : VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE, bytes, false, false, seed ? 1 : 0, seed};
            shader.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, "HairDepthResolve.vert"},
                {VK_SHADER_STAGE_FRAGMENT_BIT, name + ".frag"}};
            RegisterGraphicsShader(name, std::move(shader));
        };
        hairResolve("HairDepthResolve", 0, false);
        hairResolve("HairPackedDepthResolve", sizeof(VansTransparencyResolveParamsGPU), false);
        hairResolve("HairPackedLightingSeed", sizeof(VansTransparencyResolveParamsGPU), true);
        hairPass("Lighting", VansPass::HAIR_LIGHTING);
        hairPass("LightingSky", VansPass::HAIR_LIGHTING_SKY);

        hairPass("LightingMedia", VansPass::HAIR_LIGHTING_MEDIA);
        hairPass("LightingMediaSky", VansPass::HAIR_LIGHTING_MEDIA_SKY);
        RegisterGraphicsShader("HairComposite", {
            "HairComposite",
            "EngineAssets/Shaders/Hair/Composite",
            VK_FALSE, VK_FALSE, VK_COMPARE_OP_NEVER, VK_CULL_MODE_NONE,
            0u, false, false, -1, false, 0, true
        });

        captureSurface("HairCapture", "Hair/Capture", "HairCapture", VansPass::TRANSPARENCY_CAPTURE);
        captureSurface("HairQueryCapture", "Hair/Capture", "HairCapture", VansPass::HAIR_QUERY_CAPTURE);
        captureSurface("HairQueryCaptureSky", "Hair/Capture", "HairCapture", VansPass::HAIR_QUERY_CAPTURE_SKY);

        if (target.features.capture && target.features.clouds)
        {
            RegisterComputeShaderFile("CloudHairLightingPrefix", "EngineAssets/Shaders/Cloud", "CloudHairLightingPrefix.comp", sizeof(VansTransparencyResolveParamsGPU));
            RegisterComputeShaderFile("CloudHairPackedLightingPrefix", "EngineAssets/Shaders/Cloud", "CloudHairPackedLightingPrefix.comp", sizeof(VansTransparencyResolveParamsGPU));
        }
        if (VansGraphics::kRenderDiagnostics && target.debugPreviews) RegisterComputeShader("HairDebug", "EngineAssets/Shaders/Hair/Debug");
    }
    if (target.features.capture)
    {
        VansShaderEntry transparencyComposite{"TransparencyComposite", "EngineAssets/Shaders/Transparency",
            VK_FALSE,VK_FALSE,VK_COMPARE_OP_NEVER,VK_CULL_MODE_NONE,sizeof(VansTransparencyResolveParamsGPU),false,false,1};
        transparencyComposite.explicitStageFiles={{VK_SHADER_STAGE_VERTEX_BIT,"TransparencyComposite.vert"},
            {VK_SHADER_STAGE_FRAGMENT_BIT,"TransparencyComposite.frag"}};
        RegisterGraphicsShader("TransparencyComposite",transparencyComposite);
    }

    RegisterGraphicsShader("TransparentSimpleColor", {
        "TransparentSimpleColor",
        "EngineAssets/Shaders/UnlitTransparent/SimpleColor",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, true
    }, VansPass::FORWARD_TRANSPARENT);

    captureSurface("SimpleColorCapture", "UnlitTransparent/SimpleColor", "SimpleColorCapture", VansPass::TRANSPARENCY_CAPTURE);
    VansShaderEntry transmissionGlass = {
        "TransmissionGlass",
        "EngineAssets/Shaders/Transmission/Glass",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false
    };
    transmissionGlass.enablePremultipliedAlphaBlend = true;
    transmissionGlass.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "TransmissionGlass.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "TransmissionGlass.frag"}
    };
    RegisterGraphicsShader("TransmissionGlass", transmissionGlass, VansPass::FORWARD_TRANSPARENT);
    captureSurface("TransmissionGlassCapture", "Transmission/Glass", "TransmissionGlassCapture",
        VansPass::TRANSPARENCY_CAPTURE, VK_CULL_MODE_BACK_BIT);

    VansShaderEntry lighting{"Deferred", "EngineAssets/Shaders/Deferred",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_NEVER, VK_CULL_MODE_NONE, 0, false, false, target.features.ssgi ? 2u : 1u};
    const auto surface = [&](const char* name, const char* pass, const char* vertex, const char* fragment) {
        lighting.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, vertex}, {VK_SHADER_STAGE_FRAGMENT_BIT, fragment}};
        RegisterGraphicsShader(name, lighting, pass);
    };
    surface("Deferred", VansPass::DEFERRED, "Standard.vert", "Deferred.frag");
    surface("DeferredThin", VansPass::THIN, "Thin.vert", "Thin.frag");
    // 调试只替换显示颜色。第二个附件输出透明黑，保留主光照的漫反射历史。
#ifndef FOREST_SHIPPING
    lighting.colorAttachmentBlends.assign(lighting.colorAttachmentCount, "alpha");
    surface("DeferredProbe", VansPass::PROBE_VIEW, "Deferred.vert", "ProbeView.frag");
#endif

    RegisterGraphicsShader("Postprocess", {
        "Postprocess",
        "EngineAssets/Shaders/PostProcess",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        0, false
    }, VansPass::POST_PROCESS);

    RegisterGraphicsShader("ForestUI", {
        "ForestUI", "EngineAssets/Shaders/ForestUI",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        8, false, false, 1
    });

    RegisterGraphicsShader("SkyMotionVector", {
        "SkyMotionVector",
        "EngineAssets/Shaders/SkyMotionVector",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 1
    });



    if (target.features.vegetation)
    {
        RegisterGraphicsShader("GrassGBuffer", {
            "GrassGBuffer",
            "EngineAssets/Shaders/Grass/Deferred",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            sizeof(GrassDrawPushConstants), false, false, VansGBufferColorAttachmentCount  // P1: LOD distance parameters, 8 bytes.
        }, VansPass::GBUFFER);

        // 草先确定 alpha/depth 覆盖，再让同一表面 shader 只处理最终可见片元。
        VansShaderEntry grassDepth{
            "GrassDepth", "EngineAssets/Shaders/Grass/Depth",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            sizeof(GrassDrawPushConstants), false, false, VansGBufferColorAttachmentCount
        };
        grassDepth.colorWriteMask = 0;
        grassDepth.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"../Deferred/Grass.vert"},
            {VK_SHADER_STAGE_FRAGMENT_BIT,"GrassDepth.frag"}};
        RegisterGraphicsShader("GrassDepth", std::move(grassDepth));
        VansShaderEntry grassVisible{
            "GrassVisible", "EngineAssets/Shaders/Grass/Visible",
            VK_TRUE, VK_FALSE, VK_COMPARE_OP_EQUAL, VK_CULL_MODE_NONE,
            sizeof(GrassDrawPushConstants), false, false, VansGBufferColorAttachmentCount
        };
        grassVisible.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"../Deferred/Grass.vert"},
            {VK_SHADER_STAGE_FRAGMENT_BIT,"GrassVisible.frag"}};
        RegisterGraphicsShader("GrassVisible", std::move(grassVisible));

        VansShaderEntry grassCascadeShadow{
            "GrassShadow", "EngineAssets/Shaders/Grass/Shadow",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            sizeof(GrassShadowPushConstants), false
        };
        grassCascadeShadow.colorAttachmentCount = 0;
        RegisterGraphicsShader("GrassShadow", std::move(grassCascadeShadow));

        RegisterGraphicsShader("TreeGBuffer", {
            "TreeGBuffer",
            "EngineAssets/Shaders/Tree/Deferred",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            sizeof(TreeDrawPushConstants), false, false, VansGBufferColorAttachmentCount
        });
    }
    const auto worldShadow = [&](const char* name, const char* path, uint32_t constants) {
        VansShaderEntry shadow{name, path, VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, constants, false};
        shadow.colorAttachmentCount = 0;
        RegisterGraphicsShader(name, std::move(shadow));
    };
    worldShadow("WorldShadow", "EngineAssets/Shaders/WorldShadow", 0);
    if (target.features.vegetation) worldShadow("TreeWorldShadow", "EngineAssets/Shaders/Tree/WorldShadow", 48);
    if (target.features.terrain) worldShadow("TerrainWorldShadow", "EngineAssets/Shaders/Terrain/WorldShadow", 80);
    if (target.features.vegetation)
    {
        RegisterGraphicsShader("TreeBillboard", {
            "TreeBillboard", "EngineAssets/Shaders/Tree/Billboard",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            sizeof(TreeDrawPushConstants), false, false, VansGBufferColorAttachmentCount
        });

        VansShaderEntry treeCascadeShadow{
            "TreeShadow",
            "EngineAssets/Shaders/Tree/Shadow",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
            sizeof(TreeShadowPushConstants), false
        };
        treeCascadeShadow.colorAttachmentCount = 0;
        RegisterGraphicsShader("TreeShadow", std::move(treeCascadeShadow));

        VansShaderEntry treeBillboardShadow{
            "TreeBillboardShadow", "EngineAssets/Shaders/Tree/BillboardShadow",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            sizeof(TreeBillboardShadowPushConstants), false, false, 0
        };
        treeBillboardShadow.explicitStageFiles = {
            {VK_SHADER_STAGE_VERTEX_BIT, "TreeBillboardShadow.vert"},
            {VK_SHADER_STAGE_FRAGMENT_BIT, "../WorldShadow/TreeWorldShadow.frag"},
        };
        RegisterGraphicsShader("TreeBillboardShadow", std::move(treeBillboardShadow));
    }

    RegisterGraphicsShader("Emissive", {
        "Emissive",
        "EngineAssets/Shaders/Emissive/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGBufferColorAttachmentCount
    }, VansPass::GBUFFER);

    // Only PT packages need the forward variants without raster media inputs.
    const auto particleSurface = [&](const std::string& name, VansShaderEntry entry)
    {
        if (set==VansBuiltInShaderSet::Package && target.rayTracing && target.screenProbeRayQuery &&
            (!target.packagePathTracing || target.packagePathTracing->mode!=VansRenderMode::Raster))
            RegisterGraphicsShader("PathTracing/"+name,entry);
        RegisterGraphicsShader(name,std::move(entry));
    };
    RegisterComputeShaderFile("ParticleBatch","EngineAssets/Shaders/Particle","ParticleBatch.comp",80);
    RegisterComputeShaderFile("ParticleFrameArray","EngineAssets/Shaders/ParticleSixWay","ParticleFrameArray.comp",8);
    RegisterComputeShaderFile("ParticleFrameArrayHigh","EngineAssets/Shaders/ParticleSixWay","ParticleFrameArray.comp",8);
    RegisterComputeShaderFile("SmokeMoments","EngineAssets/Shaders/Smoke","SmokeMoments.comp",32);
    RegisterComputeShaderFile("SmokeMediumMoments","EngineAssets/Shaders/Smoke","SmokeMediumMoments.comp",32);
    RegisterComputeShaderFile("VolumeLighting","EngineAssets/Shaders/Smoke","VolumeLighting.comp");
    RegisterComputeShaderFile("ParticleBlock","EngineAssets/Shaders/Particle","ParticleBlock.comp",80);
    RegisterComputeShaderFile("ParticlePrefix","EngineAssets/Shaders/Particle","ParticlePrefix.comp",80);
    RegisterComputeShaderFile("ParticleMerge","EngineAssets/Shaders/Particle","ParticleMerge.comp",80);
    RegisterComputeShaderFile("ParticleGather","EngineAssets/Shaders/Particle","ParticleGather.comp",80);
    // Particle billboard shader.
    // - Depth test enabled and depth write disabled for transparent pass.
    // - CULL_NONE keeps billboards visible from both sides.
    // - Standard alpha blend. Other output modes are explicit SpriteCard programs.
    // - Push constant: 16 bytes, vec4 spriteSheetParams.
    VansShaderEntry particle{
        "Particle",
        "EngineAssets/Shaders/Particle",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        16, true
    };
    particle.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"Particle.vert"},{VK_SHADER_STAGE_FRAGMENT_BIT,"Particle.frag"}};
    for (const std::string name:{"ParticleDecal","ParticleDistortion"})
    {
        auto effect=particle;
        effect.name=name;
        effect.explicitStageFiles={{VK_SHADER_STAGE_VERTEX_BIT,name=="ParticleDecal" ? "ParticleDecal.vert" : "Particle.vert"},
            {VK_SHADER_STAGE_FRAGMENT_BIT,name+".frag"}};
        if (name=="ParticleDecal") particleSurface(name,std::move(effect));
        else RegisterGraphicsShader(name,std::move(effect));
    }
    particleSurface("Particle", std::move(particle));

    for (const std::string output : {"Alpha", "Additive", "HalfBlendAdd"})
        for (const bool soft : {false,true})
        {
            const auto name = "ParticleCard" + output + (soft ? "Soft" : "");
            VansShaderEntry card{
                name, "EngineAssets/Shaders/ParticleCard",
                VK_TRUE,VK_FALSE,VK_COMPARE_OP_LESS_OR_EQUAL,VK_CULL_MODE_NONE,
                // sheet/style/material/breakup 四个 vec4，覆盖 VS/PS 的完整常量范围。
                64,output == "Alpha"
            };
            card.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"ParticleCard.vert"},
                {VK_SHADER_STAGE_FRAGMENT_BIT,soft ? "ParticleCardSoft.frag" : "ParticleCard.frag"}};
            card.enableAdditiveBlend = output == "Additive";
            card.enablePremultipliedAlphaBlend = output == "HalfBlendAdd";
            particleSurface(name,std::move(card));
        }

    if (target.features.weather) for (const std::string name : {"RainStreak", "RainSplash"})
    {
        const bool splash = name == "RainSplash";
        VansShaderEntry draw{name, "EngineAssets/Shaders/Weather", splash ? VK_TRUE : VK_FALSE, VK_FALSE,
            splash ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE, 0, false};
        draw.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, name + ".vert"}, {VK_SHADER_STAGE_FRAGMENT_BIT, name + ".frag"}};
        draw.enablePremultipliedAlphaBlend = !splash;
        draw.enableAdditiveBlend = splash;
        particleSurface(name, std::move(draw));
        if (!target.features.capture) continue;
    		const std::string sourceName = std::string(name) + "Source";
    		VansShaderEntry capture{sourceName, "EngineAssets/Shaders/Weather",
    			splash ? VK_TRUE : VK_FALSE, VK_FALSE,
    			splash ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE, 24, false};
    		capture.colorAttachmentCount = 0;
    		capture.explicitStageFiles = {
    			{VK_SHADER_STAGE_VERTEX_BIT, splash ? "RainSplashSource.vert" : "RainStreak.vert"},
    			{VK_SHADER_STAGE_FRAGMENT_BIT, sourceName + ".frag"}
    		};
    		RegisterGraphicsShader(sourceName, std::move(capture));
    	}

    VansShaderEntry ribbon{
        "ParticleRibbon", "EngineAssets/Shaders/ParticleRibbon",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        16, true
    };
    ribbon.explicitStageFiles = {
        { VK_SHADER_STAGE_VERTEX_BIT, "ParticleRibbon.vert" },
        { VK_SHADER_STAGE_FRAGMENT_BIT, "ParticleRibbon.frag" },
    };
    particleSurface("ParticleRibbon", std::move(ribbon));
    // 软交界按资产选择独立程序；关闭时不声明场景深度采样器。
    VansShaderEntry ribbonSoft{
        "ParticleRibbonSoft", "EngineAssets/Shaders/ParticleRibbon",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        16, true
    };
    ribbonSoft.explicitStageFiles = {
        { VK_SHADER_STAGE_VERTEX_BIT, "ParticleRibbon.vert" },
        { VK_SHADER_STAGE_FRAGMENT_BIT, "ParticleRibbonSoft.frag" },
    };
    particleSurface("ParticleRibbonSoft", std::move(ribbonSoft));

    // Six-way smoke lighting particle shader.
    // - Keeps the regular transparent particle render state.
    // - Set 1 binds positive/negative axis lightmaps.
    // - 帧网格和六向材质参数。主光来自全局灯光数据。
    VansShaderEntry sixWay{
        "ParticleSixWay",
        "EngineAssets/Shaders/ParticleSixWay",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        64, true
    };
    sixWay.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"ParticleSixWay.vert"},{VK_SHADER_STAGE_FRAGMENT_BIT,"ParticleSixWay.frag"}};
    if (target.rayTracing)
    {
        auto indirect = sixWay;
        indirect.name = "ParticleSixWayGI";
        RegisterGraphicsShader("ParticleSixWayGI", std::move(indirect));
    }
    particleSurface("ParticleSixWay", std::move(sixWay));

    if (target.features.capture)
    {
        const auto captureParticle = [&](const std::string& name, const std::string& folder,
            const std::string& vertex, const std::string& fragment)
        {
            VansShaderEntry capture{name+"Capture", folder,
                VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
                VANS_TRANSPARENCY_PARTICLE_PUSH_BYTES, false};
            capture.colorAttachmentCount = 0;
            capture.materialPasses = {VansPass::TRANSPARENCY_CAPTURE};
            capture.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,vertex},{VK_SHADER_STAGE_FRAGMENT_BIT,fragment}};
            RegisterGraphicsShader(name+"Capture", std::move(capture));
        };
        captureParticle("Particle", "EngineAssets/Shaders/Particle", "ParticleCapture.vert", "ParticleCapture.frag");
        captureParticle("ParticleDecal","EngineAssets/Shaders/Particle","ParticleDecalCapture.vert","ParticleDecalCapture.frag");
        captureParticle("ParticleDistortion","EngineAssets/Shaders/Particle","ParticleCapture.vert","ParticleDistortionCapture.frag");
        captureParticle("ParticleSixWay", "EngineAssets/Shaders/ParticleSixWay", "ParticleSixWayCapture.vert", "ParticleSixWayCapture.frag");
        if (target.rayTracing)
            captureParticle("ParticleSixWayGI", "EngineAssets/Shaders/ParticleSixWay", "ParticleSixWayCapture.vert", "ParticleSixWayCapture.frag");
        for (const bool soft : {false,true})
        {
            const std::string suffix = soft ? "Soft" : "";
            captureParticle("ParticleRibbon"+suffix, "EngineAssets/Shaders/ParticleRibbon", "ParticleRibbonCapture.vert",
                "ParticleRibbon"+suffix+"Capture.frag");
            for (const std::string output : {"Alpha", "Additive", "HalfBlendAdd"})
                captureParticle("ParticleCard"+output+suffix, "EngineAssets/Shaders/ParticleCard", "ParticleCardCapture.vert",
                    "ParticleCard"+suffix+"Capture.frag");
        }
    }

    if (target.features.decals)
    {
        const auto decal = [&](const std::string& name, const char* pass) {
            RegisterGraphicsShader(name, {name, "EngineAssets/Shaders/" + name,
                VK_TRUE, VK_FALSE, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_CULL_MODE_FRONT_BIT, 0, false, true}, pass);
        };
        decal("Decal", VansPass::DECAL_MODIFIER);
        if (target.features.pcg)
        {
            decal("RoadDecal", VansPass::ROAD_DECAL_MODIFIER);
            decal("SplineDecal", VansPass::SPLINE_DECAL_MODIFIER);
            if (target.features.terrain)
                RegisterGraphicsShader("TerrainRvtDecalResolve", {"TerrainRvtDecalResolve", "EngineAssets/Shaders/TerrainRvtDecalResolve",
                    VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE, 0, false, false, 3});
        }
    }

    // -----------------------------------------------------------------------


    if (target.features.water)
    {
        VansShaderEntry waterGBufferShader{
            "WaterGBuffer", "EngineAssets/Shaders/Water/WaterGBuffer",
            VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            sizeof(WaterPatchPushConstant), false
        };
        waterGBufferShader.colorAttachmentCount = 4;
        RegisterGraphicsShader("WaterGBuffer", std::move(waterGBufferShader));

        VansShaderEntry waterCompositeShader{
            "WaterComposite", "EngineAssets/Shaders/Water/WaterComposite",
            VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
            0, false
        };
        waterCompositeShader.colorAttachmentCount = 1;
        RegisterGraphicsShader("WaterComposite", std::move(waterCompositeShader));
    }
    if (target.features.terrain)
    {
        RegisterGraphicsShader("Terrain", {
            "Terrain", "EngineAssets/Shaders/Terrain/Deferred",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            0, false, false, VansGBufferColorAttachmentCount
        });
    }

    RegisterGraphicsShader("PBREmissive", {
        "PBREmissive",
        "EngineAssets/Shaders/Emissive/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGBufferColorAttachmentCount
    }, VansPass::GBUFFER);
    if (target.features.terrain)
    {
        VansShaderEntry terrainCascadeShadow{
            "TerrainShadow", "EngineAssets/Shaders/Terrain/Shadow",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            sizeof(int), false
        };
        terrainCascadeShadow.colorAttachmentCount = 0;
        RegisterGraphicsShader("TerrainShadow", std::move(terrainCascadeShadow));
        VansShaderEntry terrainTessShader{
            "TerrainTess", "EngineAssets/Shaders/Terrain/DeferredTess",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS, VK_CULL_MODE_NONE,
            0, false
        };
        terrainTessShader.colorAttachmentCount = VansGBufferColorAttachmentCount;
        terrainTessShader.primitiveTopology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
        terrainTessShader.patchControlPoints = 3;
        RegisterGraphicsShader("TerrainTess", std::move(terrainTessShader));
    }

    if (target.lightingFeatures.localReflectionProbe)
    {
        const auto capture = [&](const std::string& name, VkCullModeFlags cull, int pushBytes,
            const std::string& vertex, bool shadow = false) {
            VansShaderEntry shader{name, "EngineAssets/Shaders/ReflectionProbeCapture",
                VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, cull, pushBytes, false};
            shader.colorAttachmentCount = shadow ? 0 : 1;
            if (!shadow) shader.frontFace = VK_FRONT_FACE_CLOCKWISE;
            shader.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, vertex + ".vert"},
                {VK_SHADER_STAGE_FRAGMENT_BIT, name + ".frag"}};
            RegisterGraphicsShader(name, std::move(shader));
        };
        constexpr int captureBytes = sizeof(float) * (16 + 4 + 4 + 4);
        capture("ReflectionProbeCapture", VK_CULL_MODE_BACK_BIT, captureBytes, "ReflectionProbeCapture");
        if (target.lightingFeatures.cloth)
            capture("ClothProbeCapture", VK_CULL_MODE_NONE, captureBytes, "ReflectionProbeCapture");
        if (target.features.terrain)
            capture("TerrainProbeCapture", VK_CULL_MODE_BACK_BIT, 80, "TerrainProbeCapture");
        if (target.features.vegetation)
            for (const char* name : {"TreeProbeCapture", "TreeBillboardProbeCapture", "GrassProbeCapture"})
                capture(name, VK_CULL_MODE_NONE, 48, name);
        capture("ReflectionProbeSunShadow", VK_CULL_MODE_NONE, 80, "ReflectionProbeSunShadow", true);
        VansShaderEntry reflectionProbeCaptureSkyShader{
            "ReflectionProbeCaptureSky", "EngineAssets/Shaders/ReflectionProbeCaptureSky",
            VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
            0, false
        };
        reflectionProbeCaptureSkyShader.colorAttachmentCount = 1;
        RegisterGraphicsShader("ReflectionProbeCaptureSky", std::move(reflectionProbeCaptureSkyShader));
    }
	if (target.features.HasSkyCaptureSource())
	{
		RegisterComputeShader("PreConDiffuseEnvironment", "EngineAssets/Shaders/PreConDiffuseEnvironment");
		RegisterComputeShader("PreConSpecularEnvironment", "EngineAssets/Shaders/PreConSpecularEnvironment");
		RegisterComputeShaderFile("SkyEnvironmentCapture", "EngineAssets/Shaders/SkyLighting",
			"SkyEnvironmentCapture.comp", sizeof(VansSkyLighting::CapturePushConstants));
	}
	RegisterComputeShader("AmbientSkyTransmittance", "EngineAssets/Shaders/AmbientSkyTransmittance", sizeof(VansAmbientSkyCachePushConstants));
    if (target.features.ssgi)
    {
        RegisterComputeShaderFile("SSGI", "EngineAssets/Shaders/SSGI", "SSGI.comp");
        RegisterComputeShader("SSGIProbeCache", "EngineAssets/Shaders/SSGIProbeCache");
        RegisterComputeShaderFile("SSGIClipmapFilter","EngineAssets/Shaders/SSGI","SSGIClipmapFilter.comp");
        if (target.rayTracing)
        {
            RegisterComputeShaderFile("SSGIDirectionalProbeCache","EngineAssets/Shaders/SSGIProbeCache","SSGIDirectionalProbeCache.comp");
            RegisterComputeShaderFile("SSGIDirectionalReconstruct","EngineAssets/Shaders/SSGI","SSGIDirectionalReconstruct.comp");
            RegisterComputeShaderFile("SSGIPartitionProbeCache","EngineAssets/Shaders/SSGIProbeCache","SSGIPartitionProbeCache.comp",sizeof(uint32_t));
            if (target.screenProbeRayQuery)
                RegisterComputeShaderFile("SSGIPartitionNearTrace","EngineAssets/Shaders/SSGIProbeCache","SSGIPartitionNearTrace.comp",4u*sizeof(uint32_t));
            RegisterComputeShaderFile("SSGIUniformProbeSurface","EngineAssets/Shaders/SSGIProbeCache","SSGIUniformProbeSurface.comp",sizeof(float));
            RegisterComputeShaderFile("SSGIPartitionReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionReconstruct.comp",sizeof(uint32_t));
            RegisterComputeShaderFile("SSGIPartitionIrradianceReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionIrradianceReconstruct.comp",sizeof(uint32_t));
#ifndef FOREST_SHIPPING
            RegisterComputeShaderFile("SSGIPartitionScreenReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionScreenReconstruct.comp");
            RegisterComputeShaderFile("SSGIPartitionWorldFallbackReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionWorldFallbackReconstruct.comp");
            RegisterComputeShaderFile("SSGIReconstructCompare","EngineAssets/Shaders/SSGI","SSGIReconstructCompare.comp");
            RegisterComputeShaderFile("SSGIFilteredCoverage","EngineAssets/Shaders/SSGI","SSGIFilteredCoverage.comp");
#endif
            RegisterComputeShader("SSGIAtrous", "EngineAssets/Shaders/SSGIAtrous", sizeof(VansSSGIAtrousPushConstants));
            RegisterComputeShader("GIReceiverVisibilityPrepare", "EngineAssets/Shaders/GIReceiverVisibilityPrepare", 32);
            if (kRenderDiagnostics) RegisterComputeShaderFile("GIReceiverVisibilityAlternate", "EngineAssets/Shaders/GIReceiverVisibilityPrepare",
                "GIReceiverVisibilityAlternate.comp", 32);
            RegisterComputeShader("GIReceiverVisibilityReproject", "EngineAssets/Shaders/GIReceiverVisibilityReproject", 80);
            RegisterComputeShader("GIReceiverVisibilityInvalidate", "EngineAssets/Shaders/GIReceiverVisibilityInvalidate", 96);
            RegisterRayTracingShader("GIReceiverBias", "EngineAssets/Shaders/GIReceiverBias");
            RegisterRayTracingShader("GIReceiverVisibilityTrace", "EngineAssets/Shaders/GIReceiverVisibilityTrace");
        }
        RegisterComputeShader("SSGITemporal", "EngineAssets/Shaders/SSGITemporal");
        RegisterComputeShaderFile("SSGIAdvanceLighting", "EngineAssets/Shaders/SSGI", "SSGIAdvanceLighting.comp");
    }
    RegisterComputeShader("HIZ", "EngineAssets/Shaders/HIZ");
    RegisterComputeShaderFile("HIZSeed", "EngineAssets/Shaders/HIZ_SEED", "HIZ_SEED.comp");
    if (target.features.NeedsOcclusionDepth()) RegisterComputeShader("OcclusionHIZ", "EngineAssets/Shaders/HIZ_OCCLUSION");
    if (target.features.occlusion)
    {
        RegisterComputeShader("MainCameraHiZCull", "EngineAssets/Shaders/MainCameraHiZCull", sizeof(VansMainCameraHiZCullPushConstants));
    }
    RegisterComputeShaderFile("MainOpaqueCompact", "EngineAssets/Shaders/MainOpaqueCompact",
        "MainOpaqueCompact.comp", 16);
    RegisterComputeShader("GTAODepth", "EngineAssets/Shaders/GTAO/Depth", sizeof(VansGTAOParameters));
    RegisterComputeShader("GTAOMain", "EngineAssets/Shaders/GTAO/Main", sizeof(VansGTAOParameters));
    RegisterComputeShader("GTAODenoise", "EngineAssets/Shaders/GTAO/Denoise");
	if (target.features.weather) RegisterComputeShaderFile("SurfaceWeatherRipple", "EngineAssets/Shaders/Weather", "SurfaceWeatherRipple.comp");
    RegisterComputeShader("ScreenSpaceShadow", "EngineAssets/Shaders/ScreenSpaceShadow");
	RegisterComputeShader("CascadeShadowMinMaxSeed", "EngineAssets/Shaders/CascadeShadowMinMaxSeed");
	RegisterComputeShader("CascadeShadowMinMaxReduce", "EngineAssets/Shaders/CascadeShadowMinMaxReduce");
    if (target.features.ssr)
    {
        RegisterComputeShader("SSRTrace", "EngineAssets/Shaders/SSR_TRACE", sizeof(glm::vec2));
        RegisterComputeShader("SSRTemporalAA", "EngineAssets/Shaders/SSR_TEMPORALAA", sizeof(glm::vec2));
    }
	if (target.features.physicalSky)
	{
		RegisterComputeShaderFile("AtmosphereTransmittance", "EngineAssets/Shaders/Atmosphere", "TransmittanceLUT.comp");
		RegisterComputeShaderFile("AtmosphereMultiScattering", "EngineAssets/Shaders/Atmosphere", "MultiScatteringLUT.comp");
		RegisterComputeShaderFile("AtmosphereSkyView", "EngineAssets/Shaders/Atmosphere", "SkyViewLUT.comp");
		RegisterComputeShaderFile("AtmosphereAerialPerspective", "EngineAssets/Shaders/Atmosphere", "AerialPerspective.comp");
	}
	RegisterComputeShaderFile("SceneMediaBackgroundResolve", "EngineAssets/Shaders/Transparency", "SceneMediaBackgroundResolve.comp");
    RegisterComputeShaderFile("VolumeScreenIntegrate", "EngineAssets/Shaders/Transparency", "VolumeScreenIntegrate.comp", 32);
    RegisterComputeShaderFile("VolumeScreenResolve", "EngineAssets/Shaders/Transparency", "VolumeScreenResolve.comp", 32);
    if (target.features.capture && target.features.weather)
    {
        RegisterComputeShaderFile("TransparencyRainSourceInit","EngineAssets/Shaders/Transparency","TransparencyRainSourceInit.comp",0);
        RegisterComputeShaderFile("TransparencyRainBackground","EngineAssets/Shaders/Transparency","TransparencyRainBackground.comp",sizeof(VansTransparencyResolveParamsGPU));
        RegisterComputeShaderFile("TransparencyRainBackgroundClear","EngineAssets/Shaders/Transparency","TransparencyRainBackgroundClear.comp",sizeof(VansTransparencyResolveParamsGPU));
        RegisterComputeShaderFile("TransparencyRainInverseClear","EngineAssets/Shaders/Transparency","TransparencyRainInverseClear.comp",0);
        RegisterComputeShaderFile("TransparencyRainPrefix","EngineAssets/Shaders/Transparency","TransparencyRainPrefix.comp",sizeof(VansTransparencyResolveParamsGPU));
    }
	if (target.features.capture)
	{
    	RegisterComputeShaderFile("TransparencyAllocate", "EngineAssets/Shaders/Transparency", "TransparencyAllocate.comp", sizeof(VansTransparencyCaptureParamsGPU));
    	RegisterComputeShaderFile("TransparencyScan", "EngineAssets/Shaders/Transparency", "TransparencyScan.comp", sizeof(VansTransparencyScanParamsGPU));
    	RegisterComputeShaderFile("TransparencySort", "EngineAssets/Shaders/Transparency", "TransparencySort.comp", sizeof(VansTransparencyCaptureParamsGPU));
    	RegisterComputeShaderFile("TransparencyPrepareMeasuredWindow", "EngineAssets/Shaders/Transparency",
    		"TransparencyPrepareMeasuredWindow.comp", sizeof(VansTransparencyMeasuredWindowParamsGPU));
	}
    if (target.features.capture && target.features.temporalUpscaling) RegisterComputeShaderFile("TransparencyTemporalOutput", "EngineAssets/Shaders/Transparency", "TransparencyTemporalOutput.comp", sizeof(VansTransparencyResolveParamsGPU));
    if (target.features.temporalUpscaling) RegisterComputeShaderFile("TemporalCompositionMasks", "EngineAssets/Shaders/TemporalUpscale", "TemporalCompositionMasks.comp", 2u*sizeof(std::uint32_t));
	if (target.features.capture) RegisterComputeShaderFile("TransparencySurfaceResolve", "EngineAssets/Shaders/Transparency", "TransparencySurfaceResolve.comp", sizeof(VansTransparencyResolveParamsGPU));
    if (target.features.capture && target.features.clouds) RegisterComputeShaderFile("CloudSurfacePrefix", "EngineAssets/Shaders/Cloud", "CloudSurfacePrefix.comp", sizeof(VansTransparencyResolveParamsGPU));
	RegisterComputeShaderFile("LocalMediaInjection", "EngineAssets/Shaders/Atmosphere", "LocalMediaInjection.comp");
	RegisterComputeShaderFile("NearMediaLighting", "EngineAssets/Shaders/Atmosphere", "NearMediaLighting.comp");
	RegisterComputeShaderFile("LocalMediaTemporalResolve", "EngineAssets/Shaders/Atmosphere", "LocalMediaTemporalResolve.comp");
	RegisterComputeShaderFile("LocalMediaIntegration", "EngineAssets/Shaders/Atmosphere", "LocalMediaIntegration.comp");
	RegisterComputeShaderFile("NearMediaUnifiedInjection", "EngineAssets/Shaders/Atmosphere", "NearMediaUnifiedInjection.comp");
	RegisterComputeShaderFile("VolumetricParticleTemporalResolve", "EngineAssets/Shaders/Atmosphere", "VolumetricParticleTemporalResolve.comp");
	if (target.features.clouds)
	{
    	RegisterComputeShaderFile("VolumetricCloudRayMarch", "EngineAssets/Shaders/Cloud", "CloudRayMarch.comp");
    	RegisterComputeShaderFile("VolumetricCloudShadow", "EngineAssets/Shaders/Cloud", "CloudShadow.comp");
	}
    RegisterComputeShader("TileLightBuild", "EngineAssets/Shaders/TileLight", sizeof(uint32_t));
    if (VansGraphics::kRenderDiagnostics && target.debugPreviews && target.features.punctualShadows)
    {
        RegisterComputeShader("PunctualShadowDebug", "EngineAssets/Shaders/PunctualShadowDebug");
    }
    RegisterComputeShader("ExposureLuminance", "EngineAssets/Shaders/PostProcess/ExposureLuminance");
    RegisterComputeShader("ExposureAdapt", "EngineAssets/Shaders/PostProcess/ExposureAdapt");
    RegisterComputeShader("BloomPrefilter", "EngineAssets/Shaders/PostProcess/BloomPrefilter");
    RegisterComputeShader("BloomDownsample", "EngineAssets/Shaders/PostProcess/BloomDownsample");
    RegisterComputeShader("BloomUpsample", "EngineAssets/Shaders/PostProcess/BloomUpsample");
    RegisterComputeShader("BloomShape", "EngineAssets/Shaders/PostProcess/BloomShape");
    RegisterComputeShader("BloomStreak", "EngineAssets/Shaders/PostProcess/BloomStreak", 16);
    if (target.depthOfField)
        RegisterComputeShader("DepthOfField", "EngineAssets/Shaders/PostProcess/DepthOfField");
    if (target.rayTracing)
    {
        RegisterComputeShader("GIPointLight", GIPointLightShaderDirectory, sizeof(VansGIProbeDispatchParameters));
        RegisterComputeShaderFile("GILightingHistogram", "EngineAssets/Shaders/GILightingWork", "GILightingHistogram.comp", sizeof(VansGIProbeDispatchParameters));
        RegisterComputeShaderFile("GILightingPrefix", "EngineAssets/Shaders/GILightingWork", "GILightingPrefix.comp");
        RegisterComputeShaderFile("GILightingScatter", "EngineAssets/Shaders/GILightingWork", "GILightingScatter.comp");
        for(const char* name:{"GIProbeQueueInit","GIProbeQueueClassify","GIProbeQueuePrefix","GIProbeQueueScatter","GIProbeQueueSelect","GIWorldProbeAllocate",
            "GIWorldProbeAllocatePrepare","GIWorldProbeAllocatePrepared"})
            RegisterComputeShaderFile(name,"EngineAssets/Shaders/GIProbeQueue",std::string(name)+".comp");
        RegisterComputeShaderFile("GIProbeQueueRetire", "EngineAssets/Shaders/GIProbeQueue",
            "GIProbeQueueRetire.comp", sizeof(uint32_t));
        RegisterComputeShaderFile("GIWorldProbeDemand", "EngineAssets/Shaders/GIProbeQueue", "GIWorldProbeDemand.comp", sizeof(glm::vec4));
        if (target.features.ssgi) for (const std::string name : {"GIWorldProbeDemandCollect",
            "GIWorldProbeDemandIndirect", "GIWorldProbeDemandSparse"})
            RegisterComputeShaderFile(name, "EngineAssets/Shaders/GIProbeQueue", name + ".comp", sizeof(glm::vec4));
        RegisterComputeShader("GIVisibilityUpdate", "EngineAssets/Shaders/GIVisibilityUpdate", sizeof(VansGIProbeDispatchParameters));
        RegisterComputeShader("GIProbeState", "EngineAssets/Shaders/GIProbeState", sizeof(VansGIProbeDispatchParameters));
        RegisterComputeShader("GIProbeGeometry", "EngineAssets/Shaders/GIProbeGeometry", sizeof(VansGIProbeDispatchParameters));
        if (VansGraphics::kRenderDiagnostics && target.debugPreviews)
        {
            RegisterComputeShader("GIRTPreview", "EngineAssets/Shaders/GIRTPreview", sizeof(GIRTPreviewPushConstant));
            RegisterComputeShaderFile("GIWorldPreview", "EngineAssets/Shaders/GIWorld", "GIWorldPreview.comp", sizeof(GIRTPreviewPushConstant));
        }
    }
    if (target.lightingFeatures.localReflectionProbe)
        RegisterComputeShader("ReflectionProbePrefilter", "EngineAssets/Shaders/ReflectionProbePrefilter", sizeof(VansReflectionProbeSystem::PrefilterPushConstants));
    if (target.features.vegetation)
    {
        RegisterComputeShader("GrassBoneSim", "EngineAssets/Shaders/GrassBoneSim", sizeof(GrassSimPushConstants));
        RegisterComputeShader("GrassCull", "EngineAssets/Shaders/GrassCull", sizeof(GrassCullPushConstants));
        RegisterComputeShaderFile("GrassCullNoHiZ", "EngineAssets/Shaders/GrassCull", "GrassCull.comp", sizeof(GrassCullNoHiZPushConstants));
        RegisterComputeShader("TreeWind", "EngineAssets/Shaders/TreeWind", sizeof(TreeWindPushConstants));
        RegisterComputeShader("TreeCull", "EngineAssets/Shaders/TreeCull", sizeof(TreeCullPushConstants));
        RegisterComputeShaderFile("TreeCullNoHiZ", "EngineAssets/Shaders/TreeCull", "TreeCull.comp", sizeof(TreeCullPushConstants));
    }
    if (target.features.temporalUpscaling)
    {
        RegisterComputeShader("ResolveOpaqueTemporalHints","EngineAssets/Shaders/TemporalHints/Resolve",sizeof(uint32_t)*2);
        RegisterComputeShader("ComposeOpaqueTemporalHints","EngineAssets/Shaders/TemporalHints/Compose",sizeof(uint32_t)*2);
        RegisterComputeShader("MergeOpaqueFSRMask","EngineAssets/Shaders/TemporalHints/MergeFSR",sizeof(uint32_t)*2);
    }
    if (target.features.water)
    {
        RegisterComputeShader("WaterWave", "EngineAssets/Shaders/Water/WaterWave");
        RegisterComputeShaderFile("WaterWaveParticleSplat", "EngineAssets/Shaders/Water/WaveParticle", "water_wp_splat.comp");
        RegisterComputeShaderFile("WaterWaveParticleFilterX", "EngineAssets/Shaders/Water/WaveParticle", "water_wp_filter_x.comp");
        RegisterComputeShaderFile("WaterWaveParticleFilterY", "EngineAssets/Shaders/Water/WaveParticle", "water_wp_filter_y.comp");
        RegisterComputeShaderFile("WaterWaveParticleDerivative", "EngineAssets/Shaders/Water/WaveParticle", "water_wp_derivative.comp");
        RegisterComputeShader("WaterFlowMap", "EngineAssets/Shaders/Water/FlowMap");
        RegisterComputeShader("WaterSSR", "EngineAssets/Shaders/Water/SSR");
    }
    if (target.features.water)
    {
        RegisterComputeShader("WaterRefraction", "EngineAssets/Shaders/Water/Refraction");
        RegisterComputeShader("WaterThickness", "EngineAssets/Shaders/Water/SSS");
        RegisterComputeShader("WaterVolume", "EngineAssets/Shaders/Water/Volume");
        RegisterComputeShader("WaterVolumeFilter", "EngineAssets/Shaders/Water/VolumeFilter");
        RegisterComputeShader("WaterFFTInit", "EngineAssets/Shaders/Water/FFT/Init");
        RegisterComputeShader("WaterFFTEvolve", "EngineAssets/Shaders/Water/FFT/Evolve");
        RegisterComputeShader("WaterFFTIter", "EngineAssets/Shaders/Water/FFT/Iter", sizeof(VansWaterFFT::IterPushConstants));
        RegisterComputeShader("WaterFFTExtract", "EngineAssets/Shaders/Water/FFT/Extract");
        RegisterComputeShader("WaterFFTExtractSlope", "EngineAssets/Shaders/Water/FFT/ExtractSlope");
    }
    RegisterRayTracingShader("RayTracingTest", "EngineAssets/Shaders/RayTracingTest", sizeof(VansGIProbeDispatchParameters));

    if (target.rayTracing && set == VansBuiltInShaderSet::Package)
    {
        const auto* pt = target.packagePathTracing;
        if (target.screenProbeRayQuery && (!pt || pt->mode != VansRenderMode::Raster))
        {
            using PT = VansPathTracingProgram;
            const auto integrator = [&](PT base, PT cloth)
            {
                visit(MakePathTracingShaderEntry(base));
                if (target.lightingFeatures.cloth) visit(MakePathTracingShaderEntry(cloth));
            };
            visit(MakePathTracingShaderEntry(PT::Skin));
            if (!pt || pt->mode == VansRenderMode::PathTracingReference)
            {
                visit(MakePathTracingShaderEntry(PT::LightPower));
                integrator(PT::Reference, PT::ReferenceCloth);
            }
            if (!pt || pt->mode == VansRenderMode::PathTracing)
            {
                visit(MakePathTracingShaderEntry(PT::ReGIR));
                if (kRenderDiagnostics && target.debugPreviews && (!pt ||
                    (pt->realtime.indirect==VansPathIndirect::PathTrace && pt->realtime.denoiser!=VansPathDenoiser::Off &&
                     pt->samplesPerPixel==1)))
                {
                    visit(MakePathGBufferEntry());
                    for (bool queue : {false,true})
                    {
                        visit(MakeGBufferIntegrator(false,queue));
                        if (target.lightingFeatures.cloth) visit(MakeGBufferIntegrator(true,queue));
                    }
                    for (auto stage : {PTQueueStage::Resume,PTQueueStage::Resolve})
                    {
                        visit(MakePathQueueStage(stage,false));
                        if (target.lightingFeatures.cloth) visit(MakePathQueueStage(stage,true));
                    }
                    visit(MakePathPrimaryShaderEntry());
                    visit(MakePrimaryIntegrator(false));
                    if (target.lightingFeatures.cloth) visit(MakePrimaryIntegrator(true));
                }
                visit(MakePathTracingShaderEntry(PT::LocalPower));
                if (!pt || (pt->realtime.indirect==VansPathIndirect::PathTrace && pt->realtime.denoiser!=VansPathDenoiser::Off))
                    integrator(PT::CameraVolume, PT::CameraVolumeCloth);
                if (!pt || pt->RequestsRR())
                {
                    integrator(PT::VisibleCameraVolume, PT::VisibleCameraVolumeCloth);
                    integrator(PT::VisibleRealtime, PT::VisibleRealtimeCloth);
                }
                if (!pt || pt->realtime.UsesReplay()) integrator(PT::Replay, PT::ReplayCloth);
                if (!pt || pt->RequestsSHaRC())
                {
                    integrator(PT::SharcUpdate, PT::SharcUpdateCloth);
                    visit(MakePathTracingShaderEntry(PT::SharcResolve));
                    integrator(PT::SharcQuery, PT::SharcQueryCloth);
                }
                if (!pt || pt->RequestsNRC()) integrator(PT::Neural, PT::NeuralCloth);
                // NRC falls back to the regular integrator when the SDK cannot initialize.
                if (!pt || !pt->realtime.UsesReplay()) integrator(PT::Realtime, PT::RealtimeCloth);
            }
            if (target.features.terrain)
                visit(MakePathTracingShaderEntry(VansPathTracingProgram::Terrain));
            if (target.features.vegetation)
                visit(MakePathTracingShaderEntry(VansPathTracingProgram::Grass));
        }
        for (std::size_t index = 0; index < GIWorldShaders.size(); ++index)
            visit(MakeGIWorldShaderEntry(static_cast<VansGIWorldProgram>(index)));
    }
}

bool PrepareShaderProgramForCook(const std::string& programId,
    const std::filesystem::path& sourceFolder, const std::vector<std::filesystem::path>& explicitFiles,
    const std::filesystem::path& includeRoot, const std::filesystem::path& artifactRoot,
    Vans::VansShaderArtifactSelection& selection, std::string& error,
    std::vector<std::filesystem::path>* sourceInputs, const std::vector<std::string>& featureDefines)
{
    Vans::VansShaderCompileRequest request;
    request.featureDefines = featureDefines;
    request.programId = programId;
    request.sourceFolder = sourceFolder;
    AddShaderIncludeRoots(request,includeRoot);
    request.artifactRoot = artifactRoot;
    if (!Vans::VansShaderCompiler::ResolveProgramStages(sourceFolder, explicitFiles, request.stages, error))
    {
        error = "Shader program '" + programId + "': " + error;
        return false;
    }
    return Vans::VansShaderArtifactCache::Get().PrepareForCook(request, selection, error, sourceInputs);
}

bool PrepareBuiltInShaderArtifacts(const std::filesystem::path& engineRoot,
    const std::filesystem::path& artifactRoot, VansShaderTargetCapabilities target,
    std::vector<Vans::VansShaderArtifactSelection>& output, std::string& error)
{
    const auto includeRoot = engineRoot / "EngineAssets" / "Shaders";
    std::vector<Vans::VansShaderArtifactSelection> programs;
    bool prepared = true;
    VisitBuiltInShaderPrograms(target, VansBuiltInShaderSet::Package, [&](VansShaderEntry&& entry)
    {
        if (!prepared)
            return;
        std::vector<std::filesystem::path> files;
        files.reserve(entry.explicitStageFiles.size());
        for (const auto& stage : entry.explicitStageFiles)
            files.emplace_back(stage.second);

        Vans::VansShaderArtifactSelection selection;
        const auto& name = entry.name;
        const bool deferred = name == "Deferred" || name == "DeferredThin";
        std::vector<std::string> defines;
        if (!kRenderDiagnostics && (deferred || name.find("SSGI") == 0)) defines.emplace_back("VANS_SHIPPING");
        if (!target.features.ssgi && (deferred || name == "DeferredProbe")) defines.emplace_back("VANS_NO_SSGI");
        if (!target.features.ssr && deferred) defines.emplace_back("VANS_NO_SSR");
        const auto& lighting = target.lightingFeatures;
        if (deferred)
        {
            if (!lighting.skin) defines.emplace_back("VANS_NO_SKIN_LIGHTING");
            if (!lighting.subsurface) defines.emplace_back("VANS_NO_SUBSURFACE");
            if (!lighting.cloth) defines.emplace_back("VANS_NO_CLOTH_LIGHTING");
        }
        // Shared includes are also consumed by glass, hair, GI, water, and probe capture.
        if (!lighting.foliageTransmission) defines.emplace_back("VANS_NO_FOLIAGE_TRANSMISSION");
        if (!target.features.punctualShadows) defines.emplace_back("VANS_NO_PUNCTUAL_SHADOWS");
        if (!target.features.clouds) defines.emplace_back("VANS_NO_CLOUDS");
        if (!target.features.weather) defines.emplace_back("VANS_NO_WEATHER");
        if (!lighting.rectLight) defines.emplace_back("VANS_NO_RECT_LIGHT");
        if (!lighting.localReflectionProbe) defines.emplace_back("VANS_NO_LOCAL_REFLECTION_PROBE");
        if (!target.features.decals && (deferred || name == "DeferredProbe")) defines.emplace_back("VANS_NO_DECALS");
        if (!target.features.vegetation && deferred)
            defines.emplace_back("VANS_NO_VEGETATION");
        if (!target.features.terrain && (deferred || name == "ScreenSpaceShadow"))
            defines.emplace_back("VANS_NO_TERRAIN");
        if (!target.features.water && (name == "SceneMediaBackgroundResolve" ||
            name == "VolumeScreenIntegrate" || name == "VolumeScreenResolve"))
            defines.emplace_back("VANS_NO_WATER");
        if (!target.features.pcg && (name == "WaterGBuffer" || name.find("Terrain") == 0))
            defines.emplace_back("VANS_NO_PCG");
        prepared = PrepareShaderProgramForCook(name, engineRoot / entry.relativePath, files,
            includeRoot, artifactRoot, selection, error, nullptr, defines);
        if (prepared)
            programs.push_back(std::move(selection));
    });
    if (prepared)
        output = std::move(programs);
    return prepared;
}
}

void RegisterEngineShaders(VansGraphics::VansShaderTargetCapabilities target)
{
    auto& reg = VansGraphics::VansShaderManager::Get();
    VansGraphics::VisitBuiltInShaderPrograms(target, VansGraphics::VansBuiltInShaderSet::Startup,
        [&](VansGraphics::VansShaderEntry&& entry) { reg.RegisterShader(std::move(entry)); });
}
