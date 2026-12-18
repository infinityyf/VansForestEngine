#include "VansUITree.h"

namespace VansRuntime
{
    namespace
    {
        using Kind = VansUIKind;
        using Tracks = std::vector<VansUITrack>;
        float Auto(float v, float fallback) { return std::isnan(v) ? fallback : v; }
        float Size(float v) { return std::clamp(v,0.f,kUIUnlimited); }
        float Align(VansUIAlign a, float spare)
        {
            return a==VansUIAlign::Start ? 0.f : a==VansUIAlign::End ? spare : spare*.5f;
        }
        float Extent(float specified, float desired, float available, float lo, float hi, VansUIAlign align)
        {
            return std::clamp(Auto(specified,align==VansUIAlign::Stretch ? available : desired),lo,hi);
        }
        VansUITrack& Track(Tracks& t,int i) { return t[std::min(t.size()-1,size_t(i))]; }
        void Reset(Tracks& t) { for (auto& v:t) v.extent = Auto(v.size,0); }
        float TracksSize(Tracks& t, float available = kUIUnlimited)
        {
            float weight=0, fixed=0, offset=0;
            for (auto& v:t)
            {
                if (v.weight>0) weight+=v.weight;
                else fixed+=v.extent;
            }
            for (auto& v:t)
            {
                if (available<kUIUnlimited && v.weight>0)
                    v.extent=Size(available-fixed)*v.weight/weight;
                v.offset=offset;
                offset+=v.extent;
            }
            return offset;
        }
        float Limit(Tracks& t, int i, float available)
        {
            if (t.empty()) return available;
            auto& v = Track(t,i);
            if (!std::isnan(v.size)) return v.size;
            if (v.weight==0 || available>=kUIUnlimited) return kUIUnlimited;
            return v.extent;
        }
        void Grow(Tracks& t, int i, float desired)
        {
            if (!t.empty())
            {
                auto& v=Track(t,i);
                if (std::isnan(v.size)) v.extent=std::max(v.extent,desired);
            }
        }
        VansUIPoint Stretch(VansUIPoint desired,VansUIPoint available,VansUIStretch mode)
        {
            if (mode==VansUIStretch::None || desired.x<=0 || desired.y<=0) return {1,1};
            float x=available.x/desired.x, y=available.y/desired.y;
            if (available.x>=kUIUnlimited) x = available.y>=kUIUnlimited ? 1 : y;
            if (available.y>=kUIUnlimited) y = x;
            if (mode==VansUIStretch::Uniform) x=y=std::min(x,y);
            if (mode==VansUIStretch::UniformToFill) x=y=std::max(x,y);
            return {x,y};
        }
    }

    void VansUITree::Shape(VansUINode& n,float widthLimit,float scale)
    {
        if (!text) return;
        const bool constrained=n.font.wrap || (n.font.alignment!=0 && !n.Button());
        widthLimit = constrained ? std::max(1.f,widthLimit) : kUIUnlimited;
        scale = std::clamp(std::round(scale*8)/8,.25f,8.f);
        if (n.layout && n.textWidth==widthLimit && n.textScale==scale) return;
        ++stats.shaped;
        n.textWidth=widthLimit;
        n.textScale=scale;
        if (n.edit)
        {
            auto value = n.text;
            value.insert(n.edit->cursor,n.edit->composition);
            if (n.kind==Kind::PasswordBox)
            {
                std::string masked;
                auto& offsets = n.edit->offsets;
                offsets.clear();
                for (size_t i=0; i<value.size(); ++i)
                    if ((value[i]&0xc0)!=0x80) { offsets.push_back(i); masked += u8"•"; }
                offsets.push_back(value.size());
                value = std::move(masked);
            }
            n.layout=text->Shape(n.font,value,widthLimit,scale,true);
            if (n.layout && n.kind==Kind::PasswordBox)
            {
                auto layout=std::make_shared<VansUITextLayout>(*n.layout);
                auto& offsets=n.edit->offsets;
                for (auto& stop:layout->stops) stop.offset=offsets[std::min(stop.offset/3,offsets.size()-1)];
                n.layout=std::move(layout);
            }
        }
        else n.layout=text->Shape(n.font,n.text,widthLimit,scale,false);
    }

