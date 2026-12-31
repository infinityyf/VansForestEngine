#include "../EngineCore/AssetCore/VansBuiltInAssetCatalog.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include "MaterialTestSurface.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneMaterialBuilder.h"
#include "../EngineCore/SceneCore/VansSceneRenderNodeConfig.h"
#include "ClothEditorFrameSource.h"
#include <sstream>
#include "../EngineCore/RenderCore/VulkanCore/VansVKMemoryAllocator.h"
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../../EngineAssets/Shaders/PathTracing/PathTracingDI.h"
#include "../EngineCore/RenderCore/PathTracingCore/VansPathTracer.h"
#include "../EngineCore/RenderCore/VansRenderDiagnostics.h"
#include "../EngineCore/RenderCore/VansTemporalProjection.h"
#include "../EngineCore/RenderCore/VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../EngineCore/RenderCore/AtmosphereCore/VansNearMediaSystem.h"
#include "../EngineCore/ParticleCore/Serialization/VansParticleAssetJsonCodec.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKCommandBuffer.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/VulkanCore/VansTexture.h"
#include "../EngineCore/RenderCore/Animation/VansAnimationRenderBinding.h"
#include "../EngineCore/RenderCore/VansSceneCloth.h"
#include "../EngineCore/RenderCore/VegetationCore/VansVegetationCollection.h"
#include "../EngineCore/PcgCore/VansPlantTypeAsset.h"
#include "../EngineCore/PcgCore/VansPcgResourcePlan.h"
#include "../EngineCore/AuthoringCore/ModelLod/VansModelLodBuildData.h"
#include "../EngineCore/AnimationCore/VansAnimationNode.h"
#include "../EngineCore/AnimationCore/VansAnimationController.h"
#include "VansReplayTestClock.h"
#include "../EngineCore/TerrainCore/Serialization/VansTerrainAssetCodec.h"
#include "../EngineCore/TerrainCore/Serialization/VansTerrainImageCodec.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/RenderCore/TerrainCore/VansTerrain.h"
#include <chrono>
#include <thread>

