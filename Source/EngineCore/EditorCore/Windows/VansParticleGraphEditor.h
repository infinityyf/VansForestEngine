#pragma once
#include "../../EngineAPILayer/Public/IParticleEditorAPI.h"
#include "imgui.h"
#include <array>
#include <functional>
#include <string>

namespace VansGraphics
{
// 只修改调用方传入的作者快照，由 Inspector 原子提交到当前文档。
namespace ParticleGraphEdit
{
using Value = Vans::VansSerializedValue;
bool Prepare(Value& root, std::string& error);
uint32_t Allocate(Value& root);
void Connect(Value& root, uint32_t target, const std::string& path, uint32_t source);
Value CopySubgraph(const Value& root,size_t index);
Value CopyEffect(const Value& root);
Value OutputPreview(const Value& root,uint32_t outputId);
bool SetCapacity(Value& root,uint32_t emitterId,int capacity);
bool InsertSubgraph(Value& root,Value source,std::string& error);
bool DuplicateEmitter(Value& root, size_t index, std::string& error);
void PruneRemovedNodes(const Value& before, Value& root);
}

class VansParticleGraphEditor
{
public:
    using Value = Vans::VansSerializedValue;
    using Schema = Vans::EditorAPI::ParticleAuthoringSchemaSnapshot;
    using DrawProperty = std::function<bool(const std::string&,Value&,const std::string&,const std::string&)>;
    bool Draw(Vans::EditorAPI::IParticleEditorAPI& api, const Schema& schema, const Value& source,
        uint64_t state, const DrawProperty& drawProperty, Value& edited);
    void Open() { m_Open=true; }
    void Close();

private:
    struct Node;
    struct Diagram;
    bool DrawCanvas(Diagram& graph);
    bool DrawBlackboard(Diagram& graph, const Schema& schema);
    bool DrawDetails(Diagram& graph, const Schema& schema, const DrawProperty& drawProperty);
    bool DrawPreview(Vans::EditorAPI::IParticleEditorAPI& api);
    std::unique_ptr<Vans::EditorAPI::IParticlePreviewSession> m_Preview;
    Value m_Work, m_Subgraph;
    uint64_t m_State = 0;
    uint32_t m_FocusOutput=0;
    uint32_t m_Selected = 0, m_Source = 0, m_Drag = 0, m_Solo = 0, m_Wire = 0, m_Drop = 0;
    ImVec2 m_Pan{24,24}, m_Initial{}, m_Delta{};
    float m_Zoom = 1.0f, m_ViewScale = 50.f, m_Seek = 0.f;
    bool m_ScenePreview=false, m_OnlyPreview=false,m_MaterialView=false;
    int m_MaterialOutput=0,m_AtlasFrame=0;
    float m_Azimuth=-35.f,m_Elevation=32.f,m_Tint[3]{1,1,1};
    uint64_t m_PresentedRevision=0;
    float m_ScenePosition[3]{};
    bool m_Open = false, m_Playing = true, m_Dirty = true;
    ImGuiTextFilter m_Search, m_ModuleFilter;
    std::array<uint32_t,3> m_Inputs{};
    std::string m_Error, m_CompileError;
};
}
