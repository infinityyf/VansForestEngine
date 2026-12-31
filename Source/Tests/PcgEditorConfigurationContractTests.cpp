#include "PcgTileFixture.h"
#include "../EngineCore/AssetCore/VansBuiltInAssetCatalog.h"
#include "../EngineCore/AssetCore/VansMaterialAuthoringAsset.h"
#include "../EngineCore/SceneCore/Storage/VansVegetationConfigStorage.h"
#include "PcgAssetContractTests.h"
#include "../EngineCore/EngineAPILayer/Private/EngineAPIImpl.h"
#include "../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../EngineCore/AuthoringCore/VansAssetDocumentRegistry.h"
#include "../EngineCore/AuthoringCore/VansAssetDocumentEditService.h"
#include "../EngineCore/AuthoringCore/VansAuthoringAssetCreationService.h"
#include "../EngineCore/AuthoringCore/Pcg/VansPcgSplineAuthoringSession.h"
#include "../EngineCore/AuthoringCore/Pcg/VansPcgTerrainPreviewScheduler.h"
#include "../EngineCore/PcgCore/Serialization/VansPlantTypeAssetCodec.h"
#include "../EngineCore/PcgCore/Serialization/VansPcgSplineAssetCodec.h"
#include "../EngineCore/PcgCore/VansPcgMaskAsset.h"
#include "../EngineCore/PcgCore/Storage/VansPcgMaskAssetStorage.h"
#include "../EngineCore/TerrainCore/VansTerrainAsset.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/EditorCore/VansSceneEditService.h"
#include "../EngineCore/EditorCore/VansEditorAssetSaveService.h"
#include "../EngineCore/EditorCore/VansEditorWindow.h"
#include "../EngineCore/EditorCore/VansEditorConfiguration.h"
#include "../EngineCore/EditorCore/VansEditorTheme.h"
#include "../EngineCore/EditorCore/Windows/VansPcgWindow.h"
#include "imgui_internal.h"
#include "../EngineCore/SceneCore/Serialization/VansVegetationConfigCodec.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/AssetCore/Storage/VansJsonFileStorage.h"
#include "../EngineCore/AssetCore/Storage/VansAssetMetaStorage.h"
#include "../EngineCore/AssetCore/Storage/VansFileStorage.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