namespace
{
using namespace VansGraphics;
using namespace VansTests;
namespace fs = std::filesystem;
constexpr auto LeafMesh = "ab71364b-becb-461e-a249-7fb4dbda769d";
void WriteLeaf(const fs::path& models, nlohmann::json meta)
{
    Vans::VansVegetationWindBone root{};
    root.hierarchy[0] = -1; root.response[1] = 1.f;
    for (int i = 0; i < 16; i += 5) root.restLocal[i] = root.inverseBind[i] = 1.f;
    Vans::VansVegetationWindVertex leaf{};
    leaf.mask = {1.f,.3f,1.f,.2f}; leaf.weights[0] = 1.f;
    leaf.pivotLength = {0,-1,0,2}; leaf.growthFrequency = {0,1,0,1};
    leaf.rippleTilt = {0,0,1,.75f}; leaf.motion[2] = 1.f;
    std::vector<Vans::ModelLodBuild::Vertex> vertices;
    for (int y : {1,-1})
        for (int x : {-1,1})
            vertices.push_back({{float(x),float(y),0.f},{0,0,1},{(x+1)*.5f,(y+1)*.5f},leaf});
    const auto glb = Vans::ModelLodBuild::EncodeGlb(vertices,{0,2,1,1,2,3},{root},1.5f);
    std::ofstream(models / "Leaf.glb",std::ios::binary).write(glb.data(),glb.size());
    meta["guid"] = LeafMesh;
    std::ofstream(models / "Leaf.glb.meta") << meta;
}
void WriteTerrain(const fs::path& folder, nlohmann::json& scene)
{
    using namespace Vans;
    std::string bytes, error;
    nlohmann::json meta;
    std::ifstream(fs::current_path() / "EngineAssets/Textures/Default/particleWhite.png.meta") >> meta;
    const auto texture = [&](const char* name, bool height = false) {
        const auto id = VansAssetGuid::New();
        const auto file = folder / (std::string(name)+".png");
        std::ofstream(file,std::ios::binary).write(bytes.data(),bytes.size());
        meta["guid"] = id.ToString();
        meta["settings"]["importChannel"] = height ? 1 : 4;
        meta["settings"]["precision"] = height ? "mid16" : "low8";
        std::ofstream(file.string()+".meta") << meta;
        return id;
    };
    VansTerrainAsset asset;
    asset.settings.terrainSize = 32.f;
    asset.settings.maxHeight = 8.f;
    asset.settings.heightOffset = -2.f;
    asset.settings.heightDetailEnabled = false;
    asset.settings.puddle.threshold = 0.f;
    asset.settings.puddle.softness = .01f;
    Check(VansTerrainImageCodec::EncodeHeight16({64,64,std::vector<std::uint16_t>(4096,16384)},bytes,error),error);
    asset.heightmap = texture("Plane",true);
    const auto solid = [&](const char* name, std::array<std::uint8_t,4> color) {
        VansTerrainWeightImage image{64,64,{}};
        for (int i=0;i<4096;++i) image.pixels.insert(image.pixels.end(),color.begin(),color.end());
        Check(VansTerrainImageCodec::EncodeWeightsRGBA8(image,bytes,error),error);
        return texture(name);
    };
    asset.splatmaps = {solid("Weight0",{64,0,0,0}),solid("Weight1",{191,0,0,0})};
    const auto red = solid("Red",{255,0,0,255}), blue = solid("Blue",{0,0,255,255});
    const auto normal = solid("Flat",{128,128,255,255}), mask = solid("Surface",{0,255,128,64});
    for (int i=0; i<5; ++i)
        asset.layers.push_back({std::to_string(i),"Layer"+std::to_string(i), i == 4 ? blue : red,normal,mask,1.f});
    VansSerializedValue definition;
    Check(VansTerrainAssetCodec::EncodeDefinition(asset,definition,error),error);
    const auto terrain = VansAssetGuid::New().ToString();
    std::ofstream(folder/"Plane.vterrain") << EncodeSerializedValueJson<nlohmann::json>(definition);
    std::ofstream(folder/"Plane.vterrain.meta") << nlohmann::json{{"guid",terrain},{"importer","TerrainImporter"},{"version",1}};
    scene["settings"]["terrain"]["asset"] = {{"domain","ProjectAsset"},{"guid",terrain},{"assetType","terrain"}};
}
struct Project
{
    fs::path root = fs::temp_directory_path() /
        ("ForestPathTracing-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    explicit Project(bool glass)
    {
        const auto source = fs::current_path() / "Source/Tests/Fixtures/PostProcess/Project";
        fs::create_directories(root);
        for (const auto& folder : {"Assets", "ProjectSettings", "Scenes"})
            fs::copy(source / folder, root / folder, fs::copy_options::recursive);
        fs::copy_file(source / "ForestProject.json", root / "ForestProject.json");
        nlohmann::json scene;
        std::ifstream(root / "Scenes/Main.json") >> scene;
        const std::string window = "d1c79c97-30c1-4f52-8a15-d62e8ca5e040";
        const std::string square = "cf8bd81d-a0fb-4868-90ed-bd775473de38";
        if (glass)
        {
            const auto models = root / "Assets/Models";
            fs::copy_file(models / "Cube.obj", models / "Window.obj");
            nlohmann::json meta;
            std::ifstream(models / "Cube.obj.meta") >> meta;
            meta["guid"] = window;
            meta["settings"]["buildRayTracingData"] = false;
            std::ofstream(models / "Window.obj.meta") << meta;
            WriteLeaf(models, meta);
            meta["guid"] = square;
            meta["settings"]["keepCpuMeshData"] = true;
            std::ofstream(models / "Cloth.obj.meta") << meta;
            std::ofstream(models / "Cloth.obj") <<
                "v -1 1 0\nv 1 1 0\nv -1 -1 0\nv 1 -1 0\n"
                "vt 0 0\nvt 1 0\nvt 0 1\nvt 1 1\nvn 0 0 1\n"
                "f 1/1/1 3/3/1 2/2/1\nf 2/2/1 3/3/1 4/4/1\n";
            for (const auto* name : {"Gray1", "Gray2"})
            {
                const auto file = root / "Assets/Materials" / (std::string(name) + ".mat");
                nlohmann::json glassMaterial;
                std::ifstream(file) >> glassMaterial;
                glassMaterial["shader"] = {{"guid", Vans::VansBuiltInAssetCatalog::GlassShader}};
                glassMaterial["parameters"] = {{"albedo",{1.,1.,1.}},{"ior",1.5},{"roughness",0.},
                    {"refractionMode",std::string(name) == "Gray1" ? 1 : 0},{"transmission",1.},{"thickness",.1},
                    {"attenuationColor",{.5,1.,1.}},{"attenuationDistance",.2},{"scatteringColor",{0.,1.,0.}}};
                std::ofstream(file) << glassMaterial;
            }
            scene["settings"]["environment"]["skyLighting"]["intensity"] = 0.;
        }
        for (auto& entity : scene["entities"])
            for (auto& component : entity["components"])
            {
                auto& data = component["data"];
                if (glass && (entity["name"] == "Gray0" || entity["name"] == "Gray6"))
                {
                    const bool cloth = entity["name"] == "Gray0";
                    if (component["type"] == "Transform")
                    {
                        data["position"] = {480., cloth ? 67.7 : 66.964609, cloth ? 377. : 376.264609};
                        data["rotation"] = {-.382683432, 0., 0., .923879533};
                        data["scale"] = {1., 1., cloth ? 1. : .04};
                    }
                    if (component["type"] == "ModelRenderer")
                    {
                        data["rayTracingMode"] = cloth ? "disabled" : "auto";
                        if (cloth) data["model"]["guid"] = square;
                    }
                    continue;
                }
                if (glass && (entity["name"] == "Gray1" || entity["name"] == "Gray2"))
                {
                    if (component["type"] == "Transform")
                    {
                        data["position"] = {entity["name"] == "Gray1" ? 499.2 : 498.4, 67.7, 377.};
                        data["scale"] = {.25, .6, .1};
                    }
                    if (component["type"] == "ModelRenderer")
                    {
                        data["renderType"] = "transparent";
                        data["model"]["guid"] = window;
                    }
                    continue;
                }
                if (component["type"] == "ModelRenderer")
                {
                    data["rayTracingMode"] = glass && entity["name"] == "Gray5" ? "disabled" : "auto";
                    if (glass && entity["name"] == "Gray3") data["model"]["guid"] = LeafMesh;
                    if (!glass && entity["name"] == "Gray3")
                        data["materialOverrides"]["default"]["guid"] = "069c7cc0-6956-5343-aab9-713e70976ddd";
                }
                if (component["type"] != "Transform") continue;
                if (glass && entity["name"] == "Gray4")
                {
                    data["position"] = {496., 67.7, 376.2};
                    data["rotation"] = {0., .382683432, 0., .923879533};
                }
                if (glass && entity["name"] == "Gray5")
                {
                    data["position"] = {498., 67.7, 376.2};
                    data["rotation"] = {0., .70710678, 0., .70710678};
                    data["scale"] = {.4, 1., .04};
                }
                if (entity["name"] == "BrightPoint")
                {
                    data["position"] = {498., 70., 378.};
                    data["scale"] = {0.3, 0.3, 0.3};
                }
                if (entity["name"] == "Gray3")
                {
                    data["position"] = {glass ? 450. : 495.55, 67.7, 375.55};
                    data["rotation"] = {0., 0.70710678, 0., 0.70710678};
                    data["scale"] = {0.85, 1., 0.04};
                }
            }
        if (glass)
        {
            WriteTerrain(root / "Assets", scene);
            const auto box = *std::find_if(scene["entities"].begin(), scene["entities"].end(),
                [](const auto& item) { return item["name"] == "Gray7"; });
            const auto next = [] { return Vans::VansAssetGuid::New().ToString(); };
            const auto clone = [&](const std::string& name) {
                auto entity = box;
                entity["id"] = next(); entity["name"] = name;
                for (auto& c : entity["components"]) c["id"] = next();
                return entity;
            };
            const auto white = nlohmann::json{{"guid","34a4e372-93c5-44a1-a985-768a099c3c95"}};
            const auto profile = next();
            std::ofstream(root/"Assets/Linear.ies") << "IESNA:LM-63-2002\nTILT=NONE\n1 1000 1 3 1 1 2 0 0 0 1 1 10\n0 90 180\n0\n100 50 0\n";
            std::ofstream(root/"Assets/Linear.ies.meta") << nlohmann::json{{"guid",profile},{"importer","IESProfileImporter"},{"version",1}};
            auto anchor = clone("Profile");
            anchor["components"][1] = {{"id",next()},{"type","PointLight"},{"version",1},{"enabled",true},
                {"data",{{"intensity",0.},{"radius",1.},{"ies_profile_guid",profile}}}};
            scene["entities"].push_back(std::move(anchor));
            const auto pattern = next(), video = next();
            {
                std::ofstream image(root/"Assets/Panel.tga",std::ios::binary);
                const unsigned char header[18] = {0,0,2,0,0,0,0,0,0,0,0,0,8,0,8,0,32,40};
                image.write(reinterpret_cast<const char*>(header),sizeof(header));
                for (int y=0;y<8;++y) for (int x=0;x<8;++x)
                    image.put(char(128)).put(char(y<4 ? 255 : 0)).put(char(x<4 ? 255 : 0)).put(char(255));
                nlohmann::json texture;
                std::ifstream(fs::current_path()/"EngineAssets/Textures/Default/particleWhite.png.meta") >> texture;
                texture["guid"] = pattern;
                std::ofstream(root/"Assets/Panel.tga.meta") << texture;
                // The project importer uses .mp4, FFmpeg detects the lossless Y4M stream by its header.
                std::ofstream clip(root/"Assets/Panel.mp4",std::ios::binary);
                clip << "YUV4MPEG2 W16 H16 F1:1 Ip A1:1 C444\n";
                for (int gray : {16,16,235,235,16})
                    clip << "FRAME\n" << std::string(256,char(gray)) << std::string(512,char(128));
                std::ofstream(root/"Assets/Panel.mp4.meta") << nlohmann::json{{"guid",video},{"importer","VideoImporter"},
                    {"version",1},{"settings",{{"loop",false},{"autoPlay",false}}}};
            }
            for (bool moving : {false,true})
            {
                auto panel = clone(moving ? "VideoPanel" : "StaticPanel");
                auto& components = panel["components"];
                components[0]["data"] = {{"position",{.25,15.25,.3}},{"rotation",{1.,0.,0.,0.}},{"scale",{1.,1.,1.}}};
                components[1] = {{"id",next()},{"type","RectLight"},{"version",1},{"enabled",true},{"data",{{"luminousFluxLumens",0.}}}};
                if (moving) components.push_back({{"id",next()},{"type","Video"},{"version",1},{"enabled",true},
                    {"data",{{"source",{{"guid",video}}}}}});
                else components[1]["data"]["emissive_texture_guid"] = pattern;
                scene["entities"].push_back(std::move(panel));
            }
            using Catalog = Vans::VansBuiltInAssetCatalog;
            const auto materialId = [&](std::string name, const char* shader, nlohmann::json params,
                nlohmann::json maps, std::string id = {}) {
                if (id.empty()) id = next();
                const auto file = root / "Assets/Materials" / (name+".mat");
                std::ofstream(file) << nlohmann::json{{"schemaVersion",2},{"guid",id},{"shader",{{"guid",shader}}},
                    {"parameters",std::move(params)},{"textures",std::move(maps)}};
                std::ofstream(file.string()+".meta") << nlohmann::json{{"guid",id},{"importer","MaterialImporter"},{"version",1}};
                return id;
            };
            const auto addSurface = [&](const char* name, double x, const auto& id, const char* pass = nullptr) {
                auto entity = clone(name);
                entity["components"][0]["data"]["position"] = {x,67.7,377.};
                auto& draw = entity["components"][1]["data"];
                draw["materialOverrides"]["default"]["guid"] = id;
                if (pass)
                {
                    draw["model"]["guid"] = square;
                    draw["renderType"] = pass;
                    draw["rayTracingMode"] = "disabled";
                }
                scene["entities"].push_back(std::move(entity));
            };
            addSurface("Motion",600.,materialId("Motion",Catalog::LitShader,{{"roughness",.6}},nlohmann::json::object()),"opaque");
            addSurface("Lens",510.,materialId("Lens",Catalog::SimpleColorShader,nlohmann::json::object(),{{"Diffuse",white}}),"transparent");
            addSurface("Slab",520.,materialId("Slab",Catalog::SkinShader,
                {{"scatterColor",{1.,1.,1.}},{"scatterAmount",0.},{"specularScale",0.},{"roughness",.65},
                 {"transmissionScale",1.},{"profileScatterRadius",{1.,1.,1.}}},
                {{"BaseMap",white},{"ScatterMask",white},{"RoughnessMap",white}}));
            addSurface("Wax",530.,materialId("Wax",Catalog::SubsurfaceShader,
                {{"subsurfaceColor",{1.,.5,.25}},{"scatteringDistance",1.},{"subsurfaceAmount",1.},{"ior",1.}},
                {{"BaseMap",white},{"ThicknessMap",white},{"RoughnessMap",white}}));
            addSurface("Card",540.,materialId("Card",Catalog::HairShader,
                {{"longitudinalRoughness",.45},{"azimuthalRoughness",.4},{"cuticleTiltDegrees",2.},{"normalScale",0.},
                 {"coverageCutoff",0.},{"coverageScale",1.},{"flowStrength",0.},{"aoStrength",0.},{"castShadows",true}},
                {{"BaseMap",white},{"AlphaMap",white},{"RoughnessMap",white},{"FlowMap",white}}),"opaque");
            // 用显式项目依赖让两种运行时 PCG 形态走与场景相同的材质创建和程序选择。
            const auto mask = nlohmann::json{{"guid","2287a177-5033-4a4f-9ca9-bebdc1b8288f"}};
            const auto card = materialId("GrassCard", Catalog::GrassShader, {{"transmissionStrength",0.}},
                {{"BaseMap",mask}}, "424a2baf-4608-439d-90b7-fa4a72628a1b");
            const auto blade = materialId("GrassBlade", Catalog::GrassShader, {{"transmissionStrength",0.}},
                nlohmann::json::object(), "bfc6cd15-adc0-48f6-a109-207da6ae14cb");
            const auto input = [](const std::string& guid) {
                return nlohmann::json{{"guid",guid},{"assetType","material"},{"domain","ProjectAsset"}};
            };
            fs::create_directories(root / "Scripts");
            std::ofstream(root / "Scripts/Plants.lua") << "return {Plants={}}\n";
            auto plants = clone("Plants");
            auto& parts = plants["components"];
            parts.erase(parts.begin()+1, parts.end());
            parts.push_back({{"type","Script"},{"version",1},{"enabled",true},{"id",next()},
                {"data",{{"path","Scripts/Plants.lua"},{"language","lua"},{"entry","Plants"},
                    {"fields",{{"card", input(card)},{"blade", input(blade)}}}}}});
            scene["entities"].push_back(std::move(plants));
            // Cross a 32-layer page with only two projectors overlapping the test receiver.
            for (int layer : {0, 1})
            {
                const auto id = materialId(layer ? "Blue" : "Green",Catalog::DecalShader,
                    {{"albedo",{0,1-layer,layer}},{"opacity",layer ? .5 : 1.},{"roughness",.75},
                     {"roughnessWeight",1-layer},{"normalWeight",0},{"sortPriority",layer}},nlohmann::json::object());
                for (int i = 0; i < (layer ? 1 : 32); ++i)
                {
                    auto entity = clone("Projector" + std::to_string(layer*32+i));
                    auto& components = entity["components"];
                    components[0]["data"]["position"] = {550. + i + layer*32, 67.7, 376.2};
                    auto& draw = components[1]["data"];
                    draw["materialOverrides"]["default"]["guid"] = id;
                    draw["renderType"] = "decal"; draw["rayTracingMode"] = "disabled"; draw["castShadows"] = false;
                    scene["entities"].push_back(std::move(entity));
                }
            }
        }
        if (!glass)
        {
            const auto id = [] { return Vans::VansAssetGuid::New().ToString(); };
            auto volume = scene["entities"][0];
            volume["id"] = id(); volume["name"] = "Fog";
            auto& components = volume["components"];
            components.erase(components.begin()+1,components.end());
            components[0]["id"] = id();
            components[0]["data"]["position"] = {496.,66.8,379.2};
            components[0]["data"]["scale"] = {10.,10.,2.};
            components.push_back({{"id",id()},{"type","LocalVolumetricFog"},{"version",1},{"enabled",false},
                {"data",{{"visibilityDistanceMeters",2.},{"singleScatteringAlbedo",{0,0,0}},{"edgeFadeDistanceMeters",0.}}}});
            scene["entities"].push_back(std::move(volume));
        }
        scene["settings"]["environment"]["skyLighting"]["enabled"] = true;
        std::ofstream(root / "Scenes/Main.json") << scene.dump(2);
        nlohmann::json material;
        const auto path = root / "Assets/Materials/Gray4.mat";
        std::ifstream(path) >> material;
        material["shader"] = {{"guid", Vans::VansBuiltInAssetCatalog::LitShader}};
        material["parameters"] = {{"albedo", {0.8, 0.8, 0.8}}, {"roughness", 0.6}, {"metallic", 0.0}, {"specular", 0.5}};
        if (glass)
        {
            material["parameters"] = {{"albedo", {1.,1.,1.}}, {"roughness",0.}, {"metallic",1.},
                {"edgeRefraction",true}, {"refractionGlitch",true}};
            material["textures"]["MetalMap"]["guid"] = "34a4e372-93c5-44a1-a985-768a099c3c95"; // linear white
        }
        std::ofstream(path) << material.dump(2);

        auto masked = root / "Assets/Materials/Gray0.mat";
        std::ifstream(masked) >> material;
        if (glass)
        {
            material["shader"] = {{"guid", Vans::VansBuiltInAssetCatalog::ClothShader}};
            material["parameters"] = {{"albedo",{0.,0.,0.}},{"roughness",.6},{"ao",1.},{"specularWeight",0.},
                {"sheenColor",{1.,1.,1.}},{"sheenWeight",0.},{"sheenRoughness",.6},{"anisotropy",.5},
                {"fiberRotationRadians",.3},{"diffuseTransmittance",{.25,.5,1.}},{"alphaMode","opaque"},
                {"alphaCutoff",.5},{"doubleSided",true},{"gpuSkinning",true}};
            std::ofstream(masked) << material;
            masked = root / "Assets/Materials/Gray3.mat";
            std::ifstream(masked) >> material;
        }
        // Linear RGBA test texture: tilted tangent normal and a transparent square.
        const std::string guid = "2287a177-5033-4a4f-9ca9-bebdc1b8288f";
        const unsigned char header[18] = {0,0,2,0,0,0,0,0,0,0,0,0,8,0,8,0,32,40};
        std::ofstream texture(root / "Assets/Mask.tga", std::ios::binary);
        texture.write(reinterpret_cast<const char*>(header), sizeof(header));
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x)
                {
                    const bool center = x >= 2 && x < 6 && y >= 2 && y < 6;
                    texture.put(char(244)).put(char(128)).put(char(179)).put(char(glass ? (center ? 64 : 192) : (center ? 0 : 255)));
                }
        nlohmann::json meta;
        std::ifstream(fs::current_path() / "EngineAssets/Textures/Default/particleWhite.png.meta") >> meta;
        meta["guid"] = guid;
        std::ofstream(root / "Assets/Mask.tga.meta") << meta;
        material["shader"] = {{"guid", Vans::VansBuiltInAssetCatalog::LitShader}};
        material["parameters"] = {{"albedo", {1., 1., 1.}}, {"roughness", .5}, {"metallic", 0.},
            {"specular", .5}, {"alphaTest", true}, {"alphaCutoff", .5}};
        material["textures"]["BaseMap"]["guid"] = guid;
        if (glass)
            material["parameters"] = {{"albedo",{1.,1.,1.}},{"roughness",.5},{"metallic",0.},
                {"leafAlphaClip",.9},{"leafTransmission",.75}};
        else
        {
            // 遮罩图的 mip 会改变候选覆盖，法线图的 mip 只更新视图。相同像素分成独立资源以分别验证。
            texture.close();
            const auto normal = root / "Assets/Normal.tga";
            fs::copy_file(root / "Assets/Mask.tga", normal);
            const std::string normalGuid = "2287a177-5033-4a4f-9ca9-bebdc1b82890";
            meta["guid"] = normalGuid;
            std::ofstream(normal.string() + ".meta") << meta;
            material["textures"]["NormalMap"]["guid"] = normalGuid;
        }
        std::ofstream(masked) << material;
    }
    ~Project()
    {
        std::error_code ignored;
        const auto parent = fs::weakly_canonical(fs::temp_directory_path(), ignored);
        const auto target = fs::weakly_canonical(root, ignored);
        if (!ignored && target.parent_path() == parent && target.filename().string().find("ForestPathTracing-") == 0)
            fs::remove_all(target, ignored);
    }
};
struct PaintTerrain final : IVansRenderThreadTransaction
{
    VansScene& scene;
    bool publish;
    PaintTerrain(VansScene& scene,bool publish) : scene(scene),publish(publish) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        const auto& layers = static_cast<VansTerrainRenderNode*>(scene.GetTerrainRenderNode())->GetTerrain()->GetAssetSnapshot()->layers;
        const Vans::VansAssetGuid textures[]{layers.front().albedo,layers.front().normal,layers.back().albedo};
        for (unsigned i=0;i<3;++i)
        {
            const auto key = "external:pt-terrain-"+std::to_string(i);
            if (!publish) { device.UnregisterRuntimeRenderTextureSource(key); continue; }
            auto* texture = static_cast<VansTexture*>(scene.FindTextureAssetByGuid(textures[i].ToString()));
            Check(texture,"Terrain interaction source missing");
            VansRuntimeRenderTextureCatalog::Source source;
            source.key = key; source.name = source.owner = "Test imprint";
            source.ownerGeneration = 1; source.images = {&texture->GetImage()};
            std::string error;
            Check(device.RegisterRuntimeRenderTextureSource(std::move(source),error),error);
        }
        return true;
    }
};
// Use the live PCG batch builder. The same asset is deliberately shared by the
// LOD, proxy and billboard entries, which must not appear as additional ray hits.
struct AddLeaves final : IVansRenderThreadTransaction
{
    VansScene& scene;
    bool secondTree;
    explicit AddLeaves(VansScene& scene, bool secondTree = true) : scene(scene), secondTree(secondTree) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        using namespace Vans;
        auto plant = std::make_shared<VansPlantTypeAsset>();
        plant->category = VansPlantCategory::Tree;
        plant->render.hizEnabled = true;
        plant->render.castShadows = true;
        auto& variant = plant->variants.emplace_back();
        variant.geometry = VansPlantGeometry::Mesh;
        variant.id = "PTLeaf";
        VansAssetGuid mesh, material, texture;
        Check(VansAssetGuid::TryParse(LeafMesh, mesh) &&
            VansAssetGuid::TryParse("045f8c89-9df0-5448-bf22-96784178be91", material) &&
            VansAssetGuid::TryParse("2287a177-5033-4a4f-9ca9-bebdc1b8288f", texture), "Leaf asset identifiers");
        variant.parts.push_back({"leaves", VansPlantPartKind::Leaves, mesh, -1, material});
        variant.lod.centerRadius = {0,0,0,1.5f};
        variant.lod.levels.emplace_back().parts.push_back({mesh,material,0,0,1,0});
        variant.shadowProxy = variant.giProxy = variant.lod;
        auto& billboard = variant.billboard.emplace();
        billboard.model = mesh; billboard.material = material;
        billboard.visibilityNegative = billboard.visibilityPositive = texture;
        billboard.layout = {8,5,8,8}; billboard.anchorRadius = variant.lod.centerRadius;
        auto source = std::make_shared<VansPcgBatchSource>();
        source->plant = plant; source->key = {"PT", "Test", variant.id, 7, 5}; source->cellSize = 64;
        VansPcgPoint first;
        first.id = 1; first.position = {480.f,67.346447f,376.646447f};
        first.rotation = {-.382683432f,0.f,0.f,.923879533f};
        auto second = first; second.id = 2; second.position[0] = 475.f;
        first.scale = {.6f,.6f,1.f};
        if (secondTree) source->points.Reset({first, second});
        else source->points.Reset({first});
        VansPcgBatchUpdate update;
        update.replaceAll = true; update.cellSize = source->cellSize;
        update.batches.emplace(source->key, source);
        auto plan = std::make_shared<VansPcgResourcePlan>();
        plan->resources = {{material, VansAssetType::Material, false, false, true},
                           {texture, VansAssetType::Texture, false, false, true}};
        auto* trees = scene.GetVegetationCollection();
        Check(trees != nullptr, "Missing PCG fixture collection");
        std::string error;
        Check(trees->Apply(scene, static_cast<VansVKDevice&>(backend), update, error, plan), error);
        return true;
    }
};
struct AddGrass final : IVansRenderThreadTransaction
{
    VansScene& scene;
    explicit AddGrass(VansScene& scene) : scene(scene) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        using namespace Vans;
        VansPcgBatchUpdate update;
        update.replaceAll = true; update.cellSize = 64;
        auto plan = std::make_shared<VansPcgResourcePlan>();
        for (bool blade : {false, true})
        {
            VansAssetGuid mesh, material;
            Check(VansAssetGuid::TryParse("cf8bd81d-a0fb-4868-90ed-bd775473de38", mesh) &&
                VansAssetGuid::TryParse(blade ? "bfc6cd15-adc0-48f6-a109-207da6ae14cb" :
                    "424a2baf-4608-439d-90b7-fa4a72628a1b", material), "Grass fixture GUID");
            auto* grass = static_cast<VansMaterial*>(scene.FindMaterialAsset(material.ToString()));
            Check(grass && grass->m_Grass && grass->GetPassShader(VansPass::GBUFFER),
                "Declared PCG grass material did not resolve its surface program");
            plan->resources.push_back({material, VansAssetType::Material, false, false, true});
            auto plant = std::make_shared<VansPlantTypeAsset>();
            plant->category = VansPlantCategory::Grass;
            plant->grass.boneCount = 4; plant->grass.bladeHeight = 2.f;
            plant->grass.stiffness = 8.f; plant->grass.softness = .9f; plant->grass.damping = .9f;
            plant->grass.simulationFullDistance = 9.f; plant->grass.simulationFadeDistance = 15.f;
            plant->grass.subBladeLodMidDistance = 20.f; plant->grass.subBladeLodFarDistance = 40.f;
            plant->render.cullingEnabled = plant->render.hizEnabled = true;
            plant->render.cullDistance = .5f; // Both cameras are beyond raster residency.
            auto& variant = plant->variants.emplace_back();
            variant.geometry = blade ? VansPlantGeometry::ProceduralBlade : VansPlantGeometry::Mesh;
            variant.id = blade ? "Blade" : "Card"; variant.bladeWidth = 1.25f; variant.cullingRadius = 2.f;
            variant.parts.push_back({"surface", VansPlantPartKind::Surface, blade ? VansAssetGuid{} : mesh, -1, material});
            auto source = std::make_shared<VansPcgBatchSource>();
            source->plant = plant; source->key = {"PT", "Test", variant.id, 7, 5}; source->cellSize = update.cellSize;
            VansPcgPoint point;
            point.id = 1; point.position = {blade ? 465.f : 471.f, blade ? 66.7f : 67.7f, 376.2f};
            auto other = point; other.id = 2; other.position[0] = blade ? 497.f : 455.f;
            if (blade) other.rotation = {0.f,.70710678f,0.f,.70710678f};
            source->points.Reset({point,other});
            update.batches.emplace(source->key, source);
        }
        std::string error;
        Check(scene.GetVegetationCollection()->Apply(scene, static_cast<VansVKDevice&>(backend), update, error, plan), error);
        return true;
    }
};
VansAnimationNode& BindEmitter(ScenePreviewFixture& fixture, VansVKDevice& device)
{
    const auto& nodes = fixture.scene.GetOpaqueRenderNodes();
    const auto found = std::find_if(nodes.begin(), nodes.end(), [](auto* node) {
        return node && glm::distance(node->GetTransformPosition(), glm::vec3(498.f,67.7f,376.2f)) < .01f;
    });
    Check(found != nodes.end() && fixture.scene.GetRayTracingGeometry().MeshIndex(*found) < 0, "Invalid skin fixture");
    auto* emitter = *found;
    const auto receiver = std::find_if(nodes.begin(),nodes.end(),[](auto* node) {
        return node && node->GetTransformPosition().x==600.f;
    });
    Check(receiver!=nodes.end(),"Missing skinned motion receiver");
    std::vector<VansRenderNode*> parts{emitter,*receiver};
    auto animation = std::make_unique<VansAnimationNode>("PTMirrorEmitter");
    Skeleton skeleton;
    BoneInfo root;
    root.id = 0; root.name = "root"; root.canonicalPath = "/root";
    skeleton.bones.push_back(root); skeleton.boneNameToIndex.emplace(root.name, 0);
    for (int i=1;i<4;++i)
    {
        BoneInfo child;
        child.id = i; child.name = "joint"+std::to_string(i); child.canonicalPath = "/root/"+child.name; child.parentIndex = 0;
        skeleton.bones[0].children.push_back(i);
        skeleton.bones.push_back(child); skeleton.boneNameToIndex.emplace(child.name,i);
    }
    skeleton.BuildTopologicalOrder();
    animation->SetSkeleton(skeleton);
    Check(animation->SetController(std::make_unique<VansAnimationController>()), "Could not bind the fixture skeleton");
    auto binding = std::make_unique<VansAnimationRenderBinding>();
    VertexBoneData weight;
    for (int i=0;i<4;++i) weight.AddBoneInfluence(i,float(i+1)*.1f);
    Check(binding->Initialize(device.GetLogicDevice(), VansCommandRecordingConfig::MaximumFramesInFlight,
        animation->GetBoneSSBO(), "PTMirrorEmitter") &&
        binding->UploadSkinWeights({std::vector<VertexBoneData>(emitter->m_Mesh->GetMeshVertexCount(), weight),
            std::vector<VertexBoneData>((*receiver)->m_Mesh->GetMeshVertexCount(), weight)}, "PTMirrorEmitter"),
        "Could not upload animation resources");
    binding->SetRenderNodes(parts, *animation);
    for (unsigned i=0;i<parts.size();++i)
    {
        parts[i]->SetSkeletonBoneEnabled(true);
        parts[i]->SetAnimationEnabled(true);
        parts[i]->SetVertexDeformationState({VANS_VERTEX_FEATURE_SKELETAL_SKINNING, animation.get(), binding.get(), i,
            &binding->GetBoneIdBuffer(i), &binding->GetBoneWeightBuffer(i)});
        parts[i]->MarkAnimationDescriptorDirty();
    }
    Check(fixture.scene.RegisterAnimationRuntime(animation.get(), std::move(binding)), "Could not register PT test animation");
    auto* registered = animation.release();
    Check(fixture.scene.BeginExternalAnimationEvaluation(registered), "External pose control unavailable");
    return *registered;
}
void Frame(ScenePreviewFixture& fixture, double delta = -1.)
{
    if (delta < 0.) VansTimer::Update();
    else VansReplayTestClock::Tick(delta);
    Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
        fixture.renderer.WaitForIdle(), "Path tracing native frame failed");
}
struct CaptureRaw final : IVansRenderThreadTransaction
{
    explicit CaptureRaw(const fs::path& path) : path(path) {}
    fs::path path;
    bool Execute(VansGraphicsDevice& backend) override
    {
        std::string error;
        const bool ok = backend.CapturePathTracing(path.generic_string(), error);
        Check(ok, error);
        return ok;
    }
};
using Image = std::vector<glm::vec4>;
Image ReadImage(const fs::path& path, size_t expectedPixels = 320 * 180)
{
    Image pixels(expectedPixels);
    std::ifstream input(path, std::ios::binary);
    input.read(reinterpret_cast<char*>(pixels.data()), pixels.size() * sizeof(glm::vec4));
    Check(input && input.peek() == EOF, "Invalid linear HDR capture size");
    for (const auto& pixel : pixels)
        for (int c = 0; c < 4; ++c) Check(std::isfinite(pixel[c]), "Nonfinite path tracing signal");
    return pixels;
}
Image ReadRaw(ScenePreviewFixture& fixture, const fs::path& path, unsigned count, size_t expectedPixels = 320 * 180)
{
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureRaw>(path)), "Raw path tracing capture failed");
    auto pixels = ReadImage(path / "accumulation.rgba32f", expectedPixels);
    for (auto& pixel : pixels)
    {
        Check(pixel.w == float(count), "GPU per-pixel path count disagrees with the expected sample count");
        Check(glm::all(glm::greaterThanEqual(glm::vec3(pixel), glm::vec3(0))), "Negative path energy");
        pixel /= pixel.w;
    }
    return pixels;
}
std::vector<glm::vec2> ReadMotion(ScenePreviewFixture& fixture, const fs::path& path, unsigned spp)
{
    ReadRaw(fixture,path,spp);
    std::ifstream file(path/"motion.rg16f",std::ios::binary);
    std::vector<std::uint32_t> raw(320*180);
    file.read(reinterpret_cast<char*>(raw.data()),raw.size()*4);
    Check(file && file.peek()==EOF,"Invalid motion buffer");
    std::vector<glm::vec2> pixels;
    pixels.reserve(raw.size());
    for (auto packed : raw)
    {
        const auto uv = glm::unpackHalf2x16(packed);
        Check(std::isfinite(uv.x) && std::isfinite(uv.y),"Nonfinite motion vector");
        pixels.push_back(uv*glm::vec2(320,180));
    }
    return pixels;
}
// Interior of Gray4, excluding silhouettes and directly visible emission.
std::vector<float> Receiver(const Image& image)
{
    std::vector<float> result;
    for (int y = 52; y < 84; ++y)
        for (int x = 154; x < 166; ++x)
            result.push_back(glm::dot(glm::vec3(image[y * 320 + x]), glm::vec3(.2126f, .7152f, .0722f)));
    return result;
}
// Independent area quadrature over the visible faces of the two cubes in front
// of Gray4. Coordinates are relative to the receiver plane at (496,66.8,374.74).
// No ray queries, random numbers, light selection or MIS enter this integral.
double DirectReference(double extinction = 0.)
{
    constexpr double pi = 3.141592653589793, a2 = .36 * .36;
    const auto fresnel = [](double x) { return .04 + .96 * std::pow(1. - x, 5); };
    const auto smith = [=](double x) { return 2. * x / (x + std::sqrt(a2 + (1. - a2) * x * x)); };
    double energy = 0;
    for (int y = 52; y < 84; ++y)
        for (int x = 154; x < 166; ++x)
        {
            const auto p = glm::dvec3(x - 159.5, 89.5 - y, 0.) * (6.46 * std::tan(pi / 6.) / 90.);
            const auto v = glm::normalize(glm::dvec3(0., 0., 6.46) - p);
            const auto cube = [&](glm::dvec3 center, glm::dvec3 extent, double intensity) {
                constexpr int n = 12;
                for (int axis = 0; axis < 3; ++axis)
                {
                    if (std::abs(center[axis] - p[axis]) <= extent[axis]) continue;
                    const int j = (axis + 1) % 3, k = (axis + 2) % 3;
                    for (int u = 0; u < n; ++u) for (int w = 0; w < n; ++w)
                    {
                        auto d = center - p;
                        d[axis] -= std::copysign(extent[axis], d[axis]);
                        d[j] += ((2. * u + 1) / n - 1.) * extent[j];
                        d[k] += ((2. * w + 1) / n - 1.) * extent[k];
                        const auto l = glm::normalize(d), h = glm::normalize(l + v);
                        const auto D = a2 / (pi * std::pow(1. + h.z * h.z * (a2 - 1.), 2));
                        const auto f = .8 * (1. - fresnel(v.z)) * (1. - fresnel(l.z)) * l.z / pi +
                            fresnel(glm::dot(v,h)) * D * smith(v.z) * smith(l.z) / (4. * v.z);
                        const auto visibility = std::exp(-extinction*(glm::length(p-glm::dvec3(0,0,6.46))+glm::length(d)));
                        energy += visibility*f * intensity * std::abs(l[axis]) * 4. * extent[j] * extent[k] / (n * n * glm::dot(d,d));
                    }
                }
            };
            cube({2., 3.2, 3.26}, glm::dvec3(.3), 128.);
            cube({.5, .8, 3.46}, {.035, .75, .05}, .03);
        }
    return energy * glm::dot(glm::dvec3(.7,.9,1.), glm::dvec3(.2126,.7152,.0722)) / (32 * 12);
}
// Exercise the real-time integrator on a private copy of the retired scene snapshot.
struct CheckReGIRScene final : IVansRenderThreadTransaction
{
    VansScene& scene;
    bool replay;
    explicit CheckReGIRScene(VansScene& scene,bool replay = false) : scene(scene), replay(replay) {}
    bool Execute(VansGraphicsDevice& backend) override try
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        Check(device.WaitForIdle(),"ReGIR scene retirement failed");
        std::unique_ptr<VansPathTracer> tracer;
        VansPathTracingConfig config{VansRenderMode::PathTracing,4,1,1,1,123};
        if (replay)
        {
            config.realtime.indirect = VansPathIndirect::ReSTIRPT;
            config.maxBounces = 8;
            config.rrStartBounce = 3;
            config.realtime.spatialSamples = 0;
        }
        std::string error;
        // 延迟创建必须校验这一帧的快照，即使当前场景本身可以正常渲染。
        const auto& prepared = device.GetCurrentRenderSceneSnapshot();
        auto rejected = std::make_unique<VansRenderSceneFrameSnapshot>(prepared);
        auto unsupported = std::make_shared<VansWorldFogFrame>();
        unsupported->unsupported = "Unsupported prepared PT fog";
        rejected->worldFog = unsupported;
        Check(!VansPathTracer::ConfigureAtIdle(tracer,device,scene,config,error,false,rejected.get()) &&
            !tracer && error==unsupported->unsupported, "Deferred PT ignored the prepared fog snapshot");
        const bool ok = VansPathTracer::ConfigureAtIdle(tracer,device,scene,config,error,false,&prepared);
        Check(ok,error);
        VansTexture output;
        Check(output.InitTextureWithoutData(device.GetMaintenanceGraphicsCommandBuffer(),320,180,1,
            VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_VIEW_TYPE_2D,false,true),"ReGIR scene output failed");
        auto& native = device.GetLogicDevice();
        auto& cmd = device.GetImmediateGraphicsCommandBuffer();
        VansVKBuffer readback;
        struct Cleanup { VansVKBuffer& buffer; VkDevice& device; ~Cleanup() { buffer.DestroyVulkanBuffer(device); } } guard{readback,native};
        constexpr auto row = 320*sizeof(glm::vec4);
        constexpr auto bytes = 48*row + sizeof(PTDIPixel)+12;
        Check(readback.CreatVulkanBuffer(native,bytes,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && readback.PersistentMap(),
            "ReGIR scene staging failed");
        auto snapshot = std::make_unique<VansRenderSceneFrameSnapshot>(device.GetCurrentRenderSceneSnapshot());
        Check(snapshot->sceneReady && !snapshot->transforms.empty(),"Retired scene snapshot unavailable");
        const bool fog = bool(snapshot->worldFog);
        const unsigned frames = fog ? 48 : replay ? 128 : 256;
        unsigned spatialReuse = 0;
        const auto submit = [&] {
            Check(cmd.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),native,
                {cmd.GetVKCommandBuffer()},{},{},cmd.m_CommandBufferFinishSubmitFence) && cmd.ResetCommandBuffer(false),
                "ReGIR scene submit failed");
        };
        if (!replay)
        {
            // 180 rows leave the last 8x8 group half full. Check the
            // cooperative 1 SPP path in both the surface and fog fixtures.
            auto batch = config;
            batch.samplesPerPixel = 1;
            batch.maxBounces = 2;
            batch.realtime.denoiser = VansPathDenoiser::NRDRelax;
            const auto jitter = BuildVulkanTemporalJitter({.27f,-.31f},{320.f,180.f});
            std::unique_ptr<VansPathTracer> batched;
            Check(VansPathTracer::ConfigureAtIdle(batched,device,scene,batch,error),error);
            Check(cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"PT batch begin failed");
            Check(batched->Record(cmd,0,*snapshot,device.GetCameraData(),&jitter,{},output.GetImage(),true,error),error);
            submit();
            batched->ResolveRecordedFrame(true,true);
            Check(batched->Statistics().lastFrameSpp==1,"PT batch changed camera sample count");
            const auto views = batched->GetDiagnosticViews();
            Check(!fog || views.cameraFog,"Missing PT batch fog signal");
            Check(cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"PT batch readback failed");
            VkMemoryBarrier readable{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            readable.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            readable.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{readable});
            cmd.CopyBuffer(views.accumulation.GetNativeBuffer(),readback.GetNativeBuffer(),56*row,0,24*row);
            cmd.CopyBuffer(views.accumulation.GetNativeBuffer(),readback.GetNativeBuffer(),156*row,24*row,24*row);
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{host});
            submit();
            readback.InvalidateMappedRange(0,48*row);
            const auto* pixels = static_cast<const glm::vec4*>(readback.GetMappedPtr());
            for (unsigned n=0;n<48*320;++n)
            {
                const auto v = pixels[n];
                Check(v.w==1.f && std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z),
                    "Missing or invalid cooperative PT pixel");
            }
            std::cout<<"PT_BRANCH_BATCH fog="<<fog<<" checked="<<48*320<<std::endl;
        }
        const char* primary = RenderDiagnosticOption("FORESTENGINE_PT_RASTER_PRIMARY");
        if (!fog && !replay && primary && !std::strcmp(primary,"1") && device.GetDeviceFeatures().fragmentStoresAndAtomics)
        {
            // A nonzero jitter and the same scene snapshot exercise the actual camera-ray / raster alignment.
            auto probe = config;
            probe.samplesPerPixel = 1;
            probe.realtime.denoiser = VansPathDenoiser::NRDRelax;
            const auto jitter = BuildVulkanTemporalJitter({.27f,-.31f},{320.f,180.f});
            for (unsigned pass=0; pass<2; ++pass)
            {
                std::unique_ptr<VansPathTracer> primaryTracer;
                Check(VansPathTracer::ConfigureAtIdle(primaryTracer,device,scene,probe,error,pass!=0),error);
                Check(cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"PT primary begin failed");
                Check(primaryTracer->Record(cmd,0,*snapshot,device.GetCameraData(),&jitter,{},output.GetImage(),true,error),error);
                VansFrameSubmitNode frame;
                primaryTracer->AppendFrameResources(frame,0);
                const auto has = [&](const char* key) {
                    return std::any_of(frame.resources.begin(),frame.resources.end(),[&](const auto& value){return value.name==key;});
                };
                Check(has("PathTracingVisibility")==bool(pass) && has("PathTracingVisibilityDepth")==bool(pass) &&
                    has("PathTracingVisibilityLayers")==bool(pass),"PT primary attachment ownership mismatch");
                submit();
                primaryTracer->ResolveRecordedFrame(true,true);
                Check(primaryTracer->Statistics().lastFrameSpp==1,"PT primary sample count mismatch");
                Check(cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"PT primary readback failed");
                auto& guide = primaryTracer->GetDiagnosticViews().normalDepth;
                VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                barrier.image = guide.GetImage();
                barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
                barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{},{},{barrier});
                VkBufferImageCopy copy{};
                copy.bufferOffset = pass*24*row;
                copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                copy.imageOffset.y = 56;
                copy.imageExtent = {320,24,1};
                VansGraphics::vkCmdCopyImageToBuffer(cmd.GetVKCommandBuffer(),barrier.image,barrier.newLayout,
                    readback.GetNativeBuffer(),1,&copy);
                VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{host});
                submit();
            }
            readback.InvalidateMappedRange(0,48*row);
            const auto* guides = static_cast<const glm::vec4*>(readback.GetMappedPtr());
            unsigned hits = 0;
            float depth = 0, normal = 0;
            for (unsigned n=0;n<320*24;++n)
            {
                const auto a = guides[n], b = guides[n+320*24];
                Check((a.w>1e25f)==(b.w>1e25f),"PT primary silhouette changed");
                if (a.w>1e25f) continue;
                ++hits;
                const auto z = std::abs(a.w-b.w)/std::max(a.w,1e-5f);
                const auto delta = glm::distance(glm::vec3(a),glm::vec3(b));
                Check(std::isfinite(z) && std::isfinite(delta),"Nonfinite PT primary hit");
                depth = std::max(depth,z);
                normal = std::max(normal,delta);
            }
            std::cout<<"PT_RASTER_PRIMARY hits="<<hits<<" depth="<<depth<<" normal="<<normal<<std::endl;
            Check(hits>0 && depth<.001f && normal<.02f,"PT primary guide mismatch");
        }
        double total = 0, first = 0, filtered = 0;
        glm::dvec2 delta2(0), last[32*12]{};
        // Change only the private snapshot. The red probe crosses behind the large
        // emissive cube, returns into view, then leaves the dense light table.
        constexpr glm::vec3 visible(496,67.7f,377);
        for (unsigned i=0;i<frames+(fog ? 1 : replay ? 4 : 21);++i)
        {
            if (replay && i==frames/2)
            {
                config.realtime.spatialSamples = 4;
                Check(VansPathTracer::ConfigureAtIdle(tracer,device,scene,config,error),"Replay reconfiguration failed");
            }
            if (i==frames && fog)
            {
                auto clear = std::make_shared<VansWorldFogFrame>(*snapshot->worldFog);
                clear->volumes.front().scatteringAlbedo = {};
                snapshot->worldFog = clear;
            }
            else if (i==frames)
            {
                VansPunctualShadowLightInput id{0x7fff0001u};
                id.gpuLightIndex = static_cast<unsigned>(snapshot->light.pointLights.size());
                snapshot->punctualShadow.lights.push_back(id);
                auto& light = snapshot->light.pointLights.emplace_back();
                light.m_Color = {1,0,0}; light.m_Intensity = 128.f; light.m_Radius = 10;
                light.m_IESProfileIndex = -1; light.m_Position = visible;
            }
            if (i==frames+1) snapshot->light.pointLights.back().m_Position = {498.3f,70.35f,378.5f};
            if (i==frames+2) snapshot->light.pointLights.back().m_Position = visible;
            if (i==frames+3) snapshot->light.pointLights.back().m_Intensity = replay ? 0.f : 8.f;
            // A second move entirely outside the receiver's radius must not cap its history.
            if (i==frames+4 || i==frames+5) snapshot->light.pointLights.back().m_Position.x += 100.f;
            if (i==frames+6) snapshot->light.pointLights.back().m_Intensity = 0;
            // Move the receiver beyond its previous screen footprint, then hold it still.
            const bool shifted = i >= frames+19;
            if (i==frames+19)
                for (std::size_t j=0; j<snapshot->transforms.size(); ++j)
                {
                    auto t = snapshot->transforms[j];
                    if (glm::distance(glm::vec3(t.modelMatrix[3]),glm::vec3(496,67.7f,374.7f))>.01f) continue;
                    t.modelMatrix[3].x += .66f;
                    snapshot->transforms.Set(j,t);
                }
            Check(cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"ReGIR scene begin failed");
            const bool recorded = tracer->Record(cmd,i%device.GetConfiguredFramesInFlight(),*snapshot,
                device.GetCameraData(),nullptr,{},output.GetImage(),i==0 || i==frames/2,error);
            Check(recorded,error);
            submit();
            tracer->ResolveRecordedFrame(true,true);
            Check(cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"ReGIR readback begin failed");
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{barrier});
            const auto views = tracer->GetDiagnosticViews();
            Check(views.directHistory,"Missing realtime DI history");
            cmd.CopyBuffer(views.accumulation.GetNativeBuffer(),readback.GetNativeBuffer(),52*row,0,32*row);
            cmd.CopyBuffer(views.directHistory->GetNativeBuffer(),readback.GetNativeBuffer(),
                (68*320+(shifted ? 176 : 160))*sizeof(PTDIPixel),48*row,sizeof(PTDIPixel));
            Check(bool(views.indirectHistory)==replay,"Incorrect indirect reservoir lifetime");
            if (views.indirectHistory)
                cmd.CopyBuffer(views.indirectHistory->GetNativeBuffer(),readback.GetNativeBuffer(),
                    (68*320+160)*12,bytes-12,12);
            VkImageMemoryBarrier image{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            image.image = output.GetImage().GetImage();
            image.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            image.srcQueueFamilyIndex = image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            image.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; image.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            image.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; image.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{},{},{image});
            VkBufferImageCopy copy{};
            copy.bufferOffset = 32*row;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.imageOffset.y = 52;
            copy.imageExtent = {320,32,1};
            VansGraphics::vkCmdCopyImageToBuffer(cmd.GetVKCommandBuffer(),image.image,image.newLayout,readback.GetNativeBuffer(),1,&copy);
            output.GetImage().SetTrackedImageLayout(image.newLayout);
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{barrier});
            submit();
            const auto stats = tracer->Statistics();
            Check(stats.lastFrameSpp==4 && stats.accumulatedSamples==4,"Realtime inherited the reference target or history");
            readback.InvalidateMappedRange(0,bytes);
            const auto* data = static_cast<const glm::vec4*>(readback.GetMappedPtr());
            PTDIPixel center;
            std::memcpy(&center,data+48*320,sizeof(center));
            const auto history = center.tag>>24;
            // In range of the moving light we keep two historical estimates
            // plus the fresh one. Outside the influence bounds it grows again.
            const unsigned unaffected = frames+(replay ? 3u : 5u);
            const unsigned afterMotion = std::min(17u,3u+(i>=unaffected ? i-unaffected+1u : 0u));
            if (shifted)
            {
                Check(std::abs(center.position.x-496.66f)<.08f && history==17,"Moving receiver lost its corresponding history");
                continue;
            }
            if (replay)
            {
                const auto* path = reinterpret_cast<const std::uint32_t*>(static_cast<const char*>(readback.GetMappedPtr())+bytes-12);
                const float weight = glm::uintBitsToFloat(path[1]);
                const auto count = path[2];
                Check(std::isfinite(weight) && weight>0 && count>0 && count<=17,"Invalid PT reservoir");
                if (i<frames/2) Check(count==std::min(17u,i+1),"PT temporal history failed");
                else if (i==frames/2 || i>=frames) Check(count==1 && weight==1,"PT reused a stale path");
                else if (count>1) ++spatialReuse;
            }
            const unsigned expectedM = i>frames ? afterMotion : fog && i==frames ? 1u :
                std::min(17u,(i<frames/2 ? i : i-frames/2)+1);
            Check(history==expectedM,"DI temporal reuse, reset or history limit failed");
            Check((center.reservoir.x>>31) && std::isfinite(glm::uintBitsToFloat(center.reservoir.z)) &&
                glm::uintBitsToFloat(center.reservoir.w)>0,"Invalid DI sample");
            double energy = 0, red = 0, cleanRed = 0;
            for (int y=0;y<32;++y) for (int x=154;x<166;++x)
            {
                const auto& p = data[y*320+x];
                Check(p.w==4.f,"Realtime path count changed");
                const auto rg = reinterpret_cast<const glm::uvec2*>(data+32*320)[y*320+x];
                const glm::vec4 out(glm::unpackHalf2x16(rg.x),glm::unpackHalf2x16(rg.y));
                const glm::vec3 luma(.2126f,.7152f,.0722f);
                glm::dvec2 value{glm::dot(glm::vec3(p),luma)/4.,glm::dot(glm::vec3(out),luma)};
                Check(out.w==1.f && std::isfinite(value.y) && value.y>=0,"RELAX returned invalid pixels");
                // Isolate red scatter by removing the neutral receiver response.
                if (fog) value = {(p.x-.7*p.z)/4.,out.x-.7*out.z};
                energy += value.x/(32*12);
                if (i<frames)
                {
                    filtered += value.y/(32*12);
                    auto& prev = last[y*12+x-154];
                    if (i%(frames/2)>=16) delta2 += (value-prev)*(value-prev);
                    prev = value;
                }
                cleanRed += (out.x-.7*out.z)/(32*12);
                red += (p.x-.7*p.z)/(4.*32*12);
            }
            if (i>=frames)
            {
                if (fog)
                {
                    std::cout<<"PT_FOG_FILTER spp=4 mean="<<total/frames<<" filtered="<<filtered/frames
                        <<" temporal_rms_ratio="<<std::sqrt(delta2.y/delta2.x)<<" cleared="<<cleanRed<<std::endl;
                    Check(total/frames>.01 && std::abs(filtered/total-1)<.1 && delta2.y<.1*delta2.x &&
                        std::abs(cleanRed)<.02,"Fog denoising drift, noise or stale scattering");
                    return true;
                }
                if (!replay)
                {
                    const bool dark = i==frames+1 || i>=frames+4;
                    if (i==frames+3)
                    {
                        // The same emitter is now 1/16 as bright, without a camera cut.
                        Check(red>.6 && red<1.8 && cleanRed>.5 && cleanRed<2., "DI retained the old light intensity");
                    }
                    else
                    {
                        Check(dark ? std::abs(red)<.001 : red>1., "DI missed light motion, occlusion, reveal or removal");
                        Check(dark ? std::abs(cleanRed)<.1 : cleanRed>1., "RELAX light leaked across a reset");
                    }
                }
                continue;
            }
            if (!i) first = energy;
            if (i==1) Check(energy!=first,"ReGIR repeated identical random samples");
            total += energy;
        }
        if (replay)
        {
            std::cout<<"PT_REPLAY mean="<<total/frames<<" filtered="<<filtered/frames<<" mixed_reuse="<<spatialReuse
                <<" temporal_rms_ratio="<<std::sqrt(delta2.y/delta2.x)<<std::endl;
            Check(spatialReuse>16 && std::abs(total/frames-.861)<.045 && std::abs(filtered/total-1)<.1,
                "Replay energy differs from the independent 1024 SPP reference");
            return true;
        }
        const double expected = DirectReference();
        std::cout<<"PT_REGIR_SCENE frames="<<frames<<" spp=4 mean="<<total/frames<<" quadrature="<<expected
            <<" error="<<total/(frames*expected)-1.<<std::endl;
        Check(std::abs(total/(frames*expected)-1.)<=.01,"ReGIR one-bounce energy differs from quadrature");
        std::cout<<"PT_RELAX mean="<<filtered/frames<<" relative="<<filtered/total-1
            <<" temporal_rms_ratio="<<std::sqrt(delta2.y/delta2.x)<<std::endl;
        Check(std::abs(filtered/total-1)<.05 && delta2.y<.25*delta2.x,"RELAX energy drift or ineffective denoising");
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "PT_REGIR_SCENE " << error.what() << std::endl;
        return false;
    }
};
void CheckSurfaceParticles(ScenePreviewFixture& fixture,const fs::path& path,const fs::path& output, bool particlesOnly)
{
    const auto base = ReadRaw(fixture,path,10);
    const auto capture = [&](const std::string& name)
    {
        VansDisplayCapture image;
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureEditorFrame>(
            output/("particles_"+name+".ppm"),&image)),"Particle capture failed");
        return image;
    };
    const auto background = capture("off");
    auto& pool = fixture.scene.GetParticleManager();
    for (std::string kind : {"UnlitFlipbook","SpriteCard","SixWayLit"})
    {
        if (kind == "SixWayLit" && !particlesOnly) continue;
        auto source = nlohmann::json::parse(R"({"name":"PTCard","global":{"duration":5,"fixedStep":0},
            "emitters":[{"name":"card","maxParticles":1,"spawn":{"type":"Burst","bursts":[{"time":0,"count":1}]},
            "initialize":[{"module":"InitLifetime","lifetime":{"mode":"Constant","value":4}},
                {"module":"InitSize","size":{"mode":"Constant","value":0.34}},
                {"module":"InitColor","color":[1,0,0,1]}],
            "outputs":[{"type":"Billboard","textureGuid":"2287a177-5033-4a4f-9ca9-bebdc1b8288f"}]}]})");
        source["emitters"][0]["outputs"][0]["lightingMode"]=kind;
        if (kind == "SixWayLit")
        {
            auto& emitter = source["emitters"][0];
            emitter["initialize"][2]["color"] = {1,1,1,1};
            auto& material = emitter["outputs"][0];
            const auto texture = material.at("textureGuid");
            material["sixWayLighting"]={{"positiveAxesTextureGuid",texture},{"negativeAxesTextureGuid",texture},
                {"ambientIntensity",0},{"emissiveIntensity",0},{"lightIntensity",1}};
        }
        auto asset = std::make_shared<VansParticleAsset>();
        std::string error;
        Check(VansParticleAssetJsonCodec::Decode(Vans::DecodeSerializedValueJson(source),{},*asset,error),error);
        const auto handle = pool.Create(asset);
        const auto measure = [&](const char* label,float z)
        {
            glm::mat4 world(1.f);
            world[3] = {496.f,66.8f+.14f*(381.2f-z),z,1.f};
            Check(pool.SetSimulationFrozen(false) && pool.SetOwnerWorldTransform(handle,world) &&
                pool.Queue(handle,z ? VansParticleControl::Restart : VansParticleControl::Stop) &&
                pool.TickMainThread(.05f),"Particle update failed");
            pool.WaitForUpdateAndSwap();
            Frame(fixture,0.);
            Check(fixture.scene.CaptureParticleDiagnostics().rendering.drawCount==unsigned(z!=0),"Particle was not submitted");
            Check(ReadRaw(fixture,path,10)==base,"Particle changed the converged raw image");
            const auto frame = capture(kind+label);
            int changed=0, point=0, spot=0;
            for (int y=60;y<78;++y) for (int x=151;x<169;++x)
            {
                const auto i=(y*320+x)*3;
                if (int(frame.rgb[i]) > int(frame.rgb[i+2])+30) ++point;
                if (int(frame.rgb[i+1]) > int(frame.rgb[i+2])+30) ++spot;
                if (std::abs(int(frame.rgb[i+1])-background.rgb[i+1])>8 ||
                    std::abs(int(frame.rgb[i])-background.rgb[i])>8) ++changed;
            }
            if (kind=="SixWayLit" && std::string(label)=="Front")
            {
                std::cout<<"PT_SIX_WAY point="<<point<<" spot="<<spot<<std::endl;
                Check(point>40 && spot>40,"PT six-way smoke did not receive both local lights");
            }
            return changed;
        };
        const auto front=measure("Front",379.2f), behind=measure("Behind",372.f), off=measure("Stop",0.f);
        std::cout<<"PT_PARTICLE "<<kind<<" visible="<<front<<" occluded="<<behind<<" stopped="<<off<<std::endl;
        Check(front>80 && behind==0 && off==0,"Particle visibility, depth occlusion or retirement failed");
        Check(pool.Destroy(handle),"Particle removal failed");
    }
    if (particlesOnly) return;
    const auto original = fixture.scene.GetRainSettings();
    auto rain = original;
    rain.enabled = true;
    rain.rainRateMmPerHour = rain.fullIntensityRateMmPerHour;
    std::string error;
    Check(fixture.scene.ApplyRainSettings(rain,error),error);
    Frame(fixture,0.);
    Check(ReadRaw(fixture,path,10)==base,"Rain overlay changed the converged raw image");
    const auto wet = capture("rain");
    Check(fixture.scene.ApplyRainSettings(original,error),error);
    Frame(fixture,0.);
    const auto cleared = capture("cleared");
    unsigned changed=0;
    for (std::size_t i=0;i<wet.rgb.size();i+=3)
        if (std::abs(int(wet.rgb[i])-int(background.rgb[i]))>1) ++changed;
    std::cout<<"PT_RAIN pixels="<<changed<<" restored="<<(cleared.rgb==background.rgb)<<std::endl;
    Check(changed>0 && cleared.rgb==background.rgb && ReadRaw(fixture,path,10)==base,
        "Rain was invisible or persisted after disable");
}
void CheckWorldFog(ScenePreviewFixture& fixture, const fs::path& path, VansPathTracingConfig config)
{
    VansScriptLocalVolumetricFogComponent* box = nullptr;
    for (auto* object : fixture.scene.GetSceneObjects())
        if (object && (box=object->GetComponent<VansScriptLocalVolumetricFogComponent>())) break;
    Check(box && !box->IsEffectivelyEnabled(),"Missing inactive fog volume");
    const auto original = fixture.scene.GetEnvironmentSettings();
    auto env = original;
    auto& h = env.heightFog;
    h.enabled = true;
    h.groundHeightWorldMeters = 100.f;
    h.startDistanceMeters = h.nearFadeDistanceMeters = h.farFadeDistanceMeters = 0.f;
    h.visibilityAtGroundMeters = h.maximumDistanceMeters = 4.f;
    h.singleScatteringAlbedo = {0,0,0};
    h.emissivePerMeter = {.5f,0,0};
    const auto read = [&](unsigned samples) {
        Frame(fixture);
        return ReadRaw(fixture,path,samples);
    };
    constexpr unsigned emitter = 69*320+237;
    fixture.scene.SetEnvironmentSettings(env);
    const float glowing = read(4)[emitter].x;
    Check(std::abs(glowing-(2.f+62.f*std::exp(-1.f)))<.002f,"Fog emission or extinction differs from Beer law");
    h.emissivePerMeter = {};
    fixture.scene.SetEnvironmentSettings(env);
    const float height = read(4)[emitter].x;
    box->SetEnabled(true);
    const float overlap = read(4)[emitter].x;
    fixture.scene.SetEnvironmentSettings(original);
    const float slab = read(4)[emitter].x;
    const float length = std::sqrt(1.f+(77.5f*77.5f+20.5f*20.5f)/(3*90*90));
    std::cout<<"PT_FOG height="<<height<<" emission="<<glowing<<" slab="<<slab<<" overlap="<<overlap<<std::endl;
    Check(std::abs(height-64.f*std::exp(-1.f))<.002f && std::abs(slab-64.f*std::exp(-length))<.12f &&
        std::abs(overlap-slab*std::exp(-1.f))<.002f,"Height or local fog segment has the wrong optical depth");
    box->SetEnabled(false);
    Check(std::abs(read(4)[emitter].x-64.f)<.001f,"Disabled volume left stale extinction");
    h.maximumDistanceMeters = 30.f;
    h.visibilityAtGroundMeters = 10.f;
    fixture.scene.SetEnvironmentSettings(env);
    config.maxBounces = config.rrStartBounce = 1;
    config.samplesPerPixel = 64;
    config.targetSamples = 512;
    Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Fog reference rejected");
    for (int i=0;i<7;++i) Frame(fixture);
    const auto mean = [](const Image& image) {
        auto samples = Receiver(image);
        double energy = 0;
        for (float x : samples) energy += x/samples.size();
        return energy;
    };
    const auto reference = mean(read(512)), target = DirectReference(.1);
    config.mode = VansRenderMode::PathTracing;
    config.samplesPerPixel = 4;
    Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Fog DI rejected");
    double direct = 0;
    for (unsigned i=0;i<32;++i) direct += mean(read(4))/32;
    std::cout<<"PT_FOG quadrature="<<target<<" reference="<<reference<<" DI="<<direct<<std::endl;
    Check(std::abs(reference/target-1)<.04 && std::abs(direct/target-1)<.04,
        "Camera and shadow ray fog disagree with attenuated area quadrature");
    h.singleScatteringAlbedo = {1,0,0};
    h.mainLightVolumetricScale = 2.f;
    fixture.scene.SetEnvironmentSettings(env);
    const auto scattered = read(4);
    double red = 0;
    for (int y=52;y<84;++y) for (int x=154;x<166;++x)
        red += (scattered[y*320+x].x-.7*scattered[y*320+x].z)/(32*12);
    std::cout<<"PT_FOG scattering_red="<<red<<std::endl;
    Check(red>.01,"Single scattering missing in front of the receiver");
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CheckReGIRScene>(fixture.scene)),
        "Camera fog filtering failed");
    // 1 SPP 走实时相机体积。用恒定自发光验证相机散射恰好叠一次，
    // 并检查同一台相机在切换介质、切镜和切回多采样后没有沿用旧历史。
    auto single = config;
    single.samplesPerPixel = 1;
    single.realtime.denoiser = VansPathDenoiser::NRDRelax;
    single.realtime.indirect = VansPathIndirect::PathTrace;
    Check(fixture.api.ApplyPathTracingSettings(single).accepted,"1 SPP volume rejected");
    h.singleScatteringAlbedo = {};
    h.visibilityAtGroundMeters = h.maximumDistanceMeters = 4.f;
    h.emissivePerMeter = {.5f,0,0};
    fixture.scene.SetEnvironmentSettings(env);
    const float firstGlow = read(1)[emitter].x;
    const float nextGlow = read(1)[emitter].x;
    h.emissivePerMeter = {};
    fixture.scene.SetEnvironmentSettings(env);
    const float cleared = read(1)[emitter].x;
    fixture.camera.NotifyCameraCut();
    const float cut = read(1)[emitter].x;
    std::cout<<"PT_CAMERA_VOLUME glow="<<firstGlow<<" repeated="<<nextGlow
        <<" cleared="<<cleared<<" cut="<<cut<<std::endl;
    Check(std::abs(firstGlow-glowing)<.004f && std::abs(nextGlow-glowing)<.004f &&
        std::abs(cleared-height)<.004f && std::abs(cut-height)<.004f,
        "Camera extinction or scattering counted twice or stale after fog update");
    box->SetEnabled(true);
    const float layered = read(1)[emitter].x;
    Check(std::abs(layered-overlap)<.1f,"Camera height and box extinction disagree with the reference");
    box->SetEnabled(false);
    h.singleScatteringAlbedo = {1,0,0};
    h.maximumDistanceMeters = 30.f;
    h.visibilityAtGroundMeters = 10.f;
    fixture.scene.SetEnvironmentSettings(env);
    double cameraRed = 0;
    for (unsigned i=0;i<8;++i)
    {
        const auto image = read(1);
        for (int y=52;y<84;++y) for (int x=154;x<166;++x)
            cameraRed += (image[y*320+x].x-.7*image[y*320+x].z)/(8*32*12);
    }
    std::cout<<"PT_CAMERA_VOLUME scattering_red="<<cameraRed<<std::endl;
    Check(cameraRed>.01 && std::abs(cameraRed/red-1)<.2,"Camera volume scattering differs from the path integral");
    Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Restore 4 SPP fog failed");
    read(4);
    fixture.scene.SetEnvironmentSettings(original);
    config.mode = VansRenderMode::PathTracingReference;
    Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Could not restore fog fixture");
    read(4);
}
void CheckNRC(ScenePreviewFixture& fixture,const fs::path& path,VansPathTracingConfig config)
{
    config.mode = VansRenderMode::PathTracing;
    config.realtime.indirect = VansPathIndirect::NRC;
    config.realtime.terminationThreshold = .01f;
    config.maxBounces = 8;
    config.rrStartBounce = 3;
    config.samplesPerPixel = 1;
    const auto status = fixture.api.GetPathTracingSettings();
    const char* requested = std::getenv("FORESTENGINE_ENABLE_NRC");
    if (!requested || std::string(requested)!="1")
    {
        Check(status.capabilities.nrcUnavailable,"NRC loaded without startup opt-in");
        std::cout<<"PT_NRC unavailable="<<status.capabilities.nrcUnavailable<<std::endl;
        Check(!fixture.api.ApplyPathTracingSettings(config).accepted &&
            fixture.api.GetPathTracingSettings().effectiveMode==status.effectiveMode,"Unavailable NRC disturbed the active mode");
        return;
    }
    for (const auto spp : {1u,4u})
    {
        config.samplesPerPixel = spp;
        config.realtime.denoiser = spp==1 ? VansPathDenoiser::Off : VansPathDenoiser::NRDRelax;
        const auto applied = fixture.api.ApplyPathTracingSettings(config);
        Check(applied.accepted,applied.message);
        const auto actual = fixture.api.GetPathTracingSettings();
        if (const auto* why = actual.capabilities.nrcUnavailable)
        {
            Frame(fixture,0.);
            const auto fallback = ReadRaw(fixture,path,spp);
            config.realtime.indirect = VansPathIndirect::PathTrace;
            Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Cannot apply ordinary PT");
            Frame(fixture,0.);
            Check(fallback==ReadRaw(fixture,path,spp),"Unavailable NRC changed ordinary PT results");
            std::cout<<"PT_NRC fallback=PathTrace raw_equal=1 spp="<<spp<<" reason="<<why<<std::endl;
            config.realtime.indirect = VansPathIndirect::NRC;
            continue;
        }
        Check(actual.settings.RequestsNRC() && actual.effectiveMode==VansRenderMode::PathTracing,
            "NRC request was not active");
        double mean = 0.;
        for (unsigned i=1;i<=128;++i)
        {
            Frame(fixture,0.);
            if (i!=1 && i%32 && i<=120) continue;
            auto roi = Receiver(ReadRaw(fixture,path,spp));
            double value = 0;
            for (auto x : roi) value += x/double(roi.size());
            if (i>120) mean += value/8;
        }
        std::cout<<"PT_NRC mean="<<mean<<" spp="<<spp<<std::endl;
        Check(mean>.68 && mean<1.04,"NRC indirect light missing or overestimated");
        // Keep the same network and camera across a fourfold change in BrightPoint.
        const auto& nodes = fixture.scene.GetOpaqueRenderNodes();
        const auto light = std::find_if(nodes.begin(),nodes.end(),[](auto* node) {
            return node && glm::distance(node->GetTransformPosition(),glm::vec3(498.f,70.f,378.f))<.01f;
        });
        Check(light!=nodes.end() && (*light)->m_Material,"Missing NRC test emitter");
        for (float intensity : {32.f,128.f})
        {
            Check(fixture.scene.GetMaterialManager()->ApplyMaterialParameter(*(*light)->m_Material,"intensity",intensity),
                "NRC emission update rejected");
            double settled = 0.;
            for (unsigned i=1;i<=128;++i)
            {
                Frame(fixture,0.);
                if (i!=1 && i<=120) continue;
                const auto raw = ReadRaw(fixture,path,spp);
                if (intensity==128.f)
                    Check(std::abs(raw[69*320+237].x-64.f)<.001f,"NRC direct emission changed");
                const auto roi = Receiver(raw);
                double value = 0.;
                for (auto x : roi) value += x/double(roi.size());
                if (i>1) settled += value/8.;
            }
            const auto live = fixture.api.GetPathTracingSettings();
            Check(live.settings.RequestsNRC() && !live.capabilities.nrcUnavailable,"NRC dropped during light change");
            std::cout<<"PT_NRC step="<<intensity<<" spp="<<spp<<" settled="<<settled<<std::endl;
            Check(std::abs(settled/(mean*intensity/128.)-1.)<.25,"NRC receiver did not track emission change");
        }
    }
}
void CheckConvergence(ScenePreviewFixture& fixture, const fs::path& temp, VansPathTracingConfig config)
{
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CheckReGIRScene>(fixture.scene)),
        "ReGIR scene test failed");
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CheckReGIRScene>(fixture.scene,true)),
        "ReSTIR PT scene test failed");
    config.samplesPerPixel = 64;
    config.targetSamples = 1024;
    config.rrStartBounce = 1;
    std::array<double, 4> depthEnergy{};
    std::array<double, 3> mse{};
    double direct = 0.;
    std::array<std::vector<float>, 3> baseline;
    for (unsigned depth = 0; depth < 4; ++depth)
    {
        config.maxBounces = 1u << depth;
        for (unsigned seed : {123u, 78017u, 901621u})
        {
            if (depth > 0 && depth < 3 && seed != 123u) continue;
            config.seed = seed;
            Check(fixture.api.ApplyPathTracingSettings(config).accepted, "Convergence settings rejected");
            unsigned samples = 0;
            for (unsigned step = 0; step < 3; ++step)
            {
                const unsigned target = 64u << (2u * step);
                while (samples < target) { Frame(fixture); samples += config.samplesPerPixel; }
                if (step != 2 && depth < 3) continue;
                const auto roi = Receiver(ReadRaw(fixture, temp, target));
                double energy = 0;
                for (size_t i = 0; i < roi.size(); ++i)
                {
                    energy += roi[i] / double(roi.size());
                    if (depth == 3 && seed != 123u) mse[step] += std::pow(roi[i] - baseline[step][i], 2.) / (2. * roi.size());
                }
                if (depth == 0) direct += energy / 3.;
                if (seed == 123u) { baseline[step] = roi; depthEnergy[depth] = energy; }
                std::cout << "PT_HDR depth=" << config.maxBounces << " seed=" << seed << " spp=" << target
                    << " receiver_mean=" << energy << '\n';
            }
        }
    }
    std::cout << "PT_HDR seed_pair_mse_64_256_1024=" << mse[0] << ',' << mse[1] << ',' << mse[2] << '\n';
    const auto expected = DirectReference();
    std::cout << "PT_HDR direct=" << direct << " quadrature=" << expected << " error=" << direct / expected - 1. << '\n';
    Check(std::abs(direct / expected - 1.) <= .01, "One-bounce illumination differs from independent area quadrature by more than 1%");
    Check(mse[0] > mse[1] && mse[1] > mse[2] && mse[2] > 0, "Independent sequences did not converge");
    Check(depthEnergy[0] > 0 && depthEnergy[1] > depthEnergy[0] && depthEnergy[2] >= depthEnergy[1] &&
        depthEnergy[3] >= depthEnergy[2] && depthEnergy[3] - depthEnergy[2] < 0.01 * depthEnergy[3],
        "Indirect illumination failed to converge with increasing scatter depth");
}
template<class Measure>
void TestAnalyticLights(VansLightManager& lights, Measure measure)
{
    VansPointLight point{};
    point.m_Position = {0,15,2}; point.m_Color = {1,0,0}; point.m_Intensity = point.m_Radius = 4.f;
    point.m_IESProfileIndex = -1.f;
    VansSpotLight spot{};
    spot.m_Position = point.m_Position; spot.m_Color = {0,1,0}; spot.m_Intensity = spot.m_Radius = 4.f;
    spot.m_Direction = {std::sqrt(.19f),0,.9f}; spot.m_OuterCutOff = std::acos(.6f); spot.m_IESProfileIndex = -1.f;
    VansDirectionalLight sun{{0,.6f,.8f},{0,0,1},1.f};
    Check(lights.AddPointLight(point) && lights.AddSpotLight(spot) && lights.AddDirectionalLight(sun),"Analytic light setup failed");
    const auto analytic = measure();
    const auto skyKey = VansLightManager::ComputeCelestialLightingState(sun);
    const double key = skyKey.color.z*skyKey.intensity*skyKey.direction.z;
    std::cout << "PT_LIGHTS point=" << analytic.x << " spot=" << analytic.y << " direction=" << analytic.z << " key=" << key << std::endl;
    Check(std::abs(analytic.x-1.)<.025 && std::abs(analytic.y-.75)<.025 && std::abs(analytic.z-key)<.025 && key>.1,
        "Prepared directional axis, radius attenuation or spot cone differs");
    auto& cookie = lights.Cookie(2,0);
    cookie.enabled = cookie.useAlpha = true;
    cookie.textureGuid = "2287a177-5033-4a4f-9ca9-bebdc1b8288f";
    cookie.strength = .5f;
    lights.SetCookieTransform(2,0,glm::translate(glm::mat4(1.f),spot.m_Position));
    const auto projected = measure()/analytic;
    cookie.offsetX = 1.f;
    const auto border = measure()/analytic;
    cookie.repeat = true;
    cookie.useAlpha = false;
    const auto tiled = measure()/analytic;
    std::cout << "PT_COOKIE alpha=" << projected.y << " border=" << border.y << " red=" << tiled.y << std::endl;
    Check(std::abs(projected.y-(.5+.5*64./255.))<.025 && std::abs(border.y-.5)<.025 &&
        std::abs(tiled.y-(.5+.5*179./255.))<.025 && std::abs(projected.x-1.)<.025 && std::abs(tiled.z-1.)<.025,
        "Cookie projection, channel, border or independent lights differ");
    cookie.enabled = false;
    const float profile = lights.GetPointLights().front().m_IESProfileIndex;
    Check(profile==0.f,"Test IES was not published by the scene");
    lights.GetPointLights().back().m_IESProfileIndex = profile;
    lights.GetSpotLight().back().m_IESProfileIndex = profile;
    lights.GetSpotLight().back().m_IESIntensityScale = .7f;
    const auto distribution = measure()/analytic;
    const double expected = .7*(1.-std::acos(.9)/glm::pi<double>());
    std::cout << "PT_IES point=" << distribution.x << " spot=" << distribution.y << " expected=" << expected << std::endl;
    Check(std::abs(distribution.x-.5)<.025 && std::abs(distribution.y-expected)<.025 && std::abs(distribution.z-1.)<.025,
        "IES light axis or spot intensity scale differs");
}

