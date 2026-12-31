#include "../EngineCore/AuthoringCore/ModelLod/VansModelLodBuilder.h"
#include "../EngineCore/AuthoringCore/Pcg/VansPlantLodOrchestrator.h"
#include "../EngineCore/AssetCore/VansAssetDatabase.h"
#include "../EngineCore/AssetCore/VansBuiltInAssetCatalog.h"
#include "../EngineCore/AssetCore/Storage/VansMaterialAuthoringAssetStorage.h"
#include "../EngineCore/AssetCore/VansDerivedArtifactLayout.h"
#include "../EngineCore/AssetCore/Importers/VansAssimpFileReader.h"
#include "../EngineCore/AssetCore/Storage/VansAssetMetaStorage.h"
#include "../EngineCore/AssetCore/Storage/VansFileStorage.h"
#include "../EngineCore/PcgCore/Serialization/VansPlantTypeAssetCodec.h"
#include "../EngineCore/RenderCore/VegetationCore/VansVegetationCollection.h"
#include "../EngineCore/RenderCore/Lod/VansLodSelection.h"
#include "../EngineCore/ScriptCore/VansScriptComponentView.h"
#include "../EngineCore/SceneCore/VansSceneRuntimeProjection.h"
#include "../EngineCore/SceneCore/VansSceneContentBuildPlan.h"
#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <cmath>
#include <limits>
#include <glm/gtc/matrix_transform.hpp>

namespace
{
bool TestLodComponentMembershipView()
{
    std::uint64_t objectRevision=0,membershipRevision=0;
    std::vector<std::unique_ptr<VansScriptObject>> owners;
    std::vector<VansScriptObject*> objects;
    VansScriptComponentView<VansScriptLodGroupComponent> view;
    const auto matchesOriginal=[&]() {
        std::vector<VansScriptLodGroupComponent*> expected;
        for (auto* object:objects) if(object)
            if(auto* component=object->GetComponent<VansScriptLodGroupComponent>()) expected.push_back(component);
        return view.Refresh(objects,objectRevision,membershipRevision)==expected;
    };
    const auto addObject=[&]() {
        owners.push_back(std::make_unique<VansScriptObject>());
        owners.back()->BindComponentMembershipRevision(membershipRevision);
        objects.push_back(owners.back().get());++objectRevision;
        return owners.back().get();
    };
    for (unsigned i=0;i<2048;++i) addObject()->AddComponent(new VansScriptComponent);
    if (!matchesOriginal() || !view.Refresh(objects,objectRevision,membershipRevision).empty()) return false;
    const auto* stableData=view.Refresh(objects,objectRevision,membershipRevision).data();
    for (unsigned frame=0;frame<128;++frame)
        if (!matchesOriginal() || view.Refresh(objects,objectRevision,membershipRevision).data()!=stableData) return false;
    // 首帧无 LOD 后，既有对象新增组件必须立即可见；重复/派生组件保留原首匹配语义。
    auto* late=new VansScriptLodGroupComponent;
    owners[123]->AddComponent(late);
    if (!matchesOriginal() || view.Refresh(objects,objectRevision,membershipRevision).size()!=1) return false;
    owners[123]->AddComponent(new VansScriptLodGroupComponent);
    struct VansDerivedLodComponent final:VansScriptLodGroupComponent {};
    auto* earlier=new VansDerivedLodComponent;
    owners[3]->AddComponent(earlier);
    earlier->SetEnabled(false);owners[3]->SetActive(false, false);
    const auto& two=view.Refresh(objects,objectRevision,membershipRevision);
    if (!matchesOriginal() || two.size()!=2 || two[0]!=earlier || two[1]!=late) return false;
    // 删除 owner 后不再解引用其组件；切场景在删除组件前清空派生视图。
    objects.erase(objects.begin()+123);++objectRevision;owners[123].reset();
    if (!matchesOriginal() || view.Refresh(objects,objectRevision,membershipRevision).size()!=1) return false;
    view.Clear();objects.clear();++objectRevision;owners.clear();
    if (!matchesOriginal() || !view.Refresh(objects,objectRevision,membershipRevision).empty()) return false;
    auto* restored=addObject();restored->AddComponent(new VansScriptLodGroupComponent);
    if (!matchesOriginal() || view.Refresh(objects,objectRevision,membershipRevision).size()!=1) return false;
    std::cout<<"LOD_COMPONENT_VIEW_PASS emptyFrames=128 objects=2048 lateAdd=1 duplicate=1 derived=1 disabled=1 deletion=1 sceneReset=1\n";
    return true;
}
}

