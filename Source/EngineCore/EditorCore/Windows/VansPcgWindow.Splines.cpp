#include "../VansEditorWidgets.h"
#include "VansPcgWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../../EngineAPILayer/Public/IPcgEditorAPI.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"
#include "imgui.h"
#include <algorithm>
#include <cstring>

namespace VansGraphics
{
void VansPcgWindow::ShowSplines(Vans::EditorAPI::IEngineEditorAPI& api,Vans::EditorAPI::PcgSplineKind kind)
{
	using namespace Vans::EditorAPI;
	IAssetEditorAPI& assetAPI=api;
	IPcgEditorAPI& pcgAPI=api;
	IRenderEditorAPI& renderAPI=api;
	const auto snapshotOwner=pcgAPI.GetPcgSplineSnapshot();
	const auto& snapshot=*snapshotOwner;
    const auto report=[&](const PcgEditorOperationResult& result){m_Message=result.message;};
    const auto command=[&](PcgSplineCommand action) {
        PcgSplineCommandRequest request;request.command=action;request.splineId=snapshot.selectedSpline;
        request.pointId=snapshot.selectedPoint;
        request.materialGuid=action==PcgSplineCommand::AddDecal?m_DecalMaterial:m_RoadMaterial;
        request.position=m_NewSplinePosition;
		report(pcgAPI.ExecutePcgSplineCommand(request));
    };
    const auto assetName=[&](const std::string& guid) {
        if (guid.empty()) return std::string(u8"选择资源");
        const auto resolved=assetAPI.ResolveAssetGuid(guid);
        return resolved.found?resolved.asset.name:guid;
    };
    VansEditorWidgets::VansScrollableBody navigation("##pcg-spline-navigation",0);
    if (VansEditorWidgets::VansPropertyCombo combo{"Spline asset",assetName(snapshot.assetGuid).c_str(),0,u8"样条资源"})
    {
        for (const auto& asset:assetAPI.QueryAssets({AssetType::PcgSpline}))
			if (ImGui::Selectable((asset.name+"##"+asset.guid).c_str(),asset.guid==snapshot.assetGuid)) report(pcgAPI.BindPcgSplineAsset(asset.guid));
    }
	if (VansEditorWidgets::HistoryButton("Create scene spline asset",u8"新建样条资源")) report(pcgAPI.CreatePcgSplineAsset("Scene splines"));
    if (!snapshot.available) {ImGui::TextWrapped(u8"将样条资源绑定到场景地形后开始编辑。");navigation.Close();return;}
    VansEditorWidgets::SameLineIfFits(ImGui::GetFontSize()*3);ImGui::BeginDisabled(!snapshot.editable);
    if (VansEditorWidgets::HistoryButton("Save splines",u8"保存")) command(PcgSplineCommand::Save);
    VansEditorWidgets::SameLineIfFits(ImGui::GetFontSize()*6);if (VansEditorWidgets::HistoryButton("Bake fields",u8"烘焙场")) command(PcgSplineCommand::Bake);
    ImGui::EndDisabled();
    ImGui::Text("%s | %zu field tiles | rebuilt %zu",snapshot.building?"Updating":"Ready",
        snapshot.activeTiles,snapshot.rebuiltTiles);
    if (snapshot.dirty) {ImGui::SameLine();ImGui::TextUnformatted("*");}
    if (!snapshot.message.empty()) ImGui::TextWrapped("%s",snapshot.message.c_str());
    for (const auto& warning:snapshot.warnings) ImGui::TextWrapped("%s",warning.c_str());
    if (VansEditorWidgets::SectionHeader("Field quality",u8"场质量"))
    {
        if (m_SplineFieldSettingsState!=snapshot.documentState)
        {
            m_SplineFieldSettings={snapshot.fieldTexelSize,snapshot.sampleSpacing,snapshot.curveTolerance,snapshot.heightConflictThreshold};
            m_SplineFieldSettingsState=snapshot.documentState;
        }
        VansEditorWidgets::PropertyRow(u8"场纹素 (m)",[&] {return ImGui::InputFloat("Field texel (m)",&m_SplineFieldSettings[0]);});
        VansEditorWidgets::PropertyRow(u8"采样间距 (m)",[&] {return ImGui::InputFloat("Curve spacing (m)",&m_SplineFieldSettings[1]);});
        VansEditorWidgets::PropertyRow(u8"曲线误差 (m)",[&] {return ImGui::InputFloat("Curve error (m)",&m_SplineFieldSettings[2]);});
        VansEditorWidgets::PropertyRow(u8"水位警戒差 (m)",[&] {return ImGui::InputFloat("Water height warning (m)",&m_SplineFieldSettings[3]);});
        ImGui::BeginDisabled(!snapshot.editable);
        if (VansEditorWidgets::HistoryButton("Apply field quality",u8"应用质量"))
		{PcgSplineCommandRequest request;request.command=PcgSplineCommand::ConfigureFields;request.fieldSettings=m_SplineFieldSettings;report(pcgAPI.ExecutePcgSplineCommand(request));}
        ImGui::EndDisabled();
    }
    if (VansEditorWidgets::SectionHeader("Runtime control textures",u8"运行时控制纹理"))
    {
        for(const auto& preview:renderAPI.QueryRenderTextureDiagnostics(RenderTextureDiagnosticGroup::Spline)) if(preview.texture&&preview.width&&preview.height)
        {
            ImGui::TextUnformatted(preview.name.c_str());
            const float width=std::min(ImGui::GetContentRegionAvail().x,600.f);
            ImGui::Image(preview.texture,{width,width*preview.height/preview.width});
        }
    }
    ImGui::BeginDisabled(!snapshot.editable);
    ImGui::BeginDisabled(!snapshot.canUndo);if (VansEditorWidgets::HistoryButton("Undo spline edit",u8"撤销")) command(PcgSplineCommand::Undo);ImGui::EndDisabled();
    VansEditorWidgets::SameLineIfFits(ImGui::GetFontSize()*3);ImGui::BeginDisabled(!snapshot.canRedo);if (VansEditorWidgets::HistoryButton("Redo spline edit",u8"重做")) command(PcgSplineCommand::Redo);ImGui::EndDisabled();
    bool tool=snapshot.toolEnabled;
	if (ImGui::Checkbox("Edit splines in Scene",&tool)) report(pcgAPI.SelectPcgSpline(snapshot.selectedSpline,snapshot.selectedPoint,tool));
    ImGui::TextWrapped(u8"在 Scene 中选择控制点或切线，拖动 Gizmo 移动；Esc 取消拖动。");
    if (kind==PcgSplineKind::River) ImGui::TextWrapped(u8"Ctrl + 单击地形延伸端点；新点保持端点水位。");
    else ImGui::TextWrapped(kind==PcgSplineKind::Decal?
        u8"Ctrl + 单击地形延伸端点；投射遵循样条宽度。":
        u8"Ctrl + 单击地形延伸端点；新道路点采用地面高度。");
    if (kind!=PcgSplineKind::River)
    {
        const auto materials=assetAPI.QueryAssets({AssetType::Material});
        auto& selectedMaterial=kind==PcgSplineKind::Decal?m_DecalMaterial:m_RoadMaterial;
        if (kind==PcgSplineKind::Road && selectedMaterial.empty() && !materials.empty()) selectedMaterial=materials.front().guid;
        if (VansEditorWidgets::VansPropertyCombo combo{kind==PcgSplineKind::Decal?"New decal material":"New road material",
            assetName(selectedMaterial).c_str(),0,u8"新样条材质"})
        {
            for (const auto& asset:materials)
                if (ImGui::Selectable((asset.name+"##"+asset.guid).c_str(),asset.guid==selectedMaterial)) selectedMaterial=asset.guid;
        }
        if (kind==PcgSplineKind::Decal) ImGui::TextDisabled("Use a material whose type is Decal.");
    }
    VansEditorWidgets::PropertyRow(u8"起点 · 世界坐标",[&] {return ImGui::InputFloat3("New spline start (world)",m_NewSplinePosition.data());});
    if (VansEditorWidgets::HistoryButton(kind==PcgSplineKind::Road?"Add road":kind==PcgSplineKind::River?"Add river":"Add spline decal",
        kind==PcgSplineKind::Road?u8"添加道路":kind==PcgSplineKind::River?u8"添加河流":u8"添加样条贴花"))
        command(kind==PcgSplineKind::Road?PcgSplineCommand::AddRoad:
            kind==PcgSplineKind::River?PcgSplineCommand::AddRiver:PcgSplineCommand::AddDecal);
    ImGui::PushID("SplineEditor");
    const VansEditorWidgets::VansPanelIdentity originalIdentity;
    VansEditorWidgets::PanelHeader(u8"样条列表",VansEditorIcon::Spline);
    for (const auto& spline:snapshot.splines) {
        if (spline.kind!=kind) continue;
        const std::string label=spline.name+"##"+spline.id;
        if (VansEditorWidgets::IconSelectable(label.c_str(),spline.name.c_str(),VansEditorIcon::Spline,spline.id==snapshot.selectedSpline))
            report(pcgAPI.SelectPcgSpline(spline.id,{},snapshot.toolEnabled));
    }
    ImGui::PopID();
    ImGui::EndDisabled();
    navigation.Close();
    const auto selected=std::find_if(snapshot.splines.begin(),snapshot.splines.end(),[&](const auto& item){return item.id==snapshot.selectedSpline&&item.kind==kind;});
    // 两个呈现区共用草稿；本帧只同步一次，不能覆盖刚提交的单元格。
    if (selected!=snapshot.splines.end() && !m_SplinePropertyDrag)
    {m_SplineDraft=*selected;m_SplineDraftState=snapshot.documentState;}
    const auto submit=[&](PcgSplineEditPhase phase) {
        PcgSplineEditRequest request;request.phase=phase;request.documentState=m_SplineDraftState;request.spline=m_SplineDraft;
        const auto result=pcgAPI.ApplyPcgSplineEdit(request);report(result);return result.success;
    };
    const auto live=[&](bool changed) {
        if (changed)
        {
            if (!m_SplinePropertyDrag) m_SplinePropertyDrag=submit(PcgSplineEditPhase::Begin);
            if (m_SplinePropertyDrag) submit(PcgSplineEditPhase::Update);
        }
        if (ImGui::IsItemDeactivatedAfterEdit() && m_SplinePropertyDrag)
        {submit(PcgSplineEditPhase::Commit);m_SplinePropertyDrag=false;}
    };
    if (m_SplinePropertyDrag && (ImGui::IsKeyPressed(ImGuiKey_Escape)||ImGui::GetIO().AppFocusLost))
    {submit(PcgSplineEditPhase::Cancel);m_SplinePropertyDrag=false;}
    const bool propertiesVisible=BeginWorkspacePanel("PCG Properties","Inspector");
    if (propertiesVisible) {
        const VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
        VansEditorWidgets::PanelHeader(u8"样条与控制点属性",VansEditorIcon::Settings);
        VansEditorWidgets::VansScrollableBody properties("##pcg-spline-properties",0);
        ImGui::BeginDisabled(!snapshot.editable);
        if (selected!=snapshot.splines.end()) {
            if (VansEditorWidgets::HistoryButton("Frame spline in Scene",u8"在场景中定位")) command(PcgSplineCommand::Focus);
            if (ImGui::Checkbox("Locked",&m_SplineDraft.locked)) submit(PcgSplineEditPhase::Apply);
            ImGui::BeginDisabled(m_SplineDraft.locked);
            char name[256]{};std::strncpy(name,m_SplineDraft.name.c_str(),sizeof(name)-1);
            const bool renamed=VansEditorWidgets::PropertyRow(u8"名称",[&] {return ImGui::InputText("Name",name,sizeof(name));});
            if (renamed) m_SplineDraft.name=name;live(renamed);
            if (ImGui::Checkbox("Enabled",&m_SplineDraft.enabled)) submit(PcgSplineEditPhase::Apply);
            if (kind!=PcgSplineKind::Decal)
            {
                if (ImGui::Checkbox("Exclude grass and trees",&m_SplineDraft.excludeVegetation)) submit(PcgSplineEditPhase::Apply);
                if (m_SplineDraft.excludeVegetation) live(VansEditorWidgets::PropertyRow(u8"植被边缘淡出 (m)",[&] {return ImGui::DragFloat("Vegetation edge fade (m)",&m_SplineDraft.vegetationFade,.1f,.05f,1000);}));
                live(VansEditorWidgets::PropertyRow(u8"地形顺序",[&] {return ImGui::DragInt("Terrain order",&m_SplineDraft.priority,1,-10000,10000);}));
                live(VansEditorWidgets::PropertyRow(u8"路肩宽度 (m)",[&] {return ImGui::DragFloat("Terrain shoulder (m)",&m_SplineDraft.shoulder,.1f,0,1000);}));
                live(VansEditorWidgets::PropertyRow(u8"覆盖混合 (m)",[&] {return ImGui::DragFloat("Coverage blend (m)",&m_SplineDraft.blendWidth,.05f,.01f,1000);}));
            }
            if (kind==PcgSplineKind::Road)
            {
                if (VansEditorWidgets::PropertyRow(u8"参与路口融合",[&] {return ImGui::Checkbox("Junction fusion",&m_SplineDraft.junctionFusionEnabled);}))
                    submit(PcgSplineEditPhase::Apply);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"两条道路都开启时生成同层圆角路口；同一路的自交也使用此开关。");
                if (VansEditorWidgets::VansPropertyCombo combo{"PBR material",assetName(m_SplineDraft.materialGuid).c_str(),0,u8"PBR 材质"})
                {
                    for (const auto& asset:assetAPI.QueryAssets({AssetType::Material}))
                        if (ImGui::Selectable((asset.name+"##"+asset.guid).c_str(),asset.guid==m_SplineDraft.materialGuid))
                        {m_SplineDraft.materialGuid=asset.guid;submit(PcgSplineEditPhase::Apply);}
                }
                // 切换模式前也可设置独立材质，避免未赋材质的投影模式无法提交。
                if (VansEditorWidgets::VansPropertyCombo combo{"Road decal material",assetName(m_SplineDraft.roadDecalMaterialGuid).c_str(),0,u8"道路贴花材质"})
                {
                    for (const auto& asset:assetAPI.QueryAssets({AssetType::Material}))
                        if (ImGui::Selectable((asset.name+"##road-decal-"+asset.guid).c_str(),asset.guid==m_SplineDraft.roadDecalMaterialGuid))
                        {m_SplineDraft.roadDecalMaterialGuid=asset.guid;submit(PcgSplineEditPhase::Apply);}
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Independent PBR surface material for Road Decal. Uses road UV projection, not the ordinary Decal shader.");
                int roadRenderMode=static_cast<int>(m_SplineDraft.roadRenderMode);
                if (VansEditorWidgets::PropertyRow(u8"道路呈现",[&] {return ImGui::Combo("Road render",&roadRenderMode,"Road mesh\0Projected decal\0");}))
                {
                    m_SplineDraft.roadRenderMode=static_cast<PcgRoadRenderMode>(roadRenderMode);
                    submit(PcgSplineEditPhase::Apply);
                }
                if (m_SplineDraft.roadRenderMode==PcgRoadRenderMode::ProjectedDecal)
                {
                    live(VansEditorWidgets::PropertyRow(u8"贴花排序",[&] {return ImGui::DragInt("Decal sort priority",&m_SplineDraft.decalSortPriority,1,-32768,32767);}));
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Higher values draw later, above lower-priority road and ordinary decals. Terrain order is separate.");
                    live(VansEditorWidgets::PropertyRow(u8"投射深度 (m)",[&] {return ImGui::DragFloat("Projection depth (m)",&m_SplineDraft.projectedDepth,.1f,.05f,100);}));
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The proxy volume extends downward only to rasterize the road onto terrain.");
                }
                live(VansEditorWidgets::PropertyRow(u8"路面偏移 (m)",[&] {return ImGui::DragFloat("Road surface offset (m)",&m_SplineDraft.surfaceOffset,.005f,0,1);}));
                live(VansEditorWidgets::PropertyRow(u8"沿路重复 (m)",[&] {return ImGui::DragFloat("Along-road repeat (m)",&m_SplineDraft.textureRepeat,.1f,.01f,1000);}));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("One texture across the full road width; repeat along the spline. U runs across, V runs along the road.");
            }
            else if (kind==PcgSplineKind::Decal)
            {
                if (VansEditorWidgets::VansPropertyCombo combo{"Decal material",assetName(m_SplineDraft.materialGuid).c_str(),0,u8"Decal 材质"})
                {
                    for (const auto& asset:assetAPI.QueryAssets({AssetType::Material}))
                        if (ImGui::Selectable((asset.name+"##spline-decal-"+asset.guid).c_str(),asset.guid==m_SplineDraft.materialGuid))
                        {m_SplineDraft.materialGuid=asset.guid;submit(PcgSplineEditPhase::Apply);}
                }
                live(VansEditorWidgets::PropertyRow(u8"贴花排序",[&] {return ImGui::DragInt("Decal sort priority",&m_SplineDraft.decalSortPriority,1,-32768,32767);}));
                live(VansEditorWidgets::PropertyRow(u8"投射深度 (m)",[&] {return ImGui::DragFloat("Projection depth (m)",&m_SplineDraft.projectedDepth,.1f,.05f,100);}));
                live(VansEditorWidgets::PropertyRow(u8"投射高度偏移 (m)",[&] {return ImGui::DragFloat("Projection height offset (m)",&m_SplineDraft.surfaceOffset,.005f,0,1);}));
                live(VansEditorWidgets::PropertyRow(u8"沿样条重复 (m)",[&] {return ImGui::DragFloat("Along-spline repeat (m)",&m_SplineDraft.textureRepeat,.1f,.01f,1000);}));
                ImGui::TextDisabled("U spans the strip width; V follows the spline. Texture alpha shapes the tracks.");
                ImGui::TextDisabled("Side/end alpha fade and optional noise mask are set on the Decal material.");
            }
            else
            {
                bool reverse=m_SplineDraft.flowSign<0;
                live(VansEditorWidgets::PropertyRow(u8"水面下降 (m)",[&] {return ImGui::DragFloat("Water surface drop (m)",&m_SplineDraft.waterSurfaceDrop,.01f,0,100);}));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Water level = spline height - drop. Bed depth is measured below this water level.");
                ImGui::TextUnformatted("Water Level transition");
                live(VansEditorWidgets::PropertyRow(u8"边界混合 (m)",[&] {return ImGui::DragFloat("Boundary blend (m)",&m_SplineDraft.waterBlendWidthMeters,.25f,0,1000);}));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Blend water height, waves and normals inward from the buried mask edge. Minimum effective width: four field texels. Does not change terrain.");
                live(VansEditorWidgets::PropertyRow(u8"起点混合 (m)",[&] {return ImGui::DragFloat("Start blend (m)",&m_SplineDraft.waterBlendStartMeters,.5f,0,1000000);}));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Distance from the first point to full river waves. 0 keeps only the buried boundary blend. Independent of flow direction.");
                live(VansEditorWidgets::PropertyRow(u8"终点混合 (m)",[&] {return ImGui::DragFloat("End blend (m)",&m_SplineDraft.waterBlendEndMeters,.5f,0,1000000);}));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Distance from the last point to full river waves. Increase at a lake/sea outlet; use 0 at tributary junctions. Nonzero distances span at least four field texels.");
                if (ImGui::Checkbox("Carve riverbed",&m_SplineDraft.carveRiverbed)) submit(PcgSplineEditPhase::Apply);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Disable when the riverbed is sculpted directly into the terrain.");
                live(VansEditorWidgets::PropertyRow(u8"湿润河岸宽度 (m)", [&] {return ImGui::DragFloat("Wet bank width (m)",&m_SplineDraft.wetBankWidthMeters,.1f,
                    std::max(snapshot.minimumRiverTransitionWidth,.2f),1000);}));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Terrain stays fully wet below the river and fades to dry across this distance beyond each bank.");
                live(VansEditorWidgets::PropertyRow(u8"湿润强度", [&] {return ImGui::SliderFloat("Wetness strength",&m_SplineDraft.wetnessStrength,0,1,"%.2f");}));
                if (ImGui::Checkbox("Reverse water flow",&reverse)) {m_SplineDraft.flowSign=reverse?-1.f:1.f;submit(PcgSplineEditPhase::Apply);}
                live(VansEditorWidgets::PropertyRow(u8"上游淡出 (m)",[&] {return ImGui::DragFloat("Upstream fade (m)",&m_SplineDraft.fadeInDistance,.1f,0,10000);}));
                live(VansEditorWidgets::PropertyRow(u8"下游淡出 (m)",[&] {return ImGui::DragFloat("Downstream fade (m)",&m_SplineDraft.fadeOutDistance,.1f,0,10000);}));
                if (ImGui::Checkbox("Normal flow",&m_SplineDraft.normalFlowEnabled)) submit(PcgSplineEditPhase::Apply);
            }
			if (kind!=PcgSplineKind::Decal && VansEditorWidgets::SectionHeader("Continuity diagnostics",u8"连续性诊断"))
			{
				ImGui::Text("Coordinate: offset %.3f m, sign %+.0f",
					selected->coordinateOffset,selected->coordinateSign);
				ImGui::Text("Continuation: %s",selected->continuation?"yes":"no");
				ImGui::Text("Envelope: offset %.3f m, length %.3f m",
					selected->envelopeOffset,selected->envelopeLength);
				ImGui::TextDisabled("Read-only values maintained by spline split/import continuity.");
			}
            if (VansEditorWidgets::HistoryButton("Duplicate",u8"复制")) command(PcgSplineCommand::Duplicate);
            VansEditorWidgets::SameLineIfFits(ImGui::GetFontSize()*6);if (VansEditorWidgets::HistoryButton("Reverse point order",u8"反转")) command(PcgSplineCommand::Reverse);
            VansEditorWidgets::SameLineIfFits(ImGui::GetFontSize()*6);if (VansEditorWidgets::HistoryButton("Delete spline",u8"删除样条")) command(PcgSplineCommand::Remove);
            VansGraphics::VansEditorWidgets::TaskSpacing();
            for (std::size_t i=0;i<m_SplineDraft.points.size();++i)
            {
                auto& point=m_SplineDraft.points[i];
                if (point.id!=snapshot.selectedPoint) continue;
                VansEditorWidgets::GroupHeader((std::string(u8"控制点 ")+std::to_string(i+1)).c_str());
                if (m_RevealPoint) {ImGui::SetScrollHereY(.1f);m_RevealPoint=false;}
                ImGui::PushID(point.id.c_str());
                ImGui::BeginDisabled(point.tangentMode==PcgSplineTangentMode::Auto);
                live(VansEditorWidgets::PropertyRow(u8"入切线",[&] {return ImGui::DragFloat3("Incoming handle",point.arrive.data(),.05f);}));
                live(VansEditorWidgets::PropertyRow(u8"出切线",[&] {return ImGui::DragFloat3("Outgoing handle",point.leave.data(),.05f);}));ImGui::EndDisabled();
                if (ImGui::Checkbox("Link widths",&point.linkedWidth)) {if(point.linkedWidth)point.rightWidth=point.leftWidth;submit(PcgSplineEditPhase::Apply);}
                const bool width=VansEditorWidgets::PropertyRow(point.linkedWidth?u8"半宽 (m)":u8"左半宽 (m)",[&] {
                    return ImGui::DragFloat(point.linkedWidth?"Half width (m)":"Left width (m)",&point.leftWidth,.05f,.05f,1000);});
                if (point.linkedWidth) point.rightWidth=point.leftWidth;live(width);
                if (!point.linkedWidth) live(VansEditorWidgets::PropertyRow(u8"右半宽 (m)",[&] {return ImGui::DragFloat("Right width (m)",&point.rightWidth,.05f,.05f,1000);}));
                if (kind==PcgSplineKind::Road) live(VansEditorWidgets::PropertyRow(u8"倾斜角 (°)",[&] {return ImGui::DragFloat("Bank (degrees)",&point.bankAngleDegrees,.1f,-45,45);}));
                else if (kind==PcgSplineKind::River)
                {
                    live(VansEditorWidgets::PropertyRow(u8"河深 (m)",[&] {return ImGui::DragFloat("River depth (m)",&point.depth,.05f,.05f,1000);}));
                    live(VansEditorWidgets::PropertyRow(u8"河岸陡度",[&] {return ImGui::SliderFloat("Bank steepness",&point.bankSteepness,0,.9f,"%.2f");}));
                    ImGui::TextDisabled("0: gentle bowl; higher: wider deep bed, steeper banks. Ground is only lowered.");
                    live(VansEditorWidgets::PropertyRow(u8"流速 (m/s)",[&] {return ImGui::DragFloat("Flow speed (m/s)",&point.speed,.05f,0,100);}));
                    ImGui::Text("After endpoint fade: %.2f m/s",point.effectiveFlowSpeed);
                }
                ImGui::PopID();
            }
            ImGui::EndDisabled();
        } else ImGui::TextWrapped(u8"在左侧选择样条；在底部选择控制点。");
        ImGui::EndDisabled();
        properties.Close();
    }
    ImGui::End();
    if (BeginWorkspacePanel("PCG Workbench","Project")) {
        const VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
        VansEditorWidgets::PanelHeader(u8"样条控制点 / Control Points",VansEditorIcon::Spline);
        if (selected!=snapshot.splines.end()) {
            ImGui::BeginDisabled(!snapshot.editable || m_SplineDraft.locked);
            for (std::size_t i=0;i<m_SplineDraft.points.size();++i) {
                auto& point=m_SplineDraft.points[i];
                if (point.id!=snapshot.selectedPoint) continue;
                ImGui::PushID(point.id.c_str());
                if (i+1<m_SplineDraft.points.size() && VansEditorWidgets::HistoryButton("Insert midpoint after",u8"插入中点"))
                {
                    PcgSplineCommandRequest request;request.command=PcgSplineCommand::InsertPoint;request.splineId=m_SplineDraft.id;
					request.segment=static_cast<std::uint32_t>(i);report(pcgAPI.ExecutePcgSplineCommand(request));
                }
                VansEditorWidgets::SameLineIfFits(ImGui::GetFontSize()*6);if (VansEditorWidgets::HistoryButton("Delete point",u8"删除控制点")) command(PcgSplineCommand::RemovePoint);
                ImGui::PopID();
            }
            const ImVec2 tableSize(0,std::max(ImGui::GetFrameHeight()*3,ImGui::GetContentRegionAvail().y));
            if (ImGui::BeginTable("##pcg-control-points",7,ImGuiTableFlags_Borders|ImGuiTableFlags_RowBg|
                ImGuiTableFlags_ScrollY|ImGuiTableFlags_Resizable,tableSize)) {
                {
                const VansEditorWidgets::VansPanelIdentityScope rowIdentity(originalIdentity);
                ImGui::TableSetupScrollFreeze(0,1);
                ImGui::TableSetupColumn(u8"控制点",ImGuiTableColumnFlags_WidthFixed,ImGui::GetFontSize()*6);
                for (const char* title:{"X","Y","Z",u8"宽度 (m)",u8"切线",u8"下一段"}) ImGui::TableSetupColumn(title);
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;clipper.Begin(static_cast<int>(m_SplineDraft.points.size()));
                // 活动行滚出视野后仍须提交控件，接收原生结束编辑事件。
                if (m_SplinePropertyDrag) for (int i=0;i<static_cast<int>(m_SplineDraft.points.size());++i)
                    if (m_SplineDraft.points[i].id==snapshot.selectedPoint) clipper.IncludeItemByIndex(i);
                while (clipper.Step()) for (int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
                    auto& point=m_SplineDraft.points[static_cast<std::size_t>(i)];
                    ImGui::TableNextRow();ImGui::TableNextColumn();
                    const std::string label="Point "+std::to_string(i+1)+"##"+point.id;
                    ImGui::AlignTextToFramePadding();
                    if (ImGui::Selectable(label.c_str(),point.id==snapshot.selectedPoint)) {
                        const auto result=pcgAPI.SelectPcgSpline(m_SplineDraft.id,point.id,snapshot.toolEnabled);
                        report(result);if(result.success)m_RevealPoint=true;
                    }
                    const auto selectCell=[&] {
                        if (ImGui::IsItemActivated() && !m_SplinePropertyDrag && point.id!=snapshot.selectedPoint) {
                            const auto result=pcgAPI.SelectPcgSpline(m_SplineDraft.id,point.id,snapshot.toolEnabled);
                            report(result);if(result.success)m_RevealPoint=true;
                        }
                    };
                    ImGui::PushID(point.id.c_str());
                    // 保留原 DragFloat3 的 label/axis/空 label 标量 ID。
                    ImGui::PushID("Position (m)");
                    for(int axis=0;axis<3;++axis) {
                        ImGui::TableNextColumn();ImGui::PushID(axis);
                        const bool changed=VansEditorWidgets::ValueField([&] {return ImGui::DragFloat("",&point.position[axis],.05f);});
                        selectCell();live(changed);ImGui::PopID();
                    }
                    ImGui::PopID();
                    ImGui::TableNextColumn();
                    float totalWidth=point.leftWidth+point.rightWidth;
                    const bool totalChanged=VansEditorWidgets::ValueField([&] {return ImGui::DragFloat("Total width (m)",&totalWidth,.1f,.1f,2000);});
                    selectCell();
                    if (totalChanged)
                    {const float ratio=point.leftWidth/(point.leftWidth+point.rightWidth);point.leftWidth=std::max(.05f,totalWidth*ratio);point.rightWidth=std::max(.05f,totalWidth*(1-ratio));}
                    live(totalChanged);
                    ImGui::TableNextColumn();
                    int tangent=static_cast<int>(point.tangentMode);
                    const bool tangentChanged=VansEditorWidgets::ValueField([&] {return ImGui::Combo("Tangents",&tangent,"Auto\0Aligned\0Mirrored\0Broken\0");});
                    selectCell();
                    if (tangentChanged) {point.tangentMode=static_cast<PcgSplineTangentMode>(tangent);submit(PcgSplineEditPhase::Apply);}
                    ImGui::TableNextColumn();
                    int segment=static_cast<int>(point.outgoing);
                    const bool segmentChanged=VansEditorWidgets::ValueField([&] {return ImGui::Combo("Next segment",&segment,"Curve\0Line\0");});
                    selectCell();
                    if (segmentChanged) {point.outgoing=static_cast<PcgSplineSegmentMode>(segment);submit(PcgSplineEditPhase::Apply);}
                    ImGui::PopID();
                }
                }
                ImGui::EndTable();
            }
            ImGui::EndDisabled();
        } else ImGui::TextWrapped(u8"选择样条后显示真实控制点。");
    }
    ImGui::End();
}
}
