#include "VansParticleGraphEditor.h"
#include "VansParticleAuthoringControls.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <unordered_set>

namespace VansGraphics
{
namespace
{
using namespace Vans;
using Value = Vans::VansSerializedValue;
using Kind = Value::Kind;
using Items = std::vector<Value>;

Value& Field(Value& obj, const char* name) { return *FindObjectField(obj, name); }
const Value& Field(const Value& obj, const char* name) { return *FindObjectField(obj, name); }
Items& List(Value& obj, const char* name) { return Field(obj,name).arrayItems; }
uint32_t Id(const Value& obj, const char* field = "id")
{ return static_cast<uint32_t>(ReadSerializedIntField(obj,field,0)); }

template<class Object, class Visit>
void ForNodes(Object& root, Visit visit)
{
    if (auto* emitters=FindObjectField(root,"emitters"))
        for (auto& emitter : emitters->arrayItems)
        {
            visit(emitter);
            for (const char* stack : {"initialize","update","outputs"})
                if (auto* nodes = FindObjectField(emitter,stack))
                    for (auto& node : nodes->arrayItems) visit(node);
        }
}

template<class Predicate> void Remove(Items& items, Predicate predicate)
{
    items.erase(std::remove_if(items.begin(),items.end(),predicate),items.end());
}
}

namespace ParticleGraphEdit
{
uint32_t Allocate(Value& root)
{
    auto& next = Field(Field(root,"graph"),"nextId").intValue;
    return static_cast<uint32_t>(next++);
}

bool Prepare(Value& root, std::string& error)
{
    auto* emitters = FindObjectField(root,"emitters");
    if (!emitters || emitters->kind != Kind::Array)
    {
        error = "Missing particle emitter stack";
        return false;
    }
    if (!FindObjectField(root,"graph")) SetSerializedObjectField(root,"graph",Value::Object({}));
    auto& graph = Field(root,"graph");
    if (graph.kind != Kind::Object) { error = "Expected a graph object"; return false; }
    for (const char* collection : {"parameters","expressions","bindings","layout"})
    {
        if (!FindObjectField(graph,collection)) SetSerializedObjectField(graph,collection,Value::Array({}));
        if (Field(graph,collection).kind != Kind::Array) { error = std::string("Invalid graph list ") + collection; return false; }
    }
    std::unordered_set<uint32_t> used;
    int64_t next = std::max<int64_t>(1,ReadSerializedIntField(graph,"nextId",1));
    bool ok = true;
    auto reserve = [&](const Value& item, const char* key)
    {
        const auto value = ReadSerializedIntField(item,key,0);
        if (item.kind!=Kind::Object || value<=0 || value>UINT32_MAX || !used.insert(static_cast<uint32_t>(value)).second)
            ok = false;
        else next = std::max(next, value + 1);
    };
    for (const auto* name : {"parameters","expressions"})
        for (const auto& item : List(graph,name)) reserve(item,"id");
    ForNodes(root,[&](Value& item) {
        if (item.kind!=Kind::Object) ok=false;
        if (FindObjectField(item,"nodeId")) reserve(item,"nodeId");
    });
    if (!ok || next > UINT32_MAX - 65536)
    {
        error = "Invalid, exhausted or duplicate particle node identity";
        return false;
    }
    SetSerializedObjectField(graph,"nextId",Value::Int(next));
    ForNodes(root,[&](Value& item) {
        if (!FindObjectField(item,"nodeId"))
            SetSerializedObjectField(item,"nodeId",Value::Int(Allocate(root)));
    });
    error.clear();
    return true;
}

void Connect(Value& root, uint32_t target, const std::string& path, uint32_t source)
{
    auto& links = List(Field(root,"graph"),"bindings");
    Remove(links,[&](const Value& b){return Id(b,"target")==target && ReadSerializedStringField(b,"path")==path;});
    if (source) links.push_back(Value::Object({{"target",Value::Int(target)},{"path",Value::String(path)},
                                             {"source",Value::Int(source)}}));
}

void PruneRemovedNodes(const Value& before, Value& root)
{
    std::unordered_set<uint32_t> removed;
    ForNodes(before,[&](const Value& item) {if (const auto id=Id(item,"nodeId")) removed.insert(id);});
    ForNodes(root,[&](const Value& item) {removed.erase(Id(item,"nodeId"));});
    if (removed.empty()) return;
    auto& graph=Field(root,"graph");
    Remove(List(graph,"bindings"),[&](const Value& link){return removed.count(Id(link,"target"))!=0;});
    Remove(List(graph,"layout"),[&](const Value& item){return removed.count(Id(item))!=0;});
}

// A clipboard subgraph owns its parameter and expression closure. DuplicateEmitter
// remains the fast operation for a second emitter sharing the same controls.
static Value Extract(const Value& root,Value emitters)
{
    auto copy=Value::Object({{"emitters",std::move(emitters)},{"graph",Field(root,"graph")}});
    std::unordered_set<uint32_t> keep;
    ForNodes(copy,[&](const Value& item){keep.insert(Id(item,"nodeId"));});
    auto& graph=Field(copy,"graph");
    Remove(List(graph,"bindings"),[&](const Value& b){return !keep.count(Id(b,"target"));});
    std::vector<uint32_t> pending;
    for (const auto& b:List(graph,"bindings")) pending.push_back(Id(b,"source"));
    std::unordered_map<uint32_t,const Value*> expressions;
    for (const auto& expr:List(graph,"expressions")) expressions.emplace(Id(expr),&expr);
    while (!pending.empty())
    {
        const auto id=pending.back();
        pending.pop_back();
        if (!keep.insert(id).second) continue;
        const auto expr=expressions.find(id);
        if (expr==expressions.end()) continue;
        for (const auto& input:Field(*expr->second,"inputs").arrayItems) pending.push_back(uint32_t(input.intValue));
    }
    for (const auto* list:{"expressions","parameters","layout"})
        Remove(List(graph,list),[&](const Value& n){return !keep.count(Id(n));});
    return copy;
}

Value CopyEffect(const Value& root) { return Extract(root,Field(root,"emitters")); }

Value CopySubgraph(const Value& root,size_t index)
{
    const auto& emitters=Field(root,"emitters").arrayItems;
    return index<emitters.size() ? Extract(root,Value::Array({emitters[index]})) : Value{};
}

// Keep the selected output's bindings and simulation, never change the asset.
Value OutputPreview(const Value& root,uint32_t outputId)
{
    if (!outputId) return {};
    for (const auto& e:Field(root,"emitters").arrayItems)
    {
        if (!ReadSerializedBoolField(e,"enabled",true)) continue;
        for (const auto& o:Field(e,"outputs").arrayItems)
        {
            if (Id(o,"nodeId")!=outputId || !ReadSerializedBoolField(o,"enabled",true)) continue;
            auto emitter=e;
            Field(emitter,"outputs")=Value::Array({o});
            auto isolated=Extract(root,Value::Array({std::move(emitter)}));
            for (const auto& [name,value]:root.objectFields)
                if (name!="emitters" && name!="graph") SetSerializedObjectField(isolated,name,value);
            return isolated;
        }
    }
    return {};
}

bool SetCapacity(Value& root,uint32_t emitterId,int capacity)
{
    if (!emitterId || capacity<1 || capacity>65536) return false;
    for (auto& emitter:List(root,"emitters"))
        if (Id(emitter,"nodeId")==emitterId)
        {
            if (ReadSerializedIntField(emitter,"maxParticles",1000)==capacity) return false;
            SetSerializedObjectField(emitter,"maxParticles",Value::Int(capacity));
            return true;
        }
    return false;
}

bool InsertSubgraph(Value& root,Value source,std::string& error)
{
    if (!Prepare(source,error)) return false;
    auto& incoming=List(source,"emitters");
    if (incoming.empty() || incoming.size()+List(root,"emitters").size()>16)
    {error="Subgraph exceeds the emitter limit";return false;}
    auto& from=Field(source,"graph");
    auto& to=Field(root,"graph");
    auto next=Field(to,"nextId").intValue;
    std::unordered_map<uint32_t,int64_t> map;
    const auto assign=[&](Value& node,const char* key)
    {
        map.emplace(Id(node,key),next);
        Field(node,key)=Value::Int(next++);
    };
    const auto rename=[](Items& incoming,const Items& current)
    {
        std::unordered_set<std::string> names;
        for (const auto& p:current) names.insert(ReadSerializedStringField(p,"name"));
        for (auto& p:incoming)
        {
            const auto base=ReadSerializedStringField(p,"name","Emitter");
            auto label=base;
            for (int suffix=2;!names.insert(label).second;++suffix)
                label=(base.size()<=116 ? base : "Input")+"_"+std::to_string(suffix);
            SetSerializedObjectField(p,"name",Value::String(label));
        }
    };
    rename(incoming,List(root,"emitters"));
    rename(List(from,"parameters"),List(to,"parameters"));
    ForNodes(source,[&](Value& node){assign(node,"nodeId");});
    for (const auto* list:{"parameters","expressions"})
        for (auto& n:List(from,list)) assign(n,"id");
    const auto remap=[&](Value& value)
    {
        const auto it=map.find(uint32_t(value.intValue));
        if (it==map.end()) {error="Missing particle subgraph dependency";return false;}
        value=Value::Int(it->second);
        return true;
    };
    for (auto& e:List(from,"expressions"))
        for (auto& input:List(e,"inputs")) if (!remap(input)) return false;
    for (auto& b:List(from,"bindings"))
        if (!remap(Field(b,"source")) || !remap(Field(b,"target"))) return false;
    double maxY=0,minY=0;
    for (const auto& p:List(to,"layout")) maxY=std::max(maxY,ReadSerializedNumber(Field(p,"y")));
    for (const auto& p:List(from,"layout")) minY=std::min(minY,ReadSerializedNumber(Field(p,"y")));
    for (auto& p:List(from,"layout"))
    {
        if (!remap(Field(p,"id"))) return false;
        Field(p,"y")=Value::Float(ReadSerializedNumber(Field(p,"y"))+maxY-minY+200);
    }
    Field(to,"nextId")=Value::Int(next);
    for (const auto* list:{"parameters","expressions","bindings","layout"})
        for (auto& n:List(from,list)) List(to,list).push_back(std::move(n));
    for (auto& e:incoming) List(root,"emitters").push_back(std::move(e));
    return true;
}

bool DuplicateEmitter(Value& root, size_t index, std::string& error)
{
    if (!Prepare(root,error)) return false;
    auto& emitters=List(root,"emitters");
    if (index>=emitters.size() || emitters.size()>=16) {error="Cannot append emitter (limit 16)"; return false;}
    // 只追加到尾部，保留脚本使用的发射器下标。黑板引用保持共享，复制的目标拥有独立身份。
    auto emitter = emitters[index];
    SetSerializedObjectField(emitter,"name",Value::String(ReadSerializedStringField(emitter,"name","Emitter")+" Copy"));
    std::unordered_map<uint32_t,uint32_t> mapping;
    const auto duplicate = [&](Value& node)
    {
        auto& id = Field(node,"nodeId").intValue;
        const auto next = Allocate(root);
        mapping[static_cast<uint32_t>(id)] = next;
        id = next;
    };
    duplicate(emitter);
    for (const char* stage : {"initialize","update","outputs"})
        if (auto* items = FindObjectField(emitter,stage))
            for (auto& item : items->arrayItems) duplicate(item);
    auto& bindings=List(Field(root,"graph"),"bindings");
    const size_t count=bindings.size();
    for (size_t i=0;i<count;++i)
    {
        const auto it=mapping.find(Id(bindings[i],"target"));
        if (it==mapping.end()) continue;
        auto link=bindings[i];
        Field(link,"target")=Value::Int(it->second);
        bindings.push_back(std::move(link));
    }
    emitters.push_back(std::move(emitter));
    return true;
}
}

namespace
{
using namespace Vans;
using namespace Vans::EditorAPI;

ImVec2 Plus(ImVec2 a, ImVec2 b) {return {a.x+b.x,a.y+b.y};}
ImVec2 Scale(ImVec2 a, float s) {return {a.x*s,a.y*s};}
ImVec2 Minus(ImVec2 a, ImVec2 b) {return {a.x-b.x,a.y-b.y};}

std::string Name(const Value& item)
{
    return ReadSerializedStringField(item,"name",ReadSerializedStringField(item,"op","?"));
}

const Value* Element(const Value& schema, const char* collection)
{
    const auto* elements = FindObjectField(schema,"arrayElements");
    return elements ? FindObjectField(*elements,collection) : nullptr;
}

Value DefaultParameter(const std::string& type)
{
    if (type=="Bool") return Value::Bool(true);
    if (type=="Int") return Value::Int(1);
    if (type=="Float") return Value::Float(1);
    return Value::Array(Items(size_t(type.back()-'0'),Value::Float(1)));
}

uint32_t AddParameter(Value& root, const std::string& type, const std::string& prefix, Value value)
{
    const auto id=ParticleGraphEdit::Allocate(root);
    List(Field(root,"graph"),"parameters").push_back(Value::Object({
        {"name",Value::String(prefix+std::to_string(id))},{"id",Value::Int(id)},
        {"type",Value::String(type)},{"value",std::move(value)}}));
    return id;
}

bool EditText(const char* title, Value& item, const char* key)
{
    char buffer[192]{};
    const auto current = ReadSerializedStringField(item,key);
    std::snprintf(buffer,sizeof buffer,"%s",current.c_str());
    ImGui::InputText(title,buffer,sizeof buffer);
    if (!ImGui::IsItemDeactivatedAfterEdit() || current==buffer) return false;
    SetSerializedObjectField(item,key,Value::String(buffer));
    return true;
}

bool EditValue(Value& item)
{
    if (item.kind==Kind::Bool) return ImGui::Checkbox("##value",&item.boolValue);
    if (item.kind==Kind::Int)
        return ImGui::InputScalar("##value",ImGuiDataType_S64,&item.intValue);
    if (item.kind==Kind::Float) return ImGui::DragScalar("##value",ImGuiDataType_Double,&item.floatValue,0.02f);
    if (item.kind!=Kind::Array || item.arrayItems.size()<2 || item.arrayItems.size()>4) return false;
    float values[4]{};
    for (size_t i=0;i<item.arrayItems.size();++i) values[i]=float(ReadSerializedNumber(item.arrayItems[i]));
    if (!ImGui::DragScalarN("##value",ImGuiDataType_Float,values,int(item.arrayItems.size()),.02f)) return false;
    for (size_t i=0;i<item.arrayItems.size();++i) item.arrayItems[i]=Value::Float(values[i]);
    return true;
}
}


// 坐标仅供画布使用。执行顺序固定来自源数组，输出为同一条模拟链的多个消费者。
struct VansParticleGraphEditor::Node
{
    uint32_t id;
    Value* data;
    std::string stage, label, path;
    ImVec2 position;
    size_t emitter = 0, index = 0;
    bool collapsed = false;
    std::string group;
    bool Source() const { return stage=="parameters" || stage=="expressions"; }
    float Height() const {return collapsed ? 32.f : 68.f;}
};

struct VansParticleGraphEditor::Diagram
{
    Value& root;
    Value& graph;
    std::vector<Node> nodes;
    std::unordered_map<uint32_t,size_t> indices;
    std::vector<std::pair<uint32_t,uint32_t>> flow, links;
    explicit Diagram(Value& value, bool applyLayout=true) : root(value), graph(Field(value,"graph"))
    {
        auto add = [&](Node n) {
            indices[n.id] = nodes.size();
            nodes.push_back(std::move(n));
        };
        float y=0;
        auto& emitters = List(root,"emitters");
        for (size_t e=0; e<emitters.size(); ++e)
        {
            auto& em = emitters[e];
            const std::string path="/asset/emitters/"+std::to_string(e);
            uint32_t previous = Id(em,"nodeId");
            auto title=ReadSerializedStringField(em,"name","Emitter");
            if (const auto* spawn=FindObjectField(em,"spawn"); spawn && ReadSerializedStringField(*spawn,"type")=="Event")
                title=ReadSerializedStringField(*spawn,"eventName","Impact")+" > "+title;
            add({previous,&em,"emitters",title,path,{0,y},e,e});
            float x=230, bottom=y;
            for (const auto* stage : {"initialize","update","outputs"})
            {
                const auto stack=FindObjectField(em,stage);
                if (stack)
                {
                    auto& items=stack->arrayItems;
                    float top=y;
                    for (size_t i=0;i<items.size();++i)
                    {
                        auto& item=items[i];
                        const uint32_t id=Id(item,"nodeId");
                        const bool output=std::string_view(stage)=="outputs";
                        std::string name=ReadSerializedStringField(item,output ? "type" : "module");
                        if (name=="Billboard") name=ReadSerializedStringField(item,"lightingMode","UnlitFlipbook");
                        else if (name=="Beam" || name=="StretchedBillboard")
                            name=(name=="Beam" ? u8"光束 / " : u8"拉伸 / ")+ReadSerializedStringField(item,"lightingMode","UnlitFlipbook");
                        add({id,&item,stage,name,path+"/"+stage+"/"+std::to_string(i),{x,top},e,i});
                        flow.push_back({previous,id});
                        if (!output) previous=id;
                        bottom=std::max(bottom,top);
                        top+=100;
                    }
                }
                x+=230;
            }
            y=bottom+140;
        }
        for (const auto* stage : {"parameters","expressions"})
        {
            auto& terms=List(graph,stage);
            const float x=std::string_view(stage)=="parameters" ? 0.f : 230.f;
            for (size_t i=0;i<terms.size();++i)
            {
                auto& term=terms[i];
                const auto id=Id(term);
                add({id,&term,stage,Name(term),{},{x,y+100*i},0,i});
                if (auto* inputs=FindObjectField(term,"inputs"))
                    for (const auto& input : inputs->arrayItems) links.push_back({uint32_t(input.intValue),id});
            }
        }
        if (applyLayout) for (auto& item : List(graph,"layout"))
            if (auto* node=Find(Id(item)))
            {
                const auto* x=FindObjectField(item,"x");
                const auto* yValue=FindObjectField(item,"y");
                if (x && yValue) node->position={float(ReadSerializedNumber(*x)),float(ReadSerializedNumber(*yValue))};
                node->collapsed=ReadSerializedBoolField(item,"collapsed",false);
                node->group=ReadSerializedStringField(item,"group");
            }
        for (auto& b : List(graph,"bindings")) links.push_back({Id(b,"source"),Id(b,"target")});
    }

