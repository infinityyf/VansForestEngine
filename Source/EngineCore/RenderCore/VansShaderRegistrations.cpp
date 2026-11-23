#include "VansShaderPrograms.h"
#include "VansShaderManager.h"
#include "../AssetCore/Importers/Shader/VansShaderArtifactCache.h"

#include <array>
#include <tuple>
#include "VansGBufferLayout.h"
#include "VansMaterial.h"
#include "VansMainCameraVisibility.h"
#include "TransparencyCore/VansTransparencyCaptureLayout.h"
#include "VegetationCore/VansVegetationSystem.h"
#include "WaterCore/VansWaterGeometryClipmap.h"
#include "WaterCore/VansWaterFFT.h"
#include "SkyLightingCore/VansSkyLighting.h"
#include "ReflectionProbeCore/VansReflectionProbeSystem.h"
#include "RayTracingCore/VansRayTracing.h"

namespace VansGraphics
{
namespace
{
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

VansShaderEntry MakeGIWorldShaderEntry(VansGIWorldProgram program)
{
    const auto& entry = GIWorldShaders.at(static_cast<std::size_t>(program));
    const std::string stem = entry.sourceStem;
    return MakeComputeShaderEntry(std::string(VansGIWorldShaderDirectory) + "/" + stem,
        std::string("EngineAssets/Shaders/") + VansGIWorldShaderDirectory,
        entry.pushConstantSize, stem + ".comp");
}

void VisitBuiltInShaderPrograms(VansShaderTargetCapabilities target, VansBuiltInShaderSet set,
    const std::function<void(VansShaderEntry&&)>& visit)
{
    const auto RegisterGraphicsShader = [&](const std::string& name, VansShaderEntry entry)
    {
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
        visit(MakeRayTracingShaderEntry(std::move(name), std::move(path), pushConstantSize));
    };

    RegisterComputeShaderFile("TerrainRvtBake", "EngineAssets/Shaders/Terrain/Rvt", "TerrainRvtBake.comp", 16);
    RegisterComputeShaderFile("TerrainRvtFeedback", "EngineAssets/Shaders/TerrainRvtFeedback",
        "TerrainRvtFeedback.comp", 32);
    RegisterComputeShaderFile("TerrainRvtDecalBake", "EngineAssets/Shaders/TerrainRvtDecalBake",
        "TerrainRvtDecalBake.comp", 32);
    RegisterComputeShaderFile("ClothSurfaceFrames","EngineAssets/Shaders/ClothDeformation","ClothSurfaceFrames.comp");
    RegisterComputeShaderFile("ClothSkinCache","EngineAssets/Shaders/ClothDeformation","ClothSkinCache.comp");
    RegisterComputeShaderFile("ClothPackVertices","EngineAssets/Shaders/ClothDeformation","ClothPackVertices.comp",16);
    RegisterComputeShaderFile("CrowdPrepare", "EngineAssets/Shaders/Crowd", "CrowdPrepare.comp", 32);
    VansGraphics::VansShaderEntry crowdSurface{
        "CrowdSurface", "EngineAssets/Shaders/Crowd", VK_TRUE, VK_TRUE,
        VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT, 12, false, false,
        VansGraphics::VansGBufferColorAttachmentCount
    };
    crowdSurface.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "CrowdSurface.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "../UnLit/Deferred/UnLit.frag"},
    };
    RegisterGraphicsShader("CrowdSurface", std::move(crowdSurface));
    VansGraphics::VansShaderEntry crowdShadow{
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
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    });

    VansGraphics::VansShaderEntry unlitAlphaTest{
        "UnlitAlphaTest",
        "EngineAssets/Shaders/UnLit/AlphaTest",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    };
    unlitAlphaTest.explicitStageFiles = {
        { VK_SHADER_STAGE_VERTEX_BIT, "../Deferred/UnLit.vert" },
        { VK_SHADER_STAGE_FRAGMENT_BIT, "UnLitAlphaTest.frag" },
    };
    unlitAlphaTest.materialPasses = { VansGraphics::VansPass::GBUFFER };
    RegisterGraphicsShader("UnlitAlphaTest", std::move(unlitAlphaTest));

    VansGraphics::VansShaderEntry cascadeShadow{
        "Shadow",
        "EngineAssets/Shaders/Shadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false
    };
    cascadeShadow.colorAttachmentCount = 0;
    RegisterGraphicsShader("Shadow", std::move(cascadeShadow));

    VansGraphics::VansShaderEntry cascadeShadowAlphaTest{
        "ShadowAlphaTest",
        "EngineAssets/Shaders/Shadow/AlphaTest",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false
    };
    cascadeShadowAlphaTest.colorAttachmentCount = 0;
    cascadeShadowAlphaTest.materialPasses = { VansGraphics::VansPass::SHADOW };
    RegisterGraphicsShader("ShadowAlphaTest", std::move(cascadeShadowAlphaTest));

    VansGraphics::VansShaderEntry punctualShadow = {
        "PunctualShadow",
        "EngineAssets/Shaders/PunctualShadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false
    };
    // 点光/聚光阴影图集的 tile 使用正高度 viewport，保持与采样端的图集 UV
    // 布局一致。这个 viewport 约定会让 winding 相对引擎其它 Y 翻转 pass 反向；
    // 因此这里把正面定义为顺时针，让 CullBack 能正确剔除位于模型内部的点光/
    // 聚光灯所看到的内侧背面，避免这些背面写入 shadowmap。
    punctualShadow.frontFace = VK_FRONT_FACE_CLOCKWISE;
    RegisterGraphicsShader("PunctualShadow", std::move(punctualShadow));

    VansGraphics::VansShaderEntry punctualShadowAlphaTest = {
        "PunctualShadowAlphaTest",
        "EngineAssets/Shaders/PunctualShadow/AlphaTest",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false
    };
    punctualShadowAlphaTest.frontFace = VK_FRONT_FACE_CLOCKWISE;
    punctualShadowAlphaTest.materialPasses = { VansGraphics::VansPass::PUNCTUAL_SHADOW };
    RegisterGraphicsShader("PunctualShadowAlphaTest", std::move(punctualShadowAlphaTest));

