#include "../VansEditorWidgets.h"
#include "VansPcgWindow.h"
#include "../../EngineAPILayer/Public/IPcgEditorAPI.h"
#include <imgui.h>
#include <algorithm>
#include <vector>

namespace VansGraphics
{
void VansPcgWindow::ShowInstances(Vans::EditorAPI::IPcgEditorAPI& api,const Vans::EditorAPI::PcgBrushSnapshot& brush,
    const Vans::EditorAPI::PcgLayerSnapshot& layer)
{
    using namespace Vans::EditorAPI;
    if (!VansEditorWidgets::SectionHeader("Individual instances",u8"独立实例",ImGuiTreeNodeFlags_DefaultOpen)) return;
    if (m_InstanceTarget.recipeGuid!=brush.target.recipeGuid || m_InstanceTarget.regionId!=brush.target.regionId ||
        m_InstanceTarget.layerId!=brush.target.layerId) {
        m_InstanceTarget=brush.target;m_Instances={};m_InstanceDraft={};
    }
    const VansEditorWidgets::VansPanelIdentity originalIdentity;
    const int columns=ImGui::GetContentRegionAvail().x>=ImGui::GetFontSize()*45?2:1;
    if (!ImGui::BeginTable("##pcg-instance-layout",columns,ImGuiTableFlags_Resizable|ImGuiTableFlags_BordersInnerV)) return;
    {
    const VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
    ImGui::TableSetupColumn("Instances",ImGuiTableColumnFlags_WidthStretch,1.f);
    if (columns==2) ImGui::TableSetupColumn("Properties",ImGuiTableColumnFlags_WidthStretch,1.f);
    ImGui::TableNextRow();ImGui::TableNextColumn();
    const auto refresh=[&](uint64_t offset) {m_Instances=api.GetPcgInstances(brush.target,offset);};
    if (!m_Instances.success || VansEditorWidgets::HistoryButton("Refresh instances",u8"刷新实例")) refresh(m_Instances.offset);
    VansEditorWidgets::SameLineIfFits(ImGui::GetFontSize()*9);ImGui::Text(u8"%llu 个实例",static_cast<unsigned long long>(m_Instances.total));
    if (!m_Instances.message.empty()) ImGui::TextWrapped("%s",m_Instances.message.c_str());
    ImGui::BeginDisabled(!m_Instances.offset);
    if (VansEditorWidgets::HistoryButton("Previous 128",u8"上一页")) refresh(m_Instances.offset>=128?m_Instances.offset-128:0);
    ImGui::EndDisabled();ImGui::SameLine();
    ImGui::BeginDisabled(m_Instances.offset+128>=m_Instances.total);
    if (VansEditorWidgets::HistoryButton("Next 128",u8"下一页")) refresh(m_Instances.offset+128);
    ImGui::EndDisabled();
    if (ImGui::BeginChild("InstanceList",ImVec2(0,columns==2?std::max(ImGui::GetFrameHeight()*3,ImGui::GetContentRegionAvail().y):ImGui::GetFrameHeight()*6),true)) {
        for (const auto& item:m_Instances.items) {
            const char* kind=item.origin==PcgInstanceOrigin::Fixed?"Fixed":item.origin==PcgInstanceOrigin::Added?"Added":
                item.removed?"Removed":item.locked?"Locked":item.orphan?"Orphan override":"Generated";
            const std::string label=std::string(kind)+"  "+item.id+"  "+item.variant;
            const char* kindCaption=item.origin==PcgInstanceOrigin::Fixed?u8"固定":item.origin==PcgInstanceOrigin::Added?u8"添加":
                item.removed?u8"已移除":item.locked?u8"锁定":item.orphan?u8"孤立覆盖":u8"生成";
            const std::string caption=std::string(kindCaption)+"  "+item.id;
            if (VansEditorWidgets::IconSelectable(label.c_str(),caption.c_str(),VansEditorIcon::Plant,m_InstanceDraft.id==item.id)) m_InstanceDraft=item;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("ID: %s\nVariant: %s",item.id.c_str(),item.variant.c_str());
        }
    }
    ImGui::EndChild();
    const auto drawProperties=[&] {
    ImGui::TextWrapped(u8"固定与手动添加的实例保留已编辑变换。锁定可在 Mask 或密度变化时保留生成实例；重置覆盖恢复程序控制。");
    ImGui::BeginDisabled(!brush.canvasEditable || brush.strokeActive);
    if (VansEditorWidgets::HistoryButton("New instance",u8"新建实例")) m_InstanceDraft={};
    if (!m_InstanceDraft.id.empty()) ImGui::TextDisabled("ID: %s",m_InstanceDraft.id.c_str());
    // The current published layer already supplies these read-only values. Decoding the whole
    // recipe here would copy every authored instance on every frame; local configuration drafts
    // are deliberately not used, so unapplied edits cannot change the instance controls.
    const auto plant=api.GetPcgPlantConfiguration(layer.plantGuid);
    const auto selectedVariant=std::find_if(plant.variants.begin(),plant.variants.end(),[&](const auto& variant){return variant.id==m_InstanceDraft.variant;});
    const char* variantName=m_InstanceDraft.variant.empty()?u8"选择变体":selectedVariant==plant.variants.end()?m_InstanceDraft.variant.c_str():selectedVariant->name.c_str();
    if (VansEditorWidgets::VansPropertyCombo combo{"Instance variant",variantName,0,u8"实例变体"}) {
        for (const auto& variant:plant.variants)
            if (ImGui::Selectable((variant.name+"##"+variant.id).c_str(),m_InstanceDraft.variant==variant.id)) m_InstanceDraft.variant=variant.id;
    }
    VansEditorWidgets::PropertyRow(u8"位置", [&] {return VansEditorWidgets::VectorProperty("Instance position",m_InstanceDraft.position.data(),3,.05f);});
    VansEditorWidgets::PropertyRow(u8"旋转 XYZW", [&] {return VansEditorWidgets::VectorProperty("Instance rotation XYZW",m_InstanceDraft.rotation.data(),4,.01f);});
    VansEditorWidgets::PropertyRow(u8"缩放", [&] {return VansEditorWidgets::VectorProperty("Instance scale",m_InstanceDraft.scale.data(),3,.01f,.0001f,10000);});
    const auto apply=[&](PcgInstanceAction action) {
        PcgInstanceEditRequest request;request.target=brush.target;request.documentState=m_Instances.documentState;
        request.action=action;request.instance=m_InstanceDraft;
        const auto result=api.EditPcgInstance(request);m_Message=result.message;
        if (result.success) {refresh(m_Instances.offset);m_InstanceDraft={};}
    };
    if (m_InstanceDraft.id.empty()) {
        if (VansEditorWidgets::HistoryButton("Add instance",u8"添加实例")) apply(PcgInstanceAction::Add);
        VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"添加固定实例").x+ImGui::GetStyle().FramePadding.x*2);ImGui::BeginDisabled(layer.source!="fixed");
        if (VansEditorWidgets::HistoryButton("Add fixed instance",u8"添加固定实例")) apply(PcgInstanceAction::AddFixed);
        ImGui::EndDisabled();
    } else {
        if (VansEditorWidgets::HistoryButton("Apply transform",u8"应用变换")) apply(PcgInstanceAction::Transform);
        VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"删除实例").x+ImGui::GetStyle().FramePadding.x*2);if (VansEditorWidgets::HistoryButton("Delete instance",u8"删除实例")) apply(PcgInstanceAction::Remove);
        const bool authored=m_InstanceDraft.origin==PcgInstanceOrigin::Fixed || m_InstanceDraft.origin==PcgInstanceOrigin::Added;
        ImGui::BeginDisabled(authored);
        if (VansEditorWidgets::HistoryButton("Lock instance",u8"锁定实例")) apply(PcgInstanceAction::Lock);
        VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"重置覆盖 / 解锁").x+ImGui::GetStyle().FramePadding.x*2);if (VansEditorWidgets::HistoryButton("Reset override / unlock",u8"重置覆盖 / 解锁")) apply(PcgInstanceAction::ResetOverride);
        ImGui::EndDisabled();
    }
    if (VansEditorWidgets::HistoryButton("Undo instance / recipe",u8"撤销实例 / 配置")) {m_Message=api.EditPcgConfiguration(brush.target.recipeGuid,PcgConfigurationAction::Undo).message;refresh(m_Instances.offset);}
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"重做实例 / 配置").x+ImGui::GetStyle().FramePadding.x*2);if (VansEditorWidgets::HistoryButton("Redo instance / recipe",u8"重做实例 / 配置")) {m_Message=api.EditPcgConfiguration(brush.target.recipeGuid,PcgConfigurationAction::Redo).message;refresh(m_Instances.offset);}
    if (VansEditorWidgets::HistoryButton("Save recipe",u8"保存配置")) m_Message=api.EditPcgConfiguration(brush.target.recipeGuid,PcgConfigurationAction::Save).message;
    ImGui::EndDisabled();
    };
    if (columns==2) {
        ImGui::TableNextColumn();
        VansEditorWidgets::VansScrollableBody properties("##pcg-instance-properties",0);
        drawProperties();
    } else {ImGui::TableNextRow();ImGui::TableNextColumn();drawProperties();}
    }
    ImGui::EndTable();
}
}
