#include "../VansEditorWidgets.h"
#include "../VansEditorConfiguration.h"
#include "VansPcgWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../../EngineAPILayer/Public/IPcgEditorAPI.h"
#include "imgui.h"
#include <algorithm>
#include <cfloat>
namespace VansGraphics
{
bool VansPcgWindow::BeginWorkspacePanel(const char* name, const char* anchor)
{
    VansEditorWidgets::PrepareCompanionWindow(anchor);
    const bool visible=ImGui::Begin(name);
    // 两个 dock 节点分别选页；不能用只有一个全局目标的键盘焦点代替。
    if (m_RevealWorkspace && !VansEditorWidgets::RevealCurrentDockTab()) m_RevealDeferred=true;
    return visible;
}
void VansPcgWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& api)
{
    using namespace Vans::EditorAPI;
	IPcgEditorAPI& pcgAPI = api;
	IAssetEditorAPI& assetAPI = api;
    const auto report=[&](const PcgEditorOperationResult& result) {m_Message=result.message;};
    if (m_SplinePropertyDrag && (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Pcg) || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
        (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsAnyItemActive())))
    {
        PcgSplineEditRequest request;request.spline=m_SplineDraft;request.documentState=m_SplineDraftState;
        request.phase=ImGui::IsKeyPressed(ImGuiKey_Escape)?PcgSplineEditPhase::Cancel:PcgSplineEditPhase::Commit;
		report(pcgAPI.ApplyPcgSplineEdit(request));m_SplinePropertyDrag=false;
    }
    if (m_CanvasDragging && (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Pcg) || !ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsKeyPressed(ImGuiKey_Escape))) {
        PcgBrushInput input;input.target=m_CanvasTarget;input.space=PcgBrushSpace::MaskCanvas;
        input.phase=ImGui::IsKeyPressed(ImGuiKey_Escape)?PcgBrushPhase::Cancel:PcgBrushPhase::End;
		report(pcgAPI.ApplyPcgBrushInput(input));m_CanvasDragging=false;
    }
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Pcg))
    {
        m_RevealPoint=false;m_RevealDeferred=false;
		if (pcgAPI.GetPcgBrushSnapshot().enabled) report(pcgAPI.SelectPcgBrushTarget({},false));
		if (pcgAPI.GetPcgSplineStatus().toolEnabled) report(pcgAPI.SelectPcgSpline({},{},false));
        return;
    }
    const auto& metrics=VansEditorTheme::Metrics();
    ImGui::SetNextWindowSize(ImVec2(metrics.dialogMinimumSize[0],metrics.dialogWindowSize[1]),ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(metrics.labelMinimum*2.5f,metrics.headerHeight*6),ImVec2(FLT_MAX,FLT_MAX));
    if (!ImGui::Begin("PCG", VansEditorWindow::WindowOpenState(VansEditorWindowId::Pcg))) {ImGui::End();return;}
	m_RevealWorkspace = ImGui::IsWindowAppearing() || m_RevealDeferred;
    m_RevealDeferred=false;
	VansEditorWidgets::PanelHeader(u8"植被与样条 / PCG", VansEditorIcon::Plant);
	const auto snapshot=pcgAPI.GetPcgEditorSnapshot();
    if (snapshot.previewPending) ImGui::TextDisabled("Preparing vegetation resources");
    for (const auto& error : snapshot.errors) ImGui::TextWrapped("%s",error.c_str());
    if (!m_Message.empty()) ImGui::TextWrapped("%s",m_Message.c_str());
    if (ImGui::BeginTabBar("PlantCategories"))
    {
        for (int category=0;category<2;++category)
        {
            if (!ImGui::BeginTabItem(category==0?"Grass":"Trees")) continue;
			if (m_Category!=category) {report(pcgAPI.SelectPcgBrushTarget({},false));pcgAPI.SelectPcgSpline({},{},false);m_Category=category;m_RevealWorkspace=true;m_RevealPoint=false;}
			ShowLayerActions(pcgAPI,assetAPI,snapshot,category);
			auto brush=pcgAPI.GetPcgBrushSnapshot();
            // 原表格作用域成为三个呈现分区共享的命令身份；不复制选择或领域文档。
            ImGui::PushID("PlantLayers");
            {
                const VansEditorWidgets::VansPanelIdentity originalIdentity;
                VansEditorWidgets::PanelHeader(u8"分布图层", VansEditorIcon::Folder);
                VansEditorWidgets::VansScrollableBody layers("##pcg-layer-list",0);
                bool any=false;
                for (const auto& layer : snapshot.layers)
                {
                    if (layer.tree!=(category==1)) continue;
                    any=true;
                    PcgBrushTarget target{layer.recipeGuid,layer.regionId,layer.layerId,layer.densityMaskGuid};
                    const bool selected=brush.target.recipeGuid==layer.recipeGuid &&
                        brush.target.regionId==layer.regionId && brush.target.layerId==layer.layerId;
                    ImGui::PushID((layer.recipeGuid+"/"+layer.regionId+"/"+layer.layerId).c_str());
                    if (VansEditorWidgets::IconSelectable(layer.name.c_str(),layer.name.c_str(),VansEditorIcon::Plant,selected))
					{report(pcgAPI.SelectPcgBrushTarget(target,false));brush=pcgAPI.GetPcgBrushSnapshot();}
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s / %s",layer.recipeName.c_str(),layer.regionName.c_str());
                    ImGui::PopID();
                }
                if (!any) ImGui::TextWrapped(u8"当前分类没有分布图层。");
                layers.Close();
                const auto selected=std::find_if(snapshot.layers.begin(),snapshot.layers.end(),[&](const auto& layer) {
                    return layer.tree==(category==1) && layer.recipeGuid==brush.target.recipeGuid &&
                        layer.regionId==brush.target.regionId && layer.layerId==brush.target.layerId;
                });
                const bool propertiesOpen=BeginWorkspacePanel("PCG Properties","Inspector");
                if (propertiesOpen)
                {
                    const VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
                    VansEditorWidgets::PanelHeader(u8"植被属性 / Properties", VansEditorIcon::Settings);
                    VansEditorWidgets::VansScrollableBody properties("##pcg-properties",0);
                    if (selected!=snapshot.layers.end()) {
                    const auto& layer=*selected;
                    ImGui::TextUnformatted(layer.name.c_str());
                    ImGui::Text(u8"植物：%s（%zu 个变体）",layer.plantName.c_str(),layer.variantCount);
                    ImGui::Text(u8"来源：%s  密度：%.3f / m²",layer.source.c_str(),layer.density);
                    if (layer.tree && layer.source=="count") ImGui::Text(u8"目标树木：%u",layer.treeTargetCount);
                    ImGui::Text(u8"固定：%zu  添加：%zu",layer.fixedCount,layer.addedCount);
                    ImGui::Text(u8"范围：%.2f, %.2f → %.2f, %.2f",layer.boundsMin[0],layer.boundsMin[1],layer.boundsMax[0],layer.boundsMax[1]);
					ShowConfiguration(pcgAPI,assetAPI,layer);
                    VansGraphics::VansEditorWidgets::TaskSpacing();
                    VansEditorWidgets::PanelHeader(u8"遮罩笔刷",VansEditorIcon::Paint);
                    const auto chooseMask=[&](const char* label,const std::string& guid) {
                        if (guid.empty()) return;
                        if (ImGui::RadioButton(label,brush.target.maskGuid==guid))
                        {
						report(pcgAPI.SelectPcgBrushTarget({layer.recipeGuid,layer.regionId,layer.layerId,guid},false));
						brush=pcgAPI.GetPcgBrushSnapshot();
                        }
                    };
                    chooseMask("Density Mask",layer.densityMaskGuid);
                    if (!layer.exclusionMaskGuid.empty()) {ImGui::SameLine();chooseMask("Exclusion Mask",layer.exclusionMaskGuid);}
                    else {
                        ImGui::SameLine();ImGui::BeginDisabled(!brush.canvasEditable || brush.strokeActive);
						if (VansEditorWidgets::HistoryButton("Create exclusion Mask",u8"创建排除遮罩")) report(pcgAPI.CreatePcgExclusionMask(brush.target));
                        ImGui::EndDisabled();
                    }
                    bool enabled=brush.enabled;
                    ImGui::BeginDisabled(!brush.editable || layer.locked);
                    if (VansEditorWidgets::BooleanProperty("Paint in Scene",u8"在 Scene 中绘制",&enabled))
					{report(pcgAPI.SelectPcgBrushTarget(brush.target,enabled));brush=pcgAPI.GetPcgBrushSnapshot();}
                    ImGui::EndDisabled();
                    ImGui::TextDisabled(u8"左键绘制 · Shift 擦除 · Esc 取消笔触");
                    if (layer.source=="count") ImGui::TextWrapped(u8"计数模式在整个区域内补足目标数量；密度模式控制局部覆盖。");
                    if (layer.source=="fixed")
                        ImGui::TextWrapped(u8"Mask 按根部位置过滤固定实例。擦除隐藏实例，涂回可按原有变换恢复。");
                    ImGui::BeginDisabled(brush.strokeActive || !brush.canvasEditable);
                    if (!(m_BrushTarget==brush.target) || (!ImGui::IsAnyItemActive() && !m_BrushDraftEditing))
                    {m_BrushTarget=brush.target;m_BrushDraft=brush.settings;}
                    int operation=static_cast<int>(m_BrushDraft.operation);
                    bool commit=VansEditorWidgets::PropertyRow(u8"操作", [&] {return ImGui::Combo("Operation",&operation,"Add\0Subtract\0Set value\0Smooth\0Erase\0");});
                    m_BrushDraft.operation=static_cast<PcgBrushOperation>(operation);
                    const auto slider=[&](const char* label,const char* caption,float& value,float step,float minimum,float maximum) {
                        VansEditorWidgets::PropertyRow(caption,[&] {return ImGui::DragFloat(label,&value,step,minimum,maximum);});
                        if (ImGui::IsItemActive()) m_BrushDraftEditing=true;
                        commit=ImGui::IsItemDeactivatedAfterEdit()||commit;
                    };
                    slider("Radius (m)",u8"半径 (m)",m_BrushDraft.radius,.05f,.01f,10000);
                    slider("Strength",u8"强度",m_BrushDraft.strength,.01f,0,1);
                    slider("Hardness",u8"硬度",m_BrushDraft.hardness,.01f,0,1);
                    slider("Target value",u8"目标值",m_BrushDraft.targetValue,.01f,0,1);
                    slider("Dab spacing / radius",u8"笔触间距 / 半径",m_BrushDraft.spacingFraction,.01f,.01f,1);
					if (commit) {report(pcgAPI.ConfigurePcgBrush(m_BrushDraft));m_BrushDraftEditing=false;}
                    ImGui::BeginDisabled(!brush.canUndo);
					if (VansEditorWidgets::HistoryButton("Undo",u8"撤销")) report(pcgAPI.EditPcgMaskDocument(PcgMaskDocumentAction::Undo));
                    ImGui::EndDisabled();ImGui::SameLine();
                    ImGui::BeginDisabled(!brush.canRedo);
					if (VansEditorWidgets::HistoryButton("Redo",u8"重做")) report(pcgAPI.EditPcgMaskDocument(PcgMaskDocumentAction::Redo));
                    ImGui::EndDisabled();VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"保存 Mask").x+ImGui::GetStyle().FramePadding.x*2);
					if (VansEditorWidgets::HistoryButton("Save Mask",u8"保存 Mask")) report(pcgAPI.EditPcgMaskDocument(PcgMaskDocumentAction::Save));
                    ImGui::EndDisabled();
                    if (brush.dirty) {ImGui::SameLine();ImGui::TextUnformatted("*");}
                    if (!brush.message.empty()) ImGui::TextWrapped("%s",brush.message.c_str());
                    } else ImGui::TextWrapped(u8"在左侧选择一个分布图层。");
                    properties.Close();
                }
                ImGui::End();
                if (BeginWorkspacePanel("PCG Workbench","Project")) {
                    const VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
                    VansEditorWidgets::PanelHeader(u8"遮罩与实例 / Workbench", VansEditorIcon::Grid);
                    if (selected!=snapshot.layers.end()) {
                        if (ImGui::BeginTabBar("##pcg-workbench-pages")) {
                            if (ImGui::BeginTabItem(u8"遮罩 / Mask")) {
                                {const VansEditorWidgets::VansPanelIdentityScope pageIdentity(originalIdentity);
                                VansEditorWidgets::VansScrollableBody workbench("##pcg-workbench",0);
                                ShowMaskCanvas(pcgAPI,pcgAPI.GetPcgBrushSnapshot());}
                                ImGui::EndTabItem();
                            }
                            if (ImGui::BeginTabItem(u8"实例 / Instances")) {
                                {const VansEditorWidgets::VansPanelIdentityScope pageIdentity(originalIdentity);
                                VansEditorWidgets::VansScrollableBody workbench("##pcg-workbench",0);
                                ShowInstances(pcgAPI,pcgAPI.GetPcgBrushSnapshot(),*selected);}
                                ImGui::EndTabItem();
                            }
                            ImGui::EndTabBar();
                        }
                    } else ImGui::TextWrapped(u8"选择图层后编辑其 Mask 和实例。");
                }
                ImGui::End();
            }
            ImGui::PopID();
            ImGui::EndTabItem();
        }
        for (int category=2;category<5;++category)
        {
            if (!ImGui::BeginTabItem(category==2?"Roads":category==3?"Rivers":"Spline Decals")) continue;
			if (m_Category!=category) {report(pcgAPI.SelectPcgBrushTarget({},false));m_Category=category;m_RevealWorkspace=true;m_RevealPoint=false;}
            ShowSplines(api,category==2?PcgSplineKind::Road:category==3?PcgSplineKind::River:PcgSplineKind::Decal);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}
}