    VansGraphics::VansShaderEntry skin{
        "Skin",
        "EngineAssets/Shaders/UnlitSkin/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    };
    skin.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "../../Common/DeformedSurface.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "UnlitSkin.frag"}};
    RegisterGraphicsShader("Skin", std::move(skin));

    RegisterGraphicsShader("Cloth", {
        "Cloth",
        "EngineAssets/Shaders/Cloth/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    });

    // Cloth 复用现有阴影顶点路径，仅替换材质覆盖求值与本材质的双面状态。
    VansGraphics::VansShaderEntry clothShadow{
        "ClothShadow", "EngineAssets/Shaders/Cloth/Shadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, 0, false};
    clothShadow.colorAttachmentCount = 0;
    clothShadow.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "../../Shadow/AlphaTest/ShadowAlphaTest.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "ClothShadow.frag"}};
    clothShadow.materialPasses = {VansGraphics::VansPass::SHADOW};
    RegisterGraphicsShader("ClothShadow", std::move(clothShadow));

    VansGraphics::VansShaderEntry clothPunctualShadow{
        "ClothPunctualShadow", "EngineAssets/Shaders/Cloth/PunctualShadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, 0, false};
    clothPunctualShadow.frontFace = VK_FRONT_FACE_CLOCKWISE;
    clothPunctualShadow.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "../../PunctualShadow/AlphaTest/PunctualShadowAlphaTest.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "ClothPunctualShadow.frag"}};
    clothPunctualShadow.materialPasses = {VansGraphics::VansPass::PUNCTUAL_SHADOW};
    RegisterGraphicsShader("ClothPunctualShadow", std::move(clothPunctualShadow));

    RegisterGraphicsShader("HairVisibility", {
        "HairVisibility",
        "EngineAssets/Shaders/Hair/Visibility",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 1, true
    });

    VansGraphics::VansShaderEntry hairCascadeShadow{
        "HairShadow",
        "EngineAssets/Shaders/Hair/Shadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false
    };
    hairCascadeShadow.colorAttachmentCount = 0;
    RegisterGraphicsShader("HairShadow", std::move(hairCascadeShadow));

    RegisterGraphicsShader("HairPunctualShadow", {
        "HairPunctualShadow",
        "EngineAssets/Shaders/Hair/PunctualShadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false
    });



    VansGraphics::VansShaderEntry hairDepth{
        "HairDepthResolve", "EngineAssets/Shaders/Hair/DepthResolve",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        0, false, false, 0
    };
    hairDepth.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"HairDepthResolve.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"HairDepthResolve.frag"}};
    RegisterGraphicsShader("HairDepthResolve", std::move(hairDepth));

    VansGraphics::VansShaderEntry packedHairDepth{"HairPackedDepthResolve", "EngineAssets/Shaders/Hair/DepthResolve",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::VansTransparencyResolveParamsGPU), false, false, 0};
    packedHairDepth.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"HairDepthResolve.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"HairPackedDepthResolve.frag"}};
    RegisterGraphicsShader("HairPackedDepthResolve", std::move(packedHairDepth));
    VansGraphics::VansShaderEntry packedHairSeed{"HairPackedLightingSeed", "EngineAssets/Shaders/Hair/DepthResolve",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_NEVER, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::VansTransparencyResolveParamsGPU), false, false, 1, true};
    packedHairSeed.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"HairDepthResolve.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"HairPackedLightingSeed.frag"}};
    RegisterGraphicsShader("HairPackedLightingSeed", std::move(packedHairSeed));

    RegisterGraphicsShader("HairLighting", {
        "HairLighting",
        "EngineAssets/Shaders/Hair/Lighting",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 1, true
    });

    RegisterGraphicsShader("HairLightingSky", {
        "HairLightingSky", "EngineAssets/Shaders/Hair/LightingSky",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 1, true
    });

    RegisterGraphicsShader("HairComposite", {
        "HairComposite",
        "EngineAssets/Shaders/Hair/Composite",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_NEVER, VK_CULL_MODE_NONE,
        0, false, false, -1, false, 0, true
    });

    VansGraphics::VansShaderEntry transparencyComposite{"TransparencyComposite", "EngineAssets/Shaders/Transparency",
        VK_FALSE,VK_FALSE,VK_COMPARE_OP_NEVER,VK_CULL_MODE_NONE,sizeof(VansGraphics::VansTransparencyResolveParamsGPU),false,false,1};
    transparencyComposite.explicitStageFiles={{VK_SHADER_STAGE_VERTEX_BIT,"TransparencyComposite.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"TransparencyComposite.frag"}};
    RegisterGraphicsShader("TransparencyComposite",transparencyComposite);
    transparencyComposite.name="TransparencyCompositeAlpha";
    transparencyComposite.colorAttachmentCount=-1;
    transparencyComposite.enablePremultipliedAlphaBlend=true;
    RegisterGraphicsShader("TransparencyCompositeAlpha",transparencyComposite);

    RegisterGraphicsShader("HairLightingMedia", {
        "HairLightingMedia", "EngineAssets/Shaders/Hair/LightingMedia",
        VK_TRUE,VK_FALSE,VK_COMPARE_OP_LESS_OR_EQUAL,VK_CULL_MODE_NONE,0,false,false,1,true
    });
    RegisterGraphicsShader("HairLightingMediaSky", {
        "HairLightingMediaSky", "EngineAssets/Shaders/Hair/LightingMediaSky",
        VK_TRUE,VK_FALSE,VK_COMPARE_OP_LESS_OR_EQUAL,VK_CULL_MODE_NONE,0,false,false,1,true
    });

    VansGraphics::VansShaderEntry hairCapture{
        "HairCapture", "EngineAssets/Shaders/Hair/Capture",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 0
    };
    hairCapture.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT,"HairCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"HairCapture.frag"}
    };
    hairCapture.materialPasses = {VansGraphics::VansPass::TRANSPARENCY_CAPTURE};
    RegisterGraphicsShader("HairCapture", std::move(hairCapture));

    VansGraphics::VansShaderEntry hairQueryCapture{
        "HairQueryCapture", "EngineAssets/Shaders/Hair/Capture",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 0
    };
    hairQueryCapture.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT,"HairCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"HairQueryCapture.frag"}
    };
    hairQueryCapture.materialPasses = {VansGraphics::VansPass::HAIR_QUERY_CAPTURE};
    RegisterGraphicsShader("HairQueryCapture", std::move(hairQueryCapture));

    VansGraphics::VansShaderEntry hairQueryCaptureSky{
        "HairQueryCaptureSky", "EngineAssets/Shaders/Hair/Capture",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 0
    };
    hairQueryCaptureSky.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT,"HairCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"HairQueryCaptureSky.frag"}
    };
    hairQueryCaptureSky.materialPasses = {VansGraphics::VansPass::HAIR_QUERY_CAPTURE_SKY};
    RegisterGraphicsShader("HairQueryCaptureSky", std::move(hairQueryCaptureSky));

    RegisterGraphicsShader("TransparentSimpleColor", {
        "TransparentSimpleColor",
        "EngineAssets/Shaders/UnlitTransparent/SimpleColor",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, true
    });

    VansGraphics::VansShaderEntry simpleColorCapture = {
        "SimpleColorCapture", "EngineAssets/Shaders/UnlitTransparent/SimpleColor",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 0
    };
    simpleColorCapture.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "SimpleColorCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "SimpleColorCapture.frag"}
    };
    RegisterGraphicsShader("SimpleColorCapture", simpleColorCapture);

    VansGraphics::VansShaderEntry transmissionGlass = {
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
    RegisterGraphicsShader("TransmissionGlass", transmissionGlass);
    VansGraphics::VansShaderEntry glassCapture = {
        "TransmissionGlassCapture", "EngineAssets/Shaders/Transmission/Glass",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, 0
    };
    glassCapture.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "TransmissionGlassCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "TransmissionGlassCapture.frag"}
    };
    RegisterGraphicsShader("TransmissionGlassCapture", std::move(glassCapture));

    RegisterGraphicsShader("Deferred", {
        "Deferred",
        "EngineAssets/Shaders/Deferred",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_NEVER, VK_CULL_MODE_NONE,
        0, false, false, 2
    });

    RegisterGraphicsShader("Postprocess", {
        "Postprocess",
        "EngineAssets/Shaders/PostProcess",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        0, false
    });

    RegisterGraphicsShader("SkyMotionVector", {
        "SkyMotionVector",
        "EngineAssets/Shaders/SkyMotionVector",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 1
    });



    VansGraphics::VansShaderEntry subsurface{
        "Subsurface",
        "EngineAssets/Shaders/Subsurface/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    };
    subsurface.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "../../Common/DeformedSurface.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "Subsurface.frag"}};
    RegisterGraphicsShader("Subsurface", std::move(subsurface));

    RegisterGraphicsShader("GrassGBuffer", {
        "GrassGBuffer",
        "EngineAssets/Shaders/Grass/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::GrassDrawPushConstants), false, false, VansGraphics::VansGBufferColorAttachmentCount  // P1: LOD distance parameters, 8 bytes.
    });

    VansGraphics::VansShaderEntry grassCascadeShadow{
        "GrassShadow", "EngineAssets/Shaders/Grass/Shadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::GrassShadowPushConstants), false
    };
    grassCascadeShadow.colorAttachmentCount = 0;
    RegisterGraphicsShader("GrassShadow", std::move(grassCascadeShadow));

    RegisterGraphicsShader("TreeGBuffer", {
        "TreeGBuffer",
        "EngineAssets/Shaders/Tree/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::TreeDrawPushConstants), false, false, VansGraphics::VansGBufferColorAttachmentCount
    });
    for (const auto& entry:std::array<std::tuple<const char*,const char*,uint32_t>,3>{
        std::make_tuple("WorldShadow","EngineAssets/Shaders/WorldShadow",0u),
        std::make_tuple("TreeWorldShadow","EngineAssets/Shaders/Tree/WorldShadow",48u),
        std::make_tuple("TerrainWorldShadow","EngineAssets/Shaders/Terrain/WorldShadow",80u)})
    {
        VansGraphics::VansShaderEntry shadow{std::get<0>(entry),std::get<1>(entry),
            VK_TRUE,VK_TRUE,VK_COMPARE_OP_LESS_OR_EQUAL,VK_CULL_MODE_NONE,std::get<2>(entry),false};
        shadow.colorAttachmentCount=0;RegisterGraphicsShader(std::get<0>(entry),std::move(shadow));
    }
    RegisterGraphicsShader("TreeBillboard", {
        "TreeBillboard", "EngineAssets/Shaders/Tree/Billboard",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::TreeDrawPushConstants), false, false, VansGraphics::VansGBufferColorAttachmentCount
    });

    VansGraphics::VansShaderEntry treeCascadeShadow{
        "TreeShadow",
        "EngineAssets/Shaders/Tree/Shadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        sizeof(VansGraphics::TreeShadowPushConstants), false
    };
    treeCascadeShadow.colorAttachmentCount = 0;
    RegisterGraphicsShader("TreeShadow", std::move(treeCascadeShadow));

    VansGraphics::VansShaderEntry treeBillboardShadow{
        "TreeBillboardShadow", "EngineAssets/Shaders/Tree/BillboardShadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::TreeBillboardShadowPushConstants), false, false, 0
    };
    treeBillboardShadow.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "TreeBillboardShadow.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "../WorldShadow/TreeWorldShadow.frag"},
    };
    RegisterGraphicsShader("TreeBillboardShadow", std::move(treeBillboardShadow));