template<class Measure>
void TestRectLights(VansScene& scene, Measure measure)
{
    auto& lights = *scene.GetLightManager();
    lights.GetPointLights().back().m_Intensity = lights.GetSpotLight().back().m_Intensity = 0.f;
    lights.GetDirectionLights().back().m_Intensity = 0.f;
    auto& panels = lights.GetRectLights();
    auto* video = scene.GetVideoManager()->GetByRuntimeIndex(0);
    Check(panels.size()==2 && panels[0].m_TextureSlot >= 0.f && panels[1].m_TextureSlot >= 0.f &&
        panels[0].m_TextureSlot != panels[1].m_TextureSlot && video && video->IsReady(),"Missing scene rect light or video layer");
    auto& panel = panels[0];
    panel.m_LuminousFluxLumens = 1000.f;
    const auto layer = panel.m_TextureSlot;
    panel.m_TextureSlot = -1.f;
    const auto reference = measure(128);
    panel.m_TextureSlot = layer;
    const auto color = measure(128)/reference;
    panel.m_TexLodBias = 8.f;
    const auto filtered = measure(128)/reference;
    std::cout << "PT_RECT reference=" << reference.x << " rgb=" << color.x << "," << color.y << "," << color.z
        << " mip=" << filtered.x << "," << filtered.y << "," << filtered.z << std::endl;
    Check(reference.x>1. && color.x>.72 && color.y>.72 && std::abs(color.z-128./255.)<.015 &&
        glm::length(filtered-glm::dvec3(.5))<.03,"Rect light UV, linear radiance or LOD bias differs");
    panel.m_LuminousFluxLumens = 0.f;
    panels[1].m_LuminousFluxLumens = 1000.f;
    video->Play();
    const auto sample = [&](double delta, unsigned expected) {
        const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(5);
        bool ready = video->Tick(delta);
        while (!ready && std::chrono::steady_clock::now()<deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ready = video->Tick(0.);
        }
        Check(ready,"Timed out waiting for the decoded panel frame");
        return measure(expected)/reference;
    };
    const auto dark = sample(0.,128);
    const auto repeated = sample(1.,256);
    const auto white = sample(1.,128);
    const auto held = sample(1.,256);
    const auto off = sample(1.,128);
    std::cout << "PT_VIDEO ratios=" << dark.x << "," << repeated.x << "," << white.x << "," << held.x << "," << off.x
        << " samples=128,256,128,256,128" << std::endl;
    Check(glm::length(dark+repeated+off)<.01 && glm::length(white-glm::dvec3(1.))<.015 &&
        glm::length(held-glm::dvec3(1.))<.035,"Video array color or accumulation invalidation differs");
}