    void VansUITree::Measure(VansUIIndex i,VansUIPoint available)
    {
        auto& n=nodes[i];
        if (!n.dirty && n.constraint.x==available.x && n.constraint.y==available.y) return;
        ++stats.measured;
        n.constraint=available;
        n.dirty=false;
        n.desired={};
        if (n.visibility==VansUIVisibility::Collapsed) return;
        auto pad=n.Insets();
        float w=std::clamp(Auto(n.width,Size(available.x-n.margin.Width())),n.minWidth,n.maxWidth);
        float h=std::clamp(Auto(n.height,Size(available.y-n.margin.Height())),n.minHeight,n.maxHeight);
        VansUIPoint room{Size(w-pad.Width()),Size(h-pad.Height())}, content{};
        if (n.Text())
        {
            Shape(n,room.x,n.textScale>0 ? n.textScale : 1);
            if (n.layout) content=n.layout->size;
        }
        else if (n.kind==Kind::Image && n.texture)
        {
            content={float(n.texture->width),float(n.texture->height)};
            auto scale=Stretch(content,room,n.stretch);
            content={content.x*scale.x,content.y*scale.y};
        }
        else if (n.kind==Kind::Path) content={n.textureBox.x+n.textureBox.w,n.textureBox.y+n.textureBox.h};
        else if (n.kind==Kind::ProgressBar || n.kind==Kind::Slider) content={100,20};
        bool stack=n.kind==Kind::StackPanel, canvas=n.kind==Kind::Canvas, view=n.kind==Kind::Viewbox;
        Reset(n.rows);
        Reset(n.columns);
        TracksSize(n.columns,room.x);
        TracksSize(n.rows,room.y);
        const bool grid=!n.rows.empty() || !n.columns.empty();
        // 先测 Auto，再按剩余空间给星号列和行分配约束，避免把容器宽度当作文本宽度。
        for (int pass=0; pass<(grid?2:1); ++pass)
        {
            if (pass) { TracksSize(n.columns,room.x); TracksSize(n.rows,room.y); }
            for (auto j=i+1;j<n.end;j=nodes[j].end)
            {
                auto& c=nodes[j];
                if (!pass && grid && (n.columns.empty() || Track(n.columns,c.column).weight>0) &&
                    (n.rows.empty() || Track(n.rows,c.row).weight>0)) continue;
                VansUIPoint limit{Limit(n.columns,c.column,room.x),Limit(n.rows,c.row,room.y)};
                if (canvas || view || (stack && n.across)) limit.x=kUIUnlimited;
                if (canvas || view || (stack && !n.across) || n.kind==Kind::ScrollViewer) limit.y=kUIUnlimited;
                Measure(j,limit);
                if (canvas) continue;
                Grow(n.columns,c.column,c.desired.x);
                Grow(n.rows,c.row,c.desired.y);
                content.x = stack && n.across ? content.x+c.desired.x : std::max(content.x,c.desired.x);
                content.y = stack && !n.across ? content.y+c.desired.y : std::max(content.y,c.desired.y);
            }
        }
        if (!n.columns.empty()) content.x=TracksSize(n.columns);
        if (!n.rows.empty()) content.y=TracksSize(n.rows);
        if (view)
        {
            auto scale=Stretch(content,room,n.stretch);
            content={content.x*scale.x,content.y*scale.y};
        }
        if (n.kind==Kind::ScrollViewer)
        {
            n.overflow=Size(content.y-room.y);
            n.scroll=std::min(n.overflow,n.scroll);
            content.y=std::min(content.y,room.y);
        }
        n.desired={Size(std::clamp(Auto(n.width,content.x+pad.Width()),n.minWidth,n.maxWidth)+n.margin.Width()),
                   Size(std::clamp(Auto(n.height,content.y+pad.Height()),n.minHeight,n.maxHeight)+n.margin.Height())};
    }

    void VansUITree::Arrange(VansUIIndex i,VansUIRect slot,VansUITransform parent)
    {
        auto& n=nodes[i];
        if (n.visibility==VansUIVisibility::Collapsed) { n.box={}; return; }
        ++stats.arranged;
        const float aw=Size(slot.w-n.margin.Width()), ah=Size(slot.h-n.margin.Height());
        const float w=Extent(n.width,Size(n.desired.x-n.margin.Width()),aw,n.minWidth,n.maxWidth,n.horizontal);
        const float h=Extent(n.height,Size(n.desired.y-n.margin.Height()),ah,n.minHeight,n.maxHeight,n.vertical);
        const float x=slot.x+n.margin.left+Align(n.horizontal,aw-w);
        const float y=slot.y+n.margin.top+Align(n.vertical,ah-h);
        n.box={x,y,w,h};
        auto t=parent*VansUITransform::Move(x+n.dx,y+n.dy);
        if (n.angle!=0 || n.sx!=1 || n.sy!=1)
        {
            const float px=n.center.x+w*n.origin.x, py=n.center.y+h*n.origin.y;
            const float rad=n.angle*.01745329252f, cs=std::cos(rad), sn=std::sin(rad);
            t=t*VansUITransform::Move(px,py)*VansUITransform{cs*n.sx,sn*n.sx,-sn*n.sy,cs*n.sy,0,0}*
                VansUITransform::Move(-px,-py);
        }
        n.transform=t;
        auto pad=n.Insets();
        VansUIRect inner{pad.left,pad.top,Size(w-pad.Width()),Size(h-pad.Height())};
        if (n.Text()) Shape(n,inner.w,std::hypot(t.c,t.d));
        TracksSize(n.columns,inner.w);
        TracksSize(n.rows,inner.h);
        float offset=0;
        for (auto j=i+1;j<n.end;j=nodes[j].end)
        {
            auto& c=nodes[j];
            auto box=inner;
            auto matrix=t;
            if (n.kind==Kind::Canvas)
                box={Auto(c.left,0),Auto(c.top,0),c.desired.x,c.desired.y};
            else if (n.kind==Kind::StackPanel)
            {
                if (n.across) { box.x+=offset; box.w=c.desired.x; offset+=box.w; }
                else { box.y+=offset; box.h=c.desired.y; offset+=box.h; }
            }
            else if (n.kind==Kind::Viewbox)
            {
                auto scale=Stretch(c.desired,{inner.w,inner.h},n.stretch);
                matrix=t*VansUITransform::Move(inner.x+(inner.w-c.desired.x*scale.x)*.5f,
                                               inner.y+(inner.h-c.desired.y*scale.y)*.5f)*
                    VansUITransform::Scale(scale.x,scale.y);
                box={0,0,c.desired.x,c.desired.y};
            }
            else if (n.kind==Kind::ScrollViewer)
            {
                box.y-=n.scroll;
                box.h=std::max(box.h,c.desired.y);
            }
            else
            {
                if (!n.columns.empty()) { auto& col=Track(n.columns,c.column); box.x+=col.offset; box.w=col.extent; }
                if (!n.rows.empty()) { auto& row=Track(n.rows,c.row); box.y+=row.offset; box.h=row.extent; }
            }
            Arrange(j,box,matrix);
        }
    }

    void VansUITree::Layout()
    {
        Measure(0,{float(width),float(height)});
        Arrange(0,{0,0,float(width),float(height)},{});
        arrange=false;
        paint=true;
    }
}
