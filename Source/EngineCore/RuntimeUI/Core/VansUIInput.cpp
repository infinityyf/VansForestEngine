#include "VansUITree.h"

namespace VansRuntime
{
    namespace
    {
        using Type = VansUIInputType;
        using Key = VansUIKey;
        using Kind = VansUIKind;
        size_t Caret(const VansUINode& n,VansUIPoint p)
        {
            if (!n.layout) return 0;
            float best=std::numeric_limits<float>::max();
            size_t offset=0;
            auto pad=n.Insets();
            for (auto stop:n.layout->stops)
            {
                float distance=std::abs(stop.x+pad.left-p.x-n.edit->offset)+
                    std::abs(stop.y+pad.top+stop.height*.5f-p.y)*10000;
                if (distance<best) { best=distance; offset=stop.offset; }
            }
            return std::min(offset,n.text.size());
        }

        size_t Count(std::string_view text)
        {
            size_t count=0;
            for (unsigned char ch:text) if ((ch&0xc0)!=0x80) ++count;
            return count;
        }

        void Remember(std::vector<std::string>& history,const std::string& value)
        {
            if (history.size()==32) history.erase(history.begin());
            history.push_back(value);
        }
    }

    bool VansUITree::Edit(VansUINode& n,const VansUIInput& event)
    {
        auto& e=*n.edit;
        auto& value=n.text;
        auto replace=[&](std::string_view insert) {
            size_t start=std::min(e.cursor,e.anchor), end=std::max(e.cursor,e.anchor);
            if (insert.empty() && start==end) return;
            if (insert.size()>4*65535 || Count(value)-Count(std::string_view(value).substr(start,end-start))+Count(insert)>e.maxLength)
                return;
            if (n.kind!=Kind::PasswordBox) Remember(e.undo,value);
            e.redo.clear();
            value.replace(start,end-start,insert);
            e.anchor=e.cursor=start+insert.size();
            n.layout.reset();
            Dirty(focus);
        };
        if (event.type==Type::Composition || event.type==Type::Text || event.key==Key::Paste)
        {
            e.composition.clear();
            if (event.type==Type::Composition) e.composition=event.text;
            else replace(event.text);
            n.layout.reset();
            Dirty(focus);
            return true;
        }
        if (event.type!=Type::KeyDown) return false;
        if (!e.composition.empty()) return true;
        size_t prev=0,next=value.size();
        if (n.layout)
            for (auto stop:n.layout->stops)
            {
                if (stop.offset<e.cursor) prev=std::max(prev,stop.offset);
                if (stop.offset>e.cursor) next=std::min(next,stop.offset);
            }
        switch (event.key)
        {
        case Key::SelectAll: e.anchor=0; e.cursor=value.size(); break;
        case Key::Left: case Key::Right: case Key::Home: case Key::End:
            e.cursor=event.key==Key::Left ? prev : event.key==Key::Right ? next : event.key==Key::Home ? 0 : value.size();
            if (!event.shift) e.anchor=e.cursor;
            break;
        case Key::Backspace: case Key::DeleteKey: case Key::Cut:
            if (e.anchor==e.cursor && event.key!=Key::Cut) e.anchor=event.key==Key::Backspace ? prev : next;
            replace({});
            break;
        case Key::Undo: case Key::Redo:
        {
            auto& from=event.key==Key::Undo ? e.undo : e.redo;
            auto& to=event.key==Key::Undo ? e.redo : e.undo;
            if (from.empty()) break;
            Remember(to,value);
            value=std::move(from.back());
            from.pop_back();
            e.anchor=e.cursor=value.size();
            n.layout.reset();
            Dirty(focus);
            break;
        }
        case Key::Escape: ResetInput(); break;
        case Key::Tab: return false;
        default: return true;
        }
        paint=true;
        return true;
    }

    bool VansUITree::Active(VansUIIndex i) const
    {
        if (!visible || closed || i==kNoUI) return false;
        for (;i!=kNoUI;i=nodes[i].parent)
        {
            const auto& n=nodes[i];
            if (n.visibility!=VansUIVisibility::Visible || !n.Enabled()) return false;
        }
        return true;
    }

    VansUIIndex VansUITree::Hit(VansUIPoint point,bool scroll) const
    {
        if (!VansUIRect{0,0,float(width),float(height)}.Contains(point)) return kNoUI;
        for (auto i=VansUIIndex(nodes.size()); i-- >0;)
        {
            const auto& n=nodes[i];
            if (scroll ? n.kind!=Kind::ScrollViewer : !n.Interactive()) continue;
            bool inside=true;
            for (auto p=i;p!=kNoUI;p=nodes[p].parent)
            {
                const auto& parent=nodes[p];
                VansUIPoint local;
                if (parent.visibility!=VansUIVisibility::Visible || !parent.hit || !parent.Enabled() ||
                    !parent.transform.Inverse(point,local) ||
                    ((p==i || parent.clip) && !VansUIRect{0,0,parent.box.w,parent.box.h}.Contains(local)))
                { inside=false; break; }
                if (parent.ellipseClip)
                {
                    auto r=parent.ellipse;
                    if (r.w<=0 || r.h<=0 || std::hypot((local.x-r.x)*2/r.w-1,(local.y-r.y)*2/r.h-1)>1)
                    { inside=false; break; }
                }
            }
            if (inside) return i;
        }
        return kNoUI;
    }