void CheckRealtimePreview(ScenePreviewFixture& fixture, const fs::path& path, VansPathTracingConfig config,
    VansTexture* streamed = nullptr)
{
    fs::create_directories(path);
    config.mode = VansRenderMode::PathTracing;
    config.samplesPerPixel = 1;
    Image raw;
    using Indirect = VansPathIndirect;
    using Filter = VansPathDenoiser;
    for (auto [filter,indirect] : {std::pair{Filter::Off,Indirect::PathTrace},
        std::pair{Filter::NRDRelax,Indirect::PathTrace},std::pair{Filter::NRDRelax,Indirect::ReSTIRPT}})
    {
        config.realtime.denoiser = filter;
        config.realtime.indirect = indirect;
        const auto applied = fixture.api.ApplyPathTracingSettings(config);
        Check(applied.accepted,applied.message);
        Frame(fixture,0.);
        auto data = ReadRaw(fixture,path/"signals",1);
        if (raw.empty()) raw = std::move(data);
        else if (raw!=data)
        {
            std::ofstream(path/"first.rgba32f",std::ios::binary).write(
                reinterpret_cast<const char*>(raw.data()),raw.size()*sizeof(raw[0]));
            Check(false,"Denoising or replay changed the first 1 SPP raw path sequence");
        }
        using Group = VansRenderTextureDiagnosticGroup;
        fixture.device.QueryRuntimeRenderTextures(unsigned(Group::GBuffer) | unsigned(Group::RenderDebug));
        for (unsigned i=1;i<16;++i) Frame(fixture,0.);
        const auto catalog = fixture.device.PeekRuntimeRenderTextures();
        const auto count = std::count_if(catalog->begin(),catalog->end(),[](const auto& image) {
            return image.initialized && image.key.rfind("pt.",0)==0;
        });
        std::cout<<"PT_CATALOG count="<<count<<std::endl;
        const auto present = [&](std::string_view key, Group group) {
            return std::any_of(catalog->begin(),catalog->end(),[&](const auto& image) {
                return image.key==key && image.initialized && image.diagnosticGroup==group && image.displayOpaque;
            });
        };
        Check(present("pt.normalDepth",Group::GBuffer) && present("pt.albedoRoughness",Group::GBuffer) &&
            present("pt.distance",Group::GBuffer) && present("pt.roughness",Group::GBuffer) &&
            present("pt.color",Group::RenderDebug),"PT guide or color preview missing");
        Check(!present("gbuffer.normal",Group::GBuffer) && !present("render.motion",Group::RenderDebug),
            "PT exposed raster-only targets");
        Check(present("pt.motion",Group::GBuffer)==(filter==Filter::NRDRelax),"PT motion guide lifetime mismatch");
        for (auto key : {"pt.diffuse","pt.specular","pt.relaxDiffuse","pt.relaxSpecular"})
            Check(present(key,Group::RenderDebug)==(filter==Filter::NRDRelax),"PT signal lifetime mismatch");
        for (auto key : {"pt.direct","pt.indirect"})
            Check(present(key,Group::RenderDebug)==(indirect==Indirect::PathTrace),"PT lighting split unavailable or stale");
        Check(VansDefaultTexturePreview("pt.distance").channel==VansRenderTexturePreviewChannel::A &&
            VansDefaultTexturePreview("pt.normalDepth").minimum==-1.f &&
            VansDefaultTexturePreview("pt.roughness").channel==VansRenderTexturePreviewChannel::A &&
            VansDefaultTexturePreview("pt.diffuse").exposure==2.f &&
            VansDefaultTexturePreview("pt.relaxDiffuse").exposure==2.f &&
            VansDefaultTexturePreview("pt.specular").exposure==5.f &&
            VansDefaultTexturePreview("pt.relaxSpecular").exposure==5.f &&
            VansDefaultTexturePreview("pt.rrSpecular").exposure==0.f &&
            VansDefaultTexturePreview("pt.motion").minimum<0.f,"PT diagnostic transfer function mismatch");
        const auto status = fixture.api.GetPathTracingSettings();
        Check(status.effectiveMode==config.mode && status.sampling.lastFrameSpp==1 &&
            status.sampling.accumulatedSamples==1,"Realtime inherited reference accumulation");
        const std::string name = indirect==Indirect::ReSTIRPT ? PathIndirectName(indirect) : PathDenoiserName(filter);
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureEditorFrame>(path/(name+".ppm"))),
            "Realtime editor display failed");
        std::cout<<"PT_PREVIEW filter="<<name<<" frame=16 spp=1"<<std::endl;
    }
    // Compare two consecutive samples, including the frame that would first consume history.
    for (bool directOnly : {false,true})
    for (auto indirect : {Indirect::PathTrace,Indirect::ReSTIRPT})
    {
        config.realtime.maxHistoryFrames=directOnly ? 16 : 0;
        if (directOnly) config.maxBounces = config.rrStartBounce = 1;
        config.realtime.indirect=indirect;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Disabled history configuration rejected");
        Frame(fixture,0.);
        if (streamed && directOnly) fixture.scene.GetMaterialManager()->OnTextureViewChanged(*streamed,false);
        Frame(fixture,0.);
        auto image = ReadRaw(fixture,path/"signals",1);
        const auto metadata = nlohmann::json::parse(std::ifstream(path/"signals"/"capture.json"));
        Check(metadata.at("directM").is_string() && metadata.at("indirectM").is_string()==config.realtime.UsesReplay(),
            "Wrong reservoir capture lifetime");
        const auto historyPeak = [&](const char* key) {
            std::ifstream file(path/"signals"/metadata.at(key).get<std::string>(),std::ios::binary);
            std::string magic;
            unsigned width=0,height=0,limit=0;
            file>>magic>>width>>height>>limit;
            Check(magic=="P5" && width==320 && height==180 && limit==1+config.realtime.maxHistoryFrames &&
                file.get()=='\n',"Invalid reservoir map header");
            std::vector<unsigned char> m(width*height);
            file.read(reinterpret_cast<char*>(m.data()),m.size());
            const unsigned peak = *std::max_element(m.begin(),m.end());
            std::cout<<"PT_HISTORY "<<key<<" peak="<<peak<<" limit="<<limit<<std::endl;
            Check(file && file.peek()==EOF && peak>=1 && peak<=std::min(2u,limit),"Invalid reservoir M after two frames");
            return peak;
        };
        const auto peak = historyPeak("directM");
        if (!metadata.at("indirectM").is_null()) historyPeak("indirectM");
        if (streamed && directOnly)
        {
            Check(peak==2,"A resident mip change discarded all realtime light history");
            fixture.scene.GetMaterialManager()->OnTextureViewChanged(*streamed,true);
            Frame(fixture,0.);
            ReadRaw(fixture,path/"signals",1);
            Check(historyPeak("directM")==1,"Texture replacement retained stale light history");
            auto* coverage = static_cast<VansTexture*>(fixture.scene.FindTextureAssetByGuid("2287a177-5033-4a4f-9ca9-bebdc1b8288f"));
            Check(coverage && coverage != streamed, "Missing distinct coverage texture");
            Frame(fixture,0.);
            ReadRaw(fixture,path/"signals",1);
            Check(historyPeak("directM")==2,"Light history did not resume after content change");
            fixture.scene.GetMaterialManager()->OnTextureViewChanged(*coverage,false);
            Frame(fixture,0.);
            ReadRaw(fixture,path/"signals",1);
            Check(historyPeak("directM")==1,"Coverage mip retained stale light history");
            std::cout<<"PT_TEXTURE_REALTIME mip_M=2 content_M=1 mask_mip_M=1 spp=1"<<std::endl;
        }
        if (indirect==Indirect::PathTrace) raw=std::move(image);
        else Check(raw==image,"Indirect reuse changed disabled or direct-only HDR");
    }
    std::cout<<"PT_REPLAY_ZERO_HISTORY raw_equal=1 direct_equal=1"<<std::endl;
}

