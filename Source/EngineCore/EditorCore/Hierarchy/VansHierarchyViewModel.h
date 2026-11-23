#pragma once

#include "../../SceneCore/VansSceneDocument.h"
#include "../../AuthoringCore/VansEditorObjectReference.h"
#include "../../EngineAPILayer/Public/AnimationDTOs.h"
#include "../VansEditorIcon.h"
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Vans
{
    // Editor 独立视图计算；只消费作者快照和公开拓扑值，不执行场景操作或 ImGui 调用。
    class VansHierarchyViewModel final
    {
    public:
        enum class Kind { Entity, Bone, Socket };
        struct Node
        {
            std::string key, parent, name;
            EditorObjectHandle handle;
            Kind kind = Kind::Entity;
            VansGraphics::VansEditorIcon icon = VansGraphics::VansEditorIcon::Cube;
            std::size_t entityIndex = 0;
            bool animated = false;
            std::vector<std::size_t> children;
            bool HasChildren() const { return animated || !children.empty(); }
        };
        struct Row
        {
            std::size_t node = 0;
            unsigned depth = 0;
            bool hasFilteredChildren = false;
        };

        bool SetDocument(SceneDocumentSnapshot snapshot);
        bool ContainsEntity(const std::string& guid) const;
        void SetSkeletons(EditorAPI::SceneSkeletonHierarchySnapshot skeletons);
        void SetFilter(std::string_view text);
        bool IsFiltering() const { return !m_Filter.empty(); }
        void SetExpanded(const std::string& key, bool expanded);
        bool IsExpanded(const std::string& key) const { return m_Expanded.count(key) != 0; }
        void Reveal(const std::string& key);
        bool UpdateVisibleRows();
        const SceneDocumentSnapshot& Document() const { return m_Document; }
        const std::vector<std::string>& AnimationEntities() const { return m_AnimationEntities; }
        const std::vector<Node>& Nodes() const { return m_Nodes; }
        const std::vector<Row>& VisibleRows() const { return m_Rows; }
        std::optional<std::size_t> FindVisibleRow(const std::string& key) const;
        static std::string ObjectKey(const EditorObjectHandle& handle);

    private:
        void RebuildNodes();
        SceneDocumentSnapshot m_Document;
        EditorAPI::SceneSkeletonHierarchySnapshot m_Skeletons;
        std::vector<std::string> m_AnimationEntities;
        std::vector<Node> m_Nodes;
        std::vector<std::size_t> m_Roots;
        std::vector<Row> m_Rows;
        std::unordered_map<std::string, std::size_t> m_NodeIndex, m_RowIndex;
        std::unordered_set<std::string> m_Expanded;
        std::string m_Filter;
        bool m_RowsDirty = true;
    };
}