namespace
{
bool CheckPcgWorkbenchPresentation(Vans::EditorAPI::EngineAPIImpl& api,float scale,const Vans::EditorAPI::PcgBrushTarget& maskTarget,const std::string& variantFixtureGuid)
{
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    const auto original=api.GetPcgSplineSnapshot();
    const auto brushBefore=api.GetPcgBrushSnapshot();
    const auto previous=ImGui::GetCurrentContext();
    const bool openBefore=VansEditorWindow::IsWindowOpen(VansEditorWindowId::Pcg);
    const auto cleanup=[&](ImGuiContext* context) {
        *VansEditorWindow::WindowOpenState(VansEditorWindowId::Pcg)=openBefore;
        api.SelectPcgSpline(original->selectedSpline,original->selectedPoint,original->toolEnabled);
        api.SelectPcgBrushTarget(brushBefore.target,brushBefore.enabled);
        ImGui::DestroyContext(context);ImGui::SetCurrentContext(previous);
    };
    std::unique_ptr<ImGuiContext,decltype(cleanup)> context(ImGui::CreateContext(),cleanup);
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize=ImVec2(2560,1440);io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard|ImGuiConfigFlags_DockingEnable;
    VansEditorConfiguration configuration;std::string error;
    if (!VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(),configuration,error)) return false;
    VansEditorTheme::Apply(configuration,scale);
    VansPcgWindow pcg;VansBaseWindowComponent& window=pcg;
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::Pcg)=false;
    const auto frame=[&](ImGuiID activate=0) {
        ImGui::NewFrame();
        const auto dock=ImHashStr("PCGExistingLayoutContract");
        if(!ImGui::DockBuilderGetNode(dock)) {
            ImGui::DockBuilderAddNode(dock,ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dock,io.DisplaySize);
            ImGuiID center=dock;
            const auto right=ImGui::DockBuilderSplitNode(center,ImGuiDir_Right,.25f,nullptr,&center);
            const auto left=ImGui::DockBuilderSplitNode(center,ImGuiDir_Left,.2f,nullptr,&center);
            const auto bottom=ImGui::DockBuilderSplitNode(center,ImGuiDir_Down,.25f,nullptr,&center);
            ImGui::DockBuilderDockWindow("Inspector",right);ImGui::DockBuilderDockWindow("PCG",left);
            ImGui::DockBuilderDockWindow("Project",bottom);ImGui::DockBuilderDockWindow("Scene",center);
            ImGui::DockBuilderFinish(dock);
        }
        ImGui::DockSpaceOverViewport(dock);
        for(const char* anchor:{"Project","Inspector","Scene"}) {ImGui::Begin(anchor);ImGui::End();}
        if(activate) {
            GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=activate;
            GImGui->NavActivateFlags=ImGuiActivateFlags_PreferInput;
        }
        window.ShowWindow(api);
        ImGui::Render();
    };
    frame();frame();
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::Pcg)=true;
    frame();frame();frame();
    auto* properties=ImGui::FindWindowByName("PCG Properties");
    auto* workbench=ImGui::FindWindowByName("PCG Workbench");
    if(!properties || !workbench || !properties->DockTabIsVisible || !workbench->DockTabIsVisible ||
        properties->DockId!=ImGui::FindWindowByName("Inspector")->DockId ||
        workbench->DockId!=ImGui::FindWindowByName("Project")->DockId) {
        std::cerr<<"[PcgPresentation] First open did not reveal both companion dock tabs\n";return false;
    }
    auto* navigation=ImGui::FindWindowByName("PCG");
    auto* tabs=GImGui->TabBars.GetByKey(navigation->GetID("PlantCategories"));
    if(!tabs) return false;
    ImGuiID roadTab=0;
    for(auto& tab:tabs->Tabs) if(std::string(ImGui::TabBarGetTabName(tabs,&tab))=="Roads") roadTab=tab.ID;
    if(!roadTab) return false;
    tabs->NextSelectedTabId=roadTab;
    frame();
    const auto& spline=original->splines.front();
    if(!api.SelectPcgSpline(spline.id,spline.points.front().id,false).success) return false;
    frame();frame();
    const ImGuiID seed=ImHashStr("SplineEditor",0,roadTab);
    auto* table=GImGui->Tables.GetByKey(ImHashStr("##pcg-control-points",0,seed));
    if(!properties || !properties->Active || !workbench || !workbench->Active || !table || table->ColumnsCount!=7) return false;
    if(table->CurrentRow!=static_cast<int>(spline.points.size())) return false; // one header row
    const ImVec2 pointHit(table->Columns[0].MinX+40,(table->RowPosY1+table->RowPosY2)*.5f);
    io.AddMousePosEvent(pointHit.x,pointHit.y);frame();
    io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();frame();
    const auto selected=api.GetPcgSplineSnapshot();
    if(selected->selectedPoint!=spline.points.back().id || selected->dirty || selected->documentState!=original->documentState) return false;
    // The field is submitted using its old tab/table identity, even though its window changed.
    const ImGuiID nameId=ImHashStr("Name",0,seed);
    frame(nameId);
    const auto* text=ImGui::GetInputTextState(nameId);
    if(!text || std::string(text->TextA.Data)!=spline.name) return false;
    io.AddKeyEvent(ImGuiKey_Escape,true);frame();io.AddKeyEvent(ImGuiKey_Escape,false);frame();
    const auto check=[&](bool condition,const char* message) {
        if(!condition) std::cerr<<"[PcgPresentation] "<<message<<'\n';
        return condition;
    };
    const auto& point=spline.points.back();
    const ImGuiID pointSeed=ImHashStr(point.id.c_str(),0,seed);
    const ImGuiID positionSeed=ImHashStr("Position (m)",0,pointSeed);
    const int axis=0;
    const ImGuiID axisId=ImHashData(&axis,sizeof(axis),positionSeed);
    const ImGuiID widthId=ImHashStr("Total width (m)",0,pointSeed);
    const auto enter=[&](ImGuiID id,const char* value,bool cancel=false) {
        frame(id);
        if(!check(ImGui::GetInputTextState(id)!=nullptr,"Moved scalar lost its original ID")) return false;
        io.AddInputCharactersUTF8(value);frame();
        io.AddKeyEvent(cancel?ImGuiKey_Escape:ImGuiKey_Enter,true);frame();
        io.AddKeyEvent(cancel?ImGuiKey_Escape:ImGuiKey_Enter,false);frame();frame();
        return true;
    };
    const auto undo=[&] {
        PcgSplineCommandRequest request;request.command=PcgSplineCommand::Undo;
        api.ExecutePcgSplineCommand(request);frame();frame();
        const auto state=api.GetPcgSplineSnapshot();
        return check(!state->dirty && !state->canUndo && state->documentState==original->documentState,
            "One inline edit did not undo to the original document");
    };
    // Edit a different point directly from a cell, using the former DragFloat3 axis ID.
    api.SelectPcgSpline(spline.id,spline.points.front().id,false);frame();
    if(!enter(axisId,"13.5")) return false;
    auto edited=api.GetPcgSplineSnapshot();
    if(!check(edited->selectedPoint==point.id && edited->splines.front().points.back().position[0]==13.5f &&
        edited->dirty && edited->canUndo,"Inline coordinate did not select and commit the existing transaction")) return false;
    if(!undo()) return false;
    if(!enter(axisId,"27.5",true)) return false;
    if(!check(!api.GetPcgSplineStatus().dirty && api.GetPcgSplineSnapshot()->splines.front().points.back().position==point.position,
        "Escape did not cancel the inline coordinate draft")) return false;
    if(!enter(widthId,"12")) return false;
    edited=api.GetPcgSplineSnapshot();
    const auto& wide=edited->splines.front().points.back();
    if(!check(std::abs(wide.leftWidth+wide.rightWidth-12.f)<.001f &&
        std::abs(wide.leftWidth/wide.rightWidth-point.leftWidth/point.rightWidth)<.001f,
        "Inline total width changed the original left/right ratio")) return false;
    if(!undo()) return false;
    const auto choose=[&](const char* label,int index) {
        frame(ImHashStr(label,0,pointSeed));frame();
        auto* popup=ImGui::FindWindowByName("##Combo_00");
        if(!check(popup && popup->Active,"Moved combo lost its original ID")) return false;
        const ImVec2 hit(popup->Pos.x+popup->WindowPadding.x+20,
            popup->Pos.y+popup->WindowPadding.y+(index+.5f)*ImGui::GetTextLineHeightWithSpacing());
        io.AddMousePosEvent(hit.x,hit.y);frame();
        io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();frame();
        return check(GImGui->OpenPopupStack.empty(),"Inline combo did not accept a mouse choice");
    };
    if(!choose("Tangents",1) || !check(api.GetPcgSplineSnapshot()->splines.front().points.back().tangentMode==PcgSplineTangentMode::Aligned,
        "Inline tangent choice did not reach the existing document") || !undo()) return false;
    if(!choose("Next segment",1) || !check(api.GetPcgSplineSnapshot()->splines.front().points.back().outgoing==PcgSplineSegmentMode::Line,
        "Inline segment choice did not reach the existing document") || !undo()) return false;
    PcgSplineEditRequest lock;lock.phase=PcgSplineEditPhase::Apply;
    lock.documentState=api.GetPcgSplineSnapshot()->documentState;lock.spline=api.GetPcgSplineSnapshot()->splines.front();lock.spline.locked=true;
    api.ApplyPcgSplineEdit(lock);frame();frame();
    const auto locked=api.GetPcgSplineSnapshot();
    if(!check(locked->splines.front().locked,"Locked fixture was not applied")) return false;
    const ImVec2 disabledHit((table->Columns[1].MinX+table->Columns[1].MaxX)*.5f,(table->RowPosY1+table->RowPosY2)*.5f);
    io.AddMousePosEvent(disabledHit.x,disabledHit.y);io.AddKeyEvent(ImGuiMod_Ctrl,true);frame();
    io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
    io.AddKeyEvent(ImGuiMod_Ctrl,false);io.AddInputCharactersUTF8("99");frame();
    if(!check(GImGui->ActiveId!=axisId && api.GetPcgSplineSnapshot()->documentState==locked->documentState &&
        api.GetPcgSplineSnapshot()->splines.front().points.back().position==point.position,
        "Locked inline cell accepted mouse/text editing")) return false;
    if(!undo()) return false;
    // Exercise the moved Mask and instance pages through the real window and existing commands.
    ImGuiID grassTab=0;
    for(auto& tab:tabs->Tabs) if(std::string(ImGui::TabBarGetTabName(tabs,&tab))=="Grass") grassTab=tab.ID;
    if(!check(grassTab!=0,"Grass tab is missing")) return false;
    tabs->NextSelectedTabId=grassTab;frame();frame();
    if(!check(api.SelectPcgBrushTarget(maskTarget,false).success,"Cannot select the owned Mask fixture")) return false;
    frame();frame();
    const ImGuiID plantSeed=ImHashStr("PlantLayers",0,grassTab);
    auto* maskTable=GImGui->Tables.GetByKey(ImHashStr("##pcg-mask-layout",0,plantSeed));
    auto* pages=GImGui->TabBars.GetByKey(ImHashStr("##pcg-workbench-pages",0,plantSeed));
    if(!check(maskTable && maskTable->ColumnsCount==2 && pages,"Wide Mask workbench did not expose canvas and mapping")) return false;
    auto* storage=&navigation->StateStorage;
    const ImGuiID mappingHeader=ImHashStr("Mask data and mapping",0,plantSeed);
    frame(mappingHeader);frame();
    if(!check(storage->GetInt(mappingHeader,-1)==0,"Translated foldout cannot close using its original ID")) return false;
    frame(mappingHeader);frame();
    if(!check(storage->GetInt(mappingHeader,-1)==1,"Translated foldout cannot reopen using its original ID")) return false;
    const auto originalPixels=api.GetPcgMaskPreview(maskTarget.maskGuid).pixels;
    frame(ImHashStr("Fill white",0,plantSeed));frame();
    const auto filled=api.GetPcgMaskPreview(maskTarget.maskGuid).pixels;
    if(!check(!filled.empty() && filled!=originalPixels && std::all_of(filled.begin(),filled.end(),[](auto p){return p==255;}),
        "Moved Fill command did not reach the owned Mask")) return false;
    frame(ImHashStr("Undo",0,plantSeed));frame();
    if(!check(api.GetPcgMaskPreview(maskTarget.maskGuid).pixels==originalPixels && !api.GetPcgBrushSnapshot().dirty,
        "Mask Undo did not restore the original pixels")) return false;
    // Save through the moved control, then reopen the actual definition/pixel pair from disk.
    const auto saveMask=[&]() {
        ImGuiWindow* body=nullptr;
        for(auto* candidate:GImGui->Windows)
            if(candidate->Active && std::string(candidate->Name).find("/##pcg-properties_")!=std::string::npos) body=candidate;
        if(!check(body!=nullptr,"PCG properties scroll body is missing")) return false;
        ImGui::SetScrollY(body,body->ScrollMax.y);frame();frame();
        frame(ImHashStr("Save Mask",0,plantSeed));frame();
        ImGui::SetScrollY(body,0);frame();frame();
        return check(!api.GetPcgBrushSnapshot().dirty,"Moved Save Mask control did not save its owned document");
    };
    const auto reopenMask=[&](std::uint16_t expected) {
        auto& manager=Vans::VansProjectManager::Get();
        Vans::VansAssetGuid id;Vans::VansAssetGuid::TryParse(maskTarget.maskGuid,id);
        const auto record=manager.GetAssetDatabase()->Find(id);
        Vans::VansPcgMaskAsset loaded;
        const bool loadedOk=record && Vans::VansPcgMaskAssetStorage::Load(record->sourcePath,[&](Vans::VansAssetGuid pixel) -> std::optional<std::filesystem::path> {
            const auto pixelRecord=manager.GetAssetDatabase()->Find(pixel);
            return pixelRecord?std::optional<std::filesystem::path>(pixelRecord->sourcePath):std::nullopt;
        },loaded,error);
        return check(loadedOk && !loaded.mask.pixels.empty() &&
            std::all_of(loaded.mask.pixels.begin(),loaded.mask.pixels.end(),[&](auto value){return value==expected;}),
            "Reopened Mask definition/pixel pair differs from the explicit UI save");
    };
    frame(ImHashStr("Fill white",0,plantSeed));frame();
    if(!saveMask() || !reopenMask(65535)) return false;
    frame(ImHashStr("Undo",0,plantSeed));frame();
    if(!check(api.GetPcgMaskPreview(maskTarget.maskGuid).pixels==originalPixels && api.GetPcgBrushSnapshot().dirty,
        "Undo across a Mask save lost pixels or the dirty state") || !saveMask() || !reopenMask(0)) return false;
    const ImVec2 canvasHit(maskTable->Columns[0].WorkMinX+ImGui::GetFontSize()*4,
        maskTable->RowPosY1+ImGui::GetTextLineHeightWithSpacing()+ImGui::GetFrameHeightWithSpacing()+ImGui::GetFontSize()*3);
    io.AddMousePosEvent(canvasHit.x,canvasHit.y);frame();
    if(!check(GImGui->HoveredId==ImHashStr("MaskCanvas",0,plantSeed),"Canvas pointer no longer hits its original ID")) return false;
    io.AddMouseButtonEvent(0,true);frame();
    if(!check(api.GetPcgBrushSnapshot().canvasStrokeActive,"Canvas click did not begin its existing stroke")) return false;
    io.AddKeyEvent(ImGuiKey_Escape,true);frame();io.AddKeyEvent(ImGuiKey_Escape,false);frame();
    io.AddMouseButtonEvent(0,false);frame();
    if(!check(!api.GetPcgBrushSnapshot().strokeActive && api.GetPcgMaskPreview(maskTarget.maskGuid).pixels==originalPixels,
        "Escape did not cancel the moved canvas stroke")) return false;
    ImGuiID instancesTab=0;
    for(auto& tab:pages->Tabs) if(std::string(ImGui::TabBarGetTabName(pages,&tab))==u8"实例 / Instances") instancesTab=tab.ID;
    if(!check(instancesTab!=0,"Instance tab is missing")) return false;
    pages->NextSelectedTabId=instancesTab;frame();frame();
    auto* instanceTable=GImGui->Tables.GetByKey(ImHashStr("##pcg-instance-layout",0,plantSeed));
    if(!check(instanceTable && instanceTable->ColumnsCount==2,"Wide instance workbench did not expose list and properties")) return false;
    const ImGuiID instancePosition=ImHashStr("Instance position",0,plantSeed);
    const ImGuiID instanceX=ImHashData(&axis,sizeof(axis),instancePosition);
    if(!enter(instanceX,"9.25")) return false;
    frame(ImHashStr("Add instance",0,plantSeed));frame();
    if(!check(api.GetPcgInstances(maskTarget,0).total==0,
        "Blank plant accepted an instance without an existing variant")) return false;
    // Seed a valid authored instance, then drive selection, transform and history through the real controls.
    auto fixturePlant=api.GetPcgPlantConfiguration(api.GetPcgLayerConfiguration(maskTarget).plantGuid);
    const auto sourcePlant=api.GetPcgPlantConfiguration(variantFixtureGuid);
    fixturePlant.variants={sourcePlant.variants.front()};
    fixturePlant.variants.front().lodRatios=fixturePlant.defaultLodRatios;
    const auto fixturePlantResult=api.ApplyPcgPlantConfiguration(fixturePlant);
    if(!check(fixturePlantResult.success,fixturePlantResult.message.c_str())) return false;
    PcgInstanceEditRequest add;add.target=maskTarget;add.action=PcgInstanceAction::Add;
    add.documentState=api.GetPcgInstances(maskTarget,0).documentState;
    add.instance.variant=fixturePlant.variants.front().id;add.instance.position={2,3,4};
    if(!check(api.EditPcgInstance(add).success,"Cannot seed instance UI fixture")) return false;
    frame(ImHashStr("Refresh instances",0,plantSeed));frame();
    ImGuiWindow* instanceList=nullptr;ImGuiWindow* instanceProperties=nullptr;
    for(auto* candidate:GImGui->Windows) {
        if(!candidate->Active) continue;
        const std::string name=candidate->Name;
        if(name.find("/InstanceList_")!=std::string::npos) instanceList=candidate;
        if(name.find("/##pcg-instance-properties_")!=std::string::npos) instanceProperties=candidate;
    }
    if(!check(instanceList && instanceProperties,"Instance list or property child is missing")) return false;
    io.AddMousePosEvent(instanceList->Pos.x+instanceList->WindowPadding.x+30,
        instanceList->Pos.y+instanceList->WindowPadding.y+VansEditorTheme::Metrics().rowHeight*.5f);frame();
    io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();frame();
    ImGui::SetScrollY(instanceProperties,0);frame();frame();
    if(!enter(instanceX,"9.25")) return false;
    if(!check(api.GetPcgInstances(maskTarget,0).items.front().position==add.instance.position,
        "Instance draft changed the document before Apply")) return false;
    ImGui::SetScrollY(instanceProperties,instanceProperties->ScrollMax.y);frame();frame();
    frame(ImHashStr("Apply transform",0,plantSeed));frame();
    if(!check(api.GetPcgInstances(maskTarget,0).items.front().position[0]==9.25f,
        "Selected instance transform did not reach its document")) return false;
    ImGui::SetScrollY(instanceProperties,instanceProperties->ScrollMax.y);frame();frame();
    frame(ImHashStr("Undo instance / recipe",0,plantSeed));frame();
    if(!check(api.GetPcgInstances(maskTarget,0).items.front().position==add.instance.position,
        "Instance UI Undo failed to restore the authored transform")) return false;
    if(!check(api.EditPcgConfiguration(maskTarget.recipeGuid,PcgConfigurationAction::Undo).success &&
        api.GetPcgInstances(maskTarget,0).total==0 &&
        api.EditPcgConfiguration(fixturePlant.guid,PcgConfigurationAction::Undo).success &&
        api.GetPcgPlantConfiguration(fixturePlant.guid).variants.empty(),"Instance UI fixture cleanup failed")) return false;
    // Resize the same dock layout: the two workbench pages must remain reachable in one column.
    io.DisplaySize=ImVec2(1024,900);frame();frame();frame();
    if(!check(instanceTable->ColumnsCount==1,"Narrow instance layout did not stack")) return false;
    ImGuiID maskTab=0;
    for(auto& tab:pages->Tabs) if(std::string(ImGui::TabBarGetTabName(pages,&tab))==u8"遮罩 / Mask") maskTab=tab.ID;
    pages->NextSelectedTabId=maskTab;frame();frame();
    maskTable=GImGui->Tables.GetByKey(ImHashStr("##pcg-mask-layout",0,plantSeed));
    if(!check(maskTable && maskTable->ColumnsCount==1 && api.GetPcgMaskPreview(maskTarget.maskGuid).pixels==originalPixels,
        "Narrow Mask layout lost canvas/mapping or changed pixels")) return false;
    std::cout<<"PCG_PLANT_PRESENTATION_PASS scale="<<scale<<" mask_fill_undo=1 mask_ui_save_disk_reopen=1 save_undo_restore=1 canvas_mouse_escape=1 original_ids=1 instance_draft=1 invalid_add=1 instance_mouse_select_transform_undo=1 fixture_restored=1 wide_narrow_pages=2\n";
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::Pcg)=false;
    frame();
    if(properties->Active || workbench->Active || api.GetPcgSplineStatus().dirty) return false;
    std::cout<<"PCG_WORKBENCH_PRESENTATION_PASS scale="<<scale<<" panels=3 first_open_dock_tabs=2 columns=7 point_mouse_selection=1 native_name_id=1 inline_position_width=1 mouse_combos=2 locked_cell=1 escape_cancel=1 single_step_undo=5 source_clean=1 close_group=1\n";
    return true;
}

