#include "VansShaderManager.h"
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

// ---------------------------------------------------------------------------
// RegisterEngineShaders declares every built-in engine shader in one place.
//
// Two-step registration:
//   Step 1: RegisterShader: one entry per unique shader (keyed by name).
//   Step 2: RegisterMaterialPasses: maps each material type to { pass, shader }.
// ---------------------------------------------------------------------------
void RegisterEngineShaders(bool registerScreenProbeRayQuery)
{
    auto& reg = VansGraphics::VansShaderManager::Get();
    reg.RegisterComputeShaderFile("TerrainRvtBake", "EngineAssets/Shaders/Terrain/Rvt", "TerrainRvtBake.comp", 16);
    reg.RegisterComputeShaderFile("TerrainRvtFeedback", "EngineAssets/Shaders/TerrainRvtFeedback",
        "TerrainRvtFeedback.comp", 32);
    reg.RegisterComputeShaderFile("TerrainRvtDecalBake", "EngineAssets/Shaders/TerrainRvtDecalBake",
        "TerrainRvtDecalBake.comp", 32);
    reg.RegisterComputeShaderFile("ClothSurfaceFrames","EngineAssets/Shaders/ClothDeformation","ClothSurfaceFrames.comp");
    reg.RegisterComputeShaderFile("ClothSkinCache","EngineAssets/Shaders/ClothDeformation","ClothSkinCache.comp");
    reg.RegisterComputeShaderFile("ClothPackVertices","EngineAssets/Shaders/ClothDeformation","ClothPackVertices.comp",16);
    reg.RegisterComputeShaderFile("CrowdPrepare", "EngineAssets/Shaders/Crowd", "CrowdPrepare.comp", 32);
    VansGraphics::VansShaderEntry crowdSurface{
        "CrowdSurface", "EngineAssets/Shaders/Crowd", VK_TRUE, VK_TRUE,
        VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT, 12, false, false,
        VansGraphics::VansGBufferColorAttachmentCount
    };
    crowdSurface.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "CrowdSurface.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "../UnLit/Deferred/UnLit.frag"},
    };
    reg.RegisterGraphicsShader("CrowdSurface", std::move(crowdSurface));
    VansGraphics::VansShaderEntry crowdShadow{
        "CrowdShadow", "EngineAssets/Shaders/Crowd", VK_TRUE, VK_TRUE,
        VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, 12, false, false, 0
    };
    crowdShadow.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "CrowdShadow.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "../Shadow/Shadow.frag"},
    };
    reg.RegisterGraphicsShader("CrowdShadow", std::move(crowdShadow));

    // -----------------------------------------------------------------------
    // Step 1: Register all shaders by name (one entry per unique shader)
    // -----------------------------------------------------------------------

    reg.RegisterGraphicsShader("Unlit", {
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
    reg.RegisterGraphicsShader("UnlitAlphaTest", std::move(unlitAlphaTest));

    VansGraphics::VansShaderEntry cascadeShadow{
        "Shadow",
        "EngineAssets/Shaders/Shadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false
    };
    cascadeShadow.colorAttachmentCount = 0;
    reg.RegisterGraphicsShader("Shadow", std::move(cascadeShadow));

    VansGraphics::VansShaderEntry cascadeShadowAlphaTest{
        "ShadowAlphaTest",
        "EngineAssets/Shaders/Shadow/AlphaTest",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false
    };
    cascadeShadowAlphaTest.colorAttachmentCount = 0;
    cascadeShadowAlphaTest.materialPasses = { VansGraphics::VansPass::SHADOW };
    reg.RegisterGraphicsShader("ShadowAlphaTest", std::move(cascadeShadowAlphaTest));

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
    reg.RegisterGraphicsShader("PunctualShadow", std::move(punctualShadow));

    VansGraphics::VansShaderEntry punctualShadowAlphaTest = {
        "PunctualShadowAlphaTest",
        "EngineAssets/Shaders/PunctualShadow/AlphaTest",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false
    };
    punctualShadowAlphaTest.frontFace = VK_FRONT_FACE_CLOCKWISE;
    punctualShadowAlphaTest.materialPasses = { VansGraphics::VansPass::PUNCTUAL_SHADOW };
    reg.RegisterGraphicsShader("PunctualShadowAlphaTest", std::move(punctualShadowAlphaTest));

    VansGraphics::VansShaderEntry skin{
        "Skin",
        "EngineAssets/Shaders/UnlitSkin/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    };
    skin.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "../../Common/DeformedSurface.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "UnlitSkin.frag"}};
    reg.RegisterGraphicsShader("Skin", std::move(skin));

    reg.RegisterGraphicsShader("Cloth", {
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
    reg.RegisterGraphicsShader("ClothShadow", std::move(clothShadow));

    VansGraphics::VansShaderEntry clothPunctualShadow{
        "ClothPunctualShadow", "EngineAssets/Shaders/Cloth/PunctualShadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, 0, false};
    clothPunctualShadow.frontFace = VK_FRONT_FACE_CLOCKWISE;
    clothPunctualShadow.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "../../PunctualShadow/AlphaTest/PunctualShadowAlphaTest.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "ClothPunctualShadow.frag"}};
    clothPunctualShadow.materialPasses = {VansGraphics::VansPass::PUNCTUAL_SHADOW};
    reg.RegisterGraphicsShader("ClothPunctualShadow", std::move(clothPunctualShadow));

    reg.RegisterGraphicsShader("HairVisibility", {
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
    reg.RegisterGraphicsShader("HairShadow", std::move(hairCascadeShadow));

    reg.RegisterGraphicsShader("HairPunctualShadow", {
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
    reg.RegisterGraphicsShader("HairDepthResolve", std::move(hairDepth));

    VansGraphics::VansShaderEntry packedHairDepth{"HairPackedDepthResolve", "EngineAssets/Shaders/Hair/DepthResolve",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::VansTransparencyResolveParamsGPU), false, false, 0};
    packedHairDepth.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"HairDepthResolve.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"HairPackedDepthResolve.frag"}};
    reg.RegisterGraphicsShader("HairPackedDepthResolve", std::move(packedHairDepth));
    VansGraphics::VansShaderEntry packedHairSeed{"HairPackedLightingSeed", "EngineAssets/Shaders/Hair/DepthResolve",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_NEVER, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::VansTransparencyResolveParamsGPU), false, false, 1, true};
    packedHairSeed.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,"HairDepthResolve.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"HairPackedLightingSeed.frag"}};
    reg.RegisterGraphicsShader("HairPackedLightingSeed", std::move(packedHairSeed));

    reg.RegisterGraphicsShader("HairLighting", {
        "HairLighting",
        "EngineAssets/Shaders/Hair/Lighting",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 1, true
    });

    reg.RegisterGraphicsShader("HairLightingSky", {
        "HairLightingSky", "EngineAssets/Shaders/Hair/LightingSky",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, 1, true
    });

    reg.RegisterGraphicsShader("HairComposite", {
        "HairComposite",
        "EngineAssets/Shaders/Hair/Composite",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_NEVER, VK_CULL_MODE_NONE,
        0, false, false, -1, false, 0, true
    });

    VansGraphics::VansShaderEntry transparencyComposite{"TransparencyComposite", "EngineAssets/Shaders/Transparency",
        VK_FALSE,VK_FALSE,VK_COMPARE_OP_NEVER,VK_CULL_MODE_NONE,sizeof(VansGraphics::VansTransparencyResolveParamsGPU),false,false,1};
    transparencyComposite.explicitStageFiles={{VK_SHADER_STAGE_VERTEX_BIT,"TransparencyComposite.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT,"TransparencyComposite.frag"}};
    reg.RegisterGraphicsShader("TransparencyComposite",transparencyComposite);
    transparencyComposite.name="TransparencyCompositeAlpha";
    transparencyComposite.colorAttachmentCount=-1;
    transparencyComposite.enablePremultipliedAlphaBlend=true;
    reg.RegisterGraphicsShader("TransparencyCompositeAlpha",transparencyComposite);

    reg.RegisterGraphicsShader("HairLightingMedia", {
        "HairLightingMedia", "EngineAssets/Shaders/Hair/LightingMedia",
        VK_TRUE,VK_FALSE,VK_COMPARE_OP_LESS_OR_EQUAL,VK_CULL_MODE_NONE,0,false,false,1,true
    });
    reg.RegisterGraphicsShader("HairLightingMediaSky", {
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
    reg.RegisterGraphicsShader("HairCapture", std::move(hairCapture));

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
    reg.RegisterGraphicsShader("HairQueryCapture", std::move(hairQueryCapture));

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
    reg.RegisterGraphicsShader("HairQueryCaptureSky", std::move(hairQueryCaptureSky));

    reg.RegisterGraphicsShader("TransparentSimpleColor", {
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
    reg.RegisterGraphicsShader("SimpleColorCapture", simpleColorCapture);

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
    reg.RegisterGraphicsShader("TransmissionGlass", transmissionGlass);
    VansGraphics::VansShaderEntry glassCapture = {
        "TransmissionGlassCapture", "EngineAssets/Shaders/Transmission/Glass",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT,
        0, false, false, 0
    };
    glassCapture.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "TransmissionGlassCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "TransmissionGlassCapture.frag"}
    };
    reg.RegisterGraphicsShader("TransmissionGlassCapture", std::move(glassCapture));

    reg.RegisterGraphicsShader("Deferred", {
        "Deferred",
        "EngineAssets/Shaders/Deferred",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_NEVER, VK_CULL_MODE_NONE,
        0, false, false, 2
    });

    reg.RegisterGraphicsShader("Postprocess", {
        "Postprocess",
        "EngineAssets/Shaders/PostProcess",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        0, false
    });

    reg.RegisterGraphicsShader("SkyMotionVector", {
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
    reg.RegisterGraphicsShader("Subsurface", std::move(subsurface));

    reg.RegisterGraphicsShader("GrassGBuffer", {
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
    reg.RegisterGraphicsShader("GrassShadow", std::move(grassCascadeShadow));

    reg.RegisterGraphicsShader("TreeGBuffer", {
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
        shadow.colorAttachmentCount=0;reg.RegisterGraphicsShader(std::get<0>(entry),std::move(shadow));
    }
    reg.RegisterGraphicsShader("TreeBillboard", {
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
    reg.RegisterGraphicsShader("TreeShadow", std::move(treeCascadeShadow));

    VansGraphics::VansShaderEntry treeBillboardShadow{
        "TreeBillboardShadow", "EngineAssets/Shaders/Tree/BillboardShadow",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::TreeBillboardShadowPushConstants), false, false, 0
    };
    treeBillboardShadow.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "TreeBillboardShadow.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "../WorldShadow/TreeWorldShadow.frag"},
    };
    reg.RegisterGraphicsShader("TreeBillboardShadow", std::move(treeBillboardShadow));

    reg.RegisterGraphicsShader("Emissive", {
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
    reg.RegisterGraphicsShader("Particle", std::move(particle));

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
            reg.RegisterGraphicsShader(name,std::move(card));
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
	reg.RegisterGraphicsShader("RainStreak", std::move(rainStreak));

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
	reg.RegisterGraphicsShader("RainSplash", std::move(rainSplash));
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
		reg.RegisterGraphicsShader(sourceName, std::move(capture));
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
    reg.RegisterGraphicsShader("ParticleRibbon", std::move(ribbon));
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
    reg.RegisterGraphicsShader("ParticleRibbonSoft", std::move(ribbonSoft));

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
    reg.RegisterGraphicsShader("ParticleSixWay", std::move(sixWay));

    const auto captureParticle = [&](const std::string& name, const std::string& folder,
        const std::string& vertex, const std::string& fragment)
    {
        VansGraphics::VansShaderEntry capture{name+"Capture", folder,
            VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
            VANS_TRANSPARENCY_PARTICLE_PUSH_BYTES, false};
        capture.colorAttachmentCount = 0;
        capture.materialPasses = {VansGraphics::VansPass::TRANSPARENCY_CAPTURE};
        capture.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT,vertex},{VK_SHADER_STAGE_FRAGMENT_BIT,fragment}};
        reg.RegisterGraphicsShader(name+"Capture", std::move(capture));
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

    reg.RegisterGraphicsShader("Decal", {
        "Decal",
        "EngineAssets/Shaders/Decal",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_CULL_MODE_FRONT_BIT,
        0, false, true
    });
    reg.RegisterGraphicsShader("RoadDecal", {
        "RoadDecal",
        "EngineAssets/Shaders/RoadDecal",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_CULL_MODE_FRONT_BIT,
        0, false, true
    });
    reg.RegisterGraphicsShader("SplineDecal", {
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
    reg.RegisterGraphicsShader("TerrainRvtDecalResolve", std::move(decalResolve));

    // -----------------------------------------------------------------------


    VansGraphics::VansShaderEntry waterGBufferShader{
        "WaterGBuffer", "EngineAssets/Shaders/Water/WaterGBuffer",
        VK_TRUE, VK_FALSE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(VansGraphics::WaterPatchPushConstant), false
    };
    waterGBufferShader.colorAttachmentCount = 4;
    reg.RegisterGraphicsShader("WaterGBuffer", std::move(waterGBufferShader));

    VansGraphics::VansShaderEntry waterCompositeShader{
        "WaterComposite", "EngineAssets/Shaders/Water/WaterComposite",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        0, false
    };
    waterCompositeShader.colorAttachmentCount = 1;
    reg.RegisterGraphicsShader("WaterComposite", std::move(waterCompositeShader));
    reg.RegisterGraphicsShader("Terrain", {
        "Terrain", "EngineAssets/Shaders/Terrain/Deferred",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        0, false, false, VansGraphics::VansGBufferColorAttachmentCount
    });

    reg.RegisterGraphicsShader("PBREmissive", {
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
    reg.RegisterGraphicsShader("TerrainShadow", std::move(terrainCascadeShadow));
    VansGraphics::VansShaderEntry terrainTessShader{
        "TerrainTess", "EngineAssets/Shaders/Terrain/DeferredTess",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS, VK_CULL_MODE_NONE,
        0, false
    };
    terrainTessShader.colorAttachmentCount = VansGraphics::VansGBufferColorAttachmentCount;
    terrainTessShader.primitiveTopology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
    terrainTessShader.patchControlPoints = 3;
    reg.RegisterGraphicsShader("TerrainTess", std::move(terrainTessShader));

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
    reg.RegisterGraphicsShader("ReflectionProbeCapture", std::move(reflectionProbeCaptureShader));

    VansGraphics::VansShaderEntry clothProbeCaptureShader{
        "ClothProbeCapture", "EngineAssets/Shaders/ReflectionProbeCapture",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE,
        sizeof(float) * (16 + 4 + 4 + 4), false};
    clothProbeCaptureShader.colorAttachmentCount = 1;
    clothProbeCaptureShader.frontFace = VK_FRONT_FACE_CLOCKWISE;
    clothProbeCaptureShader.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "ReflectionProbeCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "ClothProbeCapture.frag"}};
    reg.RegisterGraphicsShader("ClothProbeCapture", std::move(clothProbeCaptureShader));

    VansGraphics::VansShaderEntry terrainProbeCapture{
        "TerrainProbeCapture", "EngineAssets/Shaders/ReflectionProbeCapture",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_BACK_BIT, 80, false};
    terrainProbeCapture.colorAttachmentCount = 1;
    terrainProbeCapture.frontFace = VK_FRONT_FACE_CLOCKWISE;
    terrainProbeCapture.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "TerrainProbeCapture.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "TerrainProbeCapture.frag"}};
    reg.RegisterGraphicsShader("TerrainProbeCapture", std::move(terrainProbeCapture));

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
        reg.RegisterGraphicsShader(name, std::move(vegetationCapture));
    }

    VansGraphics::VansShaderEntry reflectionProbeSunShadow{
        "ReflectionProbeSunShadow", "EngineAssets/Shaders/ReflectionProbeCapture",
        VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL, VK_CULL_MODE_NONE, 80, false};
    reflectionProbeSunShadow.colorAttachmentCount = 0;
    reflectionProbeSunShadow.explicitStageFiles = {
        {VK_SHADER_STAGE_VERTEX_BIT, "ReflectionProbeSunShadow.vert"},
        {VK_SHADER_STAGE_FRAGMENT_BIT, "ReflectionProbeSunShadow.frag"}};
    reg.RegisterGraphicsShader("ReflectionProbeSunShadow", std::move(reflectionProbeSunShadow));

    VansGraphics::VansShaderEntry reflectionProbeCaptureSkyShader{
        "ReflectionProbeCaptureSky", "EngineAssets/Shaders/ReflectionProbeCaptureSky",
        VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_CULL_MODE_NONE,
        0, false
    };
    reflectionProbeCaptureSkyShader.colorAttachmentCount = 1;
    reg.RegisterGraphicsShader("ReflectionProbeCaptureSky", std::move(reflectionProbeCaptureSkyShader));
    reg.RegisterComputeShader("PreConDiffuseEnvironment", "EngineAssets/Shaders/PreConDiffuseEnvironment");
    reg.RegisterComputeShader("PreConSpecularEnvironment", "EngineAssets/Shaders/PreConSpecularEnvironment");
    reg.RegisterComputeShaderFile("SSGI", "EngineAssets/Shaders/SSGI", "SSGI.comp");
	reg.RegisterComputeShader("AmbientSkyTransmittance", "EngineAssets/Shaders/AmbientSkyTransmittance", sizeof(VansAmbientSkyCachePushConstants));
    reg.RegisterComputeShader("SSGIProbeCache", "EngineAssets/Shaders/SSGIProbeCache");
    reg.RegisterComputeShaderFile("SSGIDirectionalProbeCache","EngineAssets/Shaders/SSGIProbeCache","SSGIDirectionalProbeCache.comp");
    reg.RegisterComputeShaderFile("SSGIDirectionalReconstruct","EngineAssets/Shaders/SSGI","SSGIDirectionalReconstruct.comp");
    reg.RegisterComputeShaderFile("SSGIPartitionProbeCache","EngineAssets/Shaders/SSGIProbeCache","SSGIPartitionProbeCache.comp",sizeof(uint32_t));
    if (registerScreenProbeRayQuery)
        reg.RegisterComputeShaderFile("SSGIPartitionNearTrace","EngineAssets/Shaders/SSGIProbeCache","SSGIPartitionNearTrace.comp",4u*sizeof(uint32_t));
    reg.RegisterComputeShaderFile("SSGIUniformProbeSurface","EngineAssets/Shaders/SSGIProbeCache","SSGIUniformProbeSurface.comp",sizeof(float));
    reg.RegisterComputeShaderFile("SSGIPartitionReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionReconstruct.comp",sizeof(uint32_t));
    reg.RegisterComputeShaderFile("SSGIPartitionScreenReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionScreenReconstruct.comp");
    reg.RegisterComputeShaderFile("SSGIPartitionWorldFallbackReconstruct","EngineAssets/Shaders/SSGI","SSGIPartitionWorldFallbackReconstruct.comp");
    reg.RegisterComputeShaderFile("SSGIReconstructCompare","EngineAssets/Shaders/SSGI","SSGIReconstructCompare.comp");
    reg.RegisterComputeShaderFile("SSGIFilteredCoverage","EngineAssets/Shaders/SSGI","SSGIFilteredCoverage.comp");
    reg.RegisterComputeShader("GIReceiverVisibilityPrepare", "EngineAssets/Shaders/GIReceiverVisibilityPrepare", 32);
    reg.RegisterComputeShaderFile("GIReceiverVisibilityAlternate", "EngineAssets/Shaders/GIReceiverVisibilityPrepare",
        "GIReceiverVisibilityAlternate.comp", 32);
    reg.RegisterComputeShader("GIReceiverVisibilityReproject", "EngineAssets/Shaders/GIReceiverVisibilityReproject", 80);
    reg.RegisterComputeShader("GIReceiverVisibilityInvalidate", "EngineAssets/Shaders/GIReceiverVisibilityInvalidate", 96);
    reg.RegisterRayTracingShader("GIReceiverBias", "EngineAssets/Shaders/GIReceiverBias");
    reg.RegisterRayTracingShader("GIReceiverVisibilityTrace", "EngineAssets/Shaders/GIReceiverVisibilityTrace");
    reg.RegisterComputeShader("SSGITemporal", "EngineAssets/Shaders/SSGITemporal");
    reg.RegisterComputeShaderFile("SSGIAdvanceLighting", "EngineAssets/Shaders/SSGI", "SSGIAdvanceLighting.comp");
    reg.RegisterComputeShader("SSGIAtrous", "EngineAssets/Shaders/SSGIAtrous", sizeof(VansGraphics::VansSSGIAtrousPushConstants));
    reg.RegisterComputeShader("HIZ", "EngineAssets/Shaders/HIZ");
    reg.RegisterComputeShaderFile("HIZSeed", "EngineAssets/Shaders/HIZ_SEED", "HIZ_SEED.comp");
    reg.RegisterComputeShader("OcclusionHIZ", "EngineAssets/Shaders/HIZ_OCCLUSION");
    reg.RegisterComputeShaderFile("OcclusionHIZSeed", "EngineAssets/Shaders/HIZ_SEED", "HIZ_SEED.comp");
    reg.RegisterComputeShader("MainCameraHiZCull", "EngineAssets/Shaders/MainCameraHiZCull", sizeof(VansGraphics::VansMainCameraHiZCullPushConstants));
    reg.RegisterComputeShaderFile("MainOpaqueCompact", "EngineAssets/Shaders/MainOpaqueCompact",
        "MainOpaqueCompact.comp", 16);
    reg.RegisterComputeShader("GTAODepth", "EngineAssets/Shaders/GTAO/Depth", sizeof(VansGraphics::VansGTAOParameters));
    reg.RegisterComputeShader("GTAOMain", "EngineAssets/Shaders/GTAO/Main", sizeof(VansGraphics::VansGTAOParameters));
    reg.RegisterComputeShader("GTAODenoise", "EngineAssets/Shaders/GTAO/Denoise");
	reg.RegisterComputeShaderFile("SurfaceWeatherRipple", "EngineAssets/Shaders/Weather", "SurfaceWeatherRipple.comp");
    reg.RegisterComputeShader("ScreenSpaceShadow", "EngineAssets/Shaders/ScreenSpaceShadow");
	reg.RegisterComputeShader("CascadeShadowMinMaxSeed", "EngineAssets/Shaders/CascadeShadowMinMaxSeed");
	reg.RegisterComputeShader("CascadeShadowMinMaxReduce", "EngineAssets/Shaders/CascadeShadowMinMaxReduce");
	reg.RegisterComputeShader("SSRClassify", "EngineAssets/Shaders/SSR_CLASSIFY");
	reg.RegisterComputeShader("SSRPrepareIndirect", "EngineAssets/Shaders/SSR_PREPARE_INDIRECT");
    reg.RegisterComputeShader("SSRTrace", "EngineAssets/Shaders/SSR_TRACE");
    reg.RegisterComputeShader("SSRTemporalAA", "EngineAssets/Shaders/SSR_TEMPORALAA");
	reg.RegisterComputeShaderFile("AtmosphereTransmittance", "EngineAssets/Shaders/Atmosphere", "TransmittanceLUT.comp");
	reg.RegisterComputeShaderFile("AtmosphereMultiScattering", "EngineAssets/Shaders/Atmosphere", "MultiScatteringLUT.comp");
	reg.RegisterComputeShaderFile("AtmosphereSkyView", "EngineAssets/Shaders/Atmosphere", "SkyViewLUT.comp");
	reg.RegisterComputeShaderFile("AtmosphereAerialPerspective", "EngineAssets/Shaders/Atmosphere", "AerialPerspective.comp");
	reg.RegisterComputeShaderFile("SceneMediaBackgroundResolve", "EngineAssets/Shaders/Transparency", "SceneMediaBackgroundResolve.comp");
    reg.RegisterComputeShaderFile("TransparencyRainSourceInit","EngineAssets/Shaders/Transparency","TransparencyRainSourceInit.comp",0);
    reg.RegisterComputeShaderFile("TransparencyRainBackground","EngineAssets/Shaders/Transparency","TransparencyRainBackground.comp",sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    reg.RegisterComputeShaderFile("TransparencyRainBackgroundClear","EngineAssets/Shaders/Transparency","TransparencyRainBackgroundClear.comp",sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    reg.RegisterComputeShaderFile("TransparencyRainInverseClear","EngineAssets/Shaders/Transparency","TransparencyRainInverseClear.comp",0);
    reg.RegisterComputeShaderFile("TransparencyRainPrefix","EngineAssets/Shaders/Transparency","TransparencyRainPrefix.comp",sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
	reg.RegisterComputeShaderFile("TransparencyAllocate", "EngineAssets/Shaders/Transparency", "TransparencyAllocate.comp", sizeof(VansGraphics::VansTransparencyCaptureParamsGPU));
	reg.RegisterComputeShaderFile("TransparencyScan", "EngineAssets/Shaders/Transparency", "TransparencyScan.comp", sizeof(VansGraphics::VansTransparencyScanParamsGPU));
	reg.RegisterComputeShaderFile("TransparencySort", "EngineAssets/Shaders/Transparency", "TransparencySort.comp", sizeof(VansGraphics::VansTransparencyCaptureParamsGPU));
	reg.RegisterComputeShaderFile("TransparencyPrepareMeasuredWindow", "EngineAssets/Shaders/Transparency",
		"TransparencyPrepareMeasuredWindow.comp", sizeof(VansGraphics::VansTransparencyMeasuredWindowParamsGPU));
    reg.RegisterComputeShaderFile("TransparencyTemporalOutput", "EngineAssets/Shaders/Transparency", "TransparencyTemporalOutput.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    reg.RegisterComputeShaderFile("TemporalCompositionMasks", "EngineAssets/Shaders/TemporalUpscale", "TemporalCompositionMasks.comp", 2u*sizeof(std::uint32_t));
	reg.RegisterComputeShaderFile("TransparencySurfaceResolve", "EngineAssets/Shaders/Transparency", "TransparencySurfaceResolve.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    reg.RegisterComputeShaderFile("CloudSurfacePrefix", "EngineAssets/Shaders/Cloud", "CloudSurfacePrefix.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    reg.RegisterComputeShaderFile("CloudHairLightingPrefix", "EngineAssets/Shaders/Cloud", "CloudHairLightingPrefix.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
    reg.RegisterComputeShaderFile("CloudHairPackedLightingPrefix", "EngineAssets/Shaders/Cloud", "CloudHairPackedLightingPrefix.comp", sizeof(VansGraphics::VansTransparencyResolveParamsGPU));
	reg.RegisterComputeShaderFile("LocalMediaInjection", "EngineAssets/Shaders/Atmosphere", "LocalMediaInjection.comp");
	reg.RegisterComputeShaderFile("NearMediaLighting", "EngineAssets/Shaders/Atmosphere", "NearMediaLighting.comp");
	reg.RegisterComputeShaderFile("LocalMediaTemporalResolve", "EngineAssets/Shaders/Atmosphere", "LocalMediaTemporalResolve.comp");
	reg.RegisterComputeShaderFile("LocalMediaIntegration", "EngineAssets/Shaders/Atmosphere", "LocalMediaIntegration.comp");
	reg.RegisterComputeShaderFile("NearMediaUnifiedInjection", "EngineAssets/Shaders/Atmosphere", "NearMediaUnifiedInjection.comp");
	reg.RegisterComputeShaderFile("VolumetricParticleTemporalResolve", "EngineAssets/Shaders/Atmosphere", "VolumetricParticleTemporalResolve.comp");
	reg.RegisterComputeShaderFile("VolumetricCloudRayMarch", "EngineAssets/Shaders/Cloud", "CloudRayMarch.comp");
	reg.RegisterComputeShaderFile("VolumetricCloudShadow", "EngineAssets/Shaders/Cloud", "CloudShadow.comp");
    reg.RegisterComputeShader("TileLightBuild", "EngineAssets/Shaders/TileLight");
    reg.RegisterComputeShader("HairDebug", "EngineAssets/Shaders/Hair/Debug");
    reg.RegisterComputeShader("PunctualShadowDebug", "EngineAssets/Shaders/PunctualShadowDebug");
    reg.RegisterComputeShader("ExposureLuminance", "EngineAssets/Shaders/PostProcess/ExposureLuminance");
    reg.RegisterComputeShader("ExposureAdapt", "EngineAssets/Shaders/PostProcess/ExposureAdapt");
    reg.RegisterComputeShader("BloomPrefilter", "EngineAssets/Shaders/PostProcess/BloomPrefilter");
    reg.RegisterComputeShader("BloomDownsample", "EngineAssets/Shaders/PostProcess/BloomDownsample");
    reg.RegisterComputeShader("BloomUpsample", "EngineAssets/Shaders/PostProcess/BloomUpsample");
    reg.RegisterComputeShader("BloomShape", "EngineAssets/Shaders/PostProcess/BloomShape");
    reg.RegisterComputeShader("DepthOfField", "EngineAssets/Shaders/PostProcess/DepthOfField");
    reg.RegisterComputeShader("GIPointLight", "EngineAssets/Shaders/GIPointLight", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    reg.RegisterComputeShaderFile("GILightingHistogram", "EngineAssets/Shaders/GILightingWork", "GILightingHistogram.comp", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    reg.RegisterComputeShaderFile("GILightingPrefix", "EngineAssets/Shaders/GILightingWork", "GILightingPrefix.comp");
    reg.RegisterComputeShaderFile("GILightingScatter", "EngineAssets/Shaders/GILightingWork", "GILightingScatter.comp");
    for(const char* name:{"GIProbeQueueInit","GIProbeQueueClassify","GIProbeQueuePrefix","GIProbeQueueScatter","GIProbeQueueSelect","GIWorldProbeAllocate",
        "GIWorldProbeAllocatePrepare","GIWorldProbeAllocatePrepared"})
        reg.RegisterComputeShaderFile(name,"EngineAssets/Shaders/GIProbeQueue",std::string(name)+".comp");
    reg.RegisterComputeShaderFile("GIProbeQueueRetire", "EngineAssets/Shaders/GIProbeQueue",
        "GIProbeQueueRetire.comp", sizeof(uint32_t));
    reg.RegisterComputeShaderFile("GIWorldProbeDemand","EngineAssets/Shaders/GIProbeQueue","GIWorldProbeDemand.comp",sizeof(glm::vec4));
    reg.RegisterComputeShaderFile("GIWorldProbeDemandCollect","EngineAssets/Shaders/GIProbeQueue","GIWorldProbeDemandCollect.comp",sizeof(glm::vec4));
    reg.RegisterComputeShaderFile("GIWorldProbeDemandIndirect","EngineAssets/Shaders/GIProbeQueue","GIWorldProbeDemandIndirect.comp",sizeof(glm::vec4));
    reg.RegisterComputeShaderFile("GIWorldProbeDemandSparse","EngineAssets/Shaders/GIProbeQueue","GIWorldProbeDemandSparse.comp",sizeof(glm::vec4));
    reg.RegisterComputeShader("GIVisibilityUpdate", "EngineAssets/Shaders/GIVisibilityUpdate", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    reg.RegisterComputeShader("GIProbeState", "EngineAssets/Shaders/GIProbeState", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    reg.RegisterComputeShader("GIProbeGeometry", "EngineAssets/Shaders/GIProbeGeometry", sizeof(VansGraphics::VansGIProbeDispatchParameters));
    reg.RegisterComputeShader("GIRTPreview", "EngineAssets/Shaders/GIRTPreview", sizeof(VansGraphics::GIRTPreviewPushConstant));
    reg.RegisterComputeShaderFile("GIWorldPreview", "EngineAssets/Shaders/GIWorld", "GIWorldPreview.comp", sizeof(VansGraphics::GIRTPreviewPushConstant));
    reg.RegisterComputeShader("ReflectionProbePrefilter", "EngineAssets/Shaders/ReflectionProbePrefilter", sizeof(VansGraphics::VansReflectionProbeSystem::PrefilterPushConstants));
    reg.RegisterComputeShader("GrassBoneSim", "EngineAssets/Shaders/GrassBoneSim", sizeof(VansGraphics::GrassSimPushConstants));
    reg.RegisterComputeShader("GrassCull", "EngineAssets/Shaders/GrassCull", sizeof(VansGraphics::GrassCullPushConstants));
    reg.RegisterComputeShader("TreeWind", "EngineAssets/Shaders/TreeWind", sizeof(VansGraphics::TreeWindPushConstants));
    reg.RegisterComputeShader("TreeCull", "EngineAssets/Shaders/TreeCull", sizeof(VansGraphics::TreeCullPushConstants));
    reg.RegisterComputeShader("ResolveOpaqueTemporalHints","EngineAssets/Shaders/TemporalHints/Resolve",sizeof(uint32_t)*2);
    reg.RegisterComputeShader("ComposeOpaqueTemporalHints","EngineAssets/Shaders/TemporalHints/Compose",sizeof(uint32_t)*2);
    reg.RegisterComputeShader("MergeOpaqueFSRMask","EngineAssets/Shaders/TemporalHints/MergeFSR",sizeof(uint32_t)*2);
    reg.RegisterComputeShader("WaterWave", "EngineAssets/Shaders/Water/WaterWave");
    reg.RegisterComputeShader("WaterWaveParticle", "EngineAssets/Shaders/Water/WaveParticle");
    reg.RegisterComputeShader("WaterFlowMap", "EngineAssets/Shaders/Water/FlowMap");
    reg.RegisterComputeShader("WaterSSR", "EngineAssets/Shaders/Water/SSR");
    reg.RegisterComputeShaderFile("SkyEnvironmentCapture", "EngineAssets/Shaders/SkyLighting",
        "SkyEnvironmentCapture.comp", sizeof(VansGraphics::VansSkyLighting::CapturePushConstants));
    reg.RegisterComputeShader("WaterRefraction", "EngineAssets/Shaders/Water/Refraction");
    reg.RegisterComputeShader("WaterThickness", "EngineAssets/Shaders/Water/SSS");
    reg.RegisterComputeShader("WaterVolume", "EngineAssets/Shaders/Water/Volume");
    reg.RegisterComputeShader("WaterVolumeFilter", "EngineAssets/Shaders/Water/VolumeFilter");
    reg.RegisterComputeShader("WaterFFTInit", "EngineAssets/Shaders/Water/FFT/Init");
    reg.RegisterComputeShader("WaterFFTEvolve", "EngineAssets/Shaders/Water/FFT/Evolve");
    reg.RegisterComputeShader("WaterFFTIter", "EngineAssets/Shaders/Water/FFT/Iter", sizeof(VansGraphics::VansWaterFFT::IterPushConstants));
    reg.RegisterComputeShader("WaterFFTExtract", "EngineAssets/Shaders/Water/FFT/Extract");
    reg.RegisterComputeShader("WaterFFTExtractSlope", "EngineAssets/Shaders/Water/FFT/ExtractSlope");
    reg.RegisterRayTracingShader("RayTracingTest", "EngineAssets/Shaders/RayTracingTest", sizeof(VansGraphics::VansGIProbeDispatchParameters));

    // Step 2: Register material type to { pass name, shader name } mappings.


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
