#include "Core/VansUITree.h"

namespace VansRuntime
{
    namespace
    {
        bool Equal(std::string_view a, std::string_view lower)
        {
            if (a.size() != lower.size()) return false;
            for (size_t i=0; i<a.size(); ++i)
            {
                char c = a[i];
                if (c >= 'A' && c <= 'Z') c += 'a'-'A';
                if (c != lower[i]) return false;
            }
            return true;
        }

        template<class Node>
        auto Numeric(Node& n, std::string_view key) -> decltype(&n.width)
        {
            if (Equal(key,"opacity")) return &n.brushes.opacity;
            if (Equal(key,"width")) return &n.width;
            if (Equal(key,"height")) return &n.height;
            if (Equal(key,"canvas.left") || Equal(key,"left")) return &n.left;
            if (Equal(key,"canvas.top") || Equal(key,"top")) return &n.top;
            if (Equal(key,"translatex") || Equal(key,"translate.x")) return &n.dx;
            if (Equal(key,"translatey") || Equal(key,"translate.y")) return &n.dy;
            if (Equal(key,"rotation") || Equal(key,"rotate.angle")) return &n.angle;
            if (Equal(key,"value") && (n.kind == VansUIKind::Slider || n.kind == VansUIKind::ProgressBar)) return &n.value;
            return nullptr;
        }

        bool Boolean(std::string_view s, bool& value)
        {
            value = Equal(s,"true") || s == "1";
            return value || Equal(s,"false") || s == "0";
        }
    }

    void VansUITree::Dirty(VansUIIndex i)
    {
        paint = arrange = true;
        while (i != kNoUI && !nodes[i].dirty)
        {
            nodes[i].dirty = true;
            i = nodes[i].parent;
        }
    }

    bool VansUITree::Set(VansUIIndex i, std::string_view key, const std::string& value)
    {
        auto& n = nodes[i];
        if (Equal(key,"text") || Equal(key,"content"))
        {
            if (!n.Text()) return false;
            if (value == n.text) return true;
            n.text = value;
            if (n.edit)
            {
                n.edit->composition.clear();
                n.edit->anchor = n.edit->cursor = value.size();
                n.edit->undo.clear();
                n.edit->redo.clear();
            }
            n.layout.reset();
            Dirty(i);
            return true;
        }
        if (Equal(key,"visibility") || Equal(key,"visible"))
        {
            VansUIVisibility next;
            if (Equal(value,"visible") || Equal(value,"true") || value=="1") next = VansUIVisibility::Visible;
            else if (Equal(value,"collapsed") || Equal(value,"false") || value=="0") next = VansUIVisibility::Collapsed;
            else if (Equal(value,"hidden")) next = VansUIVisibility::Hidden;
            else return false;
            if (n.visibility != next)
            {
                n.visibility = next;
                Dirty(i);
                if (next != VansUIVisibility::Visible &&
                    ((focus >= i && focus < n.end) || (capture >= i && capture < n.end) ||
                     (hover >= i && hover < n.end))) ResetInput();
            }
            return true;
        }
        if (Equal(key,"isenabled") || (n.kind == VansUIKind::ToggleButton && Equal(key,"ischecked")))
        {
            bool flag;
            if (!Boolean(value,flag)) return false;
            auto& field = Equal(key,"isenabled") ? n.enabled : n.checked;
            if (field != flag)
            {
                field = flag;
                paint = true;
                if (!n.enabled && ((focus >= i && focus < n.end) || (capture >= i && capture < n.end))) ResetInput();
            }
            return true;
        }
        auto* field = Numeric(n,key);
        if (!field) return false;
        bool extent = field == &n.width || field == &n.height;
        float number = kUIAuto;
        if (!(Equal(value,"auto") && (extent || field == &n.left || field == &n.top)))
        {
            if (!VansUIValues::Float(value,number) || (extent && number < 0)) return false;
            if (field == &n.brushes.opacity) number = std::clamp(number,0.f,1.f);
            if (field == &n.value) number = std::clamp(number,n.minimum,n.maximum);
        }
        if (*field == number || (std::isnan(*field) && std::isnan(number))) return true;
        *field = number;
        if (extent) Dirty(i);
        else if (field != &n.brushes.opacity && field != &n.value) arrange = true;
        paint = true;
        return true;
    }

    bool VansUITree::Get(VansUIIndex i, std::string_view key, std::string& value) const
    {
        const auto& n = nodes[i];
        if (Equal(key,"text") || Equal(key,"content"))
        {
            if (!n.Text() || n.kind == VansUIKind::PasswordBox) return false;
            value = n.text;
        }
        else if (Equal(key,"visible") || Equal(key,"visibility"))
            value = n.visibility == VansUIVisibility::Visible ? "visible" :
                n.visibility == VansUIVisibility::Hidden ? "hidden" : "collapsed";
        else if (Equal(key,"isenabled")) value = n.Enabled() ? "true" : "false";
        else if (Equal(key,"ischecked") && n.kind == VansUIKind::ToggleButton) value = n.checked ? "true" : "false";
        else if (auto field = Numeric(n,key)) value = std::isnan(*field) ? "auto" : std::to_string(*field);
        else return false;
        return true;
    }

    std::shared_ptr<VansUITree> VansUIElementHandle::Lock() const
    {
        auto tree = m_Tree.lock();
        if (tree && !tree->closed && m_Index < tree->nodes.size()) return tree;
        return {};
    }

    bool VansUIElementHandle::IsValid() const { return !!Lock(); }
    void VansUIElementHandle::SetText(const std::string& text) { SetProperty("Text",text); }
    std::string VansUIElementHandle::GetText() const
    {
        std::string value;
        TryGetProperty("Text",value);
        return value;
    }
    void VansUIElementHandle::SetVisible(bool visible) { SetProperty("Visible",visible ? "true" : "false"); }
    bool VansUIElementHandle::IsVisible() const
    {
        auto tree = Lock();
        return tree && tree->nodes[m_Index].visibility == VansUIVisibility::Visible;
    }
    void VansUIElementHandle::BindClick(std::function<void()> callback)
    {
        auto tree = Lock();
        if (tree && callback && tree->nodes[m_Index].Button())
            tree->nodes[m_Index].clicks.push_back(std::move(callback));
    }
    bool VansUIElementHandle::SetProperty(const std::string& key, const std::string& value)
    {
        auto tree = Lock();
        return tree && tree->Set(m_Index,key,value);
    }
    bool VansUIElementHandle::TryGetProperty(const std::string& key, std::string& value) const
    {
        auto tree = Lock();
        return tree && tree->Get(m_Index,key,value);
    }
}