    RegisterGraphicsShader("Emissive", {
        "Emissive",
        "EngineAssets/Shaders/Emissive/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    });

    // Particle billboard shader.
    // - Depth test enabled and depth write disabled for transparent pass.
    // - CULL_NONE keeps billboards visible from both sides.
    // - Standard alpha blend. Other output modes are explicit SpriteCard programs.
    // - Push constant: 16 bytes, vec4 spriteSheetParams.
    VansGraphics::VansShaderEntry particle{
        "Particle",
        "EngineAssets/Shaders/Particle",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        16, true
    };
    particle.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"Particle.vert"},{VK_SHADER_STAGE_FRAGMENT_BIT,"Particle.frag"}};
    RegisterGraphicsShader("Particle", std::move(particle));

    for (const std::string output : {"Alpha", "Additive", "HalfBlendAdd"})
        for (const bool soft : {false,true})
        {
            const auto name = "ParticleCard" + output + (soft ? "Soft" : "");
            VansGraphics::VansShaderEntry card{
                name, "EngineAssets/Shaders/ParticleCard",
                VK_TRUE,VK_FALSE,VK_COMPARE_OP_LESS_OR_EQUAL,VK_CULL_MODE_NONE,
                // sheet/style/material/breakup 四个 vec4，覆盖 VS/PS 的完整常量范围。
                64,output == "Alpha"
            };
            card.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"ParticleCard.vert"},
                {VK_SHADER_STAGE_FRAGMENT_BIT,soft ? "ParticleCardSoft.frag" : "ParticleCard.frag"}};
            card.enableAdditiveBlend = output == "Additive";
            card.enablePremultipliedAlphaBlend = output == "HalfBlendAdd";
            RegisterGraphicsShader(name,std::move(card));
        }

	VansGraphics::VansShaderEntry rainStreak{
		"RainStreak", "EngineAssets/Shaders/Weather",
		VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
		0, false
	};
	rainStreak.explicitStageFiles = {
		{ VK_SHADER_STAGE_VERTEX_BIT, "RainStreak.vert" },
		{ VK_SHADER_STAGE_FRAGMENT_BIT, "RainStreak.frag" }
	};
	rainStreak.enablePremultipliedAlphaBlend = true;
	RegisterGraphicsShader("RainStreak", std::move(rainStreak));

	VansGraphics::VansShaderEntry rainSplash{
		"RainSplash", "EngineAssets/Shaders/Weather",
		VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
		0, false
	};
	rainSplash.explicitStageFiles = {
		{ VK_SHADER_STAGE_VERTEX_BIT, "RainSplash.vert" },
		{ VK_SHADER_STAGE_FRAGMENT_BIT, "RainSplash.frag" }
	};
	rainSplash.enableAdditiveBlend = true;
	RegisterGraphicsShader("RainSplash", std::move(rainSplash));
	for (const auto* name : {"RainStreak", "RainSplash"})
	{
		const bool splash = std::string(name) == "RainSplash";
		const std::string sourceName = std::string(name) + "Source";
		VansGraphics::VansShaderEntry capture{sourceName, "EngineAssets/Shaders/Weather",
			splash ? VK_TRUE : VK_FALSE, VK_FALSE,
			splash ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE, 24, false};
		capture.colorAttachmentCount = 0;
		capture.explicitStageFiles = {
			{VK_SHADER_STAGE_VERTEX_BIT, splash ? "RainSplashSource.vert" : "RainStreak.vert"},
			{VK_SHADER_STAGE_FRAGMENT_BIT, sourceName + ".frag"}
		};
		RegisterGraphicsShader(sourceName, std::move(capture));
	}

    VansGraphics::VansShaderEntry ribbon{
        "ParticleRibbon", "EngineAssets/Shaders/ParticleRibbon",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        16, true
    };
    ribbon.explicitStageFiles = {
        { VK_SHADER_STAGE_VERTEX_BIT, "ParticleRibbon.vert" },
        { VK_SHADER_STAGE_FRAGMENT_BIT, "ParticleRibbon.frag" },
    };
    RegisterGraphicsShader("ParticleRibbon", std::move(ribbon));
    // 软交界按资产选择独立程序；关闭时不声明场景深度采样器。
    VansGraphics::VansShaderEntry ribbonSoft{
        "ParticleRibbonSoft", "EngineAssets/Shaders/ParticleRibbon",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        16, true
    };
    ribbonSoft.explicitStageFiles = {
        { VK_SHADER_STAGE_VERTEX_BIT, "ParticleRibbon.vert" },
        { VK_SHADER_STAGE_FRAGMENT_BIT, "ParticleRibbonSoft.frag" },
    };
    RegisterGraphicsShader("ParticleRibbonSoft", std::move(ribbonSoft));

    // Six-way smoke lighting particle shader.
    // - Keeps the regular transparent particle render state.
    // - Set 1 binds positive/negative axis lightmaps.
    // - Push constant: 80 bytes, flipbook plus six-way lighting and reserved main-light data.
    VansGraphics::VansShaderEntry sixWay{
        "ParticleSixWay",
        "EngineAssets/Shaders/ParticleSixWay",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        80, true
    };
    sixWay.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"ParticleSixWay.vert"},{VK_SHADER_STAGE_FRAGMENT_BIT,"ParticleSixWay.frag"}};
    RegisterGraphicsShader("ParticleSixWay", std::move(sixWay));

    const auto captureParticle = [&](const std::string& name, const std::string& folder,
        const std::string& vertex, const std::string& fragment)
    {
        VansGraphics::VansShaderEntry capture{name+"Capture", folder,
            VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            VANS_TRANSPARENCY_PARTICLE_PUSH_BYTES, false};
        capture.colorAttachmentCount = 0;
        capture.materialPasses = {VansGraphics::VansPass::TRANSPARENCY_CAPTURE};
        capture.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,vertex},{VK_SHADER_STAGE_FRAGMENT_BIT,fragment}};
        RegisterGraphicsShader(name+"Capture", std::move(capture));
    };
    captureParticle("Particle", "EngineAssets/Shaders/Particle", "ParticleCapture.vert", "ParticleCapture.frag");
    captureParticle("ParticleSixWay", "EngineAssets/Shaders/ParticleSixWay", "ParticleSixWayCapture.vert", "ParticleSixWayCapture.frag");
    for (const bool soft : {false,true})
    {
        const std::string suffix = soft ? "Soft" : "";
        captureParticle("ParticleRibbon"+suffix, "EngineAssets/Shaders/ParticleRibbon", "ParticleRibbonCapture.vert",
            "ParticleRibbon"+suffix+"Capture.frag");
        for (const std::string output : {"Alpha", "Additive", "HalfBlendAdd"})
            captureParticle("ParticleCard"+output+suffix, "EngineAssets/Shaders/ParticleCard", "ParticleCardCapture.vert",
                "ParticleCard"+suffix+"Capture.frag");
    }

    // Screen-space decal shader.
    // - CULL_FRONT rasterizes only the cube back faces.
    // - GREATER_OR_EQUAL accepts scene geometry inside the decal volume.
    // - depthWrite = FALSE avoids writing decal volume depth.

    RegisterGraphicsShader("Decal", {
        "Decal",
        "EngineAssets/Shaders/Decal",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_CULL_MODE_FRONT_BIT,
        0, false, true
    });
    RegisterGraphicsShader("RoadDecal", {
        "RoadDecal",
        "EngineAssets/Shaders/RoadDecal",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_CULL_MODE_FRONT_BIT,
        0, false, true
    });
    RegisterGraphicsShader("SplineDecal", {
        "SplineDecal",
        "EngineAssets/Shaders/SplineDecal",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_CULL_MODE_FRONT_BIT,
        0, false, true
    });
    VansGraphics::VansShaderEntry decalResolve{
        "TerrainRvtDecalResolve", "EngineAssets/Shaders/TerrainRvtDecalResolve",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE, 0, false, false
    };
    decalResolve.colorAttachmentCount = 3;
    RegisterGraphicsShader("TerrainRvtDecalResolve", std::move(decalResolve));

    // -----------------------------------------------------------------------


    VansGraphics::VansShaderEntry waterGBufferShader{
        "WaterGBuffer", "EngineAssets/Shaders/Water/WaterGBuffer",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::WaterPatchPushConstant), false
    };
    waterGBufferShader.colorAttachmentCount = 4;
    RegisterGraphicsShader("WaterGBuffer", std::move(waterGBufferShader));

    VansGraphics::VansShaderEntry waterCompositeShader{
        "WaterComposite", "EngineAssets/Shaders/Water/WaterComposite",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        0, false
    };
    waterCompositeShader.colorAttachmentCount = 1;
    RegisterGraphicsShader("WaterComposite", std::move(waterCompositeShader));
    RegisterGraphicsShader("Terrain", {
        "Terrain", "EngineAssets/Shaders/Terrain/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    });

    RegisterGraphicsShader("PBREmissive", {
        "PBREmissive",
        "EngineAssets/Shaders/Emissive/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    });
    VansGraphics::VansShaderEntry terrainCascadeShadow{
        "TerrainShadow", "EngineAssets/Shaders/Terrain/Shadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(int), false
    };
    terrainCascadeShadow.colorAttachmentCount = 0;
    RegisterGraphicsShader("TerrainShadow", std::move(terrainCascadeShadow));
    VansGraphics::VansShaderEntry terrainTessShader{
        "TerrainTess", "EngineAssets/Shaders/Terrain/DeferredTess",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS, VK_CULL_MODE_NONE,
        0, false
    };
    terrainTessShader.colorAttachmentCount = VansGraphics::VansGBufferColorAttachmentCount;
    terrainTessShader.primitiveTopology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
    terrainTessShader.patchControlPoints = 3;
    RegisterGraphicsShader("TerrainTess", std::move(terrainTessShader));

    VansGraphics::VansShaderEntry reflectionProbeCaptureShader{
        "ReflectionProbeCapture", "EngineAssets/Shaders/ReflectionProbeCapture",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        sizeof(float) * (16 + 4 + 4 + 4), false
    };
    reflectionProbeCaptureShader.colorAttachmentCount = 1;
    reflectionProbeCaptureShader.frontFace = VK_FRONT_FACE_CLOCKWISE;
    reflectionProbeCaptureShader.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "ReflectionProbeCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "ReflectionProbeCapture.frag"}};
    RegisterGraphicsShader("ReflectionProbeCapture", std::move(reflectionProbeCaptureShader));

    VansGraphics::VansShaderEntry clothProbeCaptureShader{
        "ClothProbeCapture", "EngineAssets/Shaders/ReflectionProbeCapture",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(float) * (16 + 4 + 4 + 4), false};
    clothProbeCaptureShader.colorAttachmentCount = 1;
    clothProbeCaptureShader.frontFace = VK_FRONT_FACE_CLOCKWISE;
    clothProbeCaptureShader.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "ReflectionProbeCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "ClothProbeCapture.frag"}};
    RegisterGraphicsShader("ClothProbeCapture", std::move(clothProbeCaptureShader));

    VansGraphics::VansShaderEntry terrainProbeCapture{
        "TerrainProbeCapture", "EngineAssets/Shaders/ReflectionProbeCapture",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT, 80, false};
    terrainProbeCapture.colorAttachmentCount = 1;
    terrainProbeCapture.frontFace = VK_FRONT_FACE_CLOCKWISE;
    terrainProbeCapture.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "TerrainProbeCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "TerrainProbeCapture.frag"}};
    RegisterGraphicsShader("TerrainProbeCapture", std::move(terrainProbeCapture));

    for (const char* name : {"TreeProbeCapture", "TreeBillboardProbeCapture", "GrassProbeCapture"})
    {
        VansGraphics::VansShaderEntry vegetationCapture{
            name, "EngineAssets/Shaders/ReflectionProbeCapture",
            VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, 48, false};
        vegetationCapture.colorAttachmentCount = 1;
        vegetationCapture.frontFace = VK_FRONT_FACE_CLOCKWISE;
        vegetationCapture.explicitStageFiles = {
            {VK_SHADER_STAGE_VERTEX_BIT, std::string(name) + ".vert"},
            {VK_SHADER_STAGE_FRAGMENT_BIT, std::string(name) + ".frag"}};
        RegisterGraphicsShader(name, std::move(vegetationCapture));
    }

    VansGraphics::VansShaderEntry reflectionProbeSunShadow{
        "ReflectionProbeSunShadow", "EngineAssets/Shaders/ReflectionProbeCapture",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, 80, false};
    reflectionProbeSunShadow.colorAttachmentCount = 0;
    reflectionProbeSunShadow.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "ReflectionProbeSunShadow.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "ReflectionProbeSunShadow.frag"}};
    RegisterGraphicsShader("ReflectionProbeSunShadow", std::move(reflectionProbeSunShadow));

    VansGraphics::VansShaderEntry reflectionProbeCaptureSkyShader{
        "ReflectionProbeCaptureSky", "EngineAssets/Shaders/ReflectionProbeCaptureSky",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        0, false
    };
    reflectionProbeCaptureSkyShader.colorAttachmentCount = 1;
    RegisterGraphicsShader("ReflectionProbeCaptureSky", std::move(reflectionProbeCaptureSkyShader));
    RegisterComputeShader("PreConDiffuseEnvironment", "EngineAssets/Shaders/PreConDiffuseEnvironment");
    RegisterComputeShader("PreConSpecularEnvironment", "EngineAssets/Shaders/PreConSpecularEnvironment");
    RegisterComputeShaderFile("SSGI", "EngineAssets/Shaders/SSGI", "SSGI.comp");
	RegisterComputeShader("AmbientSkyTransmittance", "EngineAssets/Shaders/AmbientSkyTransmittance", sizeof(VansAmbientSkyCachePushConstants));
    RegisterComputeShader("SSGIProbeCache", "EngineAssets/Shaders/SSGIProbeCache");
    RegisterComputeShaderFile("SSGIDirectionalProbeCache","EngineAssets/Shaders/SSGIProbeCache","SSGIDirectionalProbeCache.comp");
    RegisterComputeShaderFile("SSGIDirectionalReconstruct","EngineAssets/Shaders/SSGI","SSGIDirectionalReconstruct.comp");
    RegisterComputeShaderFile("SSGIPartitionProbeCache","EngineAssets/Shaders/SSGIProbeCache","SSGIPartitionProbeCache.comp",sizeof(uint32_t));
    if (target.screenProbeRayQuery)
        RegisterComputeShaderFile("SSGIPartitionNearTrace","EngineAssets/Shaders/SSGIProbeCache","SSGIPartitionNearTrace.comp",4u*sizeof(uint32_t));
    RegisterComputeShaderFile("SSGIUniformProbeSurface","EngineAssets/Shaders/SSGIProbeCache","SSGIUniformProbeSurface.comp",sizeof(float));
    RegisterComputeShaderFile("SSGIPartitionReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionReconstruct.comp",sizeof(uint32_t));
    RegisterComputeShaderFile("SSGIPartitionScreenReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionScreenReconstruct.comp");
    RegisterComputeShaderFile("SSGIPartitionWorldFallbackReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionWorldFallbackReconstruct.comp");
    RegisterComputeShaderFile("SSGIReconstructCompare","EngineAssets/Shaders/SSGI","SSGIReconstructCompare.comp");
    RegisterComputeShaderFile("SSGIFilteredCoverage","EngineAssets/Shaders/SSGI","SSGIFilteredCoverage.comp");
    RegisterComputeShader("GIReceiverVisibilityPrepare", "EngineAssets/Shaders/GIReceiverVisibilityPrepare", 32);
    RegisterComputeShaderFile("GIReceiverVisibilityAlternate", "EngineAssets/Shaders/GIReceiverVisibilityPrepare",
        "GIReceiverVisibilityAlternate.comp", 32);
    RegisterComputeShader("GIReceiverVisibilityReproject", "EngineAssets/Shaders/GIReceiverVisibilityReproject", 80);
    RegisterComputeShader("GIReceiverVisibilityInvalidate", "EngineAssets/Shaders/GIReceiverVisibilityInvalidate", 96);
    RegisterRayTracingShader("GIReceiverBias", "EngineAssets/Shaders/GIReceiverBias");
    RegisterRayTracingShader("GIReceiverVisibilityTrace", "EngineAssets/Shaders/GIReceiverVisibilityTrace");
    RegisterComputeShader("SSGITemporal", "EngineAssets/Shaders/SSGITemporal");
    RegisterComputeShaderFile("SSGIAdvanceLighting", "EngineAssets/Shaders/SSGI", "SSGIAdvanceLighting.comp");
    RegisterComputeShader("SSGIAtrous", "EngineAssets/Shaders/SSGIAtrous", sizeof(VansGraphics::VansSSGIAtrousPushConstants));
    RegisterComputeShader("HIZ", "EngineAssets/Shaders/HIZ");
    RegisterComputeShaderFile("HIZSeed", "EngineAssets/Shaders/HIZ_SEED", "HIZ_SEED.comp");
    RegisterComputeShader("OcclusionHIZ", "EngineAssets/Shaders/HIZ_OCCLUSION");
    RegisterComputeShaderFile("OcclusionHIZSeed", "EngineAssets/Shaders/HIZ_SEED", "HIZ_SEED.comp");
    RegisterComputeShader("MainCameraHiZCull", "EngineAssets/Shaders/MainCameraHiZCull", sizeof(VansGraphics::VansMainCameraHiZCullPushConstants));
    RegisterComputeShaderFile("MainOpaqueCompact", "EngineAssets/Shaders/MainOpaqueCompact",
        "MainOpaqueCompact.comp", 16);
    RegisterComputeShader("GTAODepth", "EngineAssets/Shaders/GTAO/Depth", sizeof(VansGraphics::VansGTAOParameters));
    RegisterComputeShader("GTAOMain", "EngineAssets/Shaders/GTAO/Main", sizeof(VansGraphics::VansGTAOParameters));
    RegisterComputeShader("GTAODenoise", "EngineAssets/Shaders/GTAO/Denoise");
	RegisterComputeShaderFile("SurfaceWeatherRipple", "EngineAssets/Shaders/Weather", "SurfaceWeatherRipple.comp");
    RegisterComputeShader("ScreenSpaceShadow", "EngineAssets/Shaders/ScreenSpaceShadow");
	RegisterComputeShader("CascadeShadowMinMaxSeed", "EngineAssets/Shaders/CascadeShadowMinMaxSeed");
	RegisterComputeShader("CascadeShadowMinMaxReduce", "EngineAssets/Shaders/CascadeShadowMinMaxReduce");
	RegisterComputeShader("SSRClassify", "EngineAssets/Shaders/SSR_CLASSIFY");
	RegisterComputeShader("SSRPrepareIndirect", "EngineAssets/Shaders/SSR_PREPARE_INDIRECT");
    RegisterComputeShader("SSRTrace", "EngineAssets/Shaders/SSR_TRACE", sizeof(glm::vec2));
    RegisterComputeShader("SSRTemporalAA", "EngineAssets/Shaders/SSR_TEMPORALAA", sizeof(glm::vec2));
	RegisterComputeShaderFile("AtmosphereTransmittance", "EngineAssets/Shaders/Atmosphere", "TransmittanceLUT.comp");
	RegisterComputeShaderFile("AtmosphereMultiScattering", "EngineAssets/Shaders/Atmosphere", "MultiScatteringLUT.comp");
	RegisterComputeShaderFile("AtmosphereSkyView", "EngineAssets/Shaders/Atmosphere", "SkyViewLUT.comp");
	RegisterComputeShaderFile("AtmosphereAerialPerspective", "EngineAssets/Shaders/Atmosphere", "AerialPerspective.comp");
	RegisterComputeShaderFile("SceneMediaBackgroundResolve", "EngineAssets/Shaders/Transparency", "SceneMediaBackgroundResolve.comp");
    RegisterComputeShaderFile("TransparencyRainSourceInit","EngineAssets/Shaders/Transparency","TransparencyRainSourceInit.comp",0);
    RegisterComputeShaderFile("TransparencyRainBackground","EngineAssets/Shaders/Transparency","TransparencyRainBackground.comp",sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    RegisterComputeShaderFile("TransparencyRainBackgroundClear","EngineAssets/Shaders/Transparency","TransparencyRainBackgroundClear.comp",sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    RegisterComputeShaderFile("TransparencyRainInverseClear","EngineAssets/Shaders/Transparency","TransparencyRainInverseClear.comp",0);
    RegisterComputeShaderFile("TransparencyRainPrefix","EngineAssets/Shaders/Transparency","TransparencyRainPrefix.comp",sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
	RegisterComputeShaderFile("TransparencyAllocate", "EngineAssets/Shaders/Transparency", "TransparencyAllocate.comp", sizeof(VansGraphics::VansTransparencyCaptureParamsGPU));
	RegisterComputeShaderFile("TransparencyScan", "EngineAssets/Shaders/Transparency", "TransparencyScan.comp", sizeof(VansGraphics::VansTransparencyScanParamsGPU));
	RegisterComputeShaderFile("TransparencySort", "EngineAssets/Shaders/Transparency", "TransparencySort.comp", sizeof(VansGraphics::VansTransparencyCaptureParamsGPU));
	RegisterComputeShaderFile("TransparencyPrepareMeasuredWindow", "EngineAssets/Shaders/Transparency",
		"TransparencyPrepareMeasuredWindow.comp", sizeof(VansGraphics::VansTransparencyMeasuredWindowParamsGPU));
    RegisterComputeShaderFile("TransparencyTemporalOutput", "EngineAssets/Shaders/Transparency", "TransparencyTemporalOutput.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    RegisterComputeShaderFile("TemporalCompositionMasks", "EngineAssets/Shaders/TemporalUpscale", "TemporalCompositionMasks.comp", 2u*sizeof(std::uint32_t));
	RegisterComputeShaderFile("TransparencySurfaceResolve", "EngineAssets/Shaders/Transparency", "TransparencySurfaceResolve.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    RegisterComputeShaderFile("CloudSurfacePrefix", "EngineAssets/Shaders/Cloud", "CloudSurfacePrefix.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    RegisterComputeShaderFile("CloudHairLightingPrefix", "EngineAssets/Shaders/Cloud", "CloudHairLightingPrefix.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    RegisterComputeShaderFile("CloudHairPackedLightingPrefix", "EngineAssets/Shaders/Cloud", "CloudHairPackedLightingPrefix.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
	RegisterComputeShaderFile("LocalMediaInjection", "EngineAssets/Shaders/Atmosphere", "LocalMediaInjection.comp");
	RegisterComputeShaderFile("NearMediaLighting", "EngineAssets/Shaders/Atmosphere", "NearMediaLighting.comp");
	RegisterComputeShaderFile("LocalMediaTemporalResolve", "EngineAssets/Shaders/Atmosphere", "LocalMediaTemporalResolve.comp");
	RegisterComputeShaderFile("LocalMediaIntegration", "EngineAssets/Shaders/Atmosphere", "LocalMediaIntegration.comp");
	RegisterComputeShaderFile("NearMediaUnifiedInjection", "EngineAssets/Shaders/Atmosphere", "NearMediaUnifiedInjection.comp");
	RegisterComputeShaderFile("VolumetricParticleTemporalResolve", "EngineAssets/Shaders/Atmosphere", "VolumetricParticleTemporalResolve.comp");
	RegisterComputeShaderFile("VolumetricCloudRayMarch", "EngineAssets/Shaders/Cloud", "CloudRayMarch.comp");
	RegisterComputeShaderFile("VolumetricCloudShadow", "EngineAssets/Shaders/Cloud", "CloudShadow.comp");
    RegisterComputeShader("TileLightBuild", "EngineAssets/Shaders/TileLight", sizeof(uint32_t));
    RegisterComputeShader("HairDebug", "EngineAssets/Shaders/Hair/Debug");
    RegisterComputeShader("PunctualShadowDebug", "EngineAssets/Shaders/PunctualShadowDebug");
    RegisterComputeShader("ExposureLuminance", "EngineAssets/Shaders/PostProcess/ExposureLuminance");
    RegisterComputeShader("ExposureAdapt", "EngineAssets/Shaders/PostProcess/ExposureAdapt");
    RegisterComputeShader("BloomPrefilter", "EngineAssets/Shaders/PostProcess/BloomPrefilter");
    RegisterComputeShader("BloomDownsample", "EngineAssets/Shaders/PostProcess/BloomDownsample");
    RegisterComputeShader("BloomUpsample", "EngineAssets/Shaders/PostProcess/BloomUpsample");
    RegisterComputeShader("BloomShape", "EngineAssets/Shaders/PostProcess/BloomShape");
    RegisterComputeShader("DepthOfField", "EngineAssets/Shaders/PostProcess/DepthOfField");
    RegisterComputeShader("GIPointLight", "EngineAssets/Shaders/GIPointLight", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    RegisterComputeShaderFile("GILightingHistogram", "EngineAssets/Shaders/GILightingWork", "GILightingHistogram.comp", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    RegisterComputeShaderFile("GILightingPrefix", "EngineAssets/Shaders/GILightingWork", "GILightingPrefix.comp");
    RegisterComputeShaderFile("GILightingScatter", "EngineAssets/Shaders/GILightingWork", "GILightingScatter.comp");
    for(const char* name:{"GIProbeQueueInit","GIProbeQueueClassify","GIProbeQueuePrefix","GIProbeQueueScatter","GIProbeQueueSelect","GIWorldProbeAllocate",
        "GIWorldProbeAllocatePrepare","GIWorldProbeAllocatePrepared"})
        RegisterComputeShaderFile(name,"EngineAssets/Shaders/GIProbeQueue",std::string(name)+".comp");
    RegisterComputeShaderFile("GIProbeQueueRetire", "EngineAssets/Shaders/GIProbeQueue",
        "GIProbeQueueRetire.comp", sizeof(uint32_t));
    RegisterComputeShaderFile("GIWorldProbeDemand","EngineAssets/Shaders/GIProbeQueue","GIWorldProbeDemand.comp",sizeof(glm::vec4));
    RegisterComputeShaderFile("GIWorldProbeDemandCollect","EngineAssets/Shaders/GIProbeQueue","GIWorldProbeDemandCollect.comp",sizeof(glm::vec4));
    RegisterComputeShaderFile("GIWorldProbeDemandIndirect","EngineAssets/Shaders/GIProbeQueue","GIWorldProbeDemandIndirect.comp",sizeof(glm::vec4));
    RegisterComputeShaderFile("GIWorldProbeDemandSparse","EngineAssets/Shaders/GIProbeQueue","GIWorldProbeDemandSparse.comp",sizeof(glm::vec4));
    RegisterComputeShader("GIVisibilityUpdate", "EngineAssets/Shaders/GIVisibilityUpdate", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    RegisterComputeShader("GIProbeState", "EngineAssets/Shaders/GIProbeState", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    RegisterComputeShader("GIProbeGeometry", "EngineAssets/Shaders/GIProbeGeometry", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    RegisterComputeShader("GIRTPreview", "EngineAssets/Shaders/GIRTPreview", sizeof(VansGraphics::GIRTPreviewPushConstant));
    RegisterComputeShaderFile("GIWorldPreview", "EngineAssets/Shaders/GIWorld", "GIWorldPreview.comp", sizeof(VansGraphics::GIRTPreviewPushConstant));
    RegisterComputeShader("ReflectionProbePrefilter", "EngineAssets/Shaders/ReflectionProbePrefilter", sizeof(VansGraphics::VansReflectionProbeSystem::PrefilterPushConstants));
    RegisterComputeShader("GrassBoneSim", "EngineAssets/Shaders/GrassBoneSim", sizeof(VansGraphics::GrassSimPushConstants));
    RegisterComputeShader("GrassCull", "EngineAssets/Shaders/GrassCull", sizeof(VansGraphics::GrassCullPushConstants));
    RegisterComputeShader("TreeWind", "EngineAssets/Shaders/TreeWind", sizeof(VansGraphics::TreeWindPushConstants));
    RegisterComputeShader("TreeCull", "EngineAssets/Shaders/TreeCull", sizeof(VansGraphics::TreeCullPushConstants));
    RegisterComputeShader("ResolveOpaqueTemporalHints","EngineAssets/Shaders/TemporalHints/Resolve",sizeof(uint32_t)*2);
    RegisterComputeShader("ComposeOpaqueTemporalHints","EngineAssets/Shaders/TemporalHints/Compose",sizeof(uint32_t)*2);
    RegisterComputeShader("MergeOpaqueFSRMask","EngineAssets/Shaders/TemporalHints/MergeFSR",sizeof(uint32_t)*2);
    RegisterComputeShader("WaterWave", "EngineAssets/Shaders/Water/WaterWave");
    RegisterComputeShader("WaterWaveParticle", "EngineAssets/Shaders/Water/WaveParticle");
    RegisterComputeShader("WaterFlowMap", "EngineAssets/Shaders/Water/FlowMap");
    RegisterComputeShader("WaterSSR", "EngineAssets/Shaders/Water/SSR");
    RegisterComputeShaderFile("SkyEnvironmentCapture", "EngineAssets/Shaders/SkyLighting",
        "SkyEnvironmentCapture.comp", sizeof(VansGraphics::VansSkyLighting::CapturePushConstants));
    RegisterComputeShader("WaterRefraction", "EngineAssets/Shaders/Water/Refraction");
    RegisterComputeShader("WaterThickness", "EngineAssets/Shaders/Water/SSS");
    RegisterComputeShader("WaterVolume", "EngineAssets/Shaders/Water/Volume");
    RegisterComputeShader("WaterVolumeFilter", "EngineAssets/Shaders/Water/VolumeFilter");
    RegisterComputeShader("WaterFFTInit", "EngineAssets/Shaders/Water/FFT/Init");
    RegisterComputeShader("WaterFFTEvolve", "EngineAssets/Shaders/Water/FFT/Evolve");
    RegisterComputeShader("WaterFFTIter", "EngineAssets/Shaders/Water/FFT/Iter", sizeof(VansGraphics::VansWaterFFT::IterPushConstants));
    RegisterComputeShader("WaterFFTExtract", "EngineAssets/Shaders/Water/FFT/Extract");
    RegisterComputeShader("WaterFFTExtractSlope", "EngineAssets/Shaders/Water/FFT/ExtractSlope");
    RegisterRayTracingShader("RayTracingTest", "EngineAssets/Shaders/RayTracingTest", sizeof(VansGraphics::VansGIProbeDispatchParameters));

    if (set == VansBuiltInShaderSet::Package)
    {
        for (std::size_t index = 0; index < GIWorldShaders.size(); ++index)
            visit(MakeGIWorldShaderEntry(static_cast<VansGIWorldProgram>(index)));
    }
}

bool PrepareShaderProgramForCook(const std::string& programId,
    const std::filesystem::path& sourceFolder, const std::vector<std::filesystem::path>& explicitFiles,
    const std::filesystem::path& includeRoot, const std::filesystem::path& artifactRoot,
    Vans::VansShaderArtifactSelection& selection, std::string& error)
{
    Vans::VansShaderCompileRequest request;
    request.programId = programId;
    request.sourceFolder = sourceFolder;
    request.includeRoots.push_back(includeRoot);
    request.artifactRoot = artifactRoot;
    if (!Vans::VansShaderCompiler::ResolveProgramStages(sourceFolder, explicitFiles, request.stages, error))
    {
        error = "Shader program '" + programId + "': " + error;
        return false;
    }
    return Vans::VansShaderArtifactCache::Get().PrepareForCook(request, selection, error);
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
        prepared = PrepareShaderProgramForCook(entry.name, engineRoot / entry.relativePath, files,
            includeRoot, artifactRoot, selection, error);
        if (prepared)
            programs.push_back(std::move(selection));
    });
    if (prepared)
        output = std::move(programs);
    return prepared;
}
}

void RegisterEngineShaders(bool registerScreenProbeRayQuery)
{
    auto& reg = VansGraphics::VansShaderManager::Get();
    VansGraphics::VisitBuiltInShaderPrograms({registerScreenProbeRayQuery}, VansGraphics::VansBuiltInShaderSet::Startup,
        [&](VansGraphics::VansShaderEntry&& entry) { reg.RegisterShader(std::move(entry)); });

    // Attach runtime material pass routing after registering the shader programs.


    reg.RegisterMaterialPasses(VansGraphics::VAN_PBR, {
        { VansGraphics::VansPass::GBUFFER,          "Unlit"          },
        { VansGraphics::VansPass::SHADOW,           "Shadow"         },
        { VansGraphics::VansPass::PUNCTUAL_SHADOW,  "PunctualShadow" },
        { VansGraphics::VansPass::ROAD_DECAL_MODIFIER, "RoadDecal"    },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_COAT, {
        { VansGraphics::VansPass::GBUFFER,          "Unlit"          },
        { VansGraphics::VansPass::SHADOW,           "Shadow"         },
        { VansGraphics::VansPass::PUNCTUAL_SHADOW,  "PunctualShadow" },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_SKIN, {
        { VansGraphics::VansPass::GBUFFER,          "Skin"           },
        { VansGraphics::VansPass::SHADOW,           "Shadow"         },
        { VansGraphics::VansPass::PUNCTUAL_SHADOW,  "PunctualShadow" },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_CLOTH, {
        { VansGraphics::VansPass::GBUFFER,          "Cloth"          },
        { VansGraphics::VansPass::SHADOW,           "ClothShadow"         },
        { VansGraphics::VansPass::PUNCTUAL_SHADOW,  "ClothPunctualShadow" },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_HAIR, {
        { VansGraphics::VansPass::TRANSPARENCY_CAPTURE, "HairCapture" },
        { VansGraphics::VansPass::HAIR_QUERY_CAPTURE, "HairQueryCapture" },
        { VansGraphics::VansPass::HAIR_QUERY_CAPTURE_SKY, "HairQueryCaptureSky" },
        { VansGraphics::VansPass::HAIR_VISIBILITY,  "HairVisibility" },
        { VansGraphics::VansPass::HAIR_LIGHTING,    "HairLighting" },
        { VansGraphics::VansPass::HAIR_LIGHTING_SKY, "HairLightingSky" },
        { VansGraphics::VansPass::HAIR_LIGHTING_MEDIA, "HairLightingMedia" },
        { VansGraphics::VansPass::HAIR_LIGHTING_MEDIA_SKY, "HairLightingMediaSky" },
        { VansGraphics::VansPass::SHADOW,           "HairShadow"     },
        { VansGraphics::VansPass::PUNCTUAL_SHADOW,  "HairPunctualShadow" },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_SUBSURFACE, {
        { VansGraphics::VansPass::GBUFFER,          "Subsurface"     },
        { VansGraphics::VansPass::SHADOW,           "Shadow"         },
        { VansGraphics::VansPass::PUNCTUAL_SHADOW,  "PunctualShadow" },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_GRASS, {
        { VansGraphics::VansPass::GBUFFER,          "GrassGBuffer"   },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_TRANSPARENT, {
        { VansGraphics::VansPass::FORWARD_TRANSPARENT, "TransparentSimpleColor" },
        { VansGraphics::VansPass::TRANSPARENCY_CAPTURE, "SimpleColorCapture" },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_PBR_TRANSMISSION, {
        { VansGraphics::VansPass::FORWARD_TRANSPARENT, "TransmissionGlass" },
        { VansGraphics::VansPass::TRANSPARENCY_CAPTURE, "TransmissionGlassCapture" },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_DEFERRED, {
        { VansGraphics::VansPass::DEFERRED,         "Deferred"       },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_POST_PROCESS, {
        { VansGraphics::VansPass::POST_PROCESS,     "Postprocess"    },
    });



    // Emissive: only participates in GBuffer, without shadow or velocity passes.
    reg.RegisterMaterialPasses(VansGraphics::VAN_EMISSIVE, {
        { VansGraphics::VansPass::GBUFFER,          "Emissive"       },
    });

    reg.RegisterMaterialPasses(VansGraphics::VAN_PBR_EMISSIVE, {
        { VansGraphics::VansPass::GBUFFER,          "PBREmissive"    },
        { VansGraphics::VansPass::SHADOW,           "Shadow"         },
        { VansGraphics::VansPass::PUNCTUAL_SHADOW,  "PunctualShadow" },
    });

    // Decal 仅参与独立修饰附件合成，不写入阴影和深度。
    reg.RegisterMaterialPasses(VansGraphics::VAN_DECAL, {
        { VansGraphics::VansPass::DECAL_MODIFIER,    "Decal"          },
        { VansGraphics::VansPass::SPLINE_DECAL_MODIFIER, "SplineDecal" },
    });
}
