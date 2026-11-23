#include "../VansEditorWidgets.h"
#include "VansPcgWindow.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../../EngineAPILayer/Public/IPcgEditorAPI.h"
#include "imgui.h"
#include <algorithm>
#include <limits>
#include <vector>
#include <unordered_set>

namespace VansGraphics
{
namespace
{
using namespace Vans::EditorAPI;
bool TextField(const char* label,std::string& value,const char* caption=nullptr)
{
    std::vector<char> buffer(std::max<size_t>(1024,value.size()+256),0);
    std::copy(value.begin(),value.end(),buffer.begin());
    if (!VansEditorWidgets::PropertyRow(caption?caption:label,[&] {return ImGui::InputText(label,buffer.data(),buffer.size());})) return false;
    value=buffer.data();return true;
}
void AssetField(IAssetEditorAPI& assetAPI,const char* label,std::string& guid,AssetType type,const char* caption=nullptr)
{
	const auto selected=guid.empty()?AssetGuidResolution{}:assetAPI.ResolveAssetGuid(guid);
    const std::string name=guid.empty()?"Unassigned":selected.found?selected.asset.name:guid;
    if (VansEditorWidgets::VansPropertyCombo combo{label,name.c_str(),0,caption}) {
        if (ImGui::Selectable("Unassigned",guid.empty())) guid.clear();
        for (const auto& asset : assetAPI.QueryAssets({type})) {
            ImGui::PushID(asset.guid.c_str());
            if (ImGui::Selectable(asset.name.c_str(),asset.guid==guid)) guid=asset.guid;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",asset.relativePath.c_str());
            ImGui::PopID();
        }
    }
}
void Number(const char* label,float& value,const char* caption=nullptr) {VansGraphics::VansEditorWidgets::PropertyRow(caption?caption:label, [&] { return ImGui::DragFloat(label,&value,.01f,0,0,"%.3f"); });}
void Unsigned(const char* label,uint32_t& value,const char* caption=nullptr) {VansGraphics::VansEditorWidgets::PropertyRow(caption?caption:label, [&] { return ImGui::InputScalar(label,ImGuiDataType_U32,&value); });}
void Budget(const char* label,uint64_t& value,const char* caption=nullptr) {VansGraphics::VansEditorWidgets::PropertyRow(caption?caption:label, [&] { return ImGui::InputScalar(label,ImGuiDataType_U64,&value); });}
void ConfigurationFields(std::vector<PcgConfigurationField>& fields,bool densitySource,PcgPlantConfiguration* plant=nullptr,
    uint32_t firstOrder=0,uint32_t lastOrder=(std::numeric_limits<uint32_t>::max)())
{
    std::vector<PcgConfigurationField*> ordered;
    ordered.reserve(fields.size());
    for(auto& field:fields) if(field.editorOrder>=firstOrder && field.editorOrder<=lastOrder &&
        (field.visibility!=PcgConfigurationFieldVisibility::DensitySourceOnly || densitySource))
        ordered.push_back(&field);
    std::stable_sort(ordered.begin(),ordered.end(),[](const auto* a,const auto* b){return a->editorOrder<b->editorOrder;});
    for(auto* field:ordered) {
        const char* caption=field->caption.empty()?field->label.c_str():field->caption.c_str();
        const float minimum=field->editorConstrained && field->hasMinimum?field->minimum:0;
        const float maximum=field->editorConstrained && field->hasMaximum?field->maximum:0;
        switch(field->kind) {
        case PcgConfigurationFieldKind::Float:
            if(field->values.size()==1) VansGraphics::VansEditorWidgets::PropertyRow(caption, [&] { return ImGui::DragFloat(field->label.c_str(),field->values.data(),field->editorSpeed,minimum,maximum,"%.3f"); });
            break;
        case PcgConfigurationFieldKind::Unsigned:Unsigned(field->label.c_str(),field->unsignedValue,caption);break;
        case PcgConfigurationFieldKind::Boolean:VansEditorWidgets::BooleanProperty(field->label.c_str(),caption,&field->boolValue);break;
        case PcgConfigurationFieldKind::Float2:
            if(field->values.size()==2) VansGraphics::VansEditorWidgets::PropertyRow(caption, [&] { return ImGui::DragFloat2(field->label.c_str(),field->values.data(),field->editorSpeed,minimum,maximum); });
            break;
        case PcgConfigurationFieldKind::Float3:
            if(field->values.size()==3) VansGraphics::VansEditorWidgets::PropertyRow(caption, [&] { return ImGui::DragFloat3(field->label.c_str(),field->values.data(),field->editorSpeed,minimum,maximum); });
            break;
        case PcgConfigurationFieldKind::FloatList:
            if(plant) ImGui::TextWrapped(u8"LOD0：动画网格 · LOD1：静态网格 · LOD2：PBR Billboard");
            for(size_t level=0;level<field->values.size();++level) {
                ImGui::PushID(static_cast<int>(level));
                const std::string indexedCaption=std::string(caption)+" "+std::to_string(level+1);
                VansGraphics::VansEditorWidgets::PropertyRow(indexedCaption.c_str(), [&] { return ImGui::DragFloat(field->label.c_str(),&field->values[level],field->editorSpeed,minimum,maximum); });
                ImGui::PopID();
            }
            break;
        }
    }
}
}
void VansPcgWindow::ShowLayerActions(Vans::EditorAPI::IPcgEditorAPI& api,
	Vans::EditorAPI::IAssetEditorAPI& assetAPI,
    const Vans::EditorAPI::PcgEditorSnapshot& snapshot,int category)
{
    using namespace Vans::EditorAPI;
    const auto selected=api.GetPcgBrushSnapshot().target;
    const auto beginCreate=[&](bool copy) {
        m_CreateDraft={};m_CreateDraft.tree=category==1;
        m_CreateDraft.recipeGuid=selected.recipeGuid.empty()?snapshot.sceneRecipeGuid:selected.recipeGuid;
        m_CreateDraft.regionId=selected.regionId;
        if (copy) m_CreateDraft.copyFrom=selected;
        ImGui::OpenPopup("Create plant layer");
    };
    if (VansEditorWidgets::HistoryButton("New plant layer",u8"新建图层")) beginCreate(false);
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"复制图层").x+ImGui::GetStyle().FramePadding.x*2);ImGui::BeginDisabled(selected.layerId.empty());
    if (VansEditorWidgets::HistoryButton("Copy selected layer",u8"复制图层")) beginCreate(true);
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"删除图层").x+ImGui::GetStyle().FramePadding.x*2);
    if (VansEditorWidgets::HistoryButton("Remove layer",u8"删除图层")) {m_Message=api.RemovePcgLayer(selected).message;m_ConfigurationTarget={};}
    ImGui::EndDisabled();
    if (!selected.recipeGuid.empty() && selected.recipeGuid!=snapshot.sceneRecipeGuid &&
        VansEditorWidgets::HistoryButton("Use this recipe in the current scene",u8"将此配置用于当前场景"))
        m_Message=api.BindPcgRecipeToScene(selected.recipeGuid).message;
    VansEditorWidgets::PrepareCompactPopup(true);
    if (ImGui::BeginPopupModal("Create plant layer",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
        auto& d=m_CreateDraft;
        ImGui::TextUnformatted(d.tree?"Trees":"Grass");
        TextField("Plant / layer name",d.name,u8"图层名称");
        const auto oldRecipe=d.recipeGuid;
		AssetField(assetAPI,"Recipe (unassigned creates a new one)",d.recipeGuid,AssetType::VegetationConfig,u8"分布配置");
        ImGui::TextDisabled(u8"不选择配置时，将新建独立配置资源。");
        if (oldRecipe!=d.recipeGuid) d.regionId.clear();
        if (d.recipeGuid.empty()) TextField("New recipe name",d.recipeName,u8"新配置名称");
        const auto region=std::find_if(snapshot.layers.begin(),snapshot.layers.end(),[&](const auto& layer){
            return layer.recipeGuid==d.recipeGuid && layer.regionId==d.regionId;
        });
        if (VansEditorWidgets::VansPropertyCombo combo{"Region",region==snapshot.layers.end()?"Create a region":region->regionName.c_str(),0,u8"区域"}) {
            if (ImGui::Selectable("Create a region",d.regionId.empty())) d.regionId.clear();
            std::unordered_set<std::string> shown;
            for (const auto& layer:snapshot.layers) {
                if (layer.recipeGuid!=d.recipeGuid || !shown.insert(layer.regionId).second) continue;
                ImGui::PushID(layer.regionId.c_str());
                if (ImGui::Selectable(layer.regionName.c_str(),d.regionId==layer.regionId)) d.regionId=layer.regionId;
                ImGui::PopID();
            }
        }
        if (d.regionId.empty()) {
            TextField("Region name",d.regionName,u8"区域名称");
            VansGraphics::VansEditorWidgets::PropertyRow(u8"世界最小 XZ", [&] { return ImGui::InputFloat2("World XZ minimum",d.boundsMin.data()); });
            VansGraphics::VansEditorWidgets::PropertyRow(u8"世界最大 XZ", [&] { return ImGui::InputFloat2("World XZ maximum",d.boundsMax.data()); });
            Number("Cell size (m)",d.cellSize,u8"单元尺寸 (m)");
        }
        if (d.copyFrom.layerId.empty()) {
            Unsigned("Mask width",d.maskWidth,u8"Mask 宽度");Unsigned("Mask height",d.maskHeight,u8"Mask 高度");
            ImGui::TextWrapped(u8"创建空植物、黑色 16-bit Mask 与零密度配置。请先设置表面、模型、材质与密度，再启用图层。");
        } else ImGui::TextWrapped(u8"将植物与 Mask 像素复制为独立资源。复制前需移除实例覆盖。");
        if (VansEditorWidgets::HistoryButton("Create assets",u8"创建资源")) {
            const auto created=api.CreatePcgLayer(d);m_Message=created.message;
            if (created.success) {m_ConfigurationTarget={};ImGui::CloseCurrentPopup();}
        }
        VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"取消").x+ImGui::GetStyle().FramePadding.x*2);if (VansEditorWidgets::HistoryButton("Cancel",u8"取消")) ImGui::CloseCurrentPopup();
        if (!m_Message.empty()) ImGui::TextWrapped("%s",m_Message.c_str());
        ImGui::EndPopup();
    }
}
void VansPcgWindow::ShowConfiguration(Vans::EditorAPI::IPcgEditorAPI& api,
	Vans::EditorAPI::IAssetEditorAPI& assetAPI,const Vans::EditorAPI::PcgLayerSnapshot& layer)
{
    using namespace Vans::EditorAPI;
    const PcgBrushTarget target{layer.recipeGuid,layer.regionId,layer.layerId,{}};
    const auto reload=[&]() {
        m_ConfigurationTarget=target;
        m_LayerDraft=api.GetPcgLayerConfiguration(target);
        m_PlantDraft=api.GetPcgPlantConfiguration(m_LayerDraft.plantGuid);
    };
    if (!(m_ConfigurationTarget==target)) reload();
    const auto report=[&](const PcgEditorOperationResult& result) {m_Message=result.message;return result.success;};
    const auto history=[&](const std::string& guid,bool undo,bool redo) {
        ImGui::PushID(guid.c_str());
        ImGui::BeginDisabled(!undo);
        if (VansEditorWidgets::HistoryButton("Undo configuration",u8"撤销配置")) {report(api.EditPcgConfiguration(guid,PcgConfigurationAction::Undo));reload();}
        ImGui::EndDisabled();ImGui::SameLine();
        ImGui::BeginDisabled(!redo);
        if (VansEditorWidgets::HistoryButton("Redo configuration",u8"重做配置")) {report(api.EditPcgConfiguration(guid,PcgConfigurationAction::Redo));reload();}
        ImGui::EndDisabled();
        ImGui::PopID();
    };
    if (VansEditorWidgets::HistoryButton("Reload configuration drafts",u8"重载配置草稿")) reload();
    if (VansEditorWidgets::SectionHeader("Distribution configuration",u8"分布配置")) {
        auto& d=m_LayerDraft;
        if (!d.available) ImGui::TextWrapped("%s",d.message.c_str());
        else {
            TextField("Layer name",d.name,u8"图层名称");
            VansEditorWidgets::BooleanProperty("Enabled",u8"启用图层",&d.enabled);VansEditorWidgets::BooleanProperty("Locked",u8"锁定图层",&d.locked);
			AssetField(assetAPI,"Plant asset",d.plantGuid,AssetType::PlantType,u8"植物资源");
            if (layer.tree) {
                int source=static_cast<int>(d.source);
                if (VansEditorWidgets::PropertyRow(u8"分布模式", [&] {return ImGui::Combo("Distribution mode",&source,"Density\0Target count\0Fixed instances\0");})) d.source=static_cast<PcgSourceMode>(source);
                if (d.source==PcgSourceMode::Count) Unsigned("Target trees",d.treeTargetCount,u8"目标树木数");
            } else {
                int source=d.source==PcgSourceMode::Fixed?1:0;
                if (VansEditorWidgets::PropertyRow(u8"分布模式", [&] {return ImGui::Combo("Distribution mode",&source,"Density\0Fixed instances\0");}))
                    d.source=source==1?PcgSourceMode::Fixed:PcgSourceMode::Density;
            }
            if(d.source==PcgSourceMode::Fixed) {
                int filter=static_cast<int>(d.fixedFilter);
                if(VansEditorWidgets::PropertyRow(u8"固定放置过滤", [&] {return ImGui::Combo("Fixed placement filter",&filter,"Painted coverage\0Hard exclusions only\0");}))d.fixedFilter=static_cast<PcgFixedFilter>(filter);
            }
            ConfigurationFields(d.placementFields,d.source==PcgSourceMode::Density,nullptr,0,0);
            Unsigned("Layer seed",d.seed,u8"图层种子");
            ConfigurationFields(d.placementFields,d.source==PcgSourceMode::Density,nullptr,1);
            if (ImGui::TreeNode("Generation safety budgets","%s",u8"生成数量限制")) {
                Budget("Candidate limit",d.maxCandidates,u8"候选数量上限");Budget("Instance limit",d.maxInstances,u8"实例数量上限");
                ImGui::TextWrapped(u8"超出数量上限时报告错误，不会稀疏化或补充分布。");
                ImGui::TreePop();
            }
            if (ImGui::TreeNode("Region and surface","%s",u8"区域与表面")) {
                TextField("Region name",d.regionName,u8"区域名称");VansEditorWidgets::BooleanProperty("Region enabled",u8"启用区域",&d.regionEnabled);
                VansGraphics::VansEditorWidgets::PropertyRow(u8"区域最小 XZ", [&] { return ImGui::DragFloat2("Region minimum XZ",d.boundsMin.data(),.1f); });VansGraphics::VansEditorWidgets::PropertyRow(u8"区域最大 XZ", [&] { return ImGui::DragFloat2("Region maximum XZ",d.boundsMax.data(),.1f); });
                Number("Cell size (m)",d.cellSize,u8"单元尺寸 (m)");Unsigned("Region seed",d.regionSeed,u8"区域种子");
                int surface=static_cast<int>(d.surface);
                if (VansEditorWidgets::PropertyRow(u8"表面", [&] {return ImGui::Combo("Surface",&surface,"Unassigned\0Plane\0Terrain\0");})) {
                    d.surface=static_cast<PcgSurfaceKind>(surface);
                    if (d.surface!=PcgSurfaceKind::Terrain) d.terrainGuid.clear();
                }
                if (d.surface==PcgSurfaceKind::Plane) Number("Plane height",d.planeHeight,u8"平面高度");
				if (d.surface==PcgSurfaceKind::Terrain) AssetField(assetAPI,"Terrain asset",d.terrainGuid,AssetType::Terrain,u8"地形资源");
                ImGui::TextWrapped(u8"区域设置影响该区域中的全部图层。");
                ImGui::TreePop();
            }
            if (VansEditorWidgets::HistoryButton("Apply distribution",u8"应用分布")) if (report(api.ApplyPcgLayerConfiguration(target,d))) reload();
            VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"保存分布").x+ImGui::GetStyle().FramePadding.x*2);
            if (VansEditorWidgets::HistoryButton("Save distribution",u8"保存分布")) if (report(api.ApplyPcgLayerConfiguration(target,d))) {
                report(api.EditPcgConfiguration(target.recipeGuid,PcgConfigurationAction::Save));reload();
            }
            history(target.recipeGuid,d.canUndo,d.canRedo);
        }
    }
    if (VansEditorWidgets::SectionHeader("Models and materials",u8"模型与材质")) {
        auto& p=m_PlantDraft;
        if (!p.available) ImGui::TextWrapped("%s",p.message.c_str());
        else {
            TextField("Plant name",p.name,u8"植物名称");
            ImGui::TextWrapped(u8"此植物资源可由多个独立分布图层引用。");
            if (VansEditorWidgets::HistoryButton("Add model variant",u8"添加模型变体")) {p.variants.emplace_back();p.variants.back().lodRatios=p.defaultLodRatios;}
            for (size_t index=0;index<p.variants.size();) {
                ImGui::PushID(static_cast<int>(index));auto& variant=p.variants[index];
                bool remove=false;
                const std::string title=variant.name.empty()?"Unnamed variant":variant.name;
                if (ImGui::TreeNode("Variant","%s",title.c_str())) {
                    TextField("Variant name",variant.name,u8"变体名称");
                    int geometry=static_cast<int>(variant.geometry);
                    if (VansEditorWidgets::PropertyRow(u8"几何类型", [&] {return ImGui::Combo("Geometry",&geometry,p.tree?"Unassigned\0Mesh\0":"Unassigned\0Mesh\0Procedural blade\0");})) {
                        variant.geometry=static_cast<PcgGeometry>(geometry);
                        if (variant.geometry!=PcgGeometry::Mesh) for (auto& part : variant.parts) {
                            part.mesh.clear();part.submesh=-1;
                        }
                    }
                    Number("Selection weight",variant.weight,u8"选择权重");Number("Footprint radius (m)",variant.footprintRadius,u8"占地半径 (m)");
                    Number("Culling radius (m)",variant.cullingRadius,u8"剔除半径 (m)");
                    if (variant.geometry==PcgGeometry::ProceduralBlade) Number("Blade width (m)",variant.bladeWidth,u8"草叶宽度 (m)");
                    VansGraphics::VansEditorWidgets::PropertyRow(u8"模型偏移", [&] { return VansEditorWidgets::VectorProperty("Model offset",variant.offset.data(),3,.01f); });
                    VansGraphics::VansEditorWidgets::PropertyRow(u8"模型缩放", [&] { return VansEditorWidgets::VectorProperty("Model scale",variant.scale.data(),3,.01f); });
                    VansGraphics::VansEditorWidgets::PropertyRow(u8"模型旋转 XYZW", [&] { return VansEditorWidgets::VectorProperty("Model rotation XYZW",variant.rotation.data(),4,.01f); });
                    bool collisionEnabled=variant.collision.has_value();
                    if(VansEditorWidgets::BooleanProperty("Static collision prototype",u8"静态碰撞原型",&collisionEnabled)) {
                        if(collisionEnabled) variant.collision.emplace(); else variant.collision.reset();
                    }
                    if(variant.collision) {
                        AssetField(assetAPI,"Collision model",variant.collision->mesh,AssetType::Model,u8"碰撞模型");
                        TextField("Collision layer",variant.collision->layer,u8"碰撞层");
                        ImGui::TextWrapped(u8"碰撞模型使用点的局部坐标，在加载场景时应用。");
                    }
                    if (VansEditorWidgets::HistoryButton("Add material part",u8"添加材质部件")) variant.parts.emplace_back();
                    for (size_t partIndex=0;partIndex<variant.parts.size();) {
                        ImGui::PushID(static_cast<int>(partIndex));auto& part=variant.parts[partIndex];
                        bool removePart=false;
                        if (ImGui::TreeNode("Part",u8"部件 %zu",partIndex+1)) {
                            int kind=static_cast<int>(part.kind);
                            if (VansEditorWidgets::PropertyRow(u8"部件类型", [&] {return ImGui::Combo("Part kind",&kind,"Surface\0Trunk\0Leaves\0");})) part.kind=static_cast<PcgPartKind>(kind);
                            if (variant.geometry==PcgGeometry::Mesh) {
								AssetField(assetAPI,"Model",part.mesh,AssetType::Model,u8"模型");
                                VansGraphics::VansEditorWidgets::PropertyRow(u8"子网格 (-1 = 全部)", [&] { return ImGui::InputInt("Submesh (-1 = all)",&part.submesh); });
                            }
							AssetField(assetAPI,"Material",part.material,AssetType::Material,u8"材质");
                            removePart=VansEditorWidgets::HistoryButton("Remove part",u8"删除部件");
                            ImGui::TreePop();
                        }
                        ImGui::PopID();
                        if (removePart) variant.parts.erase(variant.parts.begin()+partIndex);else ++partIndex;
                    }
                    if(variant.geometry==PcgGeometry::Mesh && ImGui::TreeNode("Automatic mesh LOD","%s",u8"自动网格 LOD")) {
                        for(size_t level=0;level<variant.lodRatios.size();++level) {
                            ImGui::PushID(static_cast<int>(level));
                            VansGraphics::VansEditorWidgets::PropertyRow(u8"三角形保留比例", [&] { return ImGui::DragFloat("Triangle ratio",&variant.lodRatios[level],.01f,.01f,.99f); });
                            ImGui::PopID();
                        }
                        Number("Maximum simplification error",variant.lodMaximumError,u8"最大简化误差");
                        ImGui::TextUnformatted(variant.lodBuildKey.empty()?u8"尚未构建；保存植物资源时自动构建 LOD。":u8"此植物资源已引用构建完成的模型 LOD。");
                        for(size_t level=0;level<variant.lodLevels.size();++level){unsigned triangles=0;for(const auto& part:variant.lodLevels[level].parts)triangles+=part.triangleCount;
                            ImGui::Text("LOD %zu: %u triangles",level+1,triangles);}
                        ImGui::TreePop();
                    }
                    remove=VansEditorWidgets::HistoryButton("Remove model variant",u8"删除变体");ImGui::TreePop();
                }
                ImGui::PopID();
                if (remove) p.variants.erase(p.variants.begin()+index);else ++index;
            }
            if (!p.tree && ImGui::TreeNode("Grass geometry and wind","%s",u8"草叶几何与风")) {
                ConfigurationFields(p.grassFields,false);
                ImGui::TreePop();
            }
            if (ImGui::TreeNode("Render settings","%s",u8"渲染设置")) {
                ConfigurationFields(p.renderFields,false,p.tree?&p:nullptr);
                if(p.tree) ImGui::TextWrapped(u8"全部树木变体共用；远距使用已构建的 LOD2 Billboard。");
                ImGui::TreePop();
            }
            if (VansEditorWidgets::HistoryButton("Apply plant",u8"应用植被")) if (report(api.ApplyPcgPlantConfiguration(p))) reload();
            VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"保存植被").x+ImGui::GetStyle().FramePadding.x*2);
            if (VansEditorWidgets::HistoryButton("Save plant",u8"保存植被")) if (report(api.ApplyPcgPlantConfiguration(p))) {
                report(api.EditPcgConfiguration(p.guid,PcgConfigurationAction::Save));reload();
            }
            if(VansEditorWidgets::HistoryButton("Build model LODs",u8"构建模型 LOD")) if(report(api.ApplyPcgPlantConfiguration(p))) {
                report(api.BuildPcgPlantLods(p.guid));reload();
            }
            history(p.guid,p.canUndo,p.canRedo);
        }
    }
}
}
