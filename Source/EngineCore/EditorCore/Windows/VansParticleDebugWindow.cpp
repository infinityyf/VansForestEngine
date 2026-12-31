#include "VansParticleDebugWindow.h"
#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IParticleEditorAPI.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace VansGraphics
{
namespace
{
using namespace Vans::EditorAPI;
constexpr ImU32 RootColor = IM_COL32(255, 160, 70, 255);
constexpr ImU32 NodeColor = IM_COL32(100, 220, 245, 255);
constexpr ImU32 LineColor = IM_COL32(100, 190, 210, 180);
bool Finite(const Vec3& point)
{
    return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
}
std::string Key(const ParticleDebugEmitter& emitter)
{
    return std::to_string(emitter.instanceIndex) + ":" + std::to_string(emitter.instanceGeneration)
        + "/" + std::to_string(emitter.emitterIndex);
}
std::string Label(const ParticleDebugEmitter& emitter)
{
    return emitter.effectName + " / " + emitter.emitterName + " [" + Key(emitter) + "]";
}
void DrawNode(ImDrawList* draw, ImVec2 position, bool root, std::size_t index, bool indices)
{
    draw->AddCircleFilled(position, root ? 4.5f : 3.0f, root ? RootColor : NodeColor, 10);
    if (indices)
    {
        char label[32];
        std::snprintf(label, sizeof(label), root ? "R" : "%zu", index);
        draw->AddText(ImVec2(position.x + 5, position.y - 7), NodeColor, label);
    }
}
}
void VansParticleDebugWindow::Refresh(Vans::EditorAPI::IEngineEditorAPI& api)
{
	Vans::EditorAPI::IParticleEditorAPI& particleAPI = api;
    if (m_Frame == ImGui::GetFrameCount()) return;
    m_Frame = ImGui::GetFrameCount();
    auto current = particleAPI.GetParticleDebugSnapshot();
    if (!current.available || current.sceneGeneration != m_Snapshot.sceneGeneration)
    {
        m_Frozen = false;
        m_SelectedEmitter.clear();
    }
    if (!m_Frozen) m_Snapshot = std::move(current);
    if (!m_SelectedEmitter.empty() && std::none_of(m_Snapshot.emitters.begin(), m_Snapshot.emitters.end(),
        [&](const auto& emitter) { return Key(emitter) == m_SelectedEmitter; })) m_SelectedEmitter.clear();
}
bool VansParticleDebugWindow::Includes(const ParticleDebugEmitter& emitter) const
{
    return m_SelectedEmitter.empty() || Key(emitter) == m_SelectedEmitter;
}
void VansParticleDebugWindow::ShowWindow(IEngineEditorAPI& api)
{
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::ParticleDebug))
    {
        if (m_Lighting) {api.SetParticleLightingView(0);m_Lighting=0;}
        m_Snapshot = {}; m_SelectedEmitter.clear(); m_Frozen = false; m_Frame = -1;
        return;
    }
    VansEditorWidgets::PrepareCompanionWindow("Inspector");
    if (!ImGui::Begin("Particle Debug", VansEditorWindow::WindowOpenState(VansEditorWindowId::ParticleDebug)))
    { ImGui::End(); return; }
    Refresh(api);
    if (m_Snapshot.available)
    {
        const auto& stats=m_Snapshot;
        ImGui::Text(u8"绘制 %u  丢弃 %u   CPU 准备 %.1f us",stats.drawCount,stats.droppedDraws,stats.prepareUs);
        ImGui::Text(u8"上传 %.1f KiB   缓冲 %.2f MiB",stats.uploadBytes/1024.,stats.allocatedBytes/1048576.);
        ImGui::Text(u8"GPU %u 点 / %u 批   CPU 展开 %u",stats.gpuPoints,stats.gpuBatches,stats.cpuExpandedPoints);
        if (stats.unsupportedOutputs) ImGui::TextWrapped(u8"当前通道不支持的输出 %u（PT 无光栅背景扭曲）",stats.unsupportedOutputs);
        if (stats.gpuPoints) ImGui::Text(u8"池占用 %u   逐点程序 %u   排序 %u   间接绘制 %u",
            stats.poolSlots,stats.programPoints,stats.sortedPoints,stats.indirectDraws);
        if (stats.gpuBatchUs>=0) ImGui::Text(u8"GPU 批更新 %.2f us",stats.gpuBatchUs);
        else if (stats.gpuBatches) ImGui::TextDisabled(u8"启用性能采集后可查看 GPU 批更新时间");
        ImGui::SeparatorText(u8"六向光照 · 场景诊断");
        ImGui::TextDisabled("%s",stats.usesProbeLighting ? u8"Clipmap 世界探针已绑定" : u8"当前未绑定世界探针");
        const char* views[]={u8"正常",u8"右 +X",u8"上 +Y",u8"后 +Z",u8"左 −X",u8"下 −Y",u8"前 −Z",
            u8"仅直接光",u8"仅探针间接光",u8"仅自发光",u8"探针发布支持度",u8"探针可见性",
            u8"取样位置",u8"透明重叠",u8"旋转测试灯"};
        ImGui::SetNextItemWidth(-1);
        bool change=ImGui::Combo("##lighting",&m_Lighting,views,IM_ARRAYSIZE(views));
        if (m_Lighting==14) change|=ImGui::SliderInt(u8"角度",&m_Angle,0,360);
        if (m_Lighting==12) ImGui::TextWrapped(u8"青色为顶点取样，橙色为逐片元取样。");
        if (m_Lighting==13) ImGui::TextWrapped(u8"每层固定 18%% 白色，越亮表示重叠越多。背景会影响读数。");
        if (m_Lighting && ImGui::Button(u8"恢复正常渲染")) {m_Lighting=0;change=true;}
        if (change) api.SetParticleLightingView(m_Lighting==14 ? 1000u+m_Angle : uint32_t(m_Lighting));
    }
    ImGui::SeparatorText(u8"轨迹");
    ImGui::Checkbox(u8"场景叠加（透视遮挡）", &m_Overlay);
    VansEditorWidgets::SameLineIfFits(ImGui::GetFrameHeight() + ImGui::CalcTextSize(u8"节点序号").x);
    ImGui::Checkbox(u8"节点序号", &m_Indices);
    ImGui::BeginDisabled(m_Snapshot.emitters.empty());
    ImGui::Checkbox(u8"冻结显示", &m_Frozen);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip(u8"冻结当前诊断快照，粒子继续模拟。");
    ImGui::EndDisabled();
    if (!m_Snapshot.available || m_Snapshot.emitters.empty())
    {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", m_Snapshot.available ? u8"没有活动的 Ribbon 节点。播放 Ribbon 特效后可查看。"
            : u8"当前没有运行时场景。");
        ImGui::PopTextWrapPos();
        ImGui::End(); return;
    }
    VansEditorWidgets::TaskSpacing();
    std::string selectedLabel = u8"全部 Ribbon 发射器";
    for (const auto& emitter : m_Snapshot.emitters)
        if (Key(emitter) == m_SelectedEmitter) selectedLabel = Label(emitter);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##Emitter", selectedLabel.c_str(), ImGuiComboFlags_HeightLarge))
    {
        static ImGuiTextFilter filter;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##RibbonEmitterSearch", u8"搜索特效或发射器…",
            filter.InputBuf, sizeof(filter.InputBuf), ImGuiInputTextFlags_EscapeClearsAll))
            filter.Build();
        if (ImGui::Selectable(u8"全部 Ribbon 发射器", m_SelectedEmitter.empty()))
            m_SelectedEmitter.clear();
        bool hasMatch = false;
        for (const auto& emitter : m_Snapshot.emitters)
        {
            const std::string label = Label(emitter);
            if (!filter.PassFilter(label.c_str()))
                continue;
            hasMatch = true;
            const auto key = Key(emitter);
            ImGui::PushID(key.c_str());
            if (ImGui::Selectable(label.c_str(), key == m_SelectedEmitter))
                m_SelectedEmitter = key;
            ImGui::PopID();
        }
        if (!hasMatch)
            ImGui::TextDisabled(u8"没有匹配的发射器。");
        ImGui::EndCombo();
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::Text(u8"发射器 %llu   节点 %llu / %llu%s",
        static_cast<unsigned long long>(m_Snapshot.totalEmitters),
        static_cast<unsigned long long>(m_Snapshot.capturedPoints),
        static_cast<unsigned long long>(m_Snapshot.totalPoints), m_Frozen ? u8"   已冻结" : "");
    if (m_Snapshot.truncated)
        ImGui::TextDisabled(u8"显示上限为 4096 个节点和 256 个发射器。");
    ImGui::PopTextWrapPos();
    const char* planes[] = {u8"正视（XY）", u8"侧视（ZY）", u8"俯视（XZ）"};
    VansEditorWidgets::CompactPropertyRow(u8"预览平面", [&] {
        return ImGui::Combo("##RibbonPlane", &m_Plane, planes, IM_ARRAYSIZE(planes));
    });
    ImGui::TextColored(VansEditorTheme::FromSRGB(0xFFA046), u8"发射源");
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"模拟节点").x);
    ImGui::TextColored(VansEditorTheme::FromSRGB(0x64DCF5), u8"模拟节点");
    // 使用轻量正交节点预览，无需新增渲染目标、深度采样或预览模拟器。
    const auto planar = [&](const Vec3& point) {
        return m_Plane == 0 ? ImVec2(point.x, point.y) : m_Plane == 1 ? ImVec2(point.z, point.y) : ImVec2(point.x, point.z);
    };
    ImVec2 lo(std::numeric_limits<float>::max(), std::numeric_limits<float>::max()), hi(-lo.x, -lo.y);
    for (const auto& emitter : m_Snapshot.emitters) if (Includes(emitter))
        for (const auto& ribbon : emitter.ribbons) for (const auto& node : ribbon.points)
        {
            if (!Finite(node.position)) continue;
            const auto p = planar(node.position);
            lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y);
            hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y);
        }
    if (lo.x > hi.x || lo.y > hi.y)
    {
        ImGui::TextDisabled(u8"所选发射器没有有效节点。");
        ImGui::End();
        return;
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const auto available = ImGui::GetContentRegionAvail();
    const float font = ImGui::GetFontSize();
    const ImVec2 size(std::max(1.0f, available.x), std::max(font * 8.0f, available.y));
    ImGui::InvisibleButton("##RibbonNodes", size);
    const bool hovered = ImGui::IsItemHovered();
    const float padding = std::min(font * 2.0f, std::min(size.x, size.y) * 0.4f);
    const float scale = std::min((size.x - padding) / std::max(.02f, hi.x - lo.x),
        (size.y - padding) / std::max(.02f, hi.y - lo.y));
    const auto project = [&](const Vec3& point) {
        const auto p = planar(point);
        return ImVec2(origin.x + size.x * .5f + (p.x - (lo.x + hi.x) * .5f) * scale,
            origin.y + size.y * .5f - (p.y - (lo.y + hi.y) * .5f) * scale);
    };
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), VansEditorTheme::ColorU32(VansEditorColor::Surface0));
    draw->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
    const ParticleRibbonPointSnapshot* hoveredNode = nullptr;
    for (const auto& emitter : m_Snapshot.emitters) if (Includes(emitter))
        for (const auto& ribbon : emitter.ribbons)
            for (std::size_t i = 0; i < ribbon.points.size(); ++i)
            {
                const auto& node = ribbon.points[i];
                if (!Finite(node.position)) continue;
                const ImVec2 screen = project(node.position);
                if (i > 0 && Finite(ribbon.points[i - 1].position))
                    draw->AddLine(project(ribbon.points[i - 1].position), screen, LineColor, 1.3f);
                DrawNode(draw, screen, i == 0 && ribbon.hasSourceRoot, i, m_Indices);
                const auto mouse = ImGui::GetMousePos();
                if (hovered && std::hypot(mouse.x - screen.x, mouse.y - screen.y) < 7) hoveredNode = &node;
            }
    draw->PopClipRect();
    if (hoveredNode)
        ImGui::SetTooltip(u8"序号  %llu\n世界坐标  %.3f, %.3f, %.3f\n宽度  %.3f m    Alpha  %.3f",
            static_cast<unsigned long long>(hoveredNode->sequence), hoveredNode->position.x, hoveredNode->position.y,
            hoveredNode->position.z, hoveredNode->width, hoveredNode->alpha);
    ImGui::End();
}
void VansParticleDebugWindow::DrawSceneOverlay(IEngineEditorAPI& api,
    const glm::mat4& viewProjection, ImVec2 origin, ImVec2 size)
{
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::ParticleDebug) || !m_Overlay) return;
    Refresh(api);
    const auto project = [&](const Vec3& point, ImVec2& screen) {
        const auto clip = viewProjection * glm::vec4(point.x, point.y, point.z, 1);
        if (!std::isfinite(clip.w) || clip.w <= .0001f) return false;
        const auto ndc = glm::vec3(clip) / clip.w;
        if (!std::isfinite(ndc.x) || !std::isfinite(ndc.y) || ndc.z < 0 || ndc.z > 1) return false;
        screen = ImVec2(origin.x + (ndc.x * .5f + .5f) * size.x, origin.y + (-ndc.y * .5f + .5f) * size.y);
        return true;
    };
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
    for (const auto& emitter : m_Snapshot.emitters) if (Includes(emitter))
        for (const auto& ribbon : emitter.ribbons)
            for (std::size_t i = 0; i < ribbon.points.size(); ++i)
            {
                ImVec2 screen, previous;
                if (!project(ribbon.points[i].position, screen)) continue;
                if (i > 0 && project(ribbon.points[i - 1].position, previous)) draw->AddLine(previous, screen, LineColor, 1.3f);
                DrawNode(draw, screen, i == 0 && ribbon.hasSourceRoot, i, m_Indices);
            }
    draw->PopClipRect();
}
}