    Node* Find(uint32_t id)
    {
        const auto it=indices.find(id);
        return it==indices.end() ? nullptr : &nodes[it->second];
    }
    Value& Place(const Node& n)
    {
        auto& layout=List(graph,"layout");
        for (auto& item : layout) if (Id(item)==n.id) return item;
        layout.push_back(Value::Object({{"id",Value::Int(n.id)},{"x",Value::Float(n.position.x)},
                                        {"y",Value::Float(n.position.y)}}));
        return layout.back();
    }
};

bool VansParticleGraphEditor::DrawCanvas(Diagram& graph)
{
    const auto origin=ImGui::GetCursorScreenPos();
    auto extent=ImGui::GetContentRegionAvail();
    extent.x=std::max(1.f,extent.x); extent.y=std::max(1.f,extent.y);
    ImGui::InvisibleButton("##VFXCanvas",extent,ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const auto& io=ImGui::GetIO();
    auto* draw=ImGui::GetWindowDrawList();
    const auto end=Plus(origin,extent);
    const bool hovered=ImGui::IsItemHovered();
    if (hovered && io.MouseWheel!=0)
    {
        const auto local=Minus(io.MousePos,origin);
        const auto old=m_Zoom;
        m_Zoom=std::clamp(m_Zoom*std::pow(1.12f,io.MouseWheel),.35f,1.8f);
        m_Pan=Minus(local,Scale(Minus(local,m_Pan),m_Zoom/old));
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) m_Pan=Plus(m_Pan,io.MouseDelta);
    const auto screen=[&](ImVec2 p){return Plus(Plus(origin,m_Pan),Scale(p,m_Zoom));};
    const auto contains=[&](ImVec2 a, ImVec2 b) {
        return io.MousePos.x>=a.x && io.MousePos.x<=b.x && io.MousePos.y>=a.y && io.MousePos.y<=b.y;
    };
    Node* under=nullptr;
    if (hovered)
        for (auto& n : graph.nodes)
            if (contains(screen(n.position),screen(Plus(n.position,{186,n.Height()})))) under=&n;

    const auto pin=[&](const Node& n){return screen(Plus(n.position,{186,n.Height()*.5f}));};
    Node* outlet=nullptr;
    if (hovered)
        for (auto& n : graph.nodes)
        {
            if (!n.Source()) continue;
            const auto p=pin(n);
            if (contains(Minus(p,{9,9}),Plus(p,{9,9}))) outlet=&n;
        }
    bool edited=false;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        if (outlet) { m_Drag=0; m_Wire=m_Source=m_Selected=outlet->id; }
        else if (under)
        {
            m_Selected=under->id;
            m_Drag=under->id;
            m_Initial=under->position;
            m_Delta={};
            if (under->Source()) m_Source=under->id;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                under->collapsed=!under->collapsed;
                SetSerializedObjectField(graph.Place(*under),"collapsed",Value::Bool(under->collapsed));
                m_Drag=0;
                edited=true;
            }
        }
        else {m_Selected=0; m_Source=0;}
    }
    if (m_Wire && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        if (under && !under->Source() && graph.Find(m_Wire))
        {
            m_Source=m_Wire;
            m_Drop=m_Selected=under->id;
        }
        m_Wire=0;
    }
    if (auto* n=graph.Find(m_Drag))
    {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            m_Delta=Scale(ImGui::GetMouseDragDelta(ImGuiMouseButton_Left),1/m_Zoom);
        const bool commit=ImGui::IsMouseReleased(ImGuiMouseButton_Left);
        for (auto& moved : graph.nodes)
        {
            if (moved.id!=n->id && (n->group.empty() || n->group!=moved.group || io.KeyAlt)) continue;
            const auto base=moved.id==n->id ? m_Initial : moved.position;
            moved.position=Plus(base,m_Delta);
            if (commit && (m_Delta.x!=0 || m_Delta.y!=0))
            {
                auto& layout=graph.Place(moved);
                SetSerializedObjectField(layout,"x",Value::Float(moved.position.x));
                SetSerializedObjectField(layout,"y",Value::Float(moved.position.y));
                edited=true;
            }
        }
        if (commit) m_Drag=0;
    }

