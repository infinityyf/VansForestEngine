#include "VansParticleAuthoringControls.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../EngineAPILayer/Public/ParticleDTOs.h"
#include "imgui.h"
#include <algorithm>
#include <string>

namespace VansGraphics::InspectorControls
{
bool ParticleStageContains(ParticleStage stage, std::string_view field)
{
    if (stage == ParticleStage::All || field == "name" || field == "enabled") return true;
    if (field == "initialize") return stage == ParticleStage::Initialize;
    if (field == "update") return stage == ParticleStage::Update;
    if (field == "outputs") return stage == ParticleStage::Output;
    return stage == ParticleStage::Spawn;
}

ParticleStage DrawParticleStages(const Vans::VansSerializedValue& emitter)
{
    const auto id = ImGui::GetID("##ParticleStage");
    auto* storage = ImGui::GetStateStorage();
    auto selected = static_cast<ParticleStage>(storage->GetInt(id, 0));
    const auto tab = [&](ParticleStage stage, const char* title, const char* stack = nullptr)
    {
        std::string caption(title);
        if (stack)
            if (const auto* modules = Vans::FindObjectField(emitter, stack))
                caption += " " + std::to_string(modules->arrayItems.size());
        const auto width = ImGui::CalcTextSize(caption.c_str()).x + 2 * ImGui::GetStyle().FramePadding.x;
        if (stage != ParticleStage::All &&
            ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <=
            ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x)
            ImGui::SameLine();
        const bool active = selected == stage;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::SmallButton(caption.c_str()))
        {
            selected = stage;
            storage->SetInt(id, static_cast<int>(stage));
        }
        if (active) ImGui::PopStyleColor();
    };
    tab(ParticleStage::All, u8"全部");
    tab(ParticleStage::Spawn, u8"发射");
    tab(ParticleStage::Initialize, u8"初始化", "initialize");
    tab(ParticleStage::Update, u8"更新", "update");
    tab(ParticleStage::Output, u8"输出", "outputs");
    return selected;
}

bool DrawParticleModuleAddMenu(Vans::VansSerializedValue& stack, std::string_view phase,
    const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema, ImGuiTextFilter& filter)
{
    const auto* modules = Vans::FindObjectField(schema.defaults, "modules");
    if (!modules || (phase != "initialize" && phase != "update")) return false;
    if (ImGui::SmallButton("Add Module")) ImGui::OpenPopup("ParticleModuleMenu");
    if (!ImGui::BeginPopup("ParticleModuleMenu")) return false;
    // Only one popup is active at this depth. Search is local UI state, never serialized into an effect.
    if (ImGui::IsWindowAppearing()) { filter.Clear(); ImGui::SetKeyboardFocusHere(); }
    filter.Draw(u8"搜索", ImGui::GetFontSize() * 14);
    bool changed = false;
    for (const auto& entry : modules->arrayItems)
    {
        if (Vans::ReadSerializedStringField(entry, "phase") != phase) continue;
        const auto* definition = Vans::FindObjectField(entry, "definition");
        if (!definition) continue;
        const auto name = Vans::ReadSerializedStringField(*definition, "module");
        if (!filter.PassFilter(name.c_str())) continue;
        const bool present = name!="GpuExpression" && std::any_of(stack.arrayItems.begin(), stack.arrayItems.end(), [&](const auto& item)
        {
            return Vans::ReadSerializedStringField(item, "module") == name;
        });
        if (ImGui::MenuItem(name.c_str(), nullptr, present, !present))
        {
            stack.arrayItems.push_back(*definition);
            changed = true;
        }
    }
    ImGui::EndPopup();
    return changed;
}

