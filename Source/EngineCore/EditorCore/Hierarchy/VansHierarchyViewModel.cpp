#include "VansHierarchyViewModel.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../SceneCore/VansSceneParentReference.h"
#include <algorithm>
#include <tuple>
#include <utility>

namespace Vans
{
namespace
{
std::string AnchorKey(const std::string& component, const std::string& anchor)
{ return "@anchor/" + component + "/" + anchor; }
bool SameTopology(const EditorAPI::SceneSkeletonHierarchySnapshot& a,
    const EditorAPI::SceneSkeletonHierarchySnapshot& b)
{
    if (a.rigs.size() != b.rigs.size()) return false;
    for (std::size_t i=0;i<a.rigs.size();++i)
    {
        const auto& x=a.rigs[i]; const auto& y=b.rigs[i];
        if (std::tie(x.entityGuid,x.animationComponentGuid,x.nodeName,x.skeletonGuid,x.skeletonSignature) !=
            std::tie(y.entityGuid,y.animationComponentGuid,y.nodeName,y.skeletonGuid,y.skeletonSignature) ||
            x.bones.size()!=y.bones.size() || x.sockets.size()!=y.sockets.size()) return false;
        for (std::size_t j=0;j<x.bones.size();++j)
        {
            const auto& u=x.bones[j]; const auto& v=y.bones[j];
            if (std::tie(u.guid,u.name,u.canonicalPath,u.parentIndex)!=std::tie(v.guid,v.name,v.canonicalPath,v.parentIndex)) return false;
        }
        for (std::size_t j=0;j<x.sockets.size();++j)
        {
            const auto& u=x.sockets[j]; const auto& v=y.sockets[j];
            if (std::tie(u.guid,u.name,u.boneGuid,u.parentBoneIndex)!=std::tie(v.guid,v.name,v.boneGuid,v.parentBoneIndex)) return false;
        }
    }
    return true;
}
}
std::string VansHierarchyViewModel::ObjectKey(const EditorObjectHandle& handle)
{
    if (handle.domain==EditorObjectDomain::SceneEntity)
        return handle.entityGuid.empty()?handle.guid:handle.entityGuid;
    if (handle.domain==EditorObjectDomain::SceneSubObject &&
        (handle.subObjectKind==SceneSubObjectKind::Bone || handle.subObjectKind==SceneSubObjectKind::Socket))
        return AnchorKey(handle.componentGuid,handle.subObjectGuid);
    return {};
}
void VansHierarchyViewModel::SetDocument(SceneDocumentSnapshot snapshot)
{
    if (&m_Document.Root()==&snapshot.Root()) return;
    m_Document=std::move(snapshot);
    RebuildNodes();
}
void VansHierarchyViewModel::SetSkeletons(EditorAPI::SceneSkeletonHierarchySnapshot skeletons)
{
    if (SameTopology(m_Skeletons,skeletons)) return;
    m_Skeletons=std::move(skeletons);
    RebuildNodes();
}
void VansHierarchyViewModel::RebuildNodes()
{
    m_Nodes.clear();m_Roots.clear();m_NodeIndex.clear();m_AnimationEntities.clear();
    const auto* entities=FindObjectField(m_Document.Root(),"entities");
    if (!entities || entities->kind!=VansSerializedValue::Kind::Array)
    { m_RowsDirty=true;return; }
    m_Nodes.reserve(entities->arrayItems.size());
    for (std::size_t index=0;index<entities->arrayItems.size();++index)
    {
        const auto& entity=entities->arrayItems[index];Node node;
        node.entityIndex=index;node.key=ReadSerializedStringField(entity,"id");
        node.name=ReadSerializedStringField(entity,"name","Unnamed Entity");
        node.handle.domain=EditorObjectDomain::SceneEntity;
        node.handle.guid=node.handle.entityGuid=node.key;node.handle.displayName=node.name;
        if (const auto* components=FindObjectField(entity,"components"))
            if (components->kind==VansSerializedValue::Kind::Array)
                for (const auto& component:components->arrayItems)
                    if (ReadSerializedStringField(component,"type")=="Animation") {node.animated=true;break;}
        if (node.animated) m_AnimationEntities.push_back(node.key);
        if (const auto* parent=FindObjectField(entity,"parent"))
        {
            VansSceneParentReference value;std::string error;
            if (!parent->IsNull() && TryReadSceneParentReference(*parent,value,error))
                node.parent=value.IsAnchor()?AnchorKey(value.animationComponentGuid.ToString(),value.anchorGuid.ToString()):value.entityGuid.ToString();
        }
        m_Nodes.push_back(std::move(node));
    }
    for (const auto& rig:m_Skeletons.rigs)
    {
        const auto appendAnchor=[&](Kind kind,const std::string& guid,const std::string& name,const std::string& parent)
        {
            if (guid.empty()) return;
            Node node;node.kind=kind;node.key=AnchorKey(rig.animationComponentGuid,guid);node.parent=parent;node.name=name;
            auto& handle=node.handle;handle.domain=EditorObjectDomain::SceneSubObject;handle.guid=handle.subObjectGuid=guid;
            handle.entityGuid=rig.entityGuid;handle.componentGuid=rig.animationComponentGuid;handle.componentType="Animation";
            handle.subObjectKind=kind==Kind::Bone?SceneSubObjectKind::Bone:SceneSubObjectKind::Socket;
            handle.subObjectName=handle.displayName=name;m_Nodes.push_back(std::move(node));
        };
        for (const auto& bone:rig.bones)
        {
            if (bone.parentIndex>=static_cast<int>(rig.bones.size())) continue;
            const auto parent=bone.parentIndex<0?rig.entityGuid:AnchorKey(rig.animationComponentGuid,rig.bones[bone.parentIndex].guid);
            appendAnchor(Kind::Bone,bone.guid,bone.name,parent);
        }
        for (const auto& socket:rig.sockets)
        {
            if (socket.parentBoneIndex<0 || socket.parentBoneIndex>=static_cast<int>(rig.bones.size())) continue;
            appendAnchor(Kind::Socket,socket.guid,socket.name,AnchorKey(rig.animationComponentGuid,rig.bones[socket.parentBoneIndex].guid));
        }
    }
    for (std::size_t i=0;i<m_Nodes.size();++i) m_NodeIndex.emplace(m_Nodes[i].key,i);
    for (std::size_t i=0;i<m_Nodes.size();++i)
    {
        const auto& parent=m_Nodes[i].parent;
        if (parent.empty()) m_Roots.push_back(i);
        else if (const auto found=m_NodeIndex.find(parent);found!=m_NodeIndex.end()) m_Nodes[found->second].children.push_back(i);
    }
    // 与原展示顺序一致：骨骼、Socket、附着实体；各类内部维持作者/拓扑数组顺序。
    for (auto& node:m_Nodes)
        std::stable_sort(node.children.begin(),node.children.end(),[&](auto a,auto b)
        {
            const auto rank=[](Kind kind){return kind==Kind::Bone?0:kind==Kind::Socket?1:2;};
            return rank(m_Nodes[a].kind)<rank(m_Nodes[b].kind);
        });
    m_RowsDirty=true;
}
void VansHierarchyViewModel::SetExpanded(const std::string& key,bool expanded)
{
    if (expanded) m_RowsDirty=m_Expanded.insert(key).second || m_RowsDirty;
    else m_RowsDirty=(m_Expanded.erase(key)!=0) || m_RowsDirty;
}
void VansHierarchyViewModel::Reveal(const std::string& key)
{
    std::unordered_set<std::string> visited;auto current=key;
    while (!current.empty() && visited.insert(current).second)
    {
        const auto found=m_NodeIndex.find(current);if(found==m_NodeIndex.end())break;
        current=m_Nodes[found->second].parent;
        if(!current.empty())SetExpanded(current,true);
    }
}
bool VansHierarchyViewModel::UpdateVisibleRows()
{
    if(!m_RowsDirty)return false;
    m_Rows.clear();m_RowIndex.clear();std::vector<bool> visited(m_Nodes.size(),false);
    // 显式栈避免合法的深层作者层级耗尽调用栈；非法循环也不会卡住 Editor。
    std::vector<Row> stack;
    for(auto i=m_Roots.rbegin();i!=m_Roots.rend();++i)stack.push_back({*i,0});
    while(!stack.empty())
    {
        const auto row=stack.back();stack.pop_back();if(visited[row.node])continue;visited[row.node]=true;
        const auto& node=m_Nodes[row.node];m_RowIndex.emplace(node.key,m_Rows.size());m_Rows.push_back(row);
        if(IsExpanded(node.key))for(auto i=node.children.rbegin();i!=node.children.rend();++i)stack.push_back({*i,row.depth+1});
    }
    m_RowsDirty=false;
    return true;
}
std::optional<std::size_t> VansHierarchyViewModel::FindVisibleRow(const std::string& key) const
{
    const auto found=m_RowIndex.find(key);if(found==m_RowIndex.end())return std::nullopt;return found->second;
}
}
