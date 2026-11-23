#include "../VansEditorWidgets.h"
#include "VansPcgWindow.h"
#include "../../EngineAPILayer/Public/IPcgEditorAPI.h"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace VansGraphics
{
void VansPcgWindow::ShowMaskCanvas(Vans::EditorAPI::IPcgEditorAPI& api,const Vans::EditorAPI::PcgBrushSnapshot& brush)
{
    using namespace Vans::EditorAPI;
    const auto preview=api.GetPcgMaskPreview(brush.target.maskGuid);
    if (!preview.available) {ImGui::TextWrapped("%s",preview.error.c_str());return;}
    if (!(m_CanvasTarget==brush.target)) {
        m_CanvasTarget=brush.target;m_CanvasDragging=false;m_CanvasZoom=1;m_CanvasPan={};
        m_MaskDataDraft={};m_MaskDataDraft.target=brush.target;
        m_MaskDataDraft.width=preview.width;m_MaskDataDraft.height=preview.height;
        m_MaskDataDraft.boundsMin=preview.boundsMin;m_MaskDataDraft.boundsMax=preview.boundsMax;
    }
    const VansEditorWidgets::VansPanelIdentity originalIdentity;
    const int columns=ImGui::GetContentRegionAvail().x>=ImGui::GetFontSize()*45?2:1;
    if (!ImGui::BeginTable("##pcg-mask-layout",columns,ImGuiTableFlags_Resizable|ImGuiTableFlags_BordersInnerV)) return;
    {
    const VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
    ImGui::TableSetupColumn("Canvas",ImGuiTableColumnFlags_WidthStretch,1.2f);
    if (columns==2) ImGui::TableSetupColumn("Mapping",ImGuiTableColumnFlags_WidthStretch,1.f);
    ImGui::TableNextRow();ImGui::TableNextColumn();
    ImGui::TextDisabled(u8"左键绘制 · Shift 擦除 · 中键平移 · 滚轮缩放");
    if (VansEditorWidgets::HistoryButton("Fit canvas",u8"适配画布")) {m_CanvasZoom=1;m_CanvasPan={};}
    VansEditorWidgets::SameLineIfFits(ImGui::GetFontSize()*22);ImGui::TextDisabled("%u x %u | +X right, +Z down",preview.width,preview.height);
    const ImVec2 origin=ImGui::GetCursorScreenPos();
    const ImVec2 available=ImGui::GetContentRegionAvail();
    const float maximumHeight=columns==2?std::max(ImGui::GetFrameHeight()*4,available.y):ImGui::GetFrameHeight()*8;
    const float fit=std::min(std::max(1.f,available.x)/preview.width,maximumHeight/preview.height);
    const float w=preview.width*fit,h=preview.height*fit;
    ImGui::InvisibleButton("MaskCanvas",ImVec2(w,h),ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered=ImGui::IsItemHovered();const auto& io=ImGui::GetIO();
    if (hovered && io.MouseWheel!=0 && !m_CanvasDragging) {
        const float previous=m_CanvasZoom;m_CanvasZoom=std::clamp(previous*std::pow(1.2f,io.MouseWheel),1.0f,16.0f);
        const float ratio=m_CanvasZoom/previous;
        m_CanvasPan[0]=(io.MousePos.x-origin.x)*(1-ratio)+m_CanvasPan[0]*ratio;
        m_CanvasPan[1]=(io.MousePos.y-origin.y)*(1-ratio)+m_CanvasPan[1]*ratio;
    }
    if (hovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle) && !m_CanvasDragging) {
        m_CanvasPan[0]+=io.MouseDelta.x;m_CanvasPan[1]+=io.MouseDelta.y;
    }
    m_CanvasPan[0]=std::clamp(m_CanvasPan[0],w*(1-m_CanvasZoom),0.0f);
    m_CanvasPan[1]=std::clamp(m_CanvasPan[1],h*(1-m_CanvasZoom),0.0f);
    const ImVec2 image(origin.x+m_CanvasPan[0],origin.y+m_CanvasPan[1]);
    auto* draw=ImGui::GetWindowDrawList();draw->PushClipRect(origin,ImVec2(origin.x+w,origin.y+h),true);
    for (uint32_t y=0;y<preview.previewHeight;++y) for (uint32_t x=0;x<preview.previewWidth;++x) {
        const auto value=preview.pixels[static_cast<size_t>(y)*preview.previewWidth+x];
        draw->AddRectFilled(ImVec2(image.x+w*m_CanvasZoom*x/preview.previewWidth,image.y+h*m_CanvasZoom*y/preview.previewHeight),
            ImVec2(image.x+w*m_CanvasZoom*(x+1)/preview.previewWidth,image.y+h*m_CanvasZoom*(y+1)/preview.previewHeight),IM_COL32(value,value,value,255));
    }
    if (hovered && brush.canvasEditable) {
        const float rx=brush.settings.radius*w*m_CanvasZoom/(preview.boundsMax[0]-preview.boundsMin[0]);
        const float ry=brush.settings.radius*h*m_CanvasZoom/(preview.boundsMax[1]-preview.boundsMin[1]);
        for (int i=0;i<=64;++i) {const float a=i*6.28318530718f/64;
            draw->PathLineTo(ImVec2(io.MousePos.x+rx*std::cos(a),io.MousePos.y+ry*std::sin(a)));}
        draw->PathStroke(IM_COL32(255,150,50,255),0,1.5f);
    }
    draw->PopClipRect();
    if (brush.canvasEditable && (hovered || m_CanvasDragging)) {
        PcgBrushInput input;input.target=brush.target;input.space=PcgBrushSpace::MaskCanvas;input.erase=io.KeyShift;
        input.maskUV={(io.MousePos.x-image.x)/(w*m_CanvasZoom),(io.MousePos.y-image.y)/(h*m_CanvasZoom)};
        bool send=false;
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !brush.strokeActive) {input.phase=PcgBrushPhase::Begin;send=true;}
        else if (m_CanvasDragging) {input.phase=hovered?PcgBrushPhase::Update:PcgBrushPhase::Break;send=true;}
        if (send) {const auto result=api.ApplyPcgBrushInput(input);m_CanvasDragging=result.strokeActive;
            if (!result.success) m_Message=result.message;}
    }
    const auto drawMapping=[&] {
    if (VansEditorWidgets::SectionHeader("Mask data and mapping",u8"Mask 数据与映射",ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(!brush.canvasEditable || brush.strokeActive);
        const auto run=[&](PcgMaskDataAction action) {
            m_MaskDataDraft.action=action;m_Message=api.EditPcgMaskData(m_MaskDataDraft).message;
        };
        if (VansEditorWidgets::HistoryButton("Clear",u8"清空")) {m_MaskDataDraft.fill=0;run(PcgMaskDataAction::Fill);}
        VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"填充白色").x+ImGui::GetStyle().FramePadding.x*2);if (VansEditorWidgets::HistoryButton("Fill white",u8"填充白色")) {m_MaskDataDraft.fill=1;run(PcgMaskDataAction::Fill);}
        VansEditorWidgets::PropertyRow(u8"填充值", [&] {return ImGui::DragFloat("Fill value",&m_MaskDataDraft.fill,.01f,0,1);});
        if (VansEditorWidgets::HistoryButton("Fill value across Mask",u8"填充整个 Mask")) run(PcgMaskDataAction::Fill);
        int width=static_cast<int>(m_MaskDataDraft.width),height=static_cast<int>(m_MaskDataDraft.height);
        VansEditorWidgets::PropertyRow(u8"宽度", [&] {return ImGui::InputInt("Width",&width);});VansEditorWidgets::PropertyRow(u8"高度", [&] {return ImGui::InputInt("Height",&height);});
        m_MaskDataDraft.width=std::max(0,width);m_MaskDataDraft.height=std::max(0,height);
        VansEditorWidgets::PropertyRow(u8"世界最小 XZ", [&] {return ImGui::DragFloat2("World minimum XZ",m_MaskDataDraft.boundsMin.data(),.1f);});
        VansEditorWidgets::PropertyRow(u8"世界最大 XZ", [&] {return ImGui::DragFloat2("World maximum XZ",m_MaskDataDraft.boundsMax.data(),.1f);});
        VansEditorWidgets::BooleanProperty("Preserve world coverage",u8"保持世界覆盖范围",&m_MaskDataDraft.preserveWorld);
        ImGui::TextWrapped(u8"取消勾选会将图像拉伸到新范围；重采样支持撤销。");
        if (VansEditorWidgets::HistoryButton("Apply mapping / resolution",u8"应用映射与分辨率")) run(PcgMaskDataAction::Remap);
        std::vector<char> path(std::max<size_t>(2048,m_MaskDataDraft.path.size()+1),0);
        std::copy(m_MaskDataDraft.path.begin(),m_MaskDataDraft.path.end(),path.begin());
        if (VansEditorWidgets::PropertyRow(u8"图像路径", [&] {return ImGui::InputText("Image path",path.data(),path.size());})) m_MaskDataDraft.path=path.data();
        int channel=static_cast<int>(m_MaskDataDraft.channel);
        VansEditorWidgets::PropertyRow(u8"导入通道", [&] {return ImGui::Combo("Import channel",&channel,"R / gray\0G\0B\0A\0");});m_MaskDataDraft.channel=channel;
        ImGui::TextWrapped(u8"导入采用图像分辨率、保留世界范围，并复制所选通道到当前 Mask。");
        if (VansEditorWidgets::HistoryButton("Import into working Mask",u8"导入 Mask")) run(PcgMaskDataAction::Import);
        VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"导出 16-bit PNG").x+ImGui::GetStyle().FramePadding.x*2);if (VansEditorWidgets::HistoryButton("Export 16-bit PNG",u8"导出 16-bit PNG")) run(PcgMaskDataAction::Export);
        ImGui::EndDisabled();
    }
    };
    if (columns==2) {
        ImGui::TableNextColumn();
        VansEditorWidgets::VansScrollableBody mapping("##pcg-mask-mapping",0);
        drawMapping();
    } else {ImGui::TableNextRow();ImGui::TableNextColumn();drawMapping();}
    }
    ImGui::EndTable();
}
}