void PrepareNativePreview(ScenePreviewFixture& fixture,VansVKDevice& device)
{
    fixture.camera.SetAspectRatio(320.f / 180.f);
    auto runtime = fixture.project.GetProjectSettings().GetRenderRuntimeConfig();
    runtime.pathTracing.mode = VansRenderMode::Raster;
    runtime.output = {320, 180};
    runtime.upscaler.backend = VansUpscalerBackend::Off;
    runtime.upscaler.quality = VansUpscaleQualityMode::NativeAA;
    runtime.commandRecording.asyncComputeEnabled = false;
    const auto applied = ApplyRenderSettings(device, &fixture.renderer, runtime);
    Check(applied.accepted, applied.error);
}
}

void TestPathTracingProjectGpu(VansGraphics::VansVKDevice& device,const char* root,const char* scene,const char* output)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto owner = std::make_unique<ScenePreviewFixture>(device);
    auto& fixture = *owner;
    fixture.Load(root,scene);
    fixture.camera.SyncFromTransform();
    PrepareNativePreview(fixture,device);
    auto config = fixture.project.GetProjectSettings().GetPathTracingConfig();
    const auto position = fixture.camera.CaptureView().pose.position;
    std::function<void()> checkMotion;
    std::cout << "PT_PROJECT camera=" << position.x << "," << position.y << "," << position.z
        << " opaque=" << fixture.scene.GetOpaqueRenderNodes().size() << " hair=" << fixture.scene.GetHairRenderNodes().size()
        << " transparent=" << fixture.scene.GetTransparentRenderNodes().size() << " budget=" << config.memoryBudgetMiB << std::endl;
    const auto capture = [&](const char* name) {
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureEditorFrame>(fs::path(output)/name)),
            "Project frame capture failed");
    };
    fs::create_directories(output);
    const auto settle = [&] { for (int i=0;i<24;++i) Frame(fixture,1./60.); };
    settle();
    capture("before.ppm");
    config.mode = VansRenderMode::PathTracingReference;
    const auto applied = fixture.api.ApplyPathTracingSettings(config);
    std::cout << "PT_PROJECT accepted=" << applied.accepted << " " << applied.message << std::endl;
    if (applied.accepted)
    {
        const auto sample = [&](unsigned frames, const char* folder, const char* image) {
            unsigned expected = 0;
            for (unsigned i=0;i<frames;++i)
            {
                Frame(fixture,0.);
                const auto status = fixture.api.GetPathTracingSettings().sampling;
                const auto batch = config.targetSamples ? std::min(config.samplesPerPixel,config.targetSamples-expected) : config.samplesPerPixel;
                expected += batch;
                Check(status.accumulatedSamples==expected && status.lastFrameSpp==batch,"Static project lost or duplicated samples");
            }
            ReadRaw(fixture,fs::path(output)/folder,expected,320*180);
            capture(image);
        };
        sample(4,"raw","reference.ppm");
        // A frozen clock does not freeze asynchronous mip uploads. Require a quiet window before A/B/A.
        unsigned stable = 4;
        for (unsigned i=0;stable<64 && i<1024;++i)
        {
            Frame(fixture,0.);
            const auto status = fixture.api.GetPathTracingSettings().sampling;
            if (status.accumulatedSamples == 1u)
            {
                std::cout << "PT_PROJECT warmup reset after " << stable << " samples" << std::endl;
                stable = 0;
            }
            ++stable;
            Check(status.lastFrameSpp==1u && status.accumulatedSamples==stable,"Incorrect SPP during texture preparation");
        }
        Check(stable==64,"Project did not reach stable texture residency");
        config.samplesPerPixel = 64;
        config.targetSamples = 1024;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Project SPP change failed");
        sample(config.targetSamples/config.samplesPerPixel+1,"converged","high.ppm");
        for (auto* actor : fixture.scene.GetAnimationNodes())
        {
            if (!actor || actor->GetName() != "Survival") continue;
            const auto& rig = actor->GetSkeleton();
            auto* controller = actor->GetController();
            const auto& meshes = fixture.scene.GetAnimationRenderNodes(actor);
            const auto spine = rig.FindBoneIndex("spine_01");
            Check(controller && !meshes.empty() && spine>=0 && fixture.scene.BeginExternalAnimationEvaluation(actor),
                "Could not drive the Survival skeleton");
            const auto rest = controller->GetCachedGlobalTransforms();
            Check(rest.size()==rig.bones.size(),"No initial character pose");
            auto bent = rest;
            const auto pivot = glm::vec3(rest[spine][3]);
            const auto axis = glm::normalize(glm::inverse(glm::mat3(meshes.front()->GetTransformMatrix()))*glm::vec3(0,0,1));
            const auto turn = glm::translate(glm::rotate(glm::translate(glm::mat4(1),pivot),.45f,axis),-pivot);
            unsigned moved = 0;
            for (const auto& bone : rig.bones)
                for (int i=bone.id;i>=0;i=rig.bones[i].parentIndex)
                    if (i==spine) { bent[bone.id] = turn*rest[bone.id]; ++moved; break; }
            const auto original = ReadImage(fs::path(output)/"converged/normal_depth.rgba32f");
            const auto inspect = [&](const auto& pose,const char* folder,const char* image) {
                Check(controller->SubmitExternalModelPose(pose,rig,.016f,VansExternalPoseEvaluationMode::DirectFinalPose),
                    "Could not publish character pose");
                sample(17,folder,image);
                const auto actual = ReadImage(fs::path(output)/folder/"normal_depth.rgba32f");
                unsigned changed = 0;
                for (std::size_t i=0;i<actual.size();++i) changed += std::abs(actual[i].w-original[i].w)>.01f;
                return changed;
            };
            const auto changed = inspect(bent,"bent","bent.ppm");
            const auto restored = inspect(rest,"returned","returned.ppm");
            fixture.scene.EndExternalAnimationEvaluation(actor);
            // Run after the aligned Raster and reference sequences, using the same two poses.
            checkMotion = [&,actor,controller,rest,bent] {
                auto realtime = config;
                realtime.mode = VansRenderMode::PathTracing;
                realtime.samplesPerPixel = 1;
                realtime.realtime.denoiser = VansPathDenoiser::NRDRelax;
                Check(fixture.scene.BeginExternalAnimationEvaluation(actor),"Could not resume the Survival pose test");
                const auto appliedMotion = fixture.api.ApplyPathTracingSettings(realtime);
                Check(appliedMotion.accepted,appliedMotion.message);
                const auto move = [&](const auto& pose) {
                    Check(controller->SubmitExternalModelPose(pose,actor->GetSkeleton(),.016f,
                        VansExternalPoseEvaluationMode::DirectFinalPose),"Could not publish motion test pose");
                    Frame(fixture,0.);
                };
                const auto vectors = [&](const char* name) {
                    unsigned movedPixels=0,rejected=0;
                    for (auto v : ReadMotion(fixture,fs::path(output)/name,1))
                    {
                        if (v==glm::vec2(640,360)) ++rejected;
                        else if (glm::length(v)>.5f) ++movedPixels;
                    }
                    std::cout<<"PT_PROJECT_MOTION slots="<<device.GetConfiguredFramesInFlight()<<" pose="<<name
                        <<" moving="<<movedPixels<<" rejected="<<rejected<<std::endl;
                    return movedPixels;
                };
                move(rest); move(bent);
                Check(vectors("poseMove")>75,"No submesh velocity on the bent Survival character");
                Frame(fixture,0.);
                Check(vectors("poseHeld")==0,"Frozen pose retained previous deformation");
                move(rest);
                Check(vectors("poseReturn")>75,"Missing reverse deformation on Survival");
                fixture.scene.EndExternalAnimationEvaluation(actor);
                Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Motion test did not restore Raster");
            };
            std::cout << "PT_PROJECT rig=" << rig.bones.size() << " submeshes=" << meshes.size() << " moved=" << moved
                << " changedDepth=" << changed << " restoredDiff=" << restored << std::endl;
            Check(moved>1 && moved<rig.bones.size() && changed>75 && !restored,"Character bend or pose restoration differs");
            for (const auto* file : {"normal_depth.rgba32f","albedo_roughness.rgba32f","accumulation.rgba32f"})
                Check(ReadImage(fs::path(output)/"converged"/file)==ReadImage(fs::path(output)/"returned"/file),
                    std::string("Character pose did not restore ")+file);
            break;
        }
        config.mode = VansRenderMode::Raster;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Project raster restore failed");
    }
    settle();
    capture("restored.ppm");
    Check(fixture.api.GetPathTracingSettings().effectiveMode==VansRenderMode::Raster,"Project did not restore Raster");
    Check(applied.accepted,applied.message);
    // Preserve the reference run's frame sequence. Check the realtime round trip separately.
    CheckRealtimePreview(fixture,fs::path(output)/"realtime",config);
    Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Realtime project raster restore failed");
    settle();
    capture("realtime/restored.ppm");
    Check(fixture.api.GetPathTracingSettings().effectiveMode==VansRenderMode::Raster,"Realtime PT did not retire");
    if (checkMotion) checkMotion();
    // Exercise installed gameplay assets without changing authored objects or running combat.
    auto& pool = fixture.scene.GetParticleManager();
    std::map<std::string,std::shared_ptr<const VansParticleAsset>> effects;
    pool.ForEachRuntime([&](auto,const VansParticleRuntime& runtime) {
        if (auto a=runtime.GetAsset())
            for (const char* name : {"WindLeaves","ImpactStone","ImpactMetal","ImpactWood","ImpactGlass","ImpactFlesh"})
                if (a->m_Name==name) effects.emplace(name,a);
    });
    if (!effects.empty())
    {
        config.mode = VansRenderMode::PathTracing;
        config.samplesPerPixel = 1;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Particle preview PT switch failed");
        for (const auto& [name,asset] : effects)
        {
            const auto handle = pool.Create(asset);
            glm::mat4 at(1.f);
            const bool leaves = name=="WindLeaves";
            at[3] = glm::vec4(position+glm::vec3(fixture.camera.GetForward())*(leaves ? 3.f : .85f)-
                glm::vec3(0,leaves ? 3.f : 0.f,0),1.f);
            Check(pool.SetSimulationFrozen(false) && pool.SetOwnerWorldTransform(handle,at) &&
                pool.Queue(handle,VansParticleControl::Restart) && pool.TickMainThread(.05f),"Gameplay particle start failed");
            pool.WaitForUpdateAndSwap();
            // Long prewarms are spread over multiple worker ticks, with no draw list until completion.
            for (unsigned i=0; pool.PendingResimulations() && i<8; ++i)
            {
                Check(pool.TickMainThread(0.f),"Particle prewarm stalled");
                pool.WaitForUpdateAndSwap();
            }
            Check(!pool.PendingResimulations(),"Particle prewarm did not finish");
            Frame(fixture,0.);
            const auto draws=fixture.scene.CaptureParticleDiagnostics().rendering;
            std::cout<<"PT_EFFECT "<<name<<" draws="<<draws.drawCount<<" dropped="<<draws.droppedDraws<<std::endl;
            Check(draws.drawCount && !draws.droppedDraws && fixture.api.GetPathTracingSettings().sampling.lastFrameSpp==1,
                "Gameplay particle draw missing or SPP changed");
            capture((name+".ppm").c_str());
            Check(pool.Destroy(handle),"Gameplay particle removal failed");
        }
        Frame(fixture,0.);
        Check(!fixture.scene.CaptureParticleDiagnostics().rendering.drawCount,"Retired particle is still drawing");
        config.mode = VansRenderMode::Raster;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Particle preview Raster restore failed");
        settle();
        capture("afterParticles.ppm");
    }
}

// 同为不裁剪的 Lit 也可能更换参数行、纹理段和法线标志。实际读回第一命中，不能只核对节点指针。
void TestMaterialRayBindingsGpu(VansGraphics::VansVKDevice& device)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    Project project(false);
    const auto file = project.root / "Assets/Materials/Gray0.mat";
    nlohmann::json asset;
    std::ifstream(file) >> asset;
    asset["parameters"]["alphaTest"] = false;
    std::ofstream(file) << asset;
    auto fixtureOwner = std::make_unique<ScenePreviewFixture>(device);
    auto& fixture = *fixtureOwner;
    fixture.Load(project.root.generic_string());
    auto view = fixture.camera.CaptureView();
    view.pose.position = {496.f, 66.8f, 381.2f};
    view.pose.rotationDegrees = Vans::VansCameraLookRotation({0.f,0.f,-1.f}, {0.f,1.f,0.f});
    view.lens.fieldOfView = 60.f;
    fixture.camera.ApplyView(view);
    PrepareNativePreview(fixture,device);
    Frame(fixture);
    auto& scene = fixture.scene;
    const auto& nodes = scene.GetOpaqueRenderNodes();
    const auto target = std::find_if(nodes.begin(), nodes.end(), [](auto* n) {
        return n && n->m_EntityGuid == "b40cec2d-4984-50a8-a3d5-4b12d235d3c3";
    });
    Check(target != nodes.end(), "Missing center receiver");
    auto* node = *target;
    auto* first = node->m_Material;
    auto* second = static_cast<VansMaterial*>(scene.FindMaterialAsset(asset.at("guid").get<std::string>()));
    Check(first && second && first != second && first->m_Lit && second->m_Lit &&
        !first->m_Lit->m_AlphaTestEnabled && !second->m_Lit->m_AlphaTestEnabled, "Distinct unclipped inputs required");
    const auto index = [&] {
        const auto& owners = scene.GetRayTracingGeometry().instanceNodes;
        const auto it = std::find(owners.begin(), owners.end(), node);
        Check(it != owners.end(), "Missing shared ray tracing instance");
        return size_t(it - owners.begin());
    };
    const auto slot = index();
    const auto checkBinding = [&](VansMaterial* expected, float cutoff) {
        const auto& geometry = scene.GetRayTracingGeometry();
        Check(node->m_Material == expected && index() == slot, "Shared instance prefix moved");
        const auto& row = geometry.materials.at(slot);
        const auto base = row.packedTextureIndex & GIInstanceMaterialGPU::TextureIndexMask;
        const auto range = ResolvePbrRayTextureBindings(*expected->m_Lit);
        Check(base + range.size() <= geometry.textureBindings.size() &&
            std::equal(range.begin(), range.end(), geometry.textureBindings.begin() + base),
            "Ray texture range differs from the active material");
        const auto flags = GIInstanceMaterialGPU::Resolve(0, cutoff > 0.f, cutoff).InstanceFlags();
        Check(row.alphaCutoff == cutoff && row.InstanceFlags() == flags, "GI coverage diverged from shared Lit");
        for (unsigned i = 0; i < device.GetConfiguredFramesInFlight(); ++i)
            Check(geometry.slots.at(i).instanceData.Rows().at(slot).flags == flags, "Stale TLAS flags");
    };
    auto config = fixture.project.GetProjectSettings().GetPathTracingConfig();
    config.mode = VansRenderMode::PathTracingReference;
    config.samplesPerPixel = 4; config.targetSamples = 64; config.seed = 123;
    const auto selected = fixture.api.ApplyPathTracingSettings(config);
    Check(selected.accepted, selected.message);
    const auto capture = [&](const char* label, unsigned expected) {
        Frame(fixture);
        const auto raw = project.root / "ray-inputs";
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureRaw>(raw)), "Capture failed");
        const auto color = ReadImage(raw / "albedo_roughness.rgba32f")[69*320+160];
        const auto normal = ReadImage(raw / "normal_depth.rgba32f");
        const auto n = normal[69*320+160];
        const auto samples = ReadImage(raw / "accumulation.rgba32f");
        std::cout << "RAY_BIND " << label << " revision=" << scene.GetRayTracingGeometryRevision()
            << " samples=" << samples.front().w << " red=" << color.x << " roughness=" << color.w
            << " nz=" << n.z << " depth=" << n.w << " left=" << normal[69*320+83].w << std::endl;
        Check(std::all_of(samples.begin(),samples.end(),[&](const auto& v){return v.w==float(expected);}),
            "Incorrect accepted PT history after material change");
        const auto left = normal[69*320+83].w;
        if (second->m_Lit->m_AlphaTestEnabled && second->m_Lit->m_AlphaCutoff > 0.f)
            Check(left > 10.f, "Coverage did not reach the other material user");
        else Check(left > 6.f && left < 8.f, "Other shared material user disappeared");
        return std::make_pair(color, n);
    };
    const auto replace = [&](VansMaterial* from, VansMaterial* to) {
        auto transaction = VansSceneMaterialBuilder::PrepareRendererMaterialBindings(scene, node->m_EntityGuid,
            {from->m_Config.guid.ToString()}, {to->m_Config.guid.ToString()});
        Check(transaction && fixture.renderer.ExecuteRenderThreadTransaction(std::move(transaction)), "Lit replacement failed");
        checkBinding(to, 0.f);
    };
    checkBinding(first, 0.f);
    const auto before = capture("base",4);
    Check(std::abs(before.first.x-.8f)<.01f && std::abs(before.first.w-.6f)<.01f, "Wrong receiver before swap");
    capture("stable",8);
    replace(first,second);
    const auto changed = capture("other",4);
    Check(std::abs(changed.first.w-.5f)<.01f && changed.second.z>.85f && changed.second.z<.97f,
        "Opaque material swap did not change the PT row and normal map");
    const auto edit = [&](bool enabled, float cutoff) {
        using Value = Vans::VansSerializedValue;
        std::string error;
        Check(VansSceneMaterialBuilder::EditSession(scene,*second,Value::Object({
            {"alphaTest",Value::Bool(enabled)},{"alphaCutoff",Value::Float(cutoff)}}),{},error),error);
        checkBinding(second,enabled ? cutoff : 0.f);
    };
    edit(true,.5f);
    const auto clipped = capture("clip",4);
    Check(clipped.second.w > 10.f, "PT did not reveal the opening");
    const auto maskedTop = scene.GetTopAS(0);
    edit(true,.25f);
    capture("positive",4);
    Check(maskedTop == scene.GetTopAS(0), "Same-opacity threshold rebuilt acceleration structures");
    edit(true,0.f);
    const auto restored = capture("zero",4);
    Check(std::abs(restored.second.w - changed.second.w)<.001f, "Zero threshold still cut the shared instance");
    edit(false,.5f);
    capture("off",4);
    replace(second,first);
    const auto after = capture("restore",4);
    Check(glm::distance(before.first,after.first)<.001f && glm::distance(before.second,after.second)<.001f,
        "PT inputs not restored after swapping back");
    const auto original = first->m_Config;
    const auto updateMap = [&](bool mapped) {
        auto next = original;
        if (mapped)
        {
            const auto* map = FindObjectField(second->m_Config.values.textures, "NormalMap");
            Check(map != nullptr, "Missing normal map input");
            SetSerializedObjectField(next.values.textures, "NormalMap", *map);
        }
        std::unordered_set<std::string> resources;
        std::string error;
        auto transaction = VansSceneMaterialBuilder::PrepareTextureBindings(scene, first->m_Config, next, resources, error);
        Check(transaction && fixture.renderer.ExecuteRenderThreadTransaction(std::move(transaction)), "Normal replacement failed");
    };
    const auto originalTop = scene.GetTopAS(0);
    updateMap(true);
    const auto mapped = capture("normal",4);
    Check(std::abs(mapped.second.z-changed.second.z)<.001f && glm::distance(mapped.first, before.first)<.001f,
        "Default-to-real normal failed to refresh PT layout");
    updateMap(false);
    Check(glm::distance(capture("default",4).second,before.second)<.001f, "Default normal did not return");
    const auto stable = scene.GetRayTracingGeometryRevision();
    Check(scene.GetMaterialManager()->ApplyMaterialParameter(*first, "roughness", .35f), "Scalar change failed");
    Check(std::abs(capture("scalar",4).first.w-.35f)<.001f, "Scalar did not reach PT");
    capture("accepted",8);
    Check(stable == scene.GetRayTracingGeometryRevision() && originalTop == scene.GetTopAS(0),
        "Scalar or texture change rebuilt geometry");
    config.mode = VansRenderMode::Raster;
    Check(fixture.api.ApplyPathTracingSettings(config).accepted, "Raster restore failed");
    Frame(fixture);
    // 同一组对象再启用八个探针，确保有实例缓冲和没有探针时都能换绑。
    auto gi = scene.GetGISettings();
    gi.regions = {GIProbeRegionDesc{}};
    auto& region = gi.regions.front();
    region.center = {496.f,66.8f,376.f};
    region.overrideGridDimensions = true;
    region.gridDimensions = glm::uvec3(2);
    region.size = glm::vec3(2.f);
    region.raysPerProbe = 100;
    scene.SetGISettings(gi);
    Frame(fixture);
    auto& rt = device.GetRayTracingContext();
    Check(rt.IsReady() && rt.GetGIRegionCount() == 1, "Missing live GI probes");
    replace(first,second);
    Frame(fixture);
    edit(true,.5f);
    Frame(fixture);
    const auto top = scene.GetTopAS(0);
    auto* radiance = rt.GetGIRegionRadianceAtlas(0);
    edit(true,.25f);
    Frame(fixture);
    const auto& geometry = scene.GetRayTracingGeometry();
    Check(!geometry.emissiveInstances.empty(), "No emissive instance in GI prefix");
    const auto emitter = geometry.emissiveInstances.front();
    auto* source = geometry.instanceNodes.at(emitter)->m_Material;
    const auto revision = scene.GetRayTracingGeometryRevision();
    auto* manager = scene.GetMaterialManager();
    Check(manager->ApplyMaterialParameter(*source, "emissive_intensity", 0.f), "Zero emission rejected");
    Frame(fixture);
    Check(geometry.lighting.emission.at(emitter) == glm::vec4(0.f), "GI kept stale emission");
    Check(manager->ApplyMaterialParameter(*source, "emissive_intensity", 3.f), "Emission change rejected");
    Frame(fixture);
    const auto scale = glm::vec3(geometry.lighting.emission.at(emitter));
    const auto expected = source->m_Emission->lit ? glm::vec3(3.f) : source->m_Emission->m_BasePBRParam.m_albedo * 3.f;
    Check(glm::length(expected) > 0.f && glm::distance(expected, scale)<.001f, "GI scale differs from source");
    Check(rt.IsReady() && radiance && radiance == rt.GetGIRegionRadianceAtlas(0) &&
        top == scene.GetTopAS(0) && revision == scene.GetRayTracingGeometryRevision(),
        "GI numeric edit rebuilt geometry or probe resources");
    std::cout << "RAY_BIND gi probes=" << rt.GetGIRegionPhysicalProbeCount(0) << " scale=" << scale.x
        << " topology=retained" << std::endl;
    edit(false,.5f);
    replace(second,first);
    Frame(fixture);
    std::cout << "MATERIAL_RAY_BINDINGS_PASS slot=" << slot << " frames=" << device.GetConfiguredFramesInFlight() << std::endl;
}