bool RunModelLodContractTests()
{
    if (!TestLodComponentMembershipView()) return false;
    using namespace Vans;
    namespace fs=std::filesystem;
    const auto root=fs::temp_directory_path()/("ForestModelLOD-"+VansAssetGuid::New().ToString());
    struct Cleanup { fs::path root; ~Cleanup(){std::error_code error;fs::remove_all(root,error);} } cleanup{root};
    const auto check=[](bool valid,const std::string& message){if(!valid)throw std::runtime_error(message);};
    try {
        VansScopedIOContext io(VansIODomain::Authoring,"ModelLod.Contract",true);
        fs::create_directories(root/"Assets");
        const auto model=VansAssetGuid::New(),material=VansAssetGuid::New();
        std::string error;
        const auto source=root/"Assets/Grid.obj";
        const auto sidecars = root / "Assets" / "sidecars";
        fs::create_directories(sidecars);
        check(VansFileStorage::WriteAtomicBytes(sidecars / "Grid.mtl",
            "newmtl grid_material\nKd 0.17 0.43 0.71\n", error), error);
        // UV 与位置具有可检查的关系；非单位导入缩放只能应用一次。
        std::ostringstream mesh;
        mesh << "mtllib sidecars/Grid.mtl\nusemtl grid_material\n";
        const int width=17;
        for(int y=0;y<width;++y)for(int x=0;x<width;++x)
            mesh<<"v "<<x<<' '<<y<<" 0\nvt "<<x/16.f<<' '<<y/16.f<<'\n';
        mesh<<"vn 0 0 1\n";
        for(int y=0;y<width-1;++y)for(int x=0;x<width-1;++x){
            const int a=y*width+x+1,b=a+1,c=a+width,d=c+1;
            mesh<<"f "<<a<<'/'<<a<<"/1 "<<b<<'/'<<b<<"/1 "<<c<<'/'<<c<<"/1\n";
            mesh<<"f "<<b<<'/'<<b<<"/1 "<<d<<'/'<<d<<"/1 "<<c<<'/'<<c<<"/1\n";
        }
        check(VansFileStorage::WriteAtomicBytes(source,mesh.str(),error),error);
        {
            VansAssimpFileReader importer;
            const auto* scene = importer.ReadFile(source, aiProcess_Triangulate);
            check(scene && scene->mNumMeshes == 1, "OBJ source could not be read through IOCore");
            const auto materialIndex = scene->mMeshes[0]->mMaterialIndex;
            aiColor3D color;
            check(materialIndex < scene->mNumMaterials &&
                scene->mMaterials[materialIndex]->Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS &&
                std::abs(color.r - 0.17f) < 0.0001f && std::abs(color.b - 0.71f) < 0.0001f,
                "OBJ import did not read relative MTL bytes through IOCore");
        }
        {
            const auto gltfRoot = root / "gltf-probe";
            fs::create_directories(gltfRoot / "sidecars");
            const auto gltf = gltfRoot / "Sidecar.gltf";
            const float vertices[] = {0.f, 0.f, 0.f, 2.f, 0.f, 0.f, 0.f, 3.f, 0.f};
            check(VansFileStorage::WriteAtomicBytes(gltfRoot / "sidecars" / "positions.bin",
                std::string(reinterpret_cast<const char*>(vertices), sizeof(vertices)), error), error);
            check(VansFileStorage::WriteAtomicBytes(gltf, R"gltf({
                "asset": {"version":"2.0"},
                "buffers": [{"uri":"sidecars/positions.bin","byteLength":36}],
                "bufferViews": [{"buffer":0,"byteLength":36,"target":34962}],
                "accessors": [{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[2,3,0]}],
                "meshes": [{"primitives":[{"attributes":{"POSITION":0}}]}],
                "nodes": [{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0
            })gltf", error), error);
            VansAssimpFileReader importer;
            const auto* scene = importer.ReadFile(gltf, aiProcess_Triangulate);
            check(scene && scene->mNumMeshes == 1 && scene->mMeshes[0]->mNumVertices == 3 &&
                std::abs(scene->mMeshes[0]->mVertices[1].x - 2.f) < 0.0001f,
                "glTF import did not read relative BIN bytes through IOCore");
        }
        std::cout << "ASSIMP_SIDECAR_IO_PASS objMtl=1 gltfBin=1\n";
        VansAssetMeta meta;meta.guid=model;meta.importer="ModelImporter";
        meta.SetSerializedSettings(VansSerializedValue::Object({{"scaleFactor",VansSerializedValue::Float(.5)},
            {"loadMultiMesh",VansSerializedValue::Bool(true)}}));
        check(VansAssetMetaStorage::SaveAtomic(VansAssetMeta::MetaPathFor(source),meta,error),error);
        const auto materialPath=root/"Assets/Surface.mat";
        VansMaterialAuthoringAsset surface;
        surface.guid = material.ToString();
        surface.SetShader(VansBuiltInAssetCatalog::LitShader);
        VansStagedFile stage;
        check(VansMaterialAuthoringAssetStorage::StageWrite(materialPath, surface, stage, error), error);
        VansStagedFileTransaction transaction;
        transaction.Add(std::move(stage));
        check(transaction.Publish(error), error);
        meta=VansAssetMeta{};meta.guid=material;meta.importer="MaterialImporter";
        check(VansAssetMetaStorage::SaveAtomic(VansAssetMeta::MetaPathFor(materialPath),meta,error),error);
        VansAssetDatabase database(root/"Assets");
        check(bool(database.Scan(VansAssetOperationPolicy::ReadOnly())),"Asset scan failed");
        const std::vector<VansModelLodSourcePart> sources{{model,material,0,false}};
        VansModelLodSettings settings;VansModelLodAsset built;
        VansPlantTypeAsset inspectSource;inspectSource.name="Inspect Tree";inspectSource.category=VansPlantCategory::Tree;
        VansPlantVariant inspectVariant;inspectVariant.id="inspect-grid";inspectVariant.name="Inspect Grid";
        inspectVariant.lodSettings=DefaultPlantModelLodSettings(VansPlantCategory::Tree);inspectVariant.geometry=VansPlantGeometry::Mesh;inspectVariant.weight=1;
        inspectVariant.parts={{"surface",VansPlantPartKind::Surface,model,0,material}};
        inspectSource.variants={inspectVariant};
        VansPlantTypeAsset inspected;
        std::vector<VansPlantLodVariantSummary> inspectSummaries;
        VansIOAudit::Reset();
        check(VansPlantLodOrchestrator::Build(database,inspectSource,VansModelLodBuildMode::Inspect,
            inspected,inspectSummaries,error),error);
        check(inspected.variants[0].lod.levels.size()==1&&inspected.variants[0].billboard.has_value()&&inspectSummaries.size()==1&&
            inspectSummaries[0].triangleCounts.size()==2,"Plant LOD inspection lost orchestration results");
        const auto modelLodLocation=VansDerivedArtifactLayout::ModelLodAuthoringAssetSet(
            root/"Assets",inspected.variants[0].lod.buildKey);
        check(modelLodLocation&&modelLodLocation.artifactClass==VansDerivedArtifactClass::AuthoringAssetSet&&
            modelLodLocation.path.parent_path().filename()=="ModelLOD",
            "Model LOD artifact layout lost its authoring-asset classification");
        check(!VansDerivedArtifactLayout::ModelLodAuthoringAssetSet(root/"Assets","../escape"),
            "Model LOD artifact layout accepted a non-leaf build key");
        for(const auto& event:VansIOAudit::Snapshot())
            check(event.operation!=VansIOOperation::StageWrite,"Plant LOD dry-run wrote a derived artifact");
        check(!fs::exists(root/"Assets/Generated/ModelLOD"),"Plant LOD dry-run created the artifact root");
        check(VansModelLodBuilder::Build(database,sources,settings,
            VansModelLodBuildMode::Publish,VansModelLodGeometryPurpose::VegetationWind,built,error),error);
        check(built.levels.size()==2 && built.centerRadius[3]>0,"LOD levels/bounds missing");
        Assimp::Importer referenceImporter;
        const auto* reference=referenceImporter.ReadFile(source.string(),aiProcess_Triangulate|aiProcess_FlipUVs|aiProcess_CalcTangentSpace|aiProcess_GenSmoothNormals);
        check(reference && reference->mMeshes[0]->HasTangentsAndBitangents(),"Reference import lost tangent frame");
        const auto referenceTangent=reference->mMeshes[0]->mTangents[0];
        const auto referenceBitangent=reference->mMeshes[0]->mBitangents[0];
        uint32_t previous=512;
        fs::path firstPath;
        for(const auto& level:built.levels){
            check(level.parts.size()==1,"Material part lost");const auto& part=level.parts[0];
            check(part.triangleCount<previous && part.triangleCount>0,"LOD did not reduce triangle count");
            check(part.material==material && part.sourcePart==0,"Material/source binding changed");
            previous=part.triangleCount;
            const auto record=database.Find(part.model);check(bool(record),"Generated model unregistered");
            if(firstPath.empty())firstPath=record->sourcePath;
            Assimp::Importer importer;const auto* scene=importer.ReadFile(record->sourcePath.string(),aiProcess_Triangulate|aiProcess_FlipUVs|aiProcess_CalcTangentSpace);
            check(scene && scene->mNumMeshes==1,"Generated GLB cannot be reimported");
            const auto* geometry=scene->mMeshes[0];check(geometry->mNumFaces==part.triangleCount,"GLB triangle count mismatch");
            for(unsigned i=0;i<geometry->mNumVertices;++i){
                const auto p=geometry->mVertices[i],uv=geometry->mTextureCoords[0][i];
                check(std::abs(uv.x-p.x/8.f)<.0001f && std::abs(uv.y-(1-p.y/8.f))<.0001f,"GLB UV or import scale changed");
                check(p.x>=0 && p.x<=8 && p.y>=0 && p.y<=8,"Generated bounds changed");
                check(geometry->HasTangentsAndBitangents() && (geometry->mTangents[i]-referenceTangent).SquareLength()<.0001f &&
                    (geometry->mBitangents[i]-referenceBitangent).SquareLength()<.0001f,
                    "GLB tangent handedness changed");
            }
        }
        const auto timestamp=fs::last_write_time(firstPath);
        VansIOAudit::Reset();VansModelLodAsset again;
        check(VansModelLodBuilder::Build(database,sources,settings,
            VansModelLodBuildMode::Publish,VansModelLodGeometryPurpose::VegetationWind,again,error),error);
        check(again.buildKey==built.buildKey && again.levels[0].parts[0].model==built.levels[0].parts[0].model &&
            fs::last_write_time(firstPath)==timestamp,"Cache did not reuse model identity and bytes");
        for(const auto& event:VansIOAudit::Snapshot())check(event.operation!=VansIOOperation::StageWrite,"Cache hit wrote an asset");
        check(VansFileStorage::WriteAtomicBytes(firstPath,"corrupt",error),error);
        check(VansModelLodBuilder::Build(database,sources,settings,
            VansModelLodBuildMode::Publish,VansModelLodGeometryPurpose::VegetationWind,again,error),error);
        check(fs::file_size(firstPath)>7 && again.buildKey==built.buildKey,"Corrupt derived asset was not rebuilt");
        check(VansFileStorage::WriteAtomicBytes(source,mesh.str()+"# source revision\n",error),error);
        check(VansModelLodBuilder::Build(database,sources,settings,
            VansModelLodBuildMode::Publish,VansModelLodGeometryPurpose::VegetationWind,again,error),error);
        check(again.buildKey!=built.buildKey,"Source edit did not invalidate derived models");
        auto oneLevel=settings;oneLevel.ratios={.4f};
        VansModelLodAsset oneLevelResult;
        check(VansModelLodBuilder::Build(database,sources,oneLevel,
            VansModelLodBuildMode::Inspect,VansModelLodGeometryPurpose::VegetationWind,oneLevelResult,error) && oneLevelResult.levels.size()==1,
            "A valid one-level LOD configuration was not built");
        auto invalid=settings;invalid.ratios={.2f,.5f};
        check(!VansModelLodBuilder::Build(database,sources,invalid,
            VansModelLodBuildMode::Publish,VansModelLodGeometryPurpose::VegetationWind,again,error),"Invalid LOD ordering accepted");
        invalid.ratios.clear();
        check(!VansModelLodBuilder::Build(database,sources,invalid,
            VansModelLodBuildMode::Publish,VansModelLodGeometryPurpose::VegetationWind,again,error),"An empty LOD configuration was accepted");
        invalid.ratios={.6f,.3f,.1f};
        check(!VansModelLodBuilder::Build(database,sources,invalid,
            VansModelLodBuildMode::Publish,VansModelLodGeometryPurpose::VegetationWind,again,error),"LOD levels exceeded the runtime capacity");
        VansPlantTypeAsset plant;plant.name="Tree";plant.category=VansPlantCategory::Tree;
        VansPlantVariant variant;variant.id="grid";variant.geometry=VansPlantGeometry::Mesh;variant.weight=1;
        variant.parts={{"surface",VansPlantPartKind::Surface,model,0,material}};
        variant.lodSettings=DefaultPlantModelLodSettings(VansPlantCategory::Tree);variant.shadowProxy=inspected.variants[0].shadowProxy;variant.giProxy=inspected.variants[0].giProxy;variant.lod=inspected.variants[0].lod;variant.billboard=inspected.variants[0].billboard;
        plant.variants={variant};plant.render.lodDistances={50,200};
        VansSerializedValue encoded;VansPlantTypeAsset decoded;
        check(VansPlantTypeAssetCodec::Encode(plant,encoded,error) && VansPlantTypeAssetCodec::Decode(encoded,decoded,error),error);
        const auto dependencies = decoded.Dependencies();
        check(decoded.render.lodDistances == plant.render.lodDistances &&
            dependencies == plant.Dependencies(), "LOD references or shared distance policy changed on round trip");
        const auto hasDependency = [&](VansAssetGuid guid) {
            return !guid.IsValid() || std::binary_search(dependencies.begin(), dependencies.end(), guid);
        };
        const auto& billboard = *variant.billboard;
        check(hasDependency(model) && hasDependency(material) &&
            hasDependency(billboard.model) && hasDependency(billboard.material) &&
            hasDependency(billboard.visibilityPositive) && hasDependency(billboard.visibilityNegative),
            "Missing a base or billboard asset dependency");
        for (const auto* lod : {&variant.lod, &variant.shadowProxy, &variant.giProxy})
            for (const auto& level : lod->levels)
                for (const auto& part : level.parts)
                    check(hasDependency(part.model) && hasDependency(part.material),
                        "Missing a rendered LOD or proxy dependency");
        // 256 个生成 cell、两个树种，只能产生两个树种渲染组；实例数保持不变。
        using Collection=VansGraphics::VansVegetationCollection;
        Collection::CellSources cells;auto shared=std::make_shared<VansPlantTypeAsset>(plant);
        for(int cell=0;cell<256;++cell)for(const auto* species:{"pine","oak"}){
            auto data=std::make_shared<VansPcgBatchSource>();data->plant=shared;
            data->key={"region","layer",species,cell,0};data->points.Reset(std::vector<VansPcgPoint>(10));
            cells.emplace(data->key,std::move(data));
        }
        const auto groups=Collection::GroupTreeBatches(cells);
        check(groups.size()==2,"Tree draw groups still split by PCG cells");
        for(const auto& group:groups)check(group.second->points.size()==2560,"Cross-cell batching dropped instances");
        cells.erase(cells.begin());const auto updated=Collection::GroupTreeBatches(cells);
        size_t total=0;for(const auto& group:updated)total+=group.second->points.size();
        check(updated.size()==2 && total==5110,"Partial cell replacement lost untouched tree instances");
        // Runtime selection is pure view math: it must choose a level with
        // hysteresis and must not depend on asset generation or RT state.
        const glm::mat4 view = glm::mat4(1.0f);
        const glm::mat4 projection = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
        const auto bounds = VansGraphics::MakeRenderBoundsFromLocalAABB(
            glm::vec3(-0.5f), glm::vec3(0.5f),
            glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -10.0f)));
        VansGraphics::VansLodSelectionInput selection;
        selection.bounds = bounds; selection.view = view; selection.projection = projection;
        selection.viewportSize = glm::vec2(1920.0f, 1080.0f); selection.pixelErrorBudget = 10.0f;
        selection.levels = {{0.02f, true}, {0.08f, true}, {0.20f, true}};
        const auto medium = VansGraphics::SelectLod(selection);
        check(medium.valid && medium.level == 1 && std::isfinite(medium.projectedErrorPixels),
            "Screen-error LOD selection chose an unexpected level " + std::to_string(medium.level) +
            " error=" + std::to_string(medium.projectedErrorPixels) +
            " height=" + std::to_string(medium.screenHeight));
        selection.mode = VansGraphics::VansLodSelectionMode::ScreenRelativeHeight;
        // The projected height at z=-10 is about 0.09 of the viewport, so
        // the final level must use a threshold above that value to be selected.
        selection.levels = {{0.5f, true}, {0.2f, true}, {0.1f, true}};
        const auto far = VansGraphics::SelectLod(selection);
        check(far.valid && far.level == 2, "Screen-height LOD selection chose an unexpected level " +
            std::to_string(far.level) + " height=" + std::to_string(far.screenHeight));
        selection.previousLevel = 2; selection.hysteresis = 0.1f;
        const auto stable = VansGraphics::SelectLod(selection);
        check(stable.level == 2, "LOD hysteresis did not preserve the previous level");
        selection.previousLevel = 1;
        const auto held = VansGraphics::SelectLod(selection);
        check(held.level == 1, "LOD hysteresis did not hold the finer level near a transition");
        // 投影非有限时，屏幕误差模式继续保守选择最精细层。
        auto nonFiniteSelection = selection; nonFiniteSelection.mode = VansGraphics::VansLodSelectionMode::AutoScreenError;
        nonFiniteSelection.previousLevel = -1; nonFiniteSelection.view[2][2] = std::numeric_limits<float>::max();
        const auto invalidResult = VansGraphics::SelectLod(nonFiniteSelection);
        check(invalidResult.valid && invalidResult.level == 0,
            "Non-finite projected bounds did not retain finest screen-error LOD");
        VansSerializedValue lodEntity = VansSerializedValue::Object({
            {"id", VansSerializedValue::String(VansAssetGuid::New().ToString())},
            {"name", VansSerializedValue::String("LODEntity")},
            {"components", VansSerializedValue::Array({
                VansSerializedValue::Object({
                    {"id", VansSerializedValue::String(VansAssetGuid::New().ToString())},
                    {"type", VansSerializedValue::String("LODGroup")},
                    {"data", VansSerializedValue::Object({
                        {"mode", VansSerializedValue::String("screenRelativeHeight")},
                        {"levels", VansSerializedValue::Array({VansSerializedValue::Object({
                            {"meshes", VansSerializedValue::Array({VansSerializedValue::String(VansAssetGuid::New().ToString())})},
                            {"errors", VansSerializedValue::Array({VansSerializedValue::Float(0.25)})},
                            {"screenHeight", VansSerializedValue::Float(0.2)}
                        })})}
                    })}
                })
            })}
        });
        VansSceneContentBuildPlan lodPlan;
        std::string lodPlanError;
        check(VansSceneRuntimeProjection::BuildRuntimeSceneEntityPlan(
            VansSerializedValue::Array({lodEntity}),
            [](VansAssetGuid) { return std::optional<VansAssetRecord>{}; },
            lodPlan, lodPlanError),
            "LODGroup scene projection failed: " + lodPlanError);
        check(lodPlan.objects.objects.size() == 1 && lodPlan.objects.objects[0].lodGroup.has_value() &&
            lodPlan.objects.objects[0].lodGroup->levels.size() == 1,
            "LODGroup component was not persisted into the runtime build plan");
        std::cout<<"[ModelLOD] PASS: reduction, GLB UV/scale, cache reuse/repair/invalidation, references, shared distances, selection+hysteresis, 512 cells -> 2 tree groups\n";
        return true;
    } catch(const std::exception& exception){std::cerr<<"[ModelLOD] "<<exception.what()<<'\n';return false;}
}
