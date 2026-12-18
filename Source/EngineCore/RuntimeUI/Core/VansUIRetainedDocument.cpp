#include "VansUITree.h"

namespace VansRuntime
{
    namespace
    {
        std::string Display(const VansUIVariant& value)
        {
            return std::visit([](const auto& v) -> std::string {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T,std::string>) return v;
                else if constexpr (std::is_same_v<T,bool>) return v ? "true" : "false";
                else if constexpr (std::is_arithmetic_v<T>) return std::to_string(v);
                else return {};
            },value.value);
        }
    }

    std::shared_ptr<VansUIRetainedDocument> VansUIRetainedDocument::Create(const VansUIBlueprint& source,
        std::string path, const VansUIEnvironment& environment, std::string& error)
    {
        error.clear();
        auto tree = std::make_shared<VansUITree>();
        if (!tree->Instantiate(source,environment,error)) return {};
        auto doc = std::shared_ptr<VansUIRetainedDocument>(new VansUIRetainedDocument);
        doc->m_Tree = std::move(tree);
        doc->m_Path = std::move(path);
        return doc;
    }

    VansUIRetainedDocument::~VansUIRetainedDocument() { Close(); }
    void VansUIRetainedDocument::Close()
    {
        auto tree = std::move(m_Tree);
        if (!tree) return;
        tree->closed = true;
        tree->visible = false;
        tree->SetModel(nullptr);
        m_OwnedModel.reset();
    }

    bool VansUIRetainedDocument::IsVisible() const { return m_Tree && m_Tree->visible; }
    void VansUIRetainedDocument::SetVisible(bool visible)
    {
        if (!m_Tree || visible == m_Tree->visible) return;
        m_Tree->visible = visible;
        if (!visible) m_Tree->ResetInput();
    }

    void VansUIRetainedDocument::SetSize(std::uint32_t width, std::uint32_t height)
    {
        if (!m_Tree || (width == m_Tree->width && height == m_Tree->height)) return;
        m_Tree->width = width;
        m_Tree->height = height;
        m_Tree->Dirty(0);
        if (!width || !height) m_Tree->ResetInput();
    }

    void VansUIRetainedDocument::SetDataContext(VansUIViewModel* model)
    {
        if (m_Tree) m_Tree->SetModel(model);
        if (model!=m_OwnedModel.get()) m_OwnedModel.reset();
    }

    void VansUITree::SetModel(VansUIViewModel* next)
    {
        if (!modelLife.expired()) model->RemovePropertyChangedHandler(subscription);
        subscription = 0;
        modelLife.reset();
        model = next;
        if (closed) return;
        if (model)
        {
            modelLife = model->Lifetime();
            subscription = model->AddPropertyChangedHandler([weak=weak_from_this()](const std::string& key) {
                if (auto tree = weak.lock(); tree && !tree->closed && !tree->modelLife.expired()) tree->Changed(key);
            });
            for (const auto& entry : model->GetValues()) Changed(entry.first);
        }
        for (auto& n : nodes)
        {
            if (!n.Button()) continue;
            n.command.clear();
            if (model)
                for (auto& key : n.commands)
                    if (model->HasCommand(key)) { n.command = key; break; }
            n.commandEnabled = n.command.empty() || model->CanExecuteCommand(n.command);
        }
        paint = true;
    }

    void VansUITree::Changed(const std::string& key)
    {
        const auto range = bindings.equal_range(key);
        const auto* value = model->GetValue(key);
        for (auto it = range.first; it != range.second; ++it)
        {
            auto& [i,property] = it->second;
            auto& n = nodes[i];
            if (!property.empty())
            {
                if (value) Set(i,property,Display(*value));
                continue;
            }
            n.command.clear();
            for (const auto& candidate : n.commands)
                if (model->HasCommand(candidate)) { n.command = candidate; break; }
            n.commandEnabled = n.command.empty() || model->CanExecuteCommand(n.command);
            if (!n.commandEnabled && (capture==i || focus==i)) ResetInput();
            paint = true;
        }
    }

    void VansUITree::Activate(VansUIIndex i)
    {
        if (!Active(i)) return;
        auto& n = nodes[i];
        if (n.kind == VansUIKind::ToggleButton) { n.checked = !n.checked; paint = true; }
        // 分发时回调可能卸载文档或替换数据上下文。每次调用前重新核验。
        auto clicks = n.clicks;
        auto* owner = model;
        auto command = n.command;
        for (auto& callback : clicks)
        {
            callback();
            if (closed || !visible) return;
        }
        if (command.empty() || owner != model || modelLife.expired() || command != n.command) return;
        if (!n.parameter.empty() && owner->ExecuteCommandWithParam(command,n.parameter)) return;
        if (!owner->ExecuteCommand(command) && n.parameter.empty()) owner->ExecuteCommandWithParam(command,{});
    }

    VansUIElementHandle VansUIRetainedDocument::FindElement(const std::string& name)
    {
        VansUIElementHandle handle;
        if (!m_Tree) return handle;
        auto found = m_Tree->names.find(name);
        if (found != m_Tree->names.end())
        {
            handle.m_Tree = m_Tree;
            handle.m_Index = found->second;
        }
        return handle;
    }

    void VansUIRetainedDocument::Update(double)
    {
        if (!IsVisible() || !m_Tree->width || !m_Tree->height) return;
        if (m_Tree->model && m_Tree->modelLife.expired()) m_Tree->SetModel(nullptr);
        if (m_Tree->arrange) m_Tree->Layout();
        if (m_Tree->paint) m_Tree->Paint();
    }

    VansUIFramePtr VansUIRetainedDocument::Frame() const
    {
        return IsVisible() && m_Tree->width && m_Tree->height ? m_Tree->frame : nullptr;
    }
    VansUIStats VansUIRetainedDocument::Stats() const { return m_Tree ? m_Tree->stats : VansUIStats{}; }

    bool VansUIRetainedDocument::Dispatch(const VansUIInput& input)
    {
        auto tree = m_Tree;
        if (!tree || !tree->visible || !tree->width || !tree->height) return false;
        if (tree->arrange) tree->Layout();
        return tree->Route(input);
    }

    bool VansUIRetainedDocument::Captured() const { return IsVisible() && m_Tree->capture != kNoUI; }
    bool VansUIRetainedDocument::Focused() const { return IsVisible() && m_Tree->focus != kNoUI; }
    std::string VansUIRetainedDocument::Selection() const
    {
        if (!Focused()) return {};
        auto& n = m_Tree->nodes[m_Tree->focus];
        if (!n.edit || n.kind==VansUIKind::PasswordBox) return {};
        auto start=std::min(n.edit->cursor,n.edit->anchor);
        return n.text.substr(start,std::max(n.edit->cursor,n.edit->anchor)-start);
    }

    bool VansUIRetainedDocument::TextCaret(VansUIPoint& point) const
    {
        if (!Focused()) return false;
        auto& n = m_Tree->nodes[m_Tree->focus];
        if (!n.edit) return false;
        float x = 0, y = n.font.size;
        if (n.layout)
            for (auto stop : n.layout->stops)
                if (stop.offset <= n.edit->cursor) { x=stop.x; y=stop.y+stop.height; }
        auto pad = n.Insets();
        point = n.transform.Apply(x+pad.left-n.edit->offset,y+pad.top);
        return true;
    }

    bool VansUIRetainedDocument::Bounds(const std::string& name, VansUIRect& rect) const
    {
        if (!m_Tree) return false;
        auto it = m_Tree->names.find(name);
        if (it == m_Tree->names.end()) return false;
        const auto& n = m_Tree->nodes[it->second];
        const auto t = n.transform;
        auto origin = t.Apply(0,0);
        rect = {origin.x,origin.y,0,0};
        for (auto p : {t.Apply(n.box.w,0),t.Apply(0,n.box.h),t.Apply(n.box.w,n.box.h)})
        {
            const float x = std::min(rect.x,p.x), y = std::min(rect.y,p.y);
            rect = {x,y,std::max(rect.x+rect.w,p.x)-x,std::max(rect.y+rect.h,p.y)-y};
        }
        return true;
    }
}