    void VansUITree::ResetInput()
    {
        if (focus!=kNoUI && nodes[focus].edit && !nodes[focus].edit->composition.empty())
        {
            nodes[focus].edit->composition.clear();
            nodes[focus].layout.reset();
            Dirty(focus);
        }
        if (focus!=kNoUI || pressed!=kNoUI || hover!=kNoUI) paint=true;
        capture=focus=hover=pressed=kNoUI;
        held=Key::Unknown;
    }

    bool VansUITree::Route(const VansUIInput& event)
    {
        const auto type=event.type;
        if (type==Type::Cancel) { ResetInput(); return false; }
        if (type==Type::Wheel)
        {
            auto hit=Hit(event.point,true);
            if (hit==kNoUI) return false;
            auto& n=nodes[hit];
            n.scroll=std::clamp(n.scroll-event.wheel*48,0.f,n.overflow);
            arrange=true;
            return true;
        }
        if (type==Type::Move || type==Type::Down || type==Type::Up)
        {
            auto hit=Hit(event.point);
            if (type==Type::Down)
            {
                if (hit!=focus) ResetInput();
                if (hit!=kNoUI)
                {
                    capture=pressed=hit;
                    if (nodes[hit].focusable) focus=hit;
                    held=Key::Unknown;
                    paint=true;
                }
            }
            if (hit!=hover) { hover=hit; paint=true; }
            if (capture==kNoUI) return hit!=kNoUI;
            auto index=capture;
            auto& n=nodes[index];
            VansUIPoint p;
            if (n.transform.Inverse(event.point,p))
            {
                if (n.kind==Kind::Slider && n.box.w>0)
                {
                    n.value=n.minimum+(n.maximum-n.minimum)*std::clamp(p.x/n.box.w,0.f,1.f);
                    paint=true;
                }
                if (n.edit && n.edit->composition.empty())
                {
                    n.edit->cursor=Caret(n,p);
                    if (type==Type::Down && !event.shift) n.edit->anchor=n.edit->cursor;
                    paint=true;
                }
            }
            pressed=index==hit ? index : kNoUI;
            if (type==Type::Up)
            {
                capture=pressed=kNoUI;
                paint=true;
                if (hit==index && n.Button()) Activate(index);
            }
            return true;
        }
        if (Active(focus) && nodes[focus].edit && Edit(nodes[focus],event)) return true;
        auto key=event.key;
        if (type==Type::KeyDown && (key==Key::Tab || key==Key::Left || key==Key::Up ||
            key==Key::Right || key==Key::Down))
        {
            if (Active(focus) && nodes[focus].kind==Kind::Slider && key!=Key::Tab)
            {
                auto& n=nodes[focus];
                float step=(n.maximum-n.minimum)*.01f;
                n.value=std::clamp(n.value+(key==Key::Left || key==Key::Down ? -step : step),n.minimum,n.maximum);
                paint=true;
                return true;
            }
            bool back=key==Key::Tab ? event.shift : key==Key::Left || key==Key::Up;
            const auto count=navigation.size();
            auto current=std::find(navigation.begin(),navigation.end(),focus);
            size_t pos=current==navigation.end() ? (back ? 0 : count) : current-navigation.begin();
            for (size_t i=0;i<count;++i)
            {
                pos=back ? (pos+count-1)%count : (pos>=count ? 0 : (pos+1)%count);
                auto index=navigation[pos];
                if (!Active(index)) continue;
                ResetInput();
                focus=index;
                paint=true;
                return true;
            }
            return false;
        }
        if (!Active(focus)) return false;
        if (key==Key::Escape && type==Type::KeyDown) { ResetInput(); return true; }
        if (!nodes[focus].Button() || (key!=Key::Enter && key!=Key::Space)) return false;
        if (type==Type::KeyDown && held==Key::Unknown)
        {
            held=key;
            pressed=focus;
            paint=true;
            if (key==Key::Enter) Activate(focus);
        }
        else if (type==Type::KeyUp && held==key)
        {
            held=Key::Unknown;
            pressed=kNoUI;
            paint=true;
            if (key==Key::Space) Activate(focus);
        }
        return true;
    }
}