    draw->PushClipRect(origin,end,true);
    draw->AddRectFilled(origin,end,IM_COL32(21,24,29,255));
    const float grid=32.f*m_Zoom;
    for (float x=std::fmod(m_Pan.x,grid);x<extent.x;x+=grid)
        for (float y=std::fmod(m_Pan.y,grid);y<extent.y;y+=grid)
            draw->AddCircleFilled(Plus(origin,{x,y}),1,IM_COL32(57,62,71,255),4);

    const auto wire=[&](const auto& list,ImU32 color,bool data) {
        for (const auto& edge : list)
        {
            const auto* a=graph.Find(edge.first);
            const auto* b=graph.Find(edge.second);
            if (!a || !b) continue;
            ImVec2 from=screen(Plus(a->position,{186,a->Height()*.5f}));
            ImVec2 to=screen(Plus(b->position,{0,b->Height()*.5f}));
            const float bend=std::max(30.f,std::abs(to.x-from.x)*.4f);
            ImVec2 c1=Plus(from,{bend,0}), c2=Minus(to,{bend,0});
            if (!data && std::abs(a->position.x-b->position.x)<1)
            {
                from=screen(Plus(a->position,{93,a->Height()}));
                to=screen(Plus(b->position,{93,0}));
                c1=Plus(from,{0,20}); c2=Minus(to,{0,20});
            }
            draw->AddBezierCubic(from,c1,c2,to,color,edge.first==m_Selected || edge.second==m_Selected ? 2.8f : 1.6f);
            draw->AddCircleFilled(from,3.8f,color); draw->AddCircleFilled(to,3.8f,color);
        }
    };
    wire(graph.flow,IM_COL32(113,137,166,255),false);
    wire(graph.links,IM_COL32(225,179,89,255),true);
    for (auto& n : graph.nodes)
    {
        const auto p=screen(n.position), q=screen(Plus(n.position,{186,n.Height()}));
        if (q.x<origin.x || q.y<origin.y || p.x>end.x || p.y>end.y) continue;
        const bool selected=m_Selected==n.id;
        const bool matched=m_Search.PassFilter((n.label+" "+n.stage+" "+n.group).c_str());
        auto color=n.Source() ? IM_COL32(235,180,84,255) : n.stage=="outputs" ? IM_COL32(114,213,163,255)
            : n.stage=="update" ? IM_COL32(183,153,237,255) : IM_COL32(100,183,245,255);
        if (!matched || !ReadSerializedBoolField(*n.data,"enabled",true)) color=IM_COL32(106,113,127,255);
        draw->AddRectFilled(p,q,selected ? IM_COL32(53,62,77,255) : IM_COL32(35,41,50,255),6);
        draw->AddRect(p,q,selected || under==&n ? color : IM_COL32(73,81,94,255),6,0,selected ? 2.2f : 1.f);
        draw->AddLine({p.x+6,p.y+1},{q.x-6,p.y+1},color,2);
        draw->PushClipRect(p,q,true);
        const auto size=std::min(18.f,15.f*m_Zoom);
        const auto subtitle=n.stage+"  #"+std::to_string(n.id)+(n.group.empty() ? "" : "   "+n.group);
        if (!n.collapsed) draw->AddText(ImGui::GetFont(),size*.86f,Plus(p,Scale({10,9},m_Zoom)),color,subtitle.c_str());
        draw->AddText(ImGui::GetFont(),size,Plus(p,Scale({10,n.collapsed?8.f:34.f},m_Zoom)),
                      matched ? IM_COL32(236,240,246,255) : color,n.label.c_str());
        draw->PopClipRect();
        if (n.Source()) draw->AddCircleFilled(pin(n),outlet==&n ? 7.f : 5.f, IM_COL32(241,192,95,255));
    }
    if (const auto* node=graph.Find(m_Wire))
    {
        const auto start=pin(*node);
        draw->AddBezierCubic(start,Plus(start,{55,0}),Minus(io.MousePos,{55,0}),io.MousePos,
                             IM_COL32(241,192,95,255),2.8f);
    }
    draw->PopClipRect();
    return edited;
}