bool ParticleOutputFieldVisible(const Vans::VansSerializedValue& output, std::string_view field)
{
    if (field == "enabled" || field == "type") return true;
    const auto geometry = Vans::ReadSerializedStringField(output, "type");
    if (geometry.empty()) return true;
    if (field=="light") return geometry=="Light";
    if (field=="decal") return geometry=="Decal";
    if (field=="distortion") return geometry=="Distortion";
    if (geometry=="Light" || geometry=="Decal" || geometry=="Distortion")
    {
        if (field=="lightingMode") return Vans::ReadSerializedStringField(output,"lightingMode","UnlitFlipbook")!="UnlitFlipbook";
        if (field=="spriteSheet")
        {
            auto* sheet=Vans::FindObjectField(output,"spriteSheet");
            return sheet && Vans::ReadSerializedBoolField(*sheet,"enabled",false);
        }
        return geometry!="Light" && (field=="textureGuid" || field=="renderSortMode" || field=="simulationOrder");
    }
    if (field=="meshGuid") return geometry=="Mesh";
    if (field=="stretch") return geometry=="StretchedBillboard";
    if (geometry == "Volume") return field == "volumetric";
    if (field == "volumetric") return false;
    if (field == "trail") return geometry == "Trail";
    if (field == "ribbon") return geometry == "Ribbon" || geometry == "Trail";
    const auto lighting = Vans::ReadSerializedStringField(output, "lightingMode");
    if (geometry == "Ribbon" || geometry == "Trail")
    {
        // Keep incompatible settings visible until the artist has corrected them.
        if (field == "lightingMode") return !lighting.empty() && lighting != "UnlitFlipbook";
        if (field == "spriteSheet")
        {
            const auto* sheet = Vans::FindObjectField(output, "spriteSheet");
            return sheet && Vans::ReadSerializedBoolField(*sheet, "enabled", false);
        }
        return field == "textureGuid";
    }
    if (field == "textureGuid") return lighting != "SixWayLit";
    if (field=="meshPbr") return lighting=="MeshLit";
    if (field=="meshMetallic" || field=="meshRoughness")
        return lighting=="MeshLit" && Vans::ReadSerializedBoolField(output,"meshPbr",false);
    if (field == "projectShader") return lighting == "ProjectGLSL";
    if (field == "sixWayLighting") return lighting == "SixWayLit";
    if (field == "spriteCard") return lighting == "SpriteCard";
    return true;
}

void DrawParticleOutputSummary(const Vans::VansSerializedValue& renderer)
{
    const auto geometry = Vans::ReadSerializedStringField(renderer, "type");
    const auto lighting = Vans::ReadSerializedStringField(renderer, "lightingMode");
    std::string summary = geometry;
    if (geometry == "Mesh" || geometry == "Billboard" || geometry == "Beam" || geometry == "StretchedBillboard") summary += " / " + lighting;
    ImGui::TextDisabled("%s", summary.c_str());
    if (geometry=="Distortion") ImGui::TextWrapped(u8"RG 为像素偏移，A 为覆盖。仅使用光栅不透明背景，PT 不显示此输出。");
    if (geometry=="Decal") ImGui::TextWrapped(u8"在不透明表面投射，选择世界投射平面与相对深度。");
    if (geometry=="Light") ImGui::TextWrapped(u8"无阴影点光，颜色和透明度来自粒子。每帧最多 32 盏，场景灯光优先。");
    if (geometry == "Volume")
        ImGui::TextWrapped(u8"同一发射器只启用一个体积输出。介质密度与玩法消光共用这份数据。");
    if (geometry != "Billboard" || lighting != "SixWayLit") return;
    ImGui::TextWrapped(u8"正图 RGB 对应右、上、后，A 控制透明度。负图 RGB 对应左、下、前，A 控制自发光。两张图的排布和颜色空间要一致。线性数据选 linearParticle，sRGB 编码选 particle。只在两图 RGB 已乘正图透明度时勾选 premultipliedAxes。");
    const auto* maps = Vans::FindObjectField(renderer, "sixWayLighting");
    if (!maps || Vans::ReadSerializedStringField(*maps, "positiveAxesTextureGuid").empty() ||
        Vans::ReadSerializedStringField(*maps, "negativeAxesTextureGuid").empty())
        ImGui::TextColored(ImVec4(1,0.65f,0.25f,1), u8"六向受光需要正、负两张方向图");
    if (maps)
    {
        const auto* min = Vans::FindObjectField(*maps, "lightmapRemapMin");
        const auto* max = Vans::FindObjectField(*maps, "lightmapRemapMax");
        const auto number = [](const auto& v) { return v.kind == Vans::VansSerializedValue::Kind::Int ? double(v.intValue) : v.floatValue; };
        if (min && max && number(*min) >= number(*max))
            ImGui::TextColored(ImVec4(1,0.65f,0.25f,1), u8"重映射下限必须小于上限");
    }
}
}