class ContractAuthoringSaveHost final : public Vans::IVansAuthoringSaveHost
{
public:
    explicit ContractAuthoringSaveHost(Vans::EditorAPI::EngineAPIImpl& api) : m_Api(api) {}

    Vans::VansAuthoringSaveResult SaveAssetDocument(
        const std::shared_ptr<Vans::VansOpenAssetDocument>& document) override
    {
        const Vans::VansAssetSaveResult saved =
            Vans::VansEditorAssetSaveService::Get().SaveAsset(m_Api, document);
        return { static_cast<bool>(saved), saved.message };
    }

private:
    Vans::EditorAPI::EngineAPIImpl& m_Api;
};

class ContractSceneAuthoringHost final : public Vans::IVansSceneAuthoringHost
{
public:
    ContractSceneAuthoringHost(
        Vans::VansSceneDocument& document,
        Vans::VansSceneEditService& edits)
        : m_Document(document), m_Edits(edits) {}

    Vans::VansSceneDocument* SceneDocument() const override { return &m_Document; }

    Vans::VansSceneAuthoringResult SetSceneValue(
        const Vans::DocumentPropertyPath& path,
        Vans::VansSerializedValue value) override
    {
        const Vans::SceneEditResult edited = m_Edits.Set(path, std::move(value));
        return { edited.success, edited.message };
    }

    Vans::VansSceneAuthoringResult CommitSceneValues(std::vector<Vans::VansSceneAuthoringValue> values,
        std::uint64_t expectedState,const Vans::VansSceneAuthoringCommit& commit) override
    {
        const auto result=m_Edits.CommitValues(std::move(values),expectedState,commit);
        return {result.success,result.message};
    }

private:
    Vans::VansSceneDocument& m_Document;
    Vans::VansSceneEditService& m_Edits;
};
}