void TestPathTracingSceneGpu(VansGraphics::VansVKDevice& device, bool glass, bool particlesOnly)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    Project project(glass);
    ClothEditorFrameSource clock;
    auto owner = std::make_unique<ScenePreviewFixture>(device, glass ? &clock : nullptr);
    auto& fixture = *owner;
    clock.scene = &fixture.scene;
    fixture.Load(project.root.generic_string());
    auto view = fixture.camera.CaptureView();
    view.pose.position = {496.f, 66.8f, 381.2f};
    view.pose.rotationDegrees = Vans::VansCameraLookRotation({0.f, 0.f, -1.f}, {0.f, 1.f, 0.f});
    view.lens.fieldOfView = 60.f;
    fixture.camera.ApplyView(view);
    PrepareNativePreview(fixture,device);
    if (glass)
    {
        const auto& nodes = fixture.scene.GetOpaqueRenderNodes();
        const auto cloth = std::find_if(nodes.begin(), nodes.end(), [](auto* node) {
            return node && node->m_Material && node->m_Material->m_Cloth;
        });
        Check(cloth != nodes.end(), "Expected an imported cloth material");
        const auto clothEntity = (*cloth)->m_EntityGuid;
        VansClothSurfaceSnapshot surface;
        std::string error;
        Check(fixture.scene.CaptureClothSurface(clothEntity, surface, error), error);
        Vans::VansSceneClothConfig fabric;
        fabric.geometryFingerprint = surface.geometryFingerprint;
        for (std::uint32_t i = 0; i < surface.restLocalPositions.size(); ++i)
            if (surface.restLocalPositions[i].y > 0.f)
                fabric.pins.push_back({"eb6a5ba4-3d14-49ba-a0a7-4bd28fe0254" + std::to_string(i), i, {}});
        Check(fixture.scene.ConfigureCloth(clothEntity, "ea1d8e35-7592-412a-8127-f91912bd039a", fabric, true, error), error);
        const auto renderFrame = [&] { Frame(fixture, clock.renderDelta); };
        const auto& geometry = fixture.scene.GetRayTracingGeometry();
        auto config = fixture.project.GetProjectSettings().GetPathTracingConfig();
        config.mode = VansRenderMode::PathTracingReference;
        config.samplesPerPixel = 64; config.targetSamples = 256; config.maxBounces = config.rrStartBounce = 2;
        renderFrame();
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<AddLeaves>(fixture.scene)), "PCG tree setup failed");
        auto& animation = BindEmitter(fixture, device);
        const auto pose = [&](float y) {
            // Distinct transforms, weighted displacement = y. A missing influence breaks the reflected silhouette.
            const auto joint = [&](float delta) { return glm::translate(glm::mat4(1.f),glm::vec3(0,y+delta,0)); };
            Check(animation.GetController()->SubmitExternalModelPose({joint(16),joint(-8),joint(8),joint(-6)}, animation.GetSkeleton(), .016f,
                VansExternalPoseEvaluationMode::DirectFinalPose), "Failed to publish PT skin pose");
        };
        pose(0.f);
        auto* motionReceiver = fixture.scene.GetAnimationRenderNodes(&animation).at(1);
        view.pose.position = {600.f,67.7f,381.2f};
        fixture.camera.ApplyView(view);
        auto realtime = config;
        realtime.mode = VansRenderMode::PathTracing;
        realtime.samplesPerPixel = 2;
        const auto selected = fixture.api.ApplyPathTracingSettings(realtime);
        Check(selected.accepted,selected.message);
        const auto moveSurface = [&](float x) { motionReceiver->SetTransformData({600.f+x,67.7f,377.f},{},{1,1,1}); };
        moveSurface(0.f);
        renderFrame(); renderFrame();
        for (const int move : {1,0,-1})
        {
            if (move) { moveSurface(move>0 ? .2f : 0.f); pose(move>0 ? .25f : 0.f); }
            renderFrame();
            const auto pixels = ReadMotion(fixture,project.root/"motion",2)[90*320+160];
            const auto expected = glm::vec2(-.2f,.25f)*(float(move)*90.f/(4.2f*std::tan(glm::pi<float>()/6)));
            std::cout<<"PT_SKIN_MOTION slots="<<device.GetConfiguredFramesInFlight()<<" step="<<move
                <<" xy="<<pixels.x<<","<<pixels.y<<" expected="<<expected.x<<","<<expected.y<<std::endl;
            Check(glm::length(pixels-expected)<.05f,"Skinned and rigid RELAX motion differ from projection");
        }
        Check(fixture.scene.GetTransparentRenderNodes().size() == 3, "Expected two glass meshes and an ordinary transparent plane");
        auto* leaves = static_cast<VansMaterial*>(fixture.scene.FindMaterialAsset("045f8c89-9df0-5448-bf22-96784178be91"));
        Check(leaves && !leaves->m_Lit->m_AlphaTestEnabled &&
            fixture.scene.GetMaterialManager()->ApplyMaterialParameter(*leaves, "leafAlphaClip", .9f), "Leaf cutoff initialization failed");
        const auto result = fixture.api.ApplyPathTracingSettings(config);
        Check(result.accepted, result.message);
        for (bool solid : {true, false})
        {
            view.pose.position = {solid ? 499.2f : 498.4f, 67.7f, 381.2f};
            fixture.camera.ApplyView(view);
            for (int i = 0; i < 4; ++i) renderFrame();
            const auto raw = ReadRaw(fixture, project.root / "glass", 256);
            glm::dvec3 mean(0.);
            for (int y = 84; y < 96; ++y)
                for (int x = 156; x < 164; ++x) mean += glm::dvec3(raw[y * 320 + x]);
            mean /= 96. * (solid ? 64. : 16.);
            // Two refractions through a solid, or two independent thin sheets. Normal-incidence F = 0.04.
            const double t = solid ? .96 : .96 / 1.04;
            std::cout << "PT_GLASS solid=" << solid << " red=" << mean.x << " green=" << mean.y << " expected=" << t*t << '\n';
            Check(std::abs(mean.y - t*t) < .015 && std::abs(mean.z - t*t) < .015 && std::abs(mean.x / mean.y - .5) < .003,
                "Glass transmission or absorption differs from the independent slab reference");
        }
        auto* materials = fixture.scene.GetMaterialManager();
        const auto& panes = fixture.scene.GetTransparentRenderNodes();
        const auto [left, right] = std::minmax_element(panes.begin(),panes.end(),[](auto* a, auto* b) {
            return a->GetTransformPosition().x < b->GetTransformPosition().x;
        });
        auto* thin = *left;
        auto* lens = *right;
        {
            // Two thin sheets in front of a unit backlight. A transmission is not
            // a scattering vertex. At one scatter a reflected path cannot reach
            // the backlight. Red has single-crossing Beer factor sqrt(0.5).
            auto shallow = config;
            shallow.maxBounces = shallow.rrStartBounce = 1;
            Check(fixture.api.ApplyPathTracingSettings(shallow).accepted,"Thin sheet depth rejected");
            for (const float coverage : {1.f,.5f})
            {
                Check(materials->ApplyMaterialParameter(*thin->m_Material,"alphaCoverage",coverage),
                    "Thin coverage update rejected");
                for (int i=0;i<4;++i) renderFrame();
                const auto raw = ReadRaw(fixture,project.root/"layers",256);
                glm::dvec3 mean(0.);
                for (int y=84;y<96;++y)
                    for (int x=156;x<164;++x) mean += glm::dvec3(raw[y*320+x]);
                mean /= 96.*16.;
                const auto expected = [coverage](double beer) {
                    const double t = .96*.96*beer/(1.-.04*.04*beer*beer);
                    const double layer = 1.-coverage+coverage*t;
                    return layer*layer;
                };
                std::cout<<"PT_THIN_STACK coverage="<<coverage<<" red="<<mean.x<<" green="<<mean.y<<std::endl;
                Check(std::abs(mean.x-expected(std::sqrt(.5)))<.016 && std::abs(mean.y-expected(1.))<.016 &&
                    std::abs(mean.z-expected(1.))<.016,"Thin transmission, coverage or layer count differs");
            }
            Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Glass depth restore failed");
        }
        {
            using Value = Vans::VansSerializedValue;
            const auto start = fixture.scene.GetRayTracingGeometryRevision();
            std::string rejection;
            Check(!materials->ApplyMaterialParameters(*thin->m_Material,Value::Object({{"unlit",Value::Bool(true)}}),rejection)
                && rejection.find("unlit") != std::string::npos && thin->m_Material->m_CustomMaterialPayload.values[7].x == 0.f,
                "PT accepted unsupported unlit glass or lost the old value");
            Check(!materials->ApplyMaterialParameter(*thin->m_Material, "scatteringStrength", 1.f) &&
                fixture.scene.GetRayTracingGeometryRevision() == start, "PT accepted participating thin glass");
            for (float intensity : {1.f, 2.f, 0.f})
            {
                Check(materials->ApplyMaterialParameter(*thin->m_Material,"emissive_intensity",intensity),
                    "Glass light edit rejected");
                renderFrame();
                const auto revision = fixture.scene.GetRayTracingGeometryRevision();
                Check(revision == start + (intensity > 0.f ? 1 : 2), "Stale or redundant glass light membership");
                std::cout << "PT_GLASS_MEMBER intensity=" << intensity << " revision=" << revision << std::endl;
            }
        }
        Check(materials->ApplyMaterialParameter(*thin->m_Material, "alphaCoverage", 0.f), "Live glass coverage rejected");
        for (unsigned frame = 1; frame <= 2; ++frame)
        {
            renderFrame();
            const auto transmitted = ReadRaw(fixture, project.root / "glass", 64 * frame)[90*320 + 160];
            Check(glm::all(glm::lessThan(glm::abs(glm::vec3(transmitted) - glm::vec3(16.f)), glm::vec3(1e-5f))),
                "A live glass edit did not reach the active material slot or retained old samples");
        }
        view.pose.position = {496.f, 67.7f, 381.2f};
        fixture.camera.ApplyView(view);
        for (float offset : {0.f, 4.f, 0.f})
        {
            pose(offset);
            for (unsigned frame = 1; frame <= 2; ++frame)
            {
                renderFrame();
                const auto value = ReadRaw(fixture, project.root / "skin", 64 * frame)[90*320 + 160].x;
                const auto guide = ReadImage(project.root / "skin/normal_depth.rgba32f")[90*320 + 160];
                const auto color = ReadImage(project.root / "skin/albedo_roughness.rgba32f")[90*320 + 160];
                std::cout << "PT_SKIN offset=" << offset << " frame=" << frame << " reflected=" << value
                    << " depth=" << guide.w << " nx=" << guide.x << " nz=" << guide.z << " roughness=" << color.w << '\n';
                Check(std::abs(value - (offset == 0.f ? 1.f : 0.f)) < .01f, "Mirror did not track the skinned emitter");
            }
        }
        auto* light = fixture.scene.GetAnimationRenderNodes(&animation).at(0)->m_Material;
        Check(materials->ApplyMaterialParameter(*light, "emissive_intensity", 3.f), "Live emission rejected");
        for (unsigned frame = 1; frame <= 2; ++frame)
        {
            renderFrame();
            const auto reflected = ReadRaw(fixture, project.root / "skin", 64 * frame)[90*320 + 160].x;
            Check(std::abs(reflected - 3.f) < .01f, "Reflected emission ignored the material update");
        }
        std::cout << "PT_MATERIAL slots=2 glass_uncovered=16 reflected_emission=3 history=reset\n";
        view.pose.position = {480.f, 70.66985f, 379.96985f};
        view.pose.rotationDegrees = Vans::VansCameraLookRotation({0.f, -.70710678f, -.70710678f}, {0.f, 1.f, 0.f});
        fixture.camera.ApplyView(view);
        config.rrStartBounce = config.maxBounces = 1;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted, "Cloth depth setting rejected");
        Image fabricRaw;
        for (unsigned i = 1; i <= 4; ++i)
        {
            renderFrame();
            fabricRaw = ReadRaw(fixture, project.root / "cloth", i * 64);
            const auto guides = ReadImage(project.root / "cloth/normal_depth.rgba32f");
            Check(std::abs(guides[90*320 + 160].w - 4.2f) < .01f, "A frame slot missed the cloth upload");
        }
        const auto centerMean = [](const Image& raw) {
            glm::dvec3 measured(0.);
            for (int y = 86; y < 94; ++y)
                for (int x = 156; x < 164; ++x) measured += glm::dvec3(raw[y * 320 + x]) / 64.;
            return measured;
        };
        const auto measured = centerMean(fabricRaw);
        const auto z = ReadImage(project.root / "cloth/normal_depth.rgba32f")[90*320 + 160].w;
        const double projected = 2. * std::sqrt(2.) * std::atan(1. / std::sqrt(2.)) / glm::pi<double>();
        std::cout << "PT_CLOTH depth=" << z << " radiance=" << measured.x << "," << measured.y << "," << measured.z
            << " analytic_blue=" << 4. * projected << '\n';
        Check(std::abs(z - 4.2) < .01 && std::abs(measured.z / (4. * projected) - 1.) < .04 &&
            std::abs(measured.x / measured.z - .25) < .003 && std::abs(measured.y / measured.z - .5) < .003,
            "Cloth stream, transmission or direct/BSDF sampling differs from a unit-distance square emitter");
        for (float cutoff : {.5f, .1f, .9f})
        {
            Check(materials->ApplyMaterialParameter(*leaves, "leafAlphaClip", cutoff), "Leaf cutoff edit rejected");
            renderFrame(); renderFrame();
            const double blue = centerMean(ReadRaw(fixture, project.root / "cloth", 128)).z;
            std::cout << "PT_LEAF cutoff=" << cutoff << " shadow=" << blue << '\n';
            Check(cutoff == .5f ? blue > .4 && blue < 1.9 : cutoff < .5f ? blue < .1 : std::abs(blue - measured.z) < .12,
                "Leaf alpha coverage disagrees between direct and continuation rays");
        }
        config.rrStartBounce = config.maxBounces = 2;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted, "Leaf scattering depth rejected");
        Check(materials->ApplyMaterialParameter(*leaves, "leafAlphaClip", .1f), "Leaf coverage edit rejected");
        double blueByStrength[3]{};
        for (int i = 0; i < 3; ++i)
        {
            const float transmission = .5f * i;
            Check(materials->ApplyMaterialParameter(*leaves, "leafTransmission", transmission), "Leaf transmission edit rejected");
            renderFrame(); renderFrame();
            blueByStrength[i] = centerMean(ReadRaw(fixture, project.root / "cloth", 128)).z;
            std::cout << "PT_LEAF transmission=" << transmission << " blue=" << blueByStrength[i] << '\n';
        }
        Check(blueByStrength[0] < .1 && blueByStrength[2] > .2 && blueByStrength[2] < measured.z &&
            std::abs(blueByStrength[1] - .5 * (blueByStrength[0] + blueByStrength[2])) < .04,
            "Leaf backlighting ignored the transmission coefficient");
        // The cloth above makes the leaf a secondary hit. Move between the two
        // planes to exercise transmission on the first hit in realtime DI.
        const auto clothEye = view.pose.position;
        view.pose.position = {480.f,67.55858f,376.85858f};
        fixture.camera.ApplyView(view);
        renderFrame();
        renderFrame();
        const double leafReference = centerMean(ReadRaw(fixture,project.root/"cloth",128)).z;
        auto leafDI = realtime;
        leafDI.samplesPerPixel = 1;
        leafDI.realtime.spatialSamples = 1;
        leafDI.realtime.maxHistoryFrames = 16;
        Check(fixture.api.ApplyPathTracingSettings(leafDI).accepted,"Realtime leaf DI rejected");
        double transmitted = 0;
        for (int i=0; i<32; ++i)
        {
            renderFrame();
            if (i>=8) transmitted += centerMean(ReadRaw(fixture,project.root/"cloth",1)).z / 24.;
        }
        std::cout<<"PT_LEAF_DI reference="<<leafReference<<" realtime="<<transmitted<<std::endl;
        Check(leafReference>.2 && std::abs(transmitted/leafReference-1.)<.12,
            "Realtime first-hit leaf transmission disagrees with the path integral");
        // A correct time average can still hide a tile pulsing between reflection
        // and transmission. Measure the 8x8 region before denoising at 1 SPP.
        Check(materials->ApplyMaterialParameter(*leaves,"leafTransmission",.5f),"Leaf midpoint rejected");
        Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Leaf reference rejected");
        renderFrame();
        renderFrame();
        const double midpoint = centerMean(ReadRaw(fixture,project.root/"cloth",128)).z;
        leafDI.seed = 123;
        leafDI.realtime.localSamples = 2;
        leafDI.realtime.environmentSamples = 1;
        Check(fixture.api.ApplyPathTracingSettings(leafDI).accepted,"Leaf sampling rejected");
        double meanBlue = 0, varianceBlue = 0;
        for (int i=0; i<80; ++i)
        {
            renderFrame();
            if (i<16) continue;
            const double blue = centerMean(ReadRaw(fixture,project.root/"cloth",1)).z;
            const double delta = blue-meanBlue;
            meanBlue += delta/(i-15);
            varianceBlue += delta*(blue-meanBlue);
        }
        const double sigmaBlue = std::sqrt(varianceBlue/64);
        std::cout<<"PT_LEAF_TEMPORAL reference="<<midpoint<<" mean="<<meanBlue<<" sigma="<<sigmaBlue<<std::endl;
        Check(midpoint>.1 && std::abs(meanBlue/midpoint-1.)<.12 && sigmaBlue<.12*midpoint,
            "First-hit foliage transmission drift or temporal instability");
        Check(materials->ApplyMaterialParameter(*leaves,"leafTransmission",1.f),"Leaf restore failed");
        view.pose.position = clothEye;
        fixture.camera.ApplyView(view);
        Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Could not resume reference mode");
        Check(materials->ApplyMaterialParameter(*leaves, "leafAlphaClip", .9f), "Leaf opening edit rejected");
        Check(fixture.scene.SetClothPreview(clothEntity, true, true), "Could not start cloth simulation");
        clock.renderDelta = 1.0 / 30.0;
        for (int i = 0; i < 8; ++i) renderFrame();
        const auto depth = [&]() {
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureRaw>(project.root / "cloth")),
                "Failed to capture cloth deformation");
            return ReadImage(project.root / "cloth/normal_depth.rgba32f")[90*320 + 160].w;
        };
        const float moving = depth();
        const auto checkDeformation = [&](const char* name, unsigned staticPixelX = 0) {
            const auto start = fixture.api.ApplyPathTracingSettings(realtime);
            Check(start.accepted,start.message);
            for (int i=0;i<4;++i) renderFrame();
            const auto motion = ReadMotion(fixture,project.root/"motion",2);
            unsigned movingPixels=0;
            for (unsigned y=68;y<112;++y) for (unsigned x=132;x<188;++x)
            {
                const auto distance = glm::length(motion[y*320+x]);
                Check(distance<64.f,"Deformation history invalidated or jumped across the viewport");
                movingPixels += distance>.01f;
            }
            std::cout<<"PT_DEFORMATION "<<name<<" moving="<<movingPixels<<std::endl;
            if (staticPixelX)
                Check(glm::length(motion[90*320+staticPixelX]) < .01f, "Static vegetation inherited wind motion");
            else
                Check(movingPixels>10,"No local deformation motion on the visible surface");
            Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Could not resume reference mode");
        };
        checkDeformation("cloth");
        Check(fixture.scene.SetClothPreview(clothEntity, false, true), "Could not reset cloth simulation");
        renderFrame();
        const float restored = depth();
        std::cout << "PT_CLOTH_SIM moving=" << moving << " restored=" << restored << '\n';
        Check(moving > z + .015f && moving < 5.15f && std::abs(restored - z) < .003f, "Path tracing did not follow the hanging cloth");
        Check(materials->ApplyMaterialParameter(*leaves, "leafAlphaClip", .5f), "Leaf mask reset failed");
        view.pose.position.x = 475.f;
        fixture.camera.ApplyView(view);
        renderFrame();
        ReadRaw(fixture, project.root / "cloth", 64);
        const auto leafDepth = ReadImage(project.root / "cloth/normal_depth.rgba32f");
        const auto center = leafDepth[90*320+160].w, edge = leafDepth[90*320+185].w;
        std::cout << "PT_LEAF center=" << center << " edge=" << edge << '\n';
        Check(center > 8.f && edge > 4.7f && edge < 4.9f, "Leaf opening missing or duplicate PCG LOD/proxy geometry");
        renderFrame();
        ReadRaw(fixture, project.root / "cloth", 128);
        Vans::VansWindSettings wind;
        wind.speedMetersPerSecond = 14.f; wind.directionX = 0.f; wind.directionZ = 1.f;
        Check(fixture.scene.ApplyWindSettings(wind, error), error);
        for (int i = 0; i < 16; ++i) renderFrame();
        ReadRaw(fixture, project.root / "cloth", config.targetSamples);
        const auto windyLeaf = ReadImage(project.root / "cloth/normal_depth.rgba32f")[90*320+185].w;
        Check(std::abs(windyLeaf-edge) < .003f, "Wind changed the static PT leaf surface");
        checkDeformation("static-leaf", 185);
        view.pose.position.x += 500.f;
        fixture.camera.ApplyView(view);
        renderFrame(); renderFrame();
        ReadRaw(fixture, project.root / "cloth", 128);
        view.pose.position.x = 475.f;
        fixture.camera.ApplyView(view);
        renderFrame();
        ReadRaw(fixture, project.root / "cloth", 64);
        Check(ReadImage(project.root / "cloth/normal_depth.rgba32f")[90*320+185].w < 7.f,
            "Returning to the wind neighbourhood lost the leaf");
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<AddLeaves>(fixture.scene, false)),
            "PCG tree removal failed");
        renderFrame();
        ReadRaw(fixture, project.root / "cloth", 64);
        const float removed = ReadImage(project.root / "cloth/normal_depth.rgba32f")[90*320+185].w;
        std::cout << "PT_TREE_UPDATE removed=" << removed << '\n';
        Check(removed > 8.f, "The removed tree is still present in the path tracing scene");
        clock.renderDelta = 0.;
        Check(fixture.scene.ApplyWindSettings({}, error), error);
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<AddGrass>(fixture.scene)), "Grass setup failed");
        view.pose.rotationDegrees = Vans::VansCameraLookRotation({0.f, 0.f, -1.f}, {0.f, 1.f, 0.f});
        view.pose.position = {471.f,67.7f,381.2f};
        fixture.camera.ApplyView(view);
        renderFrame(); renderFrame();
        ReadRaw(fixture, project.root / "cloth", 128);
        const auto card = ReadImage(project.root / "cloth/normal_depth.rgba32f");
        std::cout << "PT_GRASS alpha=" << card[90*320+160].w << " rim=" << card[90*320+185].w << '\n';
        Check(card[90*320+160].w > 8.f && std::abs(card[90*320+185].w-5.06f)<.08f,
            "World-space grass mesh lost coverage outside raster residency");
        // The blade scatters light from a hemisphere. Isolate the mirror emitter
        // from the much brighter Gray7, Gray8 and BrightPoint off the specular ray.
        for (auto guid : {"dacf7c3b-20dd-575f-89c4-2adecc961dba", "f9654e15-e79d-5261-9470-64a98af6519d",
                          "967c9f52-6a6f-51d4-b05a-ba7e04ffeb13"})
        {
            auto* adjacent = static_cast<VansMaterial*>(fixture.scene.FindMaterialAsset(guid));
            Check(adjacent && materials->ApplyMaterialParameter(*adjacent, "emissive_intensity", 0.f), "Emitter isolation failed");
        }
        view.pose.position.x = 496.f;
        fixture.camera.ApplyView(view);
        auto* blade = static_cast<VansMaterial*>(fixture.scene.FindMaterialAsset("bfc6cd15-adc0-48f6-a109-207da6ae14cb"));
        double reflectedGrass[3]{};
        for (int i = 0; i < 3; ++i)
        {
            const float strength = .45f * i;
            Check(blade && (!i || materials->ApplyMaterialParameter(*blade, "transmissionStrength", strength)),
                "Grass material edit failed");
            renderFrame(); renderFrame();
            reflectedGrass[i] = centerMean(ReadRaw(fixture, project.root / "cloth", 128)).x;
            std::cout << "PT_GRASS transmission=" << strength << " mirror=" << reflectedGrass[i] << '\n';
        }
        Check(reflectedGrass[0] < .2 && reflectedGrass[2] > reflectedGrass[0] + .1 && reflectedGrass[2] < 3. &&
            std::abs(reflectedGrass[1] - .5 * (reflectedGrass[0] + reflectedGrass[2])) < .1,
            "Blade outside raster residency failed to occlude or transmit reflected light");
        const auto& projectors = fixture.scene.GetDecalRenderNodes();
        Check(projectors.size() == 33, "Missing decal projector");
        const auto place = [&](int i, float x) {
            projectors[i]->SetTransformData({x,67.7f,376.2f}, {}, {.4f,1.f,.45f});
        };
        place(0,497.f);
        renderFrame(); renderFrame();
        const auto painted = centerMean(ReadRaw(fixture, project.root / "cloth", 128));
        std::cout << "PT_DECAL secondary=" << painted.x << "," << painted.y << "," << painted.z << '\n';
        Check(painted.x < .01 && painted.y > .5, "Mirror did not receive decal-modified grass");
        place(0,496.f); place(32,496.f);
        const auto probe = [&](glm::vec4 expected) {
            renderFrame();
            ReadRaw(fixture, project.root / "cloth", 64);
            const auto a = ReadImage(project.root / "cloth/albedo_roughness.rgba32f")[90*320+160];
            std::cout << "PT_DECAL primary=" << a.x << "," << a.y << "," << a.z << "," << a.w << '\n';
            Check(glm::distance(a, expected) < .02f && std::abs(depth()-5.f)<.2f, "Incorrect decal blend, receiver or depth");
        };
        probe({0,.5f,.5f,.75f});
        Check(materials->ApplyMaterialParameter(*projectors[32]->m_Material, "sortPriority", -1), "Decal reorder failed");
        probe({0,1,0,.75f});
        projectors[0]->SetDecalReceiverId(256);
        probe({.5f,.5f,1,0});
        auto* mirror = static_cast<VansMaterial*>(fixture.scene.FindMaterialAsset("069c7cc0-6956-5343-aab9-713e70976ddd"));
        const auto receiver = std::find_if(nodes.begin(), nodes.end(), [&](auto* n) { return n && n->m_Material == mirror; });
        Check(mirror && receiver != nodes.end(), "Missing mirror receiver");
        (*receiver)->SetDecalReceiverId(256);
        probe({0,1,0,.75f});
        projectors[0]->SetDecalMinimumNormalDot(.6f);
        probe({.5f,.5f,1,0});
        projectors[0]->SetTransformData({496.f,67.7f,376.2f}, {90.f,0,0}, {.4f,1.f,.45f});
        Check(materials->ApplyMaterialParameter(*projectors[0]->m_Material, "normalWeight", 1.f), "Decal normal edit failed");
        probe({0,1,0,.75f});
        const auto mapped = ReadImage(project.root / "cloth/normal_depth.rgba32f")[90*320+160];
        std::cout << "PT_DECAL mapped=" << mapped.x << "," << mapped.y << "," << mapped.z << " z=" << mapped.w << '\n';
        Check(mapped.z > .99f, "Normal modifier did not rotate with projector");
        (*receiver)->SetDecalReceiverId(0);
        place(0,550.f); place(32,582.f);
        view.pose.position.x = 465.f;
        fixture.camera.ApplyView(view);
        renderFrame();
        const float stillGrass = depth();
        Check(fixture.scene.ApplyWindSettings(wind, error), error);
        clock.renderDelta = 1./30.;
        for (int frame = 0; frame < 8; ++frame) renderFrame();
        ReadRaw(fixture, project.root / "cloth", config.targetSamples);
        const float windyGrass = depth();
        Check(std::abs(stillGrass-5.f)<.02f && std::abs(windyGrass-stillGrass)<.003f,
            "Wind changed the static PT grass surface");
        checkDeformation("static-grass", 160);
        // Returning to the distance-based policy must release cold pools. PT must
        // recreate them even when activated before the camera returns.
        clock.renderDelta = 0.;
        Check(fixture.scene.ApplyWindSettings({}, error), error);
        auto raster = config; raster.mode = VansRenderMode::Raster;
        Check(fixture.api.ApplyPathTracingSettings(raster).accepted, "Grass switch to raster failed");
        view.pose.position.x += 500.f;
        fixture.camera.ApplyView(view);
        renderFrame();
        auto* vegetation = fixture.scene.GetVegetationCollection();
        Check(vegetation->HasNonresidentGrass(), "Raster did not retire distant grass");
        Check(materials->ApplyMaterialParameter(*thin->m_Material, "scatteringStrength", .5f), "Thin medium setup failed");
        const auto rejected = fixture.api.ApplyPathTracingSettings(config);
        Check(!rejected.accepted && rejected.message.find("solid dielectric") != std::string::npos &&
            fixture.api.GetPathTracingSettings().effectiveMode == VansRenderMode::Raster &&
            vegetation->HasNonresidentGrass(), "Rejected PT changed raster residency: " + rejected.message);
        Check(materials->ApplyMaterialParameter(*thin->m_Material, "scatteringStrength", 0.f), "Thin medium reset failed");
        renderFrame();
        const auto resumed = fixture.api.ApplyPathTracingSettings(config);
        Check(resumed.accepted && !vegetation->HasNonresidentGrass(), "Cold grass activation: " + resumed.message);
        view.pose.position.x -= 500.f;
        fixture.camera.ApplyView(view);
        renderFrame(); renderFrame();
        ReadRaw(fixture, project.root / "cloth", 128);
        const float reloaded = depth();
        std::cout << "PT_GRASS cold_reload=" << reloaded << '\n';
        Check(std::abs(reloaded - stillGrass) < .01f, "Grass lost after a cold mode switch");
        auto* ground = static_cast<VansTerrainRenderNode*>(fixture.scene.GetTerrainRenderNode());
        Check(ground && ground->GetTerrain(), "Expected terrain in test scene");
        view.pose.position = {0.f,5.f,0.f};
        view.pose.rotationDegrees = Vans::VansCameraLookRotation({0.f,-1.f,0.f},{0.f,0.f,-1.f});
        fixture.camera.ApplyView(view);
        renderFrame(); renderFrame();
        ReadRaw(fixture,project.root / "cloth",128);
        const auto terrainGuide = ReadImage(project.root / "cloth/normal_depth.rgba32f")[90*320+160];
        const auto terrainColor = ReadImage(project.root / "cloth/albedo_roughness.rgba32f")[90*320+160];
        std::cout << "PT_TERRAIN depth=" << terrainGuide.w << " ny=" << terrainGuide.y << " albedo="
            << terrainColor.x << "," << terrainColor.y << "," << terrainColor.z << " roughness=" << terrainColor.w << '\n';
        Check(std::abs(terrainGuide.w-5.f)<.003f && terrainGuide.y>.99f &&
            glm::distance(terrainColor,glm::vec4(64,0,191,191)/255.f)<.01f, "Terrain material or primary intersection failed");
        auto* bulb = static_cast<VansMaterial*>(fixture.scene.FindMaterialAsset("dacf7c3b-20dd-575f-89c4-2adecc961dba"));
        const auto lamp = std::find_if(nodes.begin(), nodes.end(), [&](auto* n) { return n && n->m_Material == bulb; });
        Check(lamp != nodes.end() && materials->ApplyMaterialParameter(*bulb, "emissive_intensity", 64.f), "Terrain lamp setup failed");
        (*lamp)->SetTransformData({4,4,0}, {}, {.5f,.5f,.5f});
        auto sampleCenter = [&] {
            renderFrame(); renderFrame();
            return centerMean(ReadRaw(fixture,project.root / "cloth",128));
        };
        const auto direct = sampleCenter();
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<PaintTerrain>(fixture.scene,true)),"Interaction registration failed");
        Vans::VansTerrainInteraction imprint;
        imprint.enabled = true;
        imprint.window.worldRect = {-1,-1,2,2};
        imprint.height = "external:pt-terrain-2";
        imprint.heightWeights = {0,0,-.4f,0};
        imprint.maxDisplacementMeters = .2f;
        Check(fixture.scene.SetTerrainInteraction(imprint,error),error);
        sampleCenter();
        const float recess = depth();
        Check(std::abs(recess-5.2f)<.003f,"Interaction negative displacement or lower AS bound failed");
        imprint.albedo = "external:pt-terrain-0"; imprint.normal = "external:pt-terrain-1";
        imprint.normalStrength = .5f;
        imprint.heightWeights.z = .4f;
        Check(fixture.scene.SetTerrainInteraction(imprint,error),error);
        const auto marked = sampleCenter();
        const auto imprintGuide = ReadImage(project.root/"cloth/normal_depth.rgba32f")[90*320+160];
        const auto tint = ReadImage(project.root/"cloth/albedo_roughness.rgba32f")[90*320+160];
        std::cout << "PT_IMPRINT recess=" << recess << " depth=" << imprintGuide.w << " ny=" << imprintGuide.y << " nz=" << imprintGuide.z
            << " albedo=" << tint.x << "," << tint.z << std::endl;
        Check(std::abs(imprintGuide.w-4.8f)<.003f && std::abs(imprintGuide.y-.707f)<.02f && imprintGuide.z>.68f &&
            tint.x>.99f && tint.z<.01f,"Interaction height clamp, albedo or world normal failed");
        (*receiver)->SetTransformData({0,2,0},{45,0,0},{1,1,.04f});
        const auto downward = view.pose;
        view.pose.position = {0,2,5};
        view.pose.rotationDegrees = Vans::VansCameraLookRotation({0,0,-1},{0,1,0});
        fixture.camera.ApplyView(view);
        const auto reflectedMark = sampleCenter();
        imprint.window.worldRect = {-8,-1,2,2};
        Check(fixture.scene.SetTerrainInteraction(imprint,error),error);
        const auto reflected = sampleCenter();
        // A 20 cm ridge fits entirely between base height samples (1.75 and 2.25 m).
        imprint.window.worldRect = {1.9f,-2,.2f,4.f};
        imprint.edgeFadeMeters = .05f;
        imprint.heightWeights.z = imprint.maxDisplacementMeters = 3.5f;
        Check(fixture.scene.SetTerrainInteraction(imprint,error),error);
        const auto ridge = sampleCenter();
        Check(fixture.scene.SetTerrainInteraction({},error),error);
        const auto clean = sampleCenter();
        std::cout << "PT_IMPRINT direct=" << marked.x << " reflected=" << reflectedMark.x << " outside=" << reflected.x
            << " ridge=" << ridge.x << " disabled=" << clean.x << std::endl;
        Check(marked.x>.01 && std::abs(reflectedMark.x/marked.x-1.)<.18 && reflectedMark.z<.05*reflected.z &&
            ridge.x<.05*reflected.x && std::abs(clean.x/reflected.x-1.)<.01,"Interaction mirror, narrow ridge occlusion or disable failed");
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<PaintTerrain>(fixture.scene,false)),"Interaction release failed");
        auto uploadGround = [&](VansRenderTerrainTexture type, unsigned x, unsigned y, unsigned w, unsigned h, std::uint16_t value) {
            VansRenderTerrainRegionUpload upload{ground->GetTerrain()->GetAssetGuid().ToString(),type,x,y,w,h};
            upload.bytes.resize(w*h*(type == VansRenderTerrainTexture::Height ? 2 : 4));
            if (type == VansRenderTerrainTexture::Height)
                for (std::size_t i=0;i<upload.bytes.size();i+=2) std::memcpy(upload.bytes.data()+i,&value,2);
            fixture.scene.QueueTerrainRegionUpload(std::move(upload));
        };
        // A live height brush raises a ridge between the emitter and the reflected point.
        uploadGround(VansRenderTerrainTexture::Height,35,16,2,32,65535);
        const auto blocked = sampleCenter();
        std::cout << "PT_TERRAIN direct=" << direct.x << " reflected=" << reflected.x << " shadow=" << blocked.x << '\n';
        Check(direct.x > .01 && std::abs(reflected.x/direct.x-1.)<.16 && blocked.x < .05*reflected.x,
            "Terrain direct, reflection and shadow rays disagree");
        (*receiver)->SetTransformData({496.f,67.7f,376.2f},{0,45,0},{.36f,1.f,.04f});
        view.pose = downward;
        fixture.camera.ApplyView(view);
        sampleCenter();
        Check(std::abs(depth()-5.f)<.003f, "Height edit leaked outside its rectangle");
        uploadGround(VansRenderTerrainTexture::Height,29,29,6,6,24576);
        sampleCenter();
        const float raised = depth();
        uploadGround(VansRenderTerrainTexture::Splat1,29,29,6,6,0);
        sampleCenter();
        const auto paintedGround = ReadImage(project.root / "cloth/albedo_roughness.rgba32f")[90*320+160];
        std::cout << "PT_TERRAIN raised=" << raised << " painted=" << paintedGround.x << "," << paintedGround.z << '\n';
        Check(std::abs(raised-4.f)<.003f && paintedGround.x>.99f && paintedGround.z<.01f, "Terrain live upload was lost");
        Check(fixture.scene.ApplyRainPuddleFill(1.f,error),error);
        sampleCenter();
        const auto wet = ReadImage(project.root / "cloth/albedo_roughness.rgba32f")[90*320+160];
        std::cout << "PT_TERRAIN puddle=" << wet.x << " roughness=" << wet.w << '\n';
        Check(std::abs(wet.x-.72f)<.005f && std::abs(wet.w-.045f)<.005f, "Terrain puddle response differs");
        auto rain = fixture.scene.GetRainSettings();
        rain.enabled = true; rain.rainRateMmPerHour = rain.fullIntensityRateMmPerHour;
        Check(fixture.scene.ApplyRainSettings(rain,error),error);
        sampleCenter();
        rain.enabled = false;
        Check(fixture.scene.ApplyRainSettings(rain,error) && fixture.scene.ApplyRainPuddleFill(0.f,error),error);
        view.pose.position.x = 15.85f;
        fixture.camera.ApplyView(view);
        sampleCenter();
        const auto boundary = ReadImage(project.root / "cloth/normal_depth.rgba32f");
        Check(std::abs(boundary[90*320+160].w-5.f)<.003f && boundary[90*320+190].w>1e20f,
            "Terrain clamp border is open or extends outside world bounds");
        view.pose.position = {510.f,67.7f,381.f};
        view.pose.rotationDegrees = Vans::VansCameraLookRotation({0,0,-1},{0,1,0});
        fixture.camera.ApplyView(view);
        lens->SetTransformData({510.f,67.7f,377.f},{},{1,1,1});
        const double front = sampleCenter().x;
        lens->SetTransformData({510.f,67.7f,377.f},{0,180,0},{1,1,1});
        const double back = sampleCenter().x;
        (*receiver)->SetTransformData({510.f,67.7f,377.f},{0,45,0},{1,1,.04f});
        lens->SetTransformData({514.f,67.7f,377.f},{0,-90,0},{1,1,1});
        const double inMirror = sampleCenter().x;
        std::cout << "PT_SIMPLE_COLOR front=" << front << " back=" << back << " mirror=" << inMirror << '\n';
        Check(std::abs(front-.4)<.025 && std::abs(back-.8)<.025 && std::abs(inMirror-.4)<.025,
            "SimpleColor coverage does not follow the incident ray");
        const auto slab = std::find_if(nodes.begin(),nodes.end(),[](auto* n) {
            return n && n->m_Material && n->m_Material->m_Skin;
        });
        Check(slab != nodes.end(), "Skin slab missing");
        (*slab)->SetTransformData({0,15,0},{},{.15f,.15f,.0005f});
        view.pose.position = {0,15,.2f};
        fixture.camera.ApplyView(view);
        config.maxBounces = config.rrStartBounce = 1;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Skin bounce change rejected");
        const auto slabLight = [&](float side, float radius = .5f, unsigned expected = 128) {
            (*lamp)->SetTransformData({0,15,side},{},{radius,radius,.01f});
            renderFrame(); renderFrame();
            const auto pixels = ReadRaw(fixture,project.root/"skin",expected);
            glm::dvec3 mean{};
            for (int y=74; y<106; ++y)
                for (int x=144; x<176; ++x) mean += glm::dvec3(pixels[y*320+x])/1024.;
            return mean;
        };
        const auto local = slabLight(1.f);
        {
            // Camera is at +0.2, looking down -Z. Two sheets lie only on the
            // receiver-to-lamp segment. One scattering event is sufficient.
            thin->SetTransformData({0,15,.6f},{},{5,5,.01f});
            for (float coverage : {1.f,.5f})
            {
                Check(materials->ApplyMaterialParameter(*thin->m_Material,"alphaCoverage",coverage),
                    "Thin shadow coverage rejected");
                const auto ratio = slabLight(1.f)/local;
                std::cout<<"PT_THIN_SHADOW coverage="<<coverage<<" red="<<ratio.x<<" green="<<ratio.y<<std::endl;
                // The area light subtends up to ~36 degrees. Absorption is greater
                // at the rim, so use angular bounds instead of a normal-only target.
                const auto within = [coverage](double x,double lo,double hi) {
                    const auto two=[coverage](double t) { const double a=1.-coverage+coverage*t; return a*a; };
                    return x>two(lo)-.025 && x<two(hi)+.025;
                };
                Check(within(ratio.x,.615,.656) && within(ratio.y,.912,.924) && within(ratio.z,.912,.924),
                    "Wrong thin shadow, alpha or terminal MIS");
            }
            thin->SetTransformData({498.4f,67.7f,377.f},{},{.25f,.6f,.1f});
            Check(materials->ApplyMaterialParameter(*thin->m_Material,"alphaCoverage",0.f),
                "Thin shadow coverage restore rejected");
        }
        const auto setSkin = [&](const char* key, float value) {
            Check(materials->ApplyMaterialParameter(*(*slab)->m_Material,key,value),"Skin edit failed");
        };
        setSkin("scatterAmount",1.f);
        const auto reflectedSkin = slabLight(1.f)/local;
        const auto throughSkin = slabLight(-1.f)/local;
        for (int i=0;i<3;++i)
        {
            const double k = 1.+2.*i, tail = .25*(std::exp(-k)+3.*std::exp(-k/3.));
            std::cout << "PT_SKIN_SLAB channel=" << i << " direct=" << local[i] << " reflected=" << reflectedSkin[i]
                << " transmitted=" << throughSkin[i] << " expected=" << tail << std::endl;
            Check(local[i]>0. && std::abs(throughSkin[i]-tail)<.035 && std::abs(throughSkin[i]+reflectedSkin[i]-1.)<.045,
                "Skin slab profile or energy partition differs");
        }
        setSkin("scatterAmount",0.f);
        setSkin("specularScale",2.f);
        setSkin("primaryRoughnessScale",.25f);
        setSkin("secondaryRoughnessScale",4.f);
        setSkin("specularLobeMix",0.f);
        const auto broad = slabLight(1.f).x;
        const float roughness = ReadImage(project.root/"skin/albedo_roughness.rgba32f")[90*320+160].w;
        setSkin("specularLobeMix",1.f);
        const auto narrow = slabLight(1.f).x;
        setSkin("specularLobeMix",.5f);
        const auto mixed = slabLight(1.f).x;
        std::cout << "PT_SKIN_LOBES roughness=" << roughness << " broad=" << broad << " narrow=" << narrow << " mixed=" << mixed << std::endl;
        Check(std::abs(roughness-.65f)<.001f && narrow>broad*1.03 && std::abs(2.*mixed/(broad+narrow)-1.)<.025,
            "Skin highlight mixture differs");
        // Observe the umbra from between the blocker and the surface.
        (*receiver)->SetTransformData({-.2f,15,.002f},{},{.2f,.2f,.0001f});
        view.pose.position = {-.00085f,15,.0013f};
        fixture.camera.ApplyView(view);
        setSkin("specularScale",0.f);
        setSkin("transmissionScale",0.f);
        const auto shadow = slabLight(1.f);
        setSkin("scatterAmount",1.f);
        const auto spread = slabLight(1.f)/local;
        setSkin("diffusionRadiusScale",2.f);
        const auto wider = slabLight(1.f)/local;
        std::cout << "PT_SKIN_EDGE shadow=" << shadow.x << " rgb=" << spread.x << "," << spread.y << "," << spread.z
            << " wider=" << wider.x << std::endl;
        Check(shadow.x<.01 && spread.x>spread.y && spread.y>spread.z && wider.x>spread.x+.03,
            "Skin did not diffuse light across a shadow edge");
        const auto wax = std::find_if(nodes.begin(),nodes.end(),[](auto* n) {
            return n && n->m_Material && n->m_Material->m_Subsurface;
        });
        Check(wax != nodes.end(),"Subsurface slab missing");
        (*receiver)->SetTransformData({510.f,67.7f,377.f},{},{1,1,.04f});
        (*slab)->SetTransformData({520.f,67.7f,377.f},{},{1,1,1});
        (*wax)->SetTransformData({0,15,0},{},{.15f,.15f,.0005f});
        view.pose.position = {0,15,.2f};
        fixture.camera.ApplyView(view);
        for (float thickness : {.5f,2.f})
        {
            Check(materials->ApplyMaterialParameter(*(*wax)->m_Material,"thickness",thickness),"Thickness edit failed");
            const auto reflectedWax = slabLight(1.f)/local;
            const auto transmitted = slabLight(-1.f)/local;
            for (int i=0;i<3;++i)
            {
                const double k = thickness*(1<<i), tail = .25*(std::exp(-k)+3.*std::exp(-k/3.));
                std::cout << "PT_WAX mm=" << thickness << " channel=" << i << " reflection=" << reflectedWax[i]
                    << " transmission=" << transmitted[i] << " expected=" << tail << std::endl;
                Check(std::abs(transmitted[i]-tail)<.035 && std::abs(reflectedWax[i]+transmitted[i]-1.)<.045,
                    "Subsurface optical thickness or energy partition differs");
            }
        }
        const auto& cards = fixture.scene.GetHairRenderNodes();
        Check(cards.size()==1,"Hair card missing");
        auto* hairCard = cards.front();
        (*wax)->SetTransformData({530.f,67.7f,377.f},{},{1,1,1});
        hairCard->SetTransformData({0,15,0},{},{.15f,.15f,.15f});
        const auto reflectedHair = slabLight(1.f);
        const auto throughHair = slabLight(-1.f);
        const auto editHair = [&](const char* key, auto value) {
            Check(materials->ApplyMaterialParameter(*hairCard->m_Material,key,value),"Hair edit failed");
        };
        editHair("coverageScale",.5f);
        const auto halfHair = slabLight(-1.f);
        std::cout << "PT_HAIR reflection=" << reflectedHair.x << " transmission=" << throughHair.x
            << " halfCoverage=" << halfHair.x << std::endl;
        // Independent square-emitter quadrature over the same 32x32 receiver patch.
        Check(std::abs(reflectedHair.x/1.87161-1.)<.04 && std::abs(throughHair.x/25.96845-1.)<.04 &&
            std::abs(halfHair.x-.5*(throughHair.x+64.))<.65,"Hair scattering or coverage differs");
        hairCard->SetTransformData({0,15,.45f},{},{1,1,1});
        (*slab)->SetTransformData({0,15,0},{},{.15f,.15f,.0005f});
        setSkin("scatterAmount",0.f);
        const auto partial = slabLight(1.f)/local;
        editHair("coverageScale",1.f);
        const auto covered = slabLight(1.f)/local;
        editHair("castShadows",false);
        const auto clear = slabLight(1.f)/local;
        editHair("coverageScale",.5f);
        const auto halfClear = slabLight(1.f)/local;
        std::cout << "PT_HAIR shadow=" << covered.x << " halfShadow=" << partial.x << " noShadow=" << clear.x
            << " halfNoShadow=" << halfClear.x << std::endl;
        Check(covered.x<.005 && std::abs(partial.x-.5)<.035 && std::abs(clear.x-1.)<.035 && std::abs(halfClear.x-1.)<.035,
            "Hair shadow coverage or castShadows differs");
        (*slab)->SetTransformData({520.f,67.7f,377.f},{},{1,1,1});
        const auto solid = std::find_if(panes.begin(),panes.end(),[&](auto* n) { return n != thin && n != lens; });
        Check(solid != panes.end() && materials->ApplyMaterialParameter(*(*solid)->m_Material,"ior",1.f) &&
            materials->ApplyMaterialParameter(*(*solid)->m_Material,"scatteringStrength",std::log(2.f)/.2f),"Glass medium setup failed");
        (*solid)->SetTransformData({0,15,0},{},{5,5,.1f});
        // tau=ln(2). Isotropic single scattering adds 1/2 integral_0^1
        // (exp(-tau)-exp(-tau/u))*u/(1-u) du to green for a uniform backlight.
        for (unsigned depth : {2u,3u})
        {
            config.maxBounces = config.rrStartBounce = depth;
            Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Glass bounce change rejected");
            const auto energy = slabLight(-.111f,5.f)/64.;
            std::cout << "PT_MEDIUM depth=" << depth << " rgb=" << energy.x << "," << energy.y << "," << energy.z << std::endl;
            Check(std::abs(energy.x-.5)<.01 && std::abs(energy.y-(depth==2 ? .5 : .610774))<.01 && std::abs(energy.z-1.)<.01,
                "Spectral extinction or isotropic single scattering differs");
        }
        (*solid)->SetTransformData({499.2f,67.7f,377.f},{},{.25f,.6f,.1f});
        hairCard->SetTransformData({540,67.7f,377},{},{1,1,1});
        (*slab)->SetTransformData({0,15,0},{},{.15f,.15f,.0005f});
        config.maxBounces = config.rrStartBounce = 1;
        Check(materials->ApplyMaterialParameter(*bulb,"emissive_intensity",0.f) && fixture.api.ApplyPathTracingSettings(config).accepted,
            "Analytic light isolation failed");
        TestAnalyticLights(*fixture.scene.GetLightManager(),[&] { return slabLight(-1.f)*glm::pi<double>(); });
        TestRectLights(fixture.scene,[&](unsigned expected) { return slabLight(-1.f,.5f,expected); });
        // A transmitting card must see both hemispheres. Compare the real-time
        // estimator against independent reference paths before reconstruction.
        auto& lights = *fixture.scene.GetLightManager();
        lights.GetRectLights()[1].m_LuminousFluxLumens = 0.f;
        auto& frontKey = lights.GetPointLights().back();
        frontKey.m_Position = {0,15,1};
        frontKey.m_Intensity = 24.f;
        frontKey.m_IESProfileIndex = -1.f;
        auto& backKey = lights.GetSpotLight().back();
        backKey.m_Position = {0,15,-1};
        backKey.m_Direction = {0,0,-1};
        backKey.m_Intensity = 4.f;
        backKey.m_IESProfileIndex = -1.f;
        (*slab)->SetTransformData({520,67.7f,377},{},{1,1,1});
        hairCard->SetTransformData({0,15,0},{},{.15f,.15f,.15f});
        editHair("coverageScale",1.f);
        editHair("castShadows",true);
        const auto cardReference = slabLight(-3.f);
        auto onePath = realtime;
        onePath.samplesPerPixel = onePath.maxBounces = onePath.rrStartBounce = 1;
        onePath.realtime.denoiser = VansPathDenoiser::NRDRelax;
        Check(fixture.api.ApplyPathTracingSettings(onePath).accepted,"Real-time hair setup failed");
        glm::dvec3 cardMean(0.);
        for (int i=0;i<8;++i)
        {
            renderFrame();
            const auto pixels = ReadRaw(fixture,project.root/"hair",1);
            for (int y=74; y<106; ++y)
                for (int x=144; x<176; ++x) cardMean += glm::dvec3(pixels[y*320+x])/(8.*1024.);
        }
        std::cout << "PT_HAIR_REALTIME front=" << cardMean.x << "/" << cardReference.x
            << " back=" << cardMean.y << "/" << cardReference.y << std::endl;
        Check(cardReference.x>0. && cardReference.y>0. && std::abs(cardMean.x/cardReference.x-1.)<.1 &&
            std::abs(cardMean.y/cardReference.y-1.)<.1,"Card light selection lost reflection or transmission");
        // With the camera fixed the previous-minus-current motion follows the
        // card, even though its DI reservoir is deliberately empty.
        hairCard->SetTransformData({.012f,15,0},{},{.15f,.15f,.15f});
        renderFrame();
        const auto cardMotion = ReadMotion(fixture,project.root/"hair",1)[90*320+160];
        const float cardShift = -.012f*90.f/(.2f*std::tan(glm::pi<float>()/6));
        std::cout << "PT_HAIR_MOTION x=" << cardMotion.x << " expected=" << cardShift << std::endl;
        Check(glm::length(cardMotion-glm::vec2(cardShift,0))<.1f,"Hair motion detached from the card");
        fixture.scene.EndExternalAnimationEvaluation(&animation);
        for (auto* node : fixture.scene.GetTransparentRenderNodes())
            Check(geometry.MeshIndex(node) < 0 && !node->m_Mesh->GetBLAS(), "PT changed the GI glass policy or mesh lifetime");
        config.mode = VansRenderMode::Raster;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted, "Could not retire glass resources");
        renderFrame();
        return;
    }
    Check(!fixture.api.ApplyPathTracingSettings(VansPathTracingConfig{VansRenderMode::PathTracing, 9u}).accepted &&
        fixture.api.GetPathTracingSettings().effectiveMode == VansRenderMode::Raster, "Invalid real-time SPP changed the raster mode");
    Frame(fixture);
    const auto output = particlesOnly ? project.root / "captures" :
        fs::current_path().parent_path().parent_path() / "EngineDoc/07_Evidence/Rendering/PathTracing_GPU_Contract";
    if (particlesOnly)
    {
        fs::create_directories(output);
        auto& lights = *fixture.scene.GetLightManager();
        VansPointLight point{};
        point.m_Position={496.f,67.08f,379.95f};
        point.m_Color={1,0,0};
        point.m_Radius=1.5f;
        point.m_Intensity=4.f;
        point.m_IESProfileIndex=-1.f;
        VansSpotLight spot{};
        spot.m_Position=point.m_Position;
        spot.m_Direction={0,0,1};
        spot.m_OuterCutOff=.75f;
        spot.m_Color={0,1,0};
        spot.m_Radius=point.m_Radius;
        spot.m_Intensity=point.m_Intensity;
        spot.m_IESProfileIndex=-1.f;
        Check(lights.AddPointLight(point) && lights.AddSpotLight(spot),"Particle local lights unavailable");
        Frame(fixture);
    }
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureEditorFrame>(output / "raster.ppm")),
        "Baseline raster capture is black or unavailable");
    auto config = fixture.project.GetProjectSettings().GetPathTracingConfig();
    const auto middle = 69 * 320 + 160;
    config.mode = VansRenderMode::PathTracingReference;
    config.samplesPerPixel = 4; config.targetSamples = 10; config.seed = 123;
    const auto start = fixture.api.ApplyPathTracingSettings(config);
    Check(start.accepted, start.message);
    for (const auto expected : {glm::uvec2(4, 4), glm::uvec2(8, 4), glm::uvec2(10, 2), glm::uvec2(10, 0)})
    {
        Frame(fixture);
        const auto status = fixture.api.GetPathTracingSettings();
        Check(status.effectiveMode == VansRenderMode::PathTracingReference &&
            status.sampling.accumulatedSamples == expected.x, "Actual reference sample count did not advance or stop exactly");
        Check(status.sampling.lastFrameSpp == expected.y, "Final SPP batch was not clamped to the remaining target");
        ReadRaw(fixture, project.root / "raw", expected.x);
        std::cout << "PATH_TRACING_NATIVE_SPP frame_spp=" << status.sampling.lastFrameSpp
            << " accepted_samples=" << status.sampling.accumulatedSamples << '\n';
    }
    CheckSurfaceParticles(fixture,project.root/"raw",output,particlesOnly);
    if (particlesOnly)
    {
        config.mode=VansRenderMode::Raster;
        Check(fixture.api.ApplyPathTracingSettings(config).accepted,"Particle test could not restore raster");
        Frame(fixture);
        Check(fixture.api.GetPathTracingSettings().effectiveMode == VansRenderMode::Raster,"Raster mode not restored");
        std::cout << "PT_PARTICLE_PASS extent=320x180 rawUnchanged=1 restoredRaster=1\n";
        return;
    }
    auto* streamed = static_cast<VansTexture*>(fixture.scene.FindTextureAssetByGuid("2287a177-5033-4a4f-9ca9-bebdc1b8288f"));
    Check(streamed,"Expected a sampled material texture");
    fixture.scene.GetMaterialManager()->OnTextureViewChanged(*streamed,false);
    for (unsigned samples : {4u,8u})
    {
        Frame(fixture);
        const auto stats = fixture.api.GetPathTracingSettings().sampling;
        Check(stats.accumulatedSamples==samples && stats.lastFrameSpp==4u,"A new resident mip must invalidate the path history exactly once");
        ReadRaw(fixture,project.root/"raw",samples);
        std::cout << "PT_TEXTURE_VIEW samples=" << samples << std::endl;
    }
    fixture.camera.NotifyCameraCut();
    Frame(fixture);
    Check(fixture.api.GetPathTracingSettings().sampling.accumulatedSamples == 4u, "A camera cut retained unrelated reference samples");
    config.samplesPerPixel = 1; config.targetSamples = 4;
    Check(fixture.api.ApplyPathTracingSettings(config).accepted, "SPP=1 reference configuration failed");
    for (int i = 0; i < 4; ++i) Frame(fixture);
    VansDisplayCapture sequential;
    const auto sequentialRaw = ReadRaw(fixture, project.root / "raw", 4);
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureEditorFrame>(output / "sequential.ppm", &sequential)),
        "Sequential SPP capture failed");
    config.samplesPerPixel = 4;
    Check(fixture.api.ApplyPathTracingSettings(config).accepted, "SPP=4 reference configuration failed");
    Frame(fixture);
    VansDisplayCapture batched;
    const auto batchedRaw = ReadRaw(fixture, output / "raw", 4);
    Check(std::abs(batchedRaw[69 * 320 + 237].x - 64.f) < 1e-4f, "Direct emission was lost or counted more than once");
    const auto normals = ReadImage(output / "raw/normal_depth.rgba32f");
    const auto albedo = ReadImage(output / "raw/albedo_roughness.rgba32f");
    const auto hole = normals[69 * 320 + 83], rim = normals[69 * 320 + 89];
    std::cout << "PT_MASK hole=" << hole.w << " opaque=" << rim.w << " normal_z=" << rim.z << '\n';
    Check(hole.w > 10.f && rim.w > 6.f && rim.w < 8.f && rim.z > .85f && rim.z < .97f,
        "Alpha cutout or tangent-space normal map disagrees with the authoring texture");
    Check(std::abs(glm::length(glm::vec3(normals[middle])) - 1.f) < .001f && normals[middle].w > 6.f &&
        normals[middle].w < 7.f && std::abs(albedo[middle].x - .8f) < .01f && std::abs(albedo[middle].w - .6f) < .01f,
        "Receiver normal, hit distance or material guides do not match the scene");
    for (size_t i = 0; i < sequentialRaw.size(); ++i)
        for (int c = 0; c < 3; ++c)
            Check(std::abs(sequentialRaw[i][c] - batchedRaw[i][c]) <= 1e-5f * std::max(1.f, sequentialRaw[i][c]),
                "Raw HDR changes with SPP batching");
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureEditorFrame>(output / "batched.ppm", &batched)),
        "Batched SPP capture failed");
    Check(sequential.rgb.size() == batched.rgb.size(), "SPP batching changed the output extent");
    int maximum = 0;
    for (std::size_t i = 0; i < batched.rgb.size(); ++i)
        maximum = std::max(maximum, std::abs(int(sequential.rgb[i]) - int(batched.rgb[i])));
    Check(maximum <= 1, "Four SPP=1 frames differ from one SPP=4 frame with the same path sequence");
    CheckWorldFog(fixture,project.root/"raw",config);
    CheckNRC(fixture,project.root/"raw",config);
    CheckConvergence(fixture, project.root / "raw", config);
    // Move the receiver out of view, exercise both frame slots and refit on return.
    auto& nodes = fixture.scene.GetOpaqueRenderNodes();
    const auto found = std::find_if(nodes.begin(), nodes.end(), [](auto* n) {
        return n && glm::distance(n->GetTransformPosition(), glm::vec3(496.f, 67.7f, 374.7f)) < .01f;
    });
    Check(found != nodes.end(), "Missing movable receiver");
    auto& node = **found;
    const auto home = node.GetTransformPosition();
    const auto& geometry = fixture.scene.GetRayTracingGeometry();
    const auto original = geometry.slots[0].instanceData.Rows();
    for (const bool away : {true, false})
    {
        node.SetTransformData(away ? home + glm::vec3(0, 30, 0) : home, node.GetTransformRotation(), node.GetTransformScale());
        for (unsigned frame = 1; frame <= 2; ++frame)
        {
            Frame(fixture);
            const auto raw = project.root / "raw";
            ReadRaw(fixture, raw, frame * 64);
            const auto depth = ReadImage(raw / "normal_depth.rgba32f")[middle].w;
            Check(away ? depth > 10.f : (depth > 6.f && depth < 7.f), "Rigid PT instance and TLAS diverged");
            for (const auto& slot : geometry.slots)
                Check(original.size() == slot.instanceData.Rows().size() && std::memcmp(original.data(), slot.instanceData.Rows().data(),
                    original.size() * sizeof(VkAccelerationStructureInstanceKHR)) == 0, "PT changed the raster GI instance table");
        }
    }
    std::cout << "PT_RIGID slots=2 history=reset build=pass refit=pass raster_instances=unchanged\n";
    auto* normalMip = static_cast<VansTexture*>(fixture.scene.FindTextureAssetByGuid("2287a177-5033-4a4f-9ca9-bebdc1b82890"));
    Check(normalMip && normalMip != streamed, "Missing independent ordinary mip reference");
    CheckRealtimePreview(fixture,project.root/"realtime",config,normalMip);
    config.mode = VansRenderMode::Raster;
    Check(fixture.api.ApplyPathTracingSettings(config).accepted, "Switching back to raster failed");
    Frame(fixture);
    Check(fixture.api.GetPathTracingSettings().effectiveMode == VansRenderMode::Raster, "Raster did not regain ownership");
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureEditorFrame>(output / "restored.ppm")),
        "Raster display failed after retiring path tracing");
    std::cout << "PATH_TRACING_NATIVE_PASS extent=320x180 slots=2 spp=4,4,2,0 target=10 camera_cut=reset "
        "batching_max_8bit=" << maximum << " raster=restored realtime=Off,NRDRelax\n";
}