bool VansParticleGraphEditor::DrawBlackboard(Diagram& graph, const Schema& schema)
{
    const auto* catalog=FindObjectField(schema.defaults,"graphCatalog");
    if (!catalog) { ImGui::TextDisabled("Missing particle catalog"); return false; }
    bool edited=false;
    ImGui::SeparatorText(u8"黑板");
    if (ImGui::Button(u8"+ 参数")) ImGui::OpenPopup("AddParameter");
    if (ImGui::BeginPopup("AddParameter"))
    {
        for (const auto& type : Field(*catalog,"types").arrayItems)
            if (ImGui::MenuItem(type.stringValue.c_str()))
            {
                m_Selected=m_Source=AddParameter(graph.root,type.stringValue,"Parameter",DefaultParameter(type.stringValue));
                edited=true;
            }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(u8"+ 运算")) ImGui::OpenPopup("AddExpression");
    if (ImGui::BeginPopup("AddExpression"))
    {
        for (const auto& op : Field(*catalog,"operators").arrayItems)
        {
            const auto name=Name(op);
            ImGui::PushID(name.c_str());
            if (ImGui::BeginMenu(name.c_str()))
            {
                const auto count=Id(op,"arity");
                bool ready=true;
                for (uint32_t i=0;i<count;++i)
                {
                    ImGui::PushID(int(i));
                    auto* n=graph.Find(m_Inputs[i]);
                    if (ImGui::BeginCombo("##input",n && n->Source()?n->label.c_str():u8"选择输入"))
                    {
                        for (const auto& option : graph.nodes)
                            if (option.Source() && ImGui::Selectable((option.label+"  #"+std::to_string(option.id)).c_str()))
                                m_Inputs[i]=option.id;
                        ImGui::EndCombo();
                    }
                    ready&=n && n->Source();
                    ImGui::PopID();
                }
                ImGui::BeginDisabled(!ready);
                if (ImGui::MenuItem(u8"添加"))
                {
                    auto inputs=Value::Array({});
                    for (uint32_t i=0;i<count;++i) inputs.arrayItems.push_back(Value::Int(m_Inputs[i]));
                    m_Selected=m_Source=ParticleGraphEdit::Allocate(graph.root);
                    List(graph.graph,"expressions").push_back(Value::Object({{"id",Value::Int(m_Source)},
                        {"op",Value::String(name)},{"inputs",std::move(inputs)}}));
                    m_Inputs={};
                    edited=true;
                }
                ImGui::EndDisabled();
                ImGui::EndMenu();
            }
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    if (edited) return true;
    for (const auto& node : graph.nodes)
    {
        if (!node.Source()) continue;
        ImGui::PushID(int(node.id));
        const std::string title=node.label+"  #"+std::to_string(node.id);
        if (ImGui::Selectable(title.c_str(),m_Source==node.id)) m_Selected=m_Source=node.id;
        if (node.stage=="parameters")
        {
            auto* value=FindObjectField(*node.data,"value");
            ImGui::SetNextItemWidth(-1);
            if (value && EditValue(*value)) edited=true;
        }
        ImGui::PopID();
    }
    ImGui::SeparatorText(u8"发射器");
    for (const auto& node : graph.nodes)
    {
        if (node.stage!="emitters") continue;
        ImGui::PushID(int(node.id));
        if (ImGui::SmallButton(m_Solo==node.id ? u8"全部" : u8"独显"))
        {
            m_Solo=m_Solo==node.id ? 0 : node.id;
            m_Dirty=true;
        }
        ImGui::SameLine();
        if (ImGui::Selectable((std::to_string(node.index+1)+"  "+node.label).c_str(),m_Selected==node.id))
        {
            m_Selected=node.id;
            m_Pan=Minus({22,22},Scale(node.position,m_Zoom));
        }
        ImGui::PopID();
    }
    ImGui::BeginDisabled(List(graph.root,"emitters").size()>=16);
    if (ImGui::Button(u8"+ 发射器"))
    {
        if (const auto* item=FindObjectField(schema.defaults,"emitter"))
        {
            auto& emitters=List(graph.root,"emitters");
            emitters.push_back(*item);
            edited=true;
        }
    }
    if (!edited)
    {
        if (ImGui::Button(u8"+ 模板或子图")) ImGui::OpenPopup("InsertSubgraph");
        if (ImGui::BeginPopup("InsertSubgraph"))
        {
            if (ImGui::MenuItem(u8"复制整组发射器"))
                m_Subgraph=ParticleGraphEdit::CopyEffect(graph.root);
            if (ImGui::MenuItem(u8"粘贴子图",nullptr,false,!m_Subgraph.IsNull()))
                edited=ParticleGraphEdit::InsertSubgraph(graph.root,m_Subgraph,m_Error);
            ImGui::Separator();
            if (const auto* templates=FindObjectField(schema.defaults,"templates"))
                for (const auto& effect:templates->arrayItems)
                    if (ImGui::MenuItem(Name(effect).c_str()))
                        edited=ParticleGraphEdit::InsertSubgraph(graph.root,effect,m_Error);
            ImGui::EndPopup();
        }
    }
    ImGui::EndDisabled();
    return edited;
}

bool VansParticleGraphEditor::DrawDetails(Diagram& graph, const Schema& schema, const DrawProperty& drawProperty)
{
    auto* n=graph.Find(m_Selected);
    if (!n)
    {
        ImGui::TextWrapped(u8"选择节点编辑。中键平移，滚轮缩放，双击折叠。拖动黑板节点右侧圆点到目标节点选择端口，也可先选择黑板值。");
        return false;
    }
    ImGui::SeparatorText(n->label.c_str());
    ImGui::TextDisabled("%s  #%u",n->stage.c_str(),n->id);
    Value group=Value::Object({{"group",Value::String(n->group)}});
    if (EditText(u8"分组",group,"group"))
    {
        SetSerializedObjectField(graph.Place(*n),"group",Field(group,"group"));
        return true;
    }
    if (n->Source())
    {
        if (n->stage=="parameters")
        {
            if (EditText(u8"名称",*n->data,"name")) return true;
            ImGui::TextDisabled("%s",ReadSerializedStringField(*n->data,"type").c_str());
        }
        else if (auto* inputs=FindObjectField(*n->data,"inputs"))
        {
            size_t slot=0;
            for (auto& input : inputs->arrayItems)
            {
                ImGui::PushID(int(slot++));
                const auto* from=graph.Find(uint32_t(input.intValue));
                bool edited=false;
                if (ImGui::BeginCombo("##wire",from ? from->label.c_str() : "?"))
                {
                    for (const auto& option : graph.nodes)
                        if (option.Source() && option.id!=n->id &&
                            ImGui::Selectable((option.label+"  #"+std::to_string(option.id)).c_str()))
                        {input=Value::Int(option.id); edited=true;}
                    ImGui::EndCombo();
                }
                ImGui::PopID();
                if (edited) return true;
            }
        }
        ImGui::TextWrapped(u8"选中目标模块，再选择要连接的输入。");
        const auto used=std::count_if(graph.links.begin(),graph.links.end(),[&](auto edge){return edge.first==n->id;});
        ImGui::BeginDisabled(used!=0);
        const bool erase=ImGui::Button(u8"移除此节点");
        ImGui::EndDisabled();
        if (used) ImGui::TextDisabled(u8"请先断开 %d 处引用",int(used));
        if (erase)
        {
            Remove(List(graph.graph,n->stage.c_str()),[&](const Value& item){return Id(item)==n->id;});
            Remove(List(graph.graph,"layout"),[&](const Value& item){return Id(item)==n->id;});
            m_Selected=m_Source=0;
            return true;
        }
        return false;
    }

    auto& emitter=List(graph.root,"emitters")[n->emitter];
    if (n->stage=="outputs" && ReadSerializedBoolField(*n->data,"enabled",true) &&
        ReadSerializedBoolField(emitter,"enabled",true) && ImGui::Button(u8"在场景中独显此输出"))
    {
        m_FocusOutput=n->id;
        m_PresentedRevision=0;
        m_Dirty=true;
    }
    if (n->stage=="emitters")
    {
        if (ImGui::Button(u8"复制子图")) m_Subgraph=ParticleGraphEdit::CopySubgraph(graph.root,n->emitter);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"复制发射器及关联参数和运算节点，可在黑板粘贴独立副本。");
        if (ImGui::Button(u8"复制发射器"))
            return ParticleGraphEdit::DuplicateEmitter(graph.root,n->emitter,m_Error);
        ImGui::SameLine();
        if (ImGui::Button(u8"+ 输出"))
        {
            if (const auto* item=Element(schema.defaults,"outputs"))
            {
                List(emitter,"outputs").push_back(*item);
                return true;
            }
        }
        for (const auto* stage : {"initialize","update"})
        {
            ImGui::PushID(stage);
            ImGui::TextUnformatted(stage);
            ImGui::SameLine();
            const bool added=InspectorControls::DrawParticleModuleAddMenu(Field(emitter,stage),stage,schema,m_ModuleFilter);
            ImGui::PopID();
            if (added)
            {
                const auto addedType=ReadSerializedStringField(List(emitter,stage).back(),"module");
                if ((addedType=="GpuExpression" || addedType=="GpuForceField") &&
                    ReadSerializedStringField(emitter,"backend","CPU")=="CPU")
                    SetSerializedObjectField(emitter,"backend",Value::String("Auto"));
                return true;
            }
        }
    }
    else
    {
        auto& stack=List(emitter,n->stage.c_str());
        ImGui::BeginDisabled(n->index==0);
        const bool up=ImGui::SmallButton(u8"上移");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(n->index+1==stack.size());
        const bool down=ImGui::SmallButton(u8"下移");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::SmallButton(u8"删除"))
        {
            stack.erase(stack.begin()+n->index);
            Remove(List(graph.graph,"bindings"),[&](const Value& item){return Id(item,"target")==n->id;});
            Remove(List(graph.graph,"layout"),[&](const Value& item){return Id(item)==n->id;});
            m_Selected=0;
            return true;
        }
        if (up || down)
        {
            std::swap(stack[n->index],stack[up ? n->index-1 : n->index+1]);
            return true;
        }
    }
    const auto visible=[&](const std::string& field)
    {
        if (field=="nodeId" || field=="initialize" || field=="update" || field=="outputs" || field=="module") return false;
        return n->stage!="outputs" || InspectorControls::ParticleOutputFieldVisible(*n->data,field);
    };
    const auto* current=graph.Find(m_Source);
    if (m_Drop==n->id) ImGui::SetNextItemOpen(true);
    if (ImGui::CollapsingHeader(u8"参数连线",ImGuiTreeNodeFlags_DefaultOpen))
    {
        const bool hasSource=current && current->Source();
        if (hasSource)
        {
            ImGui::TextColored({.98f,.77f,.38f,1},u8"输入  %s",current->label.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(u8"清除选择")) m_Source=0;
        }
        std::string unlink;
        for (auto& link : List(graph.graph,"bindings"))
        {
            if (Id(link,"target")!=n->id) continue;
            const auto* src=graph.Find(Id(link,"source"));
            const auto path=ReadSerializedStringField(link,"path");
            ImGui::PushID(path.c_str());
            if (ImGui::SmallButton(u8"断开")) unlink=path;
            ImGui::SameLine();
            ImGui::TextWrapped("%s  ->  %s",src ? src->label.c_str() : "?",path.c_str());
            ImGui::PopID();
        }
        if (!unlink.empty())
        {
            ParticleGraphEdit::Connect(graph.root,n->id,unlink,0);
            return true;
        }
        if (ImGui::Button(hasSource ? u8"选择目标端口" : u8"公开参数")) ImGui::OpenPopup("InputPins");
        if (m_Drop==n->id) { ImGui::OpenPopup("InputPins"); m_Drop=0; }
        bool linked=false;
        if (ImGui::BeginPopup("InputPins"))
        {
            std::function<void(const Value&, const std::string&)> pins=[&](const Value& field,const std::string& path)
            {
                if (field.kind==Kind::Object)
                {
                    for (const auto& entry : field.objectFields) pins(entry.second,path+"/"+entry.first);
                    return;
                }
                std::string type;
                if (field.kind==Kind::Float) type="Float";
                if (field.kind==Kind::Int) type="Int";
                if (field.kind==Kind::Bool) type="Bool";
                if (field.kind==Kind::Array && field.arrayItems.size()>=2 && field.arrayItems.size()<=4 &&
                    std::all_of(field.arrayItems.begin(),field.arrayItems.end(),[](auto& x){return x.kind==Kind::Float;}))
                    type="Float"+std::to_string(field.arrayItems.size());
                if (type.empty() || !ImGui::MenuItem(path.c_str(),type.c_str())) return;
                const auto label=path.substr(path.rfind('/')+1);
                const uint32_t source=hasSource ? m_Source : AddParameter(graph.root,type,label,field);
                ParticleGraphEdit::Connect(graph.root,n->id,path,source);
                m_Source=0;
                linked=true;
            };
            for (const auto& f : n->data->objectFields) if (visible(f.first)) pins(f.second,"/"+f.first);
            ImGui::EndPopup();
        }
        if (linked) return true;
    }
    ImGui::SeparatorText(u8"节点属性");
    for (auto& item : n->data->objectFields)
    {
        if (!visible(item.first)) continue;
        if (item.first=="code" && ReadSerializedStringField(*n->data,"module")=="GpuExpression")
        {
            ImGui::TextWrapped(u8"积分后按节点顺序执行。写入当前帧的 position.xyz、size、rotation（弧度）、frame、color.rgba，逐分量赋值。");
            ImGui::TextWrapped(u8"输入为 age、lifetime、t、seed、velocity.xyz 和可连线的 param.xyzw。支持 sin、cos、abs、sqrt、saturate、frac、min、max、clamp。");
            char code[4097]{};
            std::snprintf(code,sizeof(code),"%s",ReadSerializedStringField(*n->data,"code").c_str());
            ImGui::PushID(int(n->id));
            ImGui::InputTextMultiline("##program",code,sizeof(code),ImVec2(-1,ImGui::GetTextLineHeight()*7));
            const bool changed=ImGui::IsItemDeactivatedAfterEdit();
            ImGui::PopID();
            if (changed) { item.second=Value::String(code); return true; }
            continue;
        }
        if (drawProperty(item.first,item.second,n->path+"/"+item.first,n->stage)) return true;
    }
    return false;
}