bool RunPcgEditorConfigurationContractTests()
{
    using namespace Vans;
    using namespace Vans::EditorAPI;
    namespace fs=std::filesystem;
    const auto check=[](bool passed,const std::string& error) {
        if (!passed) std::cerr<<"[PcgConfiguration] "<<error<<'\n';
        return passed;
    };
	fs::path testSource=fs::path(__FILE__);
	if(testSource.is_relative())testSource=fs::absolute(testSource);
	const auto engineRoot=testSource.parent_path().parent_path().parent_path();
	const auto readSource=[](const fs::path& path) {
		std::ifstream input(path,std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>());
	};
	const auto resourceEdits=readSource(engineRoot/"Source/EngineCore/EngineAPILayer/Private/EngineAPIImpl.RenderResources.cpp");
	const auto previewStart=resourceEdits.find("PcgEditorOperationResult EngineAPIImpl::CommitPcgPreview");
	const auto previewEnd=resourceEdits.find("void EngineAPIImpl::BeginProjectRenderResourceUpdate",previewStart);
	const auto apiPreview=previewStart==std::string::npos ? std::string{} : resourceEdits.substr(previewStart,previewEnd-previewStart);
	const auto renderProjector=readSource(engineRoot/"Source/EngineCore/RenderCore/PcgCore/VansPcgPreviewProjector.cpp");
	const auto apiSplines=readSource(engineRoot/"Source/EngineCore/EngineAPILayer/Private/EngineAPIImpl.PcgSplines.cpp");
	const auto authoringSplineSession=readSource(engineRoot/"Source/EngineCore/AuthoringCore/Pcg/VansPcgSplineAuthoringSession.cpp");
	const auto runtimeSplineSession=readSource(engineRoot/"Source/EngineCore/RenderCore/PcgCore/VansPcgSplinePreviewSession.cpp");
	const auto engineApi=readSource(engineRoot/"Source/EngineCore/EngineAPILayer/Private/EngineAPIImpl.cpp");
	const auto terrainPreviewScheduler=readSource(engineRoot/"Source/EngineCore/AuthoringCore/Pcg/VansPcgTerrainPreviewScheduler.h");
	const auto plantAssetSource=readSource(engineRoot/"Source/EngineCore/PcgCore/VansPlantTypeAsset.cpp");
	const auto runtimePolicy=readSource(engineRoot/"Source/EngineCore/PcgCore/VansPcgRuntimePolicy.h");
	const auto vegetationCollection=readSource(engineRoot/"Source/EngineCore/RenderCore/VegetationCore/VansVegetationCollection.cpp");
	const auto vegetationSystem=readSource(engineRoot/"Source/EngineCore/RenderCore/VegetationCore/VansVegetationSystem.h");
	const auto environmentBuilder=readSource(engineRoot/"Source/EngineCore/RenderCore/SceneBuild/VansSceneEnvironmentNodeBuilder.cpp");
	const auto waterClipmap=readSource(engineRoot/"Source/EngineCore/RenderCore/WaterCore/VansWaterGeometryClipmap.cpp");
	const auto pcgConfigurationWindow=readSource(engineRoot/"Source/EngineCore/EditorCore/Windows/VansPcgWindow.Configuration.cpp");
	const auto plantCodec=readSource(engineRoot/"Source/EngineCore/PcgCore/Serialization/VansPlantTypeAssetCodec.cpp");
	const auto recipeCodec=readSource(engineRoot/"Source/EngineCore/PcgCore/Serialization/VansPcgRecipeCodec.cpp");
	const auto configurationApi=readSource(engineRoot/"Source/EngineCore/EngineAPILayer/Private/EngineAPIImpl.PcgConfiguration.cpp");
	const std::array<const char*,7> forbiddenApiGpuTokens={
		"VulkanCore/","VkDevice","VansMesh","m_Grass","VK_NULL_HANDLE",
		"VansSceneProjectResourceBuilder","IVansRenderThreadTransaction"};
	if(!check(apiPreview.find("PrepareRenderResourceUpdate")!=std::string::npos &&
		std::none_of(forbiddenApiGpuTokens.begin(),forbiddenApiGpuTokens.end(),
			[&](const char* token){return apiPreview.find(token)!=std::string::npos;}) &&
		resourceEdits.find("VansPcgPreviewProjector::Prepare")!=std::string::npos &&
		renderProjector.find("IVansRenderThreadTransaction")!=std::string::npos &&
		renderProjector.find("LoadTextures(")==std::string::npos &&
		renderProjector.find("VansSceneProjectResourceBuilder")!=std::string::npos &&
		renderProjector.find("m_Grass")!=std::string::npos,
		"PCG preview GPU projection escaped its RenderCore owner"))return false;
	const std::array<const char*,6> forbiddenApiSplineState={
		"PcgSplineAuthoringState","std::future","VansJobSystem","SplineBuildResult",
		"PublishSplineField","QueueVegetationUpdate"};
	if(!check(apiSplines.find("VansPcgSplineAuthoringSession")!=std::string::npos &&
		apiSplines.find("VansPcgSplinePreviewSession")!=std::string::npos &&
		std::none_of(forbiddenApiSplineState.begin(),forbiddenApiSplineState.end(),
			[&](const char* token){return apiSplines.find(token)!=std::string::npos;}) &&
		authoringSplineSession.find("VansAssetDocumentEditService")!=std::string::npos &&
		authoringSplineSession.find("VansJobSystem")==std::string::npos &&
		authoringSplineSession.find("RenderCore")==std::string::npos &&
		runtimeSplineSession.find("VansJobSystem")!=std::string::npos &&
		runtimeSplineSession.find("PublishSplineField")!=std::string::npos &&
		runtimeSplineSession.find("VansAssetDocumentRegistry")==std::string::npos,
		"PCG spline authoring or async preview state escaped its owning session"))return false;
	{
		VansPcgTerrainPreviewScheduler scheduler;
		const auto start=VansPcgTerrainPreviewScheduler::Clock::time_point{};
		std::uint32_t consumed=0;
		for(std::uint32_t notification=0;notification<60;++notification)
		{
			const auto now=start+std::chrono::milliseconds(notification*16);
			scheduler.NotifyHeightChanged(now);
			if(scheduler.IsRequestDue(false,now))consumed+=scheduler.MarkRequestSubmitted(now);
		}
		const auto finalTick=start+std::chrono::seconds(2);
		if(scheduler.IsRequestDue(false,finalTick))consumed+=scheduler.MarkRequestSubmitted(finalTick);
		scheduler.NotifyHeightChanged(finalTick+std::chrono::milliseconds(1));
		VansPcgTerrainPreviewScheduler busyScheduler;
		for(std::uint32_t notification=0;notification<60;++notification)
		{
			const auto now=start+std::chrono::milliseconds(notification*16);
			busyScheduler.NotifyHeightChanged(now);
			if(!check(!busyScheduler.IsRequestDue(true,now),
				"An in-flight terrain preview allowed another rebuild request"))return false;
		}
		const auto busyConsumed=busyScheduler.IsRequestDue(false,finalTick)
			?busyScheduler.MarkRequestSubmitted(finalTick):0;
		if(!check(consumed==60 && scheduler.PendingHeightChanges()==1 &&
			scheduler.SubmittedRequests()<=11 &&
			!scheduler.IsRequestDue(true,finalTick+std::chrono::seconds(1)) &&
			busyConsumed==60 && busyScheduler.SubmittedRequests()==1 &&
			engineApi.find("RequestPcgSplinePreview();")==std::string::npos &&
			engineApi.find("NotifyTerrainHeightChanged")!=std::string::npos &&
			terrainPreviewScheduler.find("MinimumRequestInterval")!=std::string::npos &&
			apiSplines.find("RequestPendingTerrainPreview")!=std::string::npos,
			"Terrain height changes are no longer losslessly coalesced behind the PCG preview throttle"))return false;
		std::cout<<"[PcgTerrainPreview] 60 notifications -> "<<scheduler.SubmittedRequests()
			<<" zero-build requests; 60 in-flight notifications -> "
			<<busyScheduler.SubmittedRequests()<<" follow-up request\n";
	}
	if(!check(plantAssetSource.find("ResolvePlantTreeRuntimeBounds")!=std::string::npos &&
		plantAssetSource.find("requires baked LOD resources")!=std::string::npos &&
		vegetationCollection.find("ResolvePlantTreeRuntimeBounds")!=std::string::npos &&
		vegetationCollection.find("variant->lod.levels.empty()?")==std::string::npos &&
		vegetationCollection.find("?variant->cullingRadius:")==std::string::npos,
		"Runtime-ready trees regained the cullingRadius fallback instead of requiring baked LOD bounds"))return false;
	if(!check(plantAssetSource.find("MinimumModelLodLevelCount")!=std::string::npos &&
		plantAssetSource.find("MaximumModelLodLevelCount")!=std::string::npos &&
		pcgConfigurationWindow.find("DragFloat2(\"Triangle ratios\"")==std::string::npos &&
		pcgConfigurationWindow.find("DragFloat2(\"Tree LOD distances")==std::string::npos,
		"Tree LOD configuration returned to a fixed two-element editor path"))return false;
	if(!check(runtimePolicy.find("MaximumExactPcgCellCoordinate")!=std::string::npos &&
		runtimePolicy.find("PcgGrassResidencyHysteresisCells")!=std::string::npos &&
		vegetationCollection.find("ResolvePcgGrassResidencyExitDistance")!=std::string::npos &&
		vegetationCollection.find("render.cullDistance+batch.cellSize")==std::string::npos &&
		vegetationSystem.find("std::optional<TreeLodRuntimeSettings>")!=std::string::npos &&
		vegetationSystem.find("m_TreeLodMidDistance=60.f")==std::string::npos &&
		environmentBuilder.find("config.m_Geometry.m_BasePatchSize = *geometry.basePatchSize")!=std::string::npos &&
		waterClipmap.find("std::ldexp(m_Config.m_BasePatchSize, lod)")!=std::string::npos &&
		waterClipmap.find("lodCount = m_Config.m_LodCount")!=std::string::npos &&
		environmentBuilder.find("const float terrainHalfSize = 512.0f")==std::string::npos,
		"PCG runtime policy returned to numeric literals, duplicate Tree defaults, or fixed water coverage"))return false;
	if(!check(plantCodec.find("ReadPcgConfigurationFields")!=std::string::npos &&
		plantCodec.find("WritePcgConfigurationFields")!=std::string::npos &&
		recipeCodec.find("ReadPcgConfigurationFields")!=std::string::npos &&
		recipeCodec.find("PlacementFloats")==std::string::npos &&
		configurationApi.find("ToPublicFields")!=std::string::npos &&
		configurationApi.find("FromPublicFields")!=std::string::npos &&
		pcgConfigurationWindow.find("ConfigurationFields(p.grassFields")!=std::string::npos &&
		pcgConfigurationWindow.find("p.grass.bladeHeight")==std::string::npos,
		"PCG configuration fields returned to hand-copied Codec, API, DTO, or ImGui paths"))return false;
    const auto directory=fs::temp_directory_path()/("ForestPcgEditor-"+VansAssetGuid::New().ToString());
    struct Cleanup {
        fs::path directory;
        ~Cleanup() {
            auto& registry=VansAssetDocumentRegistry::Get();registry.ClearWorkingCopyPublisher();registry.Clear();
            VansAssetDocumentEditService::ClearAllHistories();VansProjectManager::Get().CloseProject();
            std::error_code error;fs::remove_all(directory,error);
        }
    } cleanup{directory};
    fs::create_directories(directory/"Assets/Vegetation");fs::create_directories(directory/"Scenes");
    VansProjectConfig project;project.SetDefaults("PCG Configuration Contract");
    std::string error;
    const auto plantGuid=VansAssetGuid::New(),recipeGuid=VansAssetGuid::New(),splineGuid=VansAssetGuid::New();
    const auto plantPath=directory/"Assets/UserPlant.vplant",recipePath=directory/"Assets/Vegetation/UserVegetation.json";
    const auto splinePath=directory/"Assets/UserSpline.vpcgspline";
    const auto write=[&](const fs::path& path,VansAssetGuid guid,VansAssetType type,const VansSerializedValue& root) {
        VansAssetMeta meta;meta.guid=guid;meta.importer=VansAssetDatabase::ImporterFor(type);
        return VansJsonFileStorage::WriteAtomic(path,EncodeSerializedValueJson<nlohmann::ordered_json>(root),error) &&
            VansAssetMetaStorage::SaveAtomic(VansAssetMeta::MetaPathFor(path),meta,error);
    };
    VansPlantTypeAsset plant;plant.name="User tree";plant.category=VansPlantCategory::Tree;
    VansPlantVariant variant;variant.lodSettings=DefaultPlantModelLodSettings(VansPlantCategory::Tree);variant.id="oak";variant.name="Oak";variant.geometry=VansPlantGeometry::Mesh;variant.weight=1;
    variant.parts={{"bark",VansPlantPartKind::Trunk,VansAssetGuid::New(),1,VansAssetGuid::New()},
        {"leaves",VansPlantPartKind::Leaves,VansAssetGuid::New(),0,VansAssetGuid::New()}};
    plant.variants={variant};
    VansPcgRecipeAsset recipe;recipe.name="User recipe";
    VansPcgRegion region;region.id="region";region.name="User region";region.bounds={{-8,-8},{8,8}};region.cellSize=4;
    VansPcgLayer layer;layer.id="first";layer.name="First";layer.category=VansPlantCategory::Tree;
    layer.plant=plantGuid;layer.densityMask=VansAssetGuid::New();layer.source=VansPcgSourceMode::Fixed;
    VansPcgAuthoredInstance fixed;fixed.id="authored";fixed.variant="oak";fixed.position={2,3,4};{auto tileRecords=Vans::Tests::ReadTileRecords(layer);tileRecords.fixed={fixed};Vans::Tests::SetTileRecords(layer,tileRecords);}
    region.layers={layer};layer.id="second";layer.name="Second";layer.densityMask=VansAssetGuid::New();region.layers.push_back(layer);
    recipe.regions={region};
    VansPcgSplineAsset spline;spline.name="User spline";spline.terrain=VansAssetGuid::New();
    VansPcgSpline splineRoad;splineRoad.id=VansAssetGuid::New().ToString();splineRoad.name="Cache contract road";
    splineRoad.material=plant.variants[0].parts[0].material;
    VansPcgSplinePoint firstPoint;firstPoint.id=VansAssetGuid::New().ToString();
    auto lastPoint=firstPoint;lastPoint.id=VansAssetGuid::New().ToString();lastPoint.position={10,0,0};
    splineRoad.points={firstPoint,lastPoint};spline.splines={splineRoad};
    VansSerializedValue plantRoot,recipeRoot,splineRoot;
    {
        VansScopedIOContext scope(VansIODomain::Authoring,"PcgConfiguration.Fixture",true);
        const auto modelPath=directory/"Assets/Fixture.obj";
        const std::string geometry="o bark\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\no leaves\nv 0 0 1\nv 1 0 1\nv 0 1 1\nf 4 5 6\n";
        {std::ofstream output(modelPath);output<<geometry;}
        VansAssetMeta modelMeta;modelMeta.guid=plant.variants[0].parts[0].mesh;modelMeta.importer="ModelImporter";
        modelMeta.SetSerializedSettings(VansSerializedValue::Object({{"loadMultiMesh",VansSerializedValue::Bool(true)},{"scaleFactor",VansSerializedValue::Float(1)}}));
        plant.variants[0].parts[1].mesh=modelMeta.guid;
        if(!check(VansAssetMetaStorage::SaveAtomic(VansAssetMeta::MetaPathFor(modelPath),modelMeta,error),error))return false;
        for(size_t i=0;i<2;++i){
            const auto materialPath=directory/"Assets"/("Fixture"+std::to_string(i)+".mat");
            const auto id=plant.variants[0].parts[i].material;
            VansMaterialAuthoringAsset material;
            material.guid=id.ToString();
            material.SetShader(VansBuiltInAssetCatalog::LitShader);
            if(!check(write(materialPath,id,VansAssetType::Material,WriteMaterialAuthoringAssetRoot(material)),error))return false;
        }
        if (!check(project.SaveToFile((directory/"ForestProject.json").string()) &&
            VansPlantTypeAssetCodec::Encode(plant,plantRoot,error) && VansVegetationConfigCodec::Encode(recipe,recipeRoot,error) &&
            VansPcgSplineAssetCodec::Encode(spline,splineRoot,error) &&
            write(plantPath,plantGuid,VansAssetType::PlantType,plantRoot) &&
            write(recipePath,recipeGuid,VansAssetType::VegetationConfig,recipeRoot) &&
            VansVegetationConfigStorage::SaveAtomic(recipePath,recipe,error) &&
            write(splinePath,splineGuid,VansAssetType::PcgSpline,splineRoot),error)) return false;
    }
    auto& manager=VansProjectManager::Get();manager.CloseProject();
    VansProjectOpenRequest openRequest;openRequest.m_ProjectRootPath=directory.string();
    openRequest.m_Options.m_UpdateRecentProjects=false;openRequest.m_Options.m_LoadProjectSettings=false;
    if (!check(manager.OpenProject(openRequest).m_Opened,"Cannot open the isolated editor fixture")) return false;
	{
		VansPcgSplineAuthoringSession session;
		session.ResetContext(directory.string(),17);
		if(!check(session.MatchesContext(directory.string(),17) &&
			session.BindAsset(splineGuid.ToString(),manager.GetAssetDatabase(),manager.GetAssetObjectRepository(),{}) &&
			session.SynchronizeDocument(manager.GetAssetObjectRepository(),true) &&
			session.Document() && session.WorkingAsset().name=="User spline",
			"Spline authoring session could not bind and decode its document"))return false;
		std::string sessionError;
		if(!check(session.BeginEdit(splineRoad.id,sessionError),sessionError))return false;
		auto draftRoad=session.WorkingAsset().splines.front();draftRoad.name="Draft road";
		if(!check(session.ReplaceRoadDraft(draftRoad,sessionError) && session.Dragging() &&
			session.WorkingAsset().splines.front().name=="Draft road" && !session.Document()->IsDirty(),
			"Spline drag draft wrote the document or lost its working copy"))return false;
		session.CancelEdit();
		if(!check(!session.RequestPreview(manager.GetAssetObjectRepository(),{},sessionError) &&
			session.WorkingAsset().splines.front().name==splineRoad.name && sessionError=="Spline terrain is unavailable.",
			"Spline cancel did not restore the document snapshot before preview validation"))return false;
		if(!check(session.BeginEdit(splineRoad.id,sessionError),sessionError))return false;
		draftRoad.name="Committed road";
		bool roadChanged=false;
		if(!check(session.ReplaceRoadDraft(draftRoad,sessionError) &&
			session.CommitRoadDraft(roadChanged,sessionError) && roadChanged && !session.Dragging() &&
			session.Document()->IsDirty() && !fs::exists(splinePath.string()+".tmp"),
			"Spline commit did not remain an in-memory authoring transaction"))return false;
		const auto undone=VansAssetDocumentEditService::Undo(session.Document()->sourceDocument);
		const auto terrainOverride=std::make_shared<VansTerrainAsset>();
		if(!check(undone && session.RequestPreview(manager.GetAssetObjectRepository(),terrainOverride,sessionError) &&
			session.TakeBuildRequest().kind==VansPcgSplinePreviewKind::RoadCommit &&
			session.WorkingAsset().splines.front().name==splineRoad.name,
			"Spline session did not preserve the road preview path through Undo"))return false;
		if(!check(VansAssetDocumentEditService::Redo(session.Document()->sourceDocument).success &&
			session.RequestPreview(manager.GetAssetObjectRepository(),terrainOverride,sessionError) &&
			session.TakeBuildRequest().kind==VansPcgSplinePreviewKind::RoadCommit &&
			session.WorkingAsset().splines.front().name==draftRoad.name &&
			VansAssetDocumentEditService::Undo(session.Document()->sourceDocument).success &&
			session.SynchronizeDocument(manager.GetAssetObjectRepository(),true),
			"Spline session did not preserve the road preview path through Redo"))return false;
	}
	{
		const auto rollbackDirectory=directory/"Assets/CreationRollback";
		const auto rollbackPath=rollbackDirectory/"Plant.vplant";
		const auto rollbackGuid=VansAssetGuid::New();
		VansAuthoringAssetCreateItem item;
		item.sourcePath=rollbackPath;
		item.guid=rollbackGuid;
		item.type=VansAssetType::PlantType;
		item.serializedRoot=plantRoot;
		const auto rolledBack=VansAuthoringAssetCreationService::CreateBundle(
			*manager.GetAssetDatabase(),manager.GetAssetObjectRepository(),rollbackDirectory,
			{std::move(item)},"Pcg.ContractCreationRollback",
			[](std::string& message){message="forced finalize failure";return false;});
		const bool sourceRemoved=!fs::exists(rollbackPath);
		const bool metaRemoved=!fs::exists(VansAssetMeta::MetaPathFor(rollbackPath));
		const bool directoryRemoved=!fs::exists(rollbackDirectory);
		const bool indexDetached=!manager.GetAssetDatabase()->Find(rollbackPath)
			&& !manager.GetAssetDatabase()->Find(rollbackGuid);
		const bool memoryRemoved=!manager.GetAssetObjectRepository().ResolveLatest<VansPlantTypeAsset>(rollbackGuid);
		if (!check(!rolledBack && sourceRemoved && metaRemoved && directoryRemoved
			&& indexDetached && memoryRemoved,
			"Authoring bundle rollback state source="+std::to_string(sourceRemoved)
			+" meta="+std::to_string(metaRemoved)
			+" directory="+std::to_string(directoryRemoved)
			+" index="+std::to_string(indexDetached)
			+" memory="+std::to_string(memoryRemoved))) return false;
	}
    EngineAPIImpl api;
    ContractAuthoringSaveHost saveHost(api);
    api.BindAuthoringSaveHost(&saveHost);
    auto& registry=VansAssetDocumentRegistry::Get();registry.Clear();
    registry.SetWorkingCopyPublisher([&](const VansOpenAssetDocument& document,std::string& message) {
        AssetWorkingCopyPublishRequest request;request.sourcePath=document.sourcePath.string();request.sourceLoaded=true;request.metaLoaded=true;
        request.sourceCanonicalJson=EncodeSerializedValueJson<nlohmann::ordered_json>(document.sourceDocument.SerializedRootSnapshot()).dump();
        request.metaCanonicalJson=EncodeSerializedValueJson<nlohmann::ordered_json>(document.metaDocument.SerializedRootSnapshot()).dump();
        const auto result=api.PublishAssetWorkingCopy(request);message=result.message;return result.success;
    });
    const PcgBrushTarget target{recipeGuid.ToString(),"region","first",{}};
    auto draft=api.GetPcgPlantConfiguration(plantGuid.ToString());
    auto distribution=api.GetPcgLayerConfiguration(target);
    if (!check(draft.available && distribution.available && draft.variants.size()==1 && draft.variants.front().parts.size()==2,
        "Typed editor snapshot lost models or material parts")) return false;
    const auto* lodDistances=FindPcgConfigurationField(draft.renderFields,"lodDistances");
    const auto* shadowDistance=FindPcgConfigurationField(draft.renderFields,"cullDistance");
    if (!check(draft.grassFields.size()==VansPlantGrassConfigurationFields.size() &&
        draft.renderFields.size()==VansPlantRenderConfigurationFields.size() &&
        distribution.placementFields.size()==VansPcgPlacementConfigurationFields.size() &&
        lodDistances && lodDistances->values==std::vector<float>({60.f,180.f}) &&
        shadowDistance && shadowDistance->label=="Shadow distance" && shadowDistance->caption==u8"阴影距离" &&
        std::all_of(draft.grassFields.begin(),draft.grassFields.end(),[](const auto& f){return !f.caption.empty();}) &&
        std::all_of(draft.renderFields.begin(),draft.renderFields.end(),[](const auto& f){return !f.caption.empty();}) &&
        std::all_of(distribution.placementFields.begin(),distribution.placementFields.end(),[](const auto& f){return !f.caption.empty();}),
        "Engine configuration descriptors did not produce the complete typed editor field snapshot")) return false;
    auto malformedDistribution=distribution;malformedDistribution.placementFields.erase(malformedDistribution.placementFields.begin());
    if (!check(!api.ApplyPcgLayerConfiguration(target,malformedDistribution).success,
        "A missing descriptor-driven configuration field was silently accepted")) return false;
    const auto stale=draft;
    draft.name="Edited tree";draft.variants[0].weight=2;draft.variants[0].scale={1.1f,1.2f,1.3f};
    draft.variants[0].collision=PcgPlantCollisionPrototype{plant.variants[0].parts[0].mesh.ToString(),"Environment"};
    VansIOAudit::Reset();
    draft.renderFields.front().caption="presentation-only-marker";
    const auto applied=api.ApplyPcgPlantConfiguration(draft);
    if (!check(applied.success,applied.message)) return false;
    if (!check(EncodeSerializedValueJson<nlohmann::ordered_json>(registry.Find(plantPath)->sourceDocument.SerializedRootSnapshot()).dump().find("presentation-only-marker")==std::string::npos,
        "UI caption escaped into the persisted plant document")) return false;
    const auto published=manager.GetAssetObjectRepository().ResolveLatest<VansPlantTypeAsset>(plantGuid);
    if (!check(published && published->name==draft.name && published->variants[0].weight==2 &&
        published->variants[0].parts[0].material==plant.variants[0].parts[0].material &&
        published->variants[0].parts[1].mesh==plant.variants[0].parts[1].mesh && published->variants[0].collision &&
        published->variants[0].collision->mesh==plant.variants[0].parts[0].mesh && published->variants[0].collision->layer=="Environment",
        "Plant application lost material/model bindings or did not publish memory")) return false;
    if (!check(!api.ApplyPcgPlantConfiguration(stale).success,"A stale draft overwrote newer edits")) return false;
    for (const auto& event : VansIOAudit::Snapshot())
        if (!check(event.operation!=VansIOOperation::StageWrite,"Apply wrote an authoring file")) return false;
    draft=api.GetPcgPlantConfiguration(plantGuid.ToString());draft.variants[0].weight=-1;
    if (!check(!api.ApplyPcgPlantConfiguration(draft).success &&
        api.GetPcgPlantConfiguration(plantGuid.ToString()).variants[0].weight==2,"Invalid input partially changed a plant")) return false;
    if (!check(api.EditPcgConfiguration(plantGuid.ToString(),PcgConfigurationAction::Undo).success &&
        api.GetPcgPlantConfiguration(plantGuid.ToString()).name==plant.name &&
        api.EditPcgConfiguration(plantGuid.ToString(),PcgConfigurationAction::Redo).success &&
        api.GetPcgPlantConfiguration(plantGuid.ToString()).name=="Edited tree","Plant undo/redo failed")) return false;
    auto* distributionDensity=FindPcgConfigurationField(distribution.placementFields,"density");
    if (!check(distributionDensity && distributionDensity->values.size()==1,"Distribution density field is missing")) return false;
    distributionDensity->values[0]=2.5f;distribution.seed=71;distribution.name="Edited distribution";
    const auto changed=api.ApplyPcgLayerConfiguration(target,distribution);
    if (!check(changed.success,changed.message)) return false;
    const auto updated=manager.GetAssetObjectRepository().ResolveLatest<VansVegetationConfigAsset>(recipeGuid);
    if (!check(updated && updated->config.regions[0].layers[0].placement.density==2.5f &&
        Vans::Tests::ReadTileRecords(updated->config.regions[0].layers[0]).fixed[0].position==fixed.position &&
        updated->config.regions[0].layers[1].name=="Second" &&
        updated->config.regions[0].layers[1].densityMask==region.layers[1].densityMask,
        "Distribution edit changed fixed transforms or another layer's configuration/Mask")) return false;
    const auto saved=api.EditPcgConfiguration(plantGuid.ToString(),PcgConfigurationAction::Save);
    if (!check(saved.success,saved.message)) return false;
    registry.Clear();
    const auto reopened=api.GetPcgPlantConfiguration(plantGuid.ToString());
    if (!check(reopened.available && !reopened.dirty && reopened.name=="Edited tree" &&
        reopened.variants[0].scale==std::array<float,3>{1.1f,1.2f,1.3f} && reopened.variants[0].collision &&
        reopened.variants[0].collision->mesh==draft.variants[0].collision->mesh && reopened.variants[0].collision->layer=="Environment",
        "Explicit save/reopen lost plant settings or collision prototype")) return false;
    PcgLayerCreateRequest create;
    create.name="User grass A";create.recipeName="User-created recipe";create.regionName="User region";
    create.boundsMin={-8,-8};create.boundsMax={8,8};create.cellSize=4;create.maskWidth=32;create.maskHeight=32;
    const auto created=api.CreatePcgLayer(create);
    if (!check(created.success,created.message)) return false;
    const auto first=api.GetPcgLayerConfiguration(created.target);
    auto countGrass=first;countGrass.source=PcgSourceMode::Count;
    if (!check(!api.ApplyPcgLayerConfiguration(created.target,countGrass).success,
        "Grass editor accepted the removed Count mode")) return false;
    countGrass=first;countGrass.treeTargetCount=1;
    if (!check(!api.ApplyPcgLayerConfiguration(created.target,countGrass).success,
        "Grass editor accepted a tree target count")) return false;
    const auto blank=api.GetPcgPlantConfiguration(first.plantGuid);
    const auto* firstDensity=FindPcgConfigurationField(first.placementFields,"density");
    if (!check(first.available && !first.enabled && firstDensity && firstDensity->values==std::vector<float>{0} && blank.variants.empty(),
        "New plant creation introduced a preset or enabled density")) return false;
    VansAssetGuid maskId;VansAssetGuid::TryParse(created.target.maskGuid,maskId);
    const auto black=manager.GetAssetObjectRepository().ResolveLatest<VansPcgMaskAsset>(maskId);
    if (!check(black && black->mask.pixels==std::vector<std::uint16_t>(1024,0),"New Mask is not independently black")) return false;
    const auto pixels=manager.GetAssetDatabase()->Find(black->pixelAsset);
    if (!check(pixels && pixels->textureImport.linear && !pixels->textureImport.compressed &&
        !pixels->textureImport.mipmapped && pixels->textureImport.channelCount==1 && pixels->textureImport.precision=="mid16",
        "New Mask metadata violates the linear 16-bit contract")) return false;
    const auto recordsBefore=manager.GetAssetDatabase()->All().size();
    create.maskWidth=0;
    if (!check(!api.CreatePcgLayer(create).success && recordsBefore==manager.GetAssetDatabase()->All().size(),
        "Invalid creation left indexed assets behind")) return false;
    create.recipeGuid=created.target.recipeGuid;create.regionId=created.target.regionId;create.name="User grass B";
    create.copyFrom=created.target;
    const auto copied=api.CreatePcgLayer(create);
    if (!check(copied.success && copied.target.maskGuid!=created.target.maskGuid,copied.message)) return false;
    VansAssetGuid copyMask;VansAssetGuid::TryParse(copied.target.maskGuid,copyMask);
    const auto independent=manager.GetAssetObjectRepository().ResolveLatest<VansPcgMaskAsset>(copyMask);
    if (!check(independent && independent->pixelAsset!=black->pixelAsset && independent->mask.pixels==black->mask.pixels &&
        api.GetPcgLayerConfiguration(copied.target).plantGuid!=first.plantGuid,"Copied layers share writable assets")) return false;
    const auto scenePath=directory/"Scenes/PcgAuthoring.json";
    {
        VansScopedIOContext scope(VansIODomain::Authoring,"PcgConfiguration.SceneFixture",true);
        nlohmann::ordered_json root={{"schemaVersion",2},{"sceneGuid",VansAssetGuid::New().ToString()},
            {"name","PCG authoring"},{"entities",nlohmann::ordered_json::array()},
            {"settings",{{"pcgSplines",{{"domain","ProjectAsset"},{"guid",splineGuid.ToString()},{"assetType","pcgSpline"}}}}}};
        if (!check(VansJsonFileStorage::WriteAtomic(scenePath,root,error),error)) return false;
    }
    auto scene=VansSceneDocumentLoader::Load(scenePath);
    if (!check(static_cast<bool>(scene),"Cannot open the scene authoring fixture")) return false;
    VansSceneEditService edits(*scene.document);
    ContractSceneAuthoringHost sceneHost(*scene.document,edits);
    api.BindSceneAuthoring(&sceneHost);
    {
        api.UpdatePcgSplineAuthoring();
        const auto original=api.GetPcgSplineSnapshot();
        if(!check(original->available && original->splines.size()==1 &&
            original==api.GetPcgSplineSnapshot() && !api.GetPcgSplineStatus().toolEnabled,
            "Idle spline queries rebuilt the immutable snapshot or lost their status"))return false;
        for(float scale:{1.f,1.5f,2.f})
            if(!check(CheckPcgWorkbenchPresentation(api,scale,created.target,plantGuid.ToString()),"PCG workspace presentation, selection or identity failed"))return false;
        if(!check(api.SelectPcgSpline(splineRoad.id,firstPoint.id,true).success,
            "Cannot select the cache fixture spline"))return false;
        const auto selected=api.GetPcgSplineSnapshot();
        api.UpdatePcgSplineAuthoring();
        if(!check(selected!=original && selected->toolEnabled && !original->toolEnabled &&
            selected->guides.size()==1 && !selected->guides.front().center.empty() &&
            selected==api.GetPcgSplineSnapshot(),
            "Spline tool selection changed an old snapshot or failed to cache guides"))return false;
        PcgSplineEditRequest edit;edit.documentState=selected->documentState;edit.spline=selected->splines.front();
        edit.phase=PcgSplineEditPhase::Begin;
        if(!check(api.ApplyPcgSplineEdit(edit).success,"Cannot begin the cache fixture draft"))return false;
        edit.phase=PcgSplineEditPhase::Commit;
        if(!check(api.ApplyPcgSplineEdit(edit).success && !api.GetPcgSplineStatus().dirty &&
            !api.GetPcgSplineStatus().canUndo && api.GetPcgSplineStatus().documentState==selected->documentState,
            "An unmoved road control committed a document edit"))return false;
        edit.phase=PcgSplineEditPhase::Begin;
        if(!check(api.ApplyPcgSplineEdit(edit).success,"Cannot restart a road drag"))return false;
        edit.phase=PcgSplineEditPhase::Update;edit.spline.points.front().position[1]=2;
        const auto draftPreview=api.ApplyPcgSplineEdit(edit);
        const auto updated=api.GetPcgSplineSnapshot();
        if(!check(draftPreview.success && updated->dirty && !updated->canUndo && !updated->building &&
            updated->documentState==selected->documentState &&
            updated->splines.front().points.front().position[1]==2 &&
            selected->splines.front().points.front().position[1]==0 &&
            updated==api.GetPcgSplineSnapshot(),
            "A road drag tried to build a terrain field or mutated its retained snapshot or document"))return false;
        edit.phase=PcgSplineEditPhase::Cancel;
        api.ApplyPcgSplineEdit(edit);
        const auto canceled=api.GetPcgSplineSnapshot();
        if(!check(!canceled->dirty && canceled->splines.front().points.front().position[1]==0,
            "Cancel did not restore cached spline points from the unchanged document"))return false;
        edit.phase=PcgSplineEditPhase::Begin;edit.spline=canceled->splines.front();
        if(!check(api.ApplyPcgSplineEdit(edit).success,"Cannot begin the committed road drag"))return false;
        edit.phase=PcgSplineEditPhase::Update;
        edit.spline.points.front().position[1]=3;
        if(!check(api.ApplyPcgSplineEdit(edit).success,"The road draft requires a terrain field"))return false;
        edit.phase=PcgSplineEditPhase::Commit;
        const auto commit=api.ApplyPcgSplineEdit(edit);
        const auto committed=api.GetPcgSplineSnapshot();
        const auto splineDocument=registry.Find(splinePath);
        if(!check(!commit.success && commit.message=="Spline terrain is unavailable." &&
            committed->dirty && committed->canUndo &&
            committed->splines.front().points.front().position[1]==3 && splineDocument,
            "Commit did not invalidate the spline cache and preserve its authoring history"))return false;
        if(!check(VansAssetDocumentEditService::Undo(splineDocument->sourceDocument).success,
            "Cannot undo the cached spline edit"))return false;
        api.UpdatePcgSplineAuthoring();
        if(!check(api.GetPcgSplineSnapshot()->splines.front().points.front().position[1]==0 &&
            committed->splines.front().points.front().position[1]==3,
            "External Undo did not invalidate the spline cache or mutated a retained snapshot"))return false;
        if(!check(VansAssetDocumentEditService::Redo(splineDocument->sourceDocument).success,
            "Cannot redo the cached spline edit"))return false;
        api.UpdatePcgSplineAuthoring();
        if(!check(api.GetPcgSplineSnapshot()->splines.front().points.front().position[1]==3,
            "External Redo did not invalidate the spline cache"))return false;
        VansAssetDocumentEditService::Undo(splineDocument->sourceDocument);
        api.UpdatePcgSplineAuthoring();
        if(!check(api.SelectPcgSpline({},{},false).success && !api.GetPcgSplineStatus().toolEnabled,
            "Disabling the spline tool did not retain a lightweight closed-window status"))return false;
    }
    if (!check(api.BindPcgRecipeToScene(created.target.recipeGuid).success && scene.document->IsDirty(),
        "Binding the new recipe did not edit the scene document")) return false;
    auto surface=api.GetPcgLayerConfiguration(created.target);surface.surface=PcgSurfaceKind::Plane;
    if (!check(api.ApplyPcgLayerConfiguration(created.target,surface).success,"Cannot choose the painting surface")) return false;
    if (!check(api.SelectPcgBrushTarget(created.target,true).success,"Cannot enable the new scene brush")) return false;
    PcgBrushSettings brush;brush.radius=2;brush.strength=1;brush.hardness=.5f;brush.spacingFraction=.15f;
    if (!check(api.ConfigurePcgBrush(brush).success,"Cannot configure the new brush")) return false;
	if (!check(!api.GetPcgBrushSnapshot().dirty,
		"Changing a PCG tool brush dirtied the Mask asset before any pixel edit")) return false;
    PcgBrushInput input;input.target=created.target;input.rayOrigin={0,10,0};input.rayDirection={0,-1,0};input.phase=PcgBrushPhase::Begin;
    const auto painted=api.ApplyPcgBrushInput(input);
    input.phase=PcgBrushPhase::End;
    if (!check(painted.success && painted.hit && painted.ring.size()==65 && api.ApplyPcgBrushInput(input).success,
        "Scene brush did not raycast and paint the owned Mask")) return false;
    const auto paintedMask=manager.GetAssetObjectRepository().ResolveLatest<VansPcgMaskAsset>(maskId);
    if (!check(paintedMask->mask.pixels!=black->mask.pixels &&
        manager.GetAssetObjectRepository().ResolveLatest<VansPcgMaskAsset>(copyMask)->mask.pixels==black->mask.pixels,
        "Painting one layer changed another layer's pixels")) return false;
    if (!check(api.EditPcgMaskDocument(PcgMaskDocumentAction::Undo).success &&
        manager.GetAssetObjectRepository().ResolveLatest<VansPcgMaskAsset>(maskId)->mask.pixels==black->mask.pixels &&
        api.EditPcgMaskDocument(PcgMaskDocumentAction::Redo).success,"Scene brush undo/redo failed")) return false;
    if (!check(api.EditPcgMaskDocument(PcgMaskDocumentAction::Save).success &&
        api.EditPcgConfiguration(created.target.recipeGuid,PcgConfigurationAction::Save).success,"New assets could not be saved")) return false;
    if (!check(api.RemovePcgLayer(copied.target).success && !api.GetPcgLayerConfiguration(copied.target).available &&
        api.EditPcgConfiguration(created.target.recipeGuid,PcgConfigurationAction::Undo).success &&
        api.GetPcgLayerConfiguration(copied.target).available,"Layer removal undo lost the independent layer")) return false;
    api.BindSceneAuthoring(nullptr);
    if (!check(api.SelectPcgBrushTarget(created.target,false).success,"Cannot select the canvas Mask")) return false;
    input.target=created.target;input.space=PcgBrushSpace::MaskCanvas;input.maskUV={.25f,.25f};input.phase=PcgBrushPhase::Begin;
    if (!check(api.ApplyPcgBrushInput(input).success && api.GetPcgBrushSnapshot().canvasStrokeActive,
        "Canvas painting requires the Scene tool or does not own its stroke")) return false;
    auto wrongSpace=input;wrongSpace.space=PcgBrushSpace::Scene;wrongSpace.phase=PcgBrushPhase::End;
    if (!check(!api.ApplyPcgBrushInput(wrongSpace).success && api.GetPcgBrushSnapshot().canvasStrokeActive,
        "Scene input stole a canvas stroke")) return false;
    input.phase=PcgBrushPhase::Cancel;
    if (!check(api.ApplyPcgBrushInput(input).success && !api.GetPcgBrushSnapshot().strokeActive,"Canvas cancel failed")) return false;
    PcgMaskDataRequest data;data.target=created.target;data.action=PcgMaskDataAction::Fill;data.fill=.25f;
    const auto pixelFingerprint=VansAssetDocument::Fingerprint(pixels->sourcePath,error);
    if (!check(api.EditPcgMaskData(data).success,"Fill failed")) return false;
    data.action=PcgMaskDataAction::Remap;data.width=64;data.height=16;data.boundsMin={-16,-8};data.boundsMax={16,8};data.preserveWorld=false;
    if (!check(api.EditPcgMaskData(data).success && api.GetPcgMaskPreview(data.target.maskGuid).width==64 &&
        api.EditPcgMaskDocument(PcgMaskDocumentAction::Undo).success && api.GetPcgMaskPreview(data.target.maskGuid).width==32 &&
        api.EditPcgMaskDocument(PcgMaskDocumentAction::Redo).success && api.GetPcgMaskPreview(data.target.maskGuid).width==64 &&
        VansAssetDocument::Fingerprint(pixels->sourcePath,error)==pixelFingerprint,"Mapping history changed disk or lost dimensions")) return false;
    data.action=PcgMaskDataAction::Export;data.path=(directory/"Export.png").string();
    if (!check(api.EditPcgMaskData(data).success,"16-bit export failed")) return false;
    data.action=PcgMaskDataAction::Fill;data.fill=0;
    if (!check(api.EditPcgMaskData(data).success,"Clear failed")) return false;
    data.action=PcgMaskDataAction::Import;data.channel=3;
    if (!check(!api.EditPcgMaskData(data).success,"Import accepted a missing channel")) return false;
    data.channel=0;
    if (!check(api.EditPcgMaskData(data).success && api.EditPcgMaskDocument(PcgMaskDocumentAction::Save).success &&
        manager.GetAssetObjectRepository().ResolveLatest<VansPcgMaskAsset>(maskId)->mask.pixels==std::vector<uint16_t>(1024,16384) &&
        manager.GetAssetObjectRepository().ResolveLatest<VansPcgMaskAsset>(copyMask)->mask.pixels==black->mask.pixels,
        "Import/save lost precision or touched another layer")) return false;
    if (!check(api.CreatePcgExclusionMask(created.target).success && !api.CreatePcgExclusionMask(created.target).success,
        "Exclusion creation failed or replaced an existing Mask")) return false;
    const auto exclusionTarget=api.GetPcgBrushSnapshot().target;
    VansAssetGuid exclusionGuid;VansAssetGuid::TryParse(exclusionTarget.maskGuid,exclusionGuid);
    const auto exclusion=manager.GetAssetObjectRepository().ResolveLatest<VansPcgMaskAsset>(exclusionGuid);
    if (!check(exclusion && exclusion->pixelAsset!=black->pixelAsset && exclusion->mask.pixels==std::vector<uint16_t>(1024,0),
        "Exclusion pixels were shared or not initially empty")) return false;
    auto instances=api.GetPcgInstances(target,0);
    if (!check(instances.success && instances.items.size()==1 && instances.items[0].position==fixed.position,
        "Fixed instance editor lost author transforms")) return false;
    PcgInstanceEditRequest instanceEdit;instanceEdit.target=target;instanceEdit.documentState=instances.documentState;
    instanceEdit.instance=instances.items[0];instanceEdit.instance.position={5,6,7};
    if (!check(api.EditPcgInstance(instanceEdit).success && api.GetPcgInstances(target,0).items[0].position==instanceEdit.instance.position &&
        !api.EditPcgInstance(instanceEdit).success,"Instance edit failed or accepted a stale recipe state")) return false;
    if (!check(api.EditPcgConfiguration(target.recipeGuid,PcgConfigurationAction::Undo).success &&
        api.GetPcgInstances(target,0).items[0].position==fixed.position,"Instance undo failed")) return false;
    instances=api.GetPcgInstances(target,0);instanceEdit.documentState=instances.documentState;instanceEdit.action=PcgInstanceAction::Add;
    if (!check(api.EditPcgInstance(instanceEdit).success && api.GetPcgInstances(target,0).total==2,"Manual instance addition failed")) return false;
    instances=api.GetPcgInstances(target,0);instanceEdit.documentState=instances.documentState;instanceEdit.instance=instances.items.back();
    instanceEdit.action=PcgInstanceAction::Remove;
    if (!check(api.EditPcgInstance(instanceEdit).success && api.GetPcgInstances(target,0).total==1,"Manual instance removal failed")) return false;
    std::cout<<"[PcgConfiguration] Typed edits, blank creation, independent copy, scene paint, undo/redo, save and removal passed\n";
    return true;
}