void VansParticleGraphEditor::Close()
{
    if (m_Preview || m_Open || m_State)
    {
        Value clipboard=std::move(m_Subgraph);
        *this=VansParticleGraphEditor{};
        m_Subgraph=std::move(clipboard);
    }
}

bool VansParticleGraphEditor::DrawPreview(Vans::EditorAPI::IParticleEditorAPI& api)
{
    bool edited=false;
    ImGui::SeparatorText(u8"模拟预览");
    auto action=m_Playing ? ParticlePreviewAction::Advance : ParticlePreviewAction::Hold;
    float seconds=std::min(.1f,ImGui::GetIO().DeltaTime);
    if (ImGui::Button(m_Playing ? u8"暂停" : u8"播放"))
    {
        m_Playing=!m_Playing;
        action=m_Playing ? ParticlePreviewAction::Advance : ParticlePreviewAction::Hold;
        if (m_Playing && m_Preview->Snapshot().finished) action=ParticlePreviewAction::Restart;
    }
    ImGui::SameLine();
    if (ImGui::Button(u8"单步"))
    {
        action=ParticlePreviewAction::Advance;
        m_Playing=false;
        seconds=1.f/60.f;
    }
    ImGui::SameLine();
    if (ImGui::Button(u8"重播")) action=ParticlePreviewAction::Restart;
    const auto& frame=m_Preview->Snapshot();
    ImGui::SetNextItemWidth(-1);
    const bool seeking=ImGui::SliderFloat("##Playhead",&m_Seek,0,std::clamp(frame.duration,.1f,300.f),
                                          "%.3f s",ImGuiSliderFlags_AlwaysClamp);
    if (seeking) {m_Playing=false; action=ParticlePreviewAction::Seek; seconds=m_Seek;}
    if (frame.revision && (action!=ParticlePreviewAction::Hold || frame.pending))
    {
        std::string failure;
        if (!m_Preview->Tick(action,seconds,failure)) {m_Error=failure; m_Playing=false;}
    }
    if (!frame.pending)
        for (const auto& event:frame.events)
        {
            ImGui::PushID(event.c_str());
            if (ImGui::SmallButton(u8"触发事件")) m_Preview->SendEvent(event,m_Error);
            ImGui::SameLine();
            ImGui::TextUnformatted(event.c_str());
            ImGui::PopID();
        }
    bool present=false;
    if (m_FocusOutput)
    {
        ImGui::TextDisabled(u8"独显输出 #%u",m_FocusOutput);
        if (ImGui::SmallButton(u8"恢复完整特效")) { m_FocusOutput=0; m_Dirty=true; present=true; }
    }
    else present=ImGui::Checkbox(u8"在编辑场景中预览",&m_ScenePreview);
    if (m_ScenePreview || m_FocusOutput)
    {
        if (!m_FocusOutput) present|=ImGui::Checkbox(u8"仅显示预览粒子",&m_OnlyPreview);
        ImGui::SetNextItemWidth(-1);
        ImGui::DragFloat3("##PreviewXYZ",m_ScenePosition,.02f,-100000.f,100000.f,"%.2f");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"世界位置 XYZ，松开后从头预览。使用当前场景已加载的资源。");
        present|=ImGui::IsItemDeactivatedAfterEdit() || m_PresentedRevision!=frame.revision;
    }
    if (present)
    {
        if (!api.SetParticleScenePreview(*m_Preview,m_ScenePreview || m_FocusOutput,
            {m_ScenePosition[0],m_ScenePosition[1],m_ScenePosition[2]},m_OnlyPreview || m_FocusOutput,m_Error))
        {
            m_ScenePreview=false;
            if (m_FocusOutput) {m_FocusOutput=0; m_Dirty=true;}
            std::string ignored;
            api.SetParticleScenePreview(*m_Preview,false,{},false,ignored);
        }
        m_PresentedRevision=frame.revision;
    }
    if (!seeking && !frame.pending) m_Seek=frame.seconds;
    if (frame.finished) m_Playing=false;
    if (!frame.emitters.empty() && ImGui::CollapsingHeader(u8"发射器负载与后端"))
    {
        ImGui::TextDisabled(u8"容量范围 1 – 65536，回车确认");
        ImGui::BeginDisabled(!m_CompileError.empty());
        for (const auto& e:frame.emitters)
        {
            ImGui::PushID(int(e.nodeId));
            if (ImGui::Selectable(e.name.c_str(),e.nodeId && m_Selected==e.nodeId) && e.nodeId)
                m_Selected=e.nodeId;
            ImGui::Text("%s    %u / %u",e.gpu ? "GPU" : "CPU",e.alive,e.capacity);
            ImGui::SameLine();
            ImGui::TextDisabled(u8"输出 %u    排序 %u",e.outputs,e.sorted);
            int capacity=int(e.capacity);
            ImGui::SetNextItemWidth(-50.f);
            if (ImGui::InputInt(u8"容量",&capacity,0,0,ImGuiInputTextFlags_EnterReturnsTrue))
                edited|=ParticleGraphEdit::SetCapacity(m_Work,e.nodeId,std::clamp(capacity,1,65536));
            if (!e.backendHint.empty()) ImGui::TextWrapped("%s",e.backendHint.c_str());
            ImGui::PopID();
        }
        ImGui::EndDisabled();
    }
    ImGui::Checkbox(u8"独立材质预览",&m_MaterialView);
    if (m_MaterialView)
    {
        constexpr float rad=.01745329252f;
        const float el=m_Elevation*rad,az=m_Azimuth*rad;
        const auto& material=m_Preview->Material(m_MaterialOutput,m_AtlasFrame,
            {std::sin(az)*std::cos(el),std::sin(el),-std::cos(az)*std::cos(el)},
            {m_Tint[0],m_Tint[1],m_Tint[2]});
        if (material.outputs>1)
            ImGui::SliderInt(u8"输出",&m_MaterialOutput,0,material.outputs-1);
        else m_MaterialOutput=0;
        ImGui::TextWrapped("%s",material.name.c_str());
        if (!material.message.empty()) ImGui::TextWrapped("%s",material.message.c_str());
        if (!material.rgba.empty())
        {
            auto* draw=ImGui::GetWindowDrawList();
            const auto p=ImGui::GetCursorScreenPos();
            const float side=std::clamp(ImGui::GetContentRegionAvail().x,64.f,240.f);
            ImGui::Dummy({side,side});
            if (ImGui::IsItemVisible())
            {
                const float step=side/material.Resolution;
                for (int y=0;y<material.Resolution;++y)
                    for (int x=0;x<material.Resolution;++x)
                        draw->AddRectFilled(Plus(p,{x*step,y*step}),Plus(p,{(x+1)*step,(y+1)*step}),
                            material.rgba[y*material.Resolution+x]);
            }
            if (material.frames>1)
                ImGui::SliderInt(u8"图集帧",&m_AtlasFrame,0,material.frames-1);
            ImGui::ColorEdit3(u8"染色",m_Tint,ImGuiColorEditFlags_NoInputs);
            if (material.sixWay)
            {
                ImGui::SliderFloat(u8"方位",&m_Azimuth,-180,180,"%.0f°");
                ImGui::SliderFloat(u8"仰角",&m_Elevation,-90,90,"%.0f°");
                ImGui::TextDisabled(u8"固定环境光 · 无场景 GI 和阴影");
            }
        }
        return edited;
    }
    const auto p=ImGui::GetCursorScreenPos();
    const float width=std::max(1.f,ImGui::GetContentRegionAvail().x);
    const ImVec2 extent{width,std::clamp(width*.72f,100.f,220.f)};
    ImGui::InvisibleButton("##Preview",extent);
    if (ImGui::IsItemHovered()) m_ViewScale=std::clamp(m_ViewScale*std::pow(1.15f,ImGui::GetIO().MouseWheel),1.f,800.f);
    auto* draw=ImGui::GetWindowDrawList();
    const auto center=Plus(p,Scale(extent,.5f)), end=Plus(p,extent);
    draw->PushClipRect(p,end,true);
    draw->AddRectFilled(p,end,IM_COL32(24,27,32,255),5);
    draw->AddLine({p.x,center.y},{end.x,center.y},IM_COL32(71,80,92,255));
    draw->AddLine({center.x,p.y},{center.x,end.y},IM_COL32(71,80,92,255));
    for (const auto& point : frame.points)
    {
        const auto screen=Plus(center,Scale({point.position.x,-point.position.y},m_ViewScale));
        const auto color=ImGui::ColorConvertFloat4ToU32({point.r,point.g,point.b,point.a});
        draw->AddCircleFilled(screen,std::clamp(.5f*m_ViewScale*point.size,1.4f,width),color,16);
    }
    draw->PopClipRect();
    ImGui::TextDisabled(u8"XY 点位  %u / %llu   %s",frame.alive,static_cast<unsigned long long>(frame.capacity),
                        frame.pending ? u8"重模拟中" : "");
    ImGui::TextDisabled(u8"模拟 %.3f ms  编译 %.2f ms",frame.simulationMs,frame.compileMs);
    ImGui::TextDisabled(u8"表达式 %u   绑定 %u   复用 %u",frame.expressions,frame.bindings,frame.reusedEmitters);
    if (frame.continued) ImGui::TextDisabled(u8"材质已更新，保留模拟进度");
    if (frame.points.size()==4096) ImGui::TextDisabled(u8"仅显示前 4096 个点位");
    return edited;
}

bool VansParticleGraphEditor::Draw(IParticleEditorAPI& api, const Schema& schema, const Value& source,
    uint64_t state, const DrawProperty& drawProperty, Value& edited)
{
    if (ImGui::Button(u8"打开粒子图###OpenParticleGraph"))
    {
        m_Open=true;
        ImGui::SetWindowFocus("###ParticleGraph");
    }
    if (!m_Open) return false;
    if (!m_Preview) m_Preview=api.CreateParticlePreview();
    if (!m_Preview) {ImGui::TextDisabled("Preview is unavailable"); return false;}
    ImGui::SetNextWindowSize({1340,770},ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints({780,420},{FLT_MAX,FLT_MAX});
    bool changed=false;
    if (ImGui::Begin(u8"粒子图  /  VFX###ParticleGraph",&m_Open,ImGuiWindowFlags_NoScrollbar))
    {
        if (m_State!=state || m_Dirty)
        {
            m_Work=source;
            m_State=state;
            m_Dirty=false;
            if (!ParticleGraphEdit::Prepare(m_Work,m_Error)) m_Work=Value{};
            else
            {
                const auto& emitters=List(m_Work,"emitters");
                if (m_Solo && std::none_of(emitters.begin(),emitters.end(),[&](const auto& item) {
                    return Id(item,"nodeId")==m_Solo;
                })) m_Solo=0;
                const auto before=m_Preview->Snapshot().revision;
                const auto focused=ParticleGraphEdit::OutputPreview(m_Work,m_FocusOutput);
                if (focused.IsNull()) m_FocusOutput=0;
                if (m_Preview->Compile(m_FocusOutput ? focused : m_Work,m_CompileError,m_FocusOutput ? 0 : m_Solo) && before &&
                    m_Preview->Snapshot().revision!=before && !m_Preview->Snapshot().continued &&
                    m_Preview->Snapshot().events.empty() && m_Seek>0 && m_Seek<=300.f)
                    m_Preview->Tick(ParticlePreviewAction::Seek,m_Seek,m_Error);
            }
        }
        if (!m_CompileError.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text,{1,.54f,.42f,1});
            ImGui::TextWrapped("%s",m_CompileError.c_str());
            ImGui::PopStyleColor();
        }
        if (!m_Error.empty()) ImGui::TextWrapped("%s",m_Error.c_str());
        if (!m_Work.IsNull())
        {
            Diagram graph(m_Work);
            ImGui::TextUnformatted(u8"搜索");
            ImGui::SameLine(); m_Search.Draw("##FindNode",165);
            ImGui::SameLine();
            if (ImGui::Button(u8"定位"))
                for (const auto& n : graph.nodes)
                    if (m_Search.PassFilter((n.label+" "+n.stage+" "+n.group).c_str()))
                    {m_Selected=n.id;m_Pan=Minus({26,26},Scale(n.position,m_Zoom));break;}
            ImGui::SameLine();
            if (ImGui::Button(u8"适配"))
            {
                ImVec2 low{},high{900,120};
                for (const auto& n : graph.nodes)
                {
                    low.x=std::min(low.x,n.position.x); low.y=std::min(low.y,n.position.y);
                    high.x=std::max(high.x,n.position.x+186);high.y=std::max(high.y,n.position.y+n.Height());
                }
                const auto avail=ImGui::GetContentRegionAvail();
                m_Zoom=std::clamp(std::min((avail.x-600)/(high.x-low.x),(avail.y-60)/(high.y-low.y)),.35f,1.3f);
                m_Pan=Minus({20,20},Scale(low,m_Zoom));
            }
            ImGui::SameLine();
            if (ImGui::Button(u8"自动布局"))
            {
                Diagram automatic(m_Work,false);
                for (auto& item : List(graph.graph,"layout"))
                    if (const auto* node=automatic.Find(Id(item)))
                    {
                        SetSerializedObjectField(item,"x",Value::Float(node->position.x));
                        SetSerializedObjectField(item,"y",Value::Float(node->position.y));
                    }
                m_Zoom=.8f; m_Pan={20,20}; changed=true;
            }
            ImGui::SameLine(); ImGui::TextDisabled(u8"%.0f%%   %s",m_Zoom*100,ReadSerializedStringField(m_Work,"name").c_str());
            const float left=std::clamp(ImGui::GetContentRegionAvail().x*.18f,190.f,270.f);
            const float right=std::clamp(ImGui::GetContentRegionAvail().x*.24f,260.f,440.f);
            if (ImGui::BeginChild("##Board",{left,0},ImGuiChildFlags_Borders))
            {
                changed|=DrawPreview(api);
                if (!changed) changed=DrawBlackboard(graph,schema);
            }
            ImGui::EndChild();
            ImGui::SameLine();
            if (ImGui::BeginChild("##Workspace",{-right-ImGui::GetStyle().ItemSpacing.x,0},
                                  ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse))
                if (!changed) changed=DrawCanvas(graph);
            ImGui::EndChild();
            ImGui::SameLine();
            if (ImGui::BeginChild("##Inspector",{0,0},ImGuiChildFlags_Borders))
                if (!changed) changed=DrawDetails(graph,schema,drawProperty);
            ImGui::EndChild();
            if (changed)
            {
                m_Dirty=true;
                if (!ParticleGraphEdit::Prepare(m_Work,m_Error)) changed=false;
                else edited=std::move(m_Work);
            }
        }
    }
    ImGui::End();
    if (!m_Open) Close();
    return changed;
}
}
