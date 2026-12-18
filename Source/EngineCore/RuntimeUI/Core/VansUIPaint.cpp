#include "VansUITree.h"

namespace VansRuntime
{
    namespace
    {
        using Vertex=VansUIVertex;
        using Point=VansUIPoint;
        using Rect=VansUIRect;
        using Color=std::uint32_t;
        using Kind=VansUIKind;
        Color Mix(Color a,Color b,float t)
        {
            Color result=0;
            for (int shift=0;shift<32;shift+=8)
            {
                float ca=float((a>>shift)&255),cb=float((b>>shift)&255);
                result|=Color(ca+(cb-ca)*t+.5f)<<shift;
            }
            return result;
        }

        Color Gradient(const VansUIGradient& g,Point p,Rect box)
        {
            if (!g.absolute) { p.x=(p.x-box.x)/box.w; p.y=(p.y-box.y)/box.h; }
            float x=g.end.x-g.start.x, y=g.end.y-g.start.y;
            float t=((p.x-g.start.x)*x+(p.y-g.start.y)*y)/std::max(x*x+y*y,1e-8f);
            auto& stops=g.stops;
            if (t<=stops.front().first) return stops.front().second;
            for (size_t i=1;i<stops.size();++i)
                if (t<stops[i].first)
                    return Mix(stops[i-1].second,stops[i].second,(t-stops[i-1].first)/(stops[i].first-stops[i-1].first));
            return stops.back().second;
        }

        struct VansUIPainter
        {
            VansUITree& tree;
            VansUIDrawFrame& frame;
            std::vector<VansUIPlane>& planes;
            std::vector<Vertex>& polygon;
            std::vector<Vertex>& scratch;
            VansUITransform transform;
            float opacity=1;

            Vertex Make(float x,float y,float u,float v,Color argb) const
            {
                auto p=transform.Apply(x,y);
                Color rgba=(argb&0xff00)|((argb&255)<<16)|((argb>>16)&255)|(Color((argb>>24)*opacity+.5f)<<24);
                return {p.x,p.y,u,v,rgba};
            }

            void Clip(Rect box,bool ellipse)
            {
                const int count=ellipse ? 48 : 4;
                Point corners[]={{box.x,box.y},{box.x+box.w,box.y},{box.x+box.w,box.y+box.h},{box.x,box.y+box.h}};
                auto point=[&](int i) {
                    auto p=ellipse ? Point{box.x+box.w*(.5f+.5f*std::cos(i*6.2831853f/count)),
                                           box.y+box.h*(.5f+.5f*std::sin(i*6.2831853f/count))} : corners[i%4];
                    return transform.Apply(p.x,p.y);
                };
                auto a=point(0);
                float sign=transform.a*transform.d<transform.b*transform.c ? -1.f : 1.f;
                for (int i=1;i<=count;++i)
                {
                    auto b=point(i);
                    planes.push_back({(a.y-b.y)*sign,(b.x-a.x)*sign,(a.x*b.y-a.y*b.x)*sign});
                    a=b;
                }
            }
            void Emit(const VansUITexturePtr& texture={})
            {
                // 在主线程将凸裁剪区域应用到实际三角形，插值 UV 与颜色，命中共用同一局部空间。
                for (auto plane:planes)
                {
                    if (polygon.size()<3) return;
                    bool inside=false, outside=false;
                    for (auto& v : polygon)
                    {
                        if (plane.Distance(v)<0) outside=true;
                        else inside=true;
                        if (inside && outside) break;
                    }
                    if (!inside) return;
                    if (!outside) continue;
                    auto a=polygon.back();
                    float da=plane.Distance(a);
                    scratch.clear();
                    for (auto b:polygon)
                    {
                        float db=plane.Distance(b);
                        if ((da<0)!=(db<0))
                        {
                            float t=da/(da-db);
                            scratch.push_back({a.x+t*(b.x-a.x),a.y+t*(b.y-a.y),a.u+t*(b.u-a.u),a.v+t*(b.v-a.v),
                                               Mix(a.rgba,b.rgba,t)});
                        }
                        if (db>=0) scratch.push_back(b);
                        a=b;
                        da=db;
                    }
                    polygon.swap(scratch);
                }
                if (polygon.size()<3) return;
                auto first=std::uint32_t(frame.vertices.size());
                for (size_t j=2;j<polygon.size();++j)
                {
                    frame.vertices.push_back(polygon[0]);
                    frame.vertices.push_back(polygon[j-1]);
                    frame.vertices.push_back(polygon[j]);
                }
                if (frame.ranges.empty() || frame.ranges.back().texture!=texture)
                    frame.ranges.push_back({texture,first,0});
                frame.ranges.back().count+=std::uint32_t(frame.vertices.size())-first;
            }

            void Quad(Rect r,Color color,const VansUITexturePtr& texture={},const VansUIGradient* g=nullptr)
            {
                if ((!g && !(color>>24)) || r.w<=0 || r.h<=0) return;
                auto vertex=[&](float u,float v) {
                    float x=r.x+r.w*u,y=r.y+r.h*v;
                    return Make(x,y,u,v,g ? Gradient(*g,{x,y},r) : color);
                };
                polygon={vertex(0,0),vertex(1,0),vertex(1,1),vertex(0,1)};
                Emit(texture);
            }

            void Rounded(Rect r,VansUIEdges radii,Color color,bool ellipse=false)
            {
                if (r.w<=0 || r.h<=0 || !(color>>24)) return;
                float corners[]={radii.left,radii.top,radii.right,radii.bottom};
                if (!ellipse && !radii.Width() && !radii.Height()) { Quad(r,color); return; }
                polygon.clear();
                for (int i=0;i<4;++i)
                {
                    float radius=std::clamp(corners[i],0.f,.5f*std::min(r.w,r.h));
                    float rx=ellipse ? r.w*.5f : radius,ry=ellipse ? r.h*.5f : radius;
                    float cx=r.x+(i==1 || i==2 ? r.w-rx : rx),cy=r.y+(i>=2 ? r.h-ry : ry);
                    int steps=std::clamp(int(std::sqrt(std::max(rx,ry))*2),1,48);
                    for (int k=0;k<=steps;++k)
                    {
                        float angle=(i+2+float(k)/steps)*1.57079633f;
                        polygon.push_back(Make(cx+rx*std::cos(angle),cy+ry*std::sin(angle),0,0,color));
                    }
                }
                Emit();
            }

            // 轮廓只覆盖内外边界之间的区域，透明中心保留已绘制的图层。
            void Ring(Rect r,VansUIEdges radii,VansUIEdges edge,Color color,bool ellipse)
            {
                if (r.w<=edge.Width() || r.h<=edge.Height()) { Rounded(r,radii,color,ellipse); return; }
                Rect inner{edge.left,edge.top,r.w-edge.Width(),r.h-edge.Height()};
                float corners[]={radii.left,radii.top,radii.right,radii.bottom};
                Vertex firstOuter{},firstInner{},lastOuter{},lastInner{};
                auto segment=[&](Vertex outer,Vertex inside) {
                    polygon={lastOuter,outer,inside,lastInner};
                    Emit();
                    lastOuter=outer; lastInner=inside;
                };
                for (int i=0;i<4;++i)
                {
                    bool right=i==1 || i==2, bottom=i>=2;
                    float radius=std::clamp(corners[i],0.f,.5f*std::min(r.w,r.h));
                    float rx=ellipse ? r.w*.5f : radius,ry=ellipse ? r.h*.5f : radius;
                    float ix=ellipse ? inner.w*.5f : std::clamp(rx-(right ? edge.right : edge.left),0.f,.5f*inner.w);
                    float iy=ellipse ? inner.h*.5f : std::clamp(ry-(bottom ? edge.bottom : edge.top),0.f,.5f*inner.h);
                    int steps=std::clamp(int(std::sqrt(std::max(rx,ry))*2),1,48);
                    for (int j=0;j<=steps;++j)
                    {
                        float angle=(i+2+float(j)/steps)*1.57079633f;
                        auto sample=[&](Rect box,float x,float y) {
                            return Make(box.x+(right?box.w-x:x)+x*std::cos(angle),
                                        box.y+(bottom?box.h-y:y)+y*std::sin(angle),0,0,color);
                        };
                        auto a=sample(r,rx,ry),b=sample(inner,ix,iy);
                        if (!i && !j) { firstOuter=lastOuter=a; firstInner=lastInner=b; }
                        else segment(a,b);
                    }
                }
                segment(firstOuter,firstInner);
            }

            void Panel(const VansUINode& n,const VansUIBrushes& colors,Rect r)
            {
                if (n.kind==Kind::Path)
                {
                    Quad(n.textureBox,colors.background,n.texture,n.gradient.get());
                    if (n.outline) Quad(n.textureBox,n.stroke,n.outline);
                    return;
                }
                if (n.kind==Kind::Image && n.texture)
                {
                    auto& t=*n.texture;
                    if (n.stretch!=VansUIStretch::Fill)
                    {
                        float w=r.w/t.width,h=r.h/t.height;
                        float scale=n.stretch==VansUIStretch::Uniform ? std::min(w,h) :
                            n.stretch==VansUIStretch::UniformToFill ? std::max(w,h) : 1;
                        r.x+=(r.w-scale*t.width)*.5f;
                        r.y+=(r.h-scale*t.height)*.5f;
                        r.w=scale*t.width;
                        r.h=scale*t.height;
                    }
                    Quad(r,0xffffffff,n.texture);
                    return;
                }
                const bool ellipse=n.kind==Kind::Ellipse;
                auto edges=n.border;
                auto border=colors.border;
                if ((ellipse || n.kind==Kind::Rectangle) && n.stroke)
                {
                    edges={n.thickness,n.thickness,n.thickness,n.thickness};
                    border=n.stroke;
                }
                if ((edges.Width() || edges.Height()) && (border>>24))
                {
                    if (ellipse || n.corners.Width() || n.corners.Height()) Ring(r,n.corners,edges,border,ellipse);
                    else
                    {
                        Quad({0,0,r.w,edges.top},border);
                        Quad({0,r.h-edges.bottom,r.w,edges.bottom},border);
                        Quad({0,edges.top,edges.left,r.h-edges.Height()},border);
                        Quad({r.w-edges.right,edges.top,edges.right,r.h-edges.Height()},border);
                    }
                    r={edges.left,edges.top,r.w-edges.Width(),r.h-edges.Height()};
                }
                if (n.gradient) Quad(r,0,{},n.gradient.get());
                else Rounded(r,n.corners,colors.background,ellipse);
                if (n.kind==Kind::Slider || n.kind==Kind::ProgressBar)
                {
                    float f=(n.value-n.minimum)/(n.maximum-n.minimum);
                    Quad({r.x,r.y+r.h*.4f,r.w,r.h*.2f},0xff808080);
                    Quad({r.x,r.y+r.h*.4f,r.w*f,r.h*.2f},colors.foreground);
                    if (n.kind==Kind::Slider) Rounded({r.x+r.w*f-5,r.y,10,r.h},{},colors.foreground,true);
                }
            }

            void Text(VansUINode& n,Color foreground,bool focused)
            {
                auto& layout=*n.layout;
                auto pad=n.Insets();
                float x=pad.left,y=pad.top;
                if (n.Button())
                {
                    x+=(n.box.w-pad.Width()-layout.size.x)*.5f;
                    y+=(n.box.h-pad.Height()-layout.size.y)*.5f;
                    // 居中的行框常有小数像素。栅格与输出逐像素对应时对齐行原点，避免再次滤波字形。
                    if (transform.b==0 && transform.c==0 && transform.a==n.textScale &&
                        transform.d==n.textScale && n.textScale>0)
                    {
                        auto origin=transform.Apply(x,y);
                        x+=(std::round(origin.x)-origin.x)/n.textScale;
                        y+=(std::round(origin.y)-origin.y)/n.textScale;
                    }
                }
                if (n.edit && focused)
                {
                    auto& edit=*n.edit;
                    VansUITextLayout::VansUIStop caret{0,0,0,n.font.size};
                    size_t lo=std::min(edit.cursor,edit.anchor),hi=std::max(edit.cursor,edit.anchor);
                    for (auto& stop:layout.stops)
                        if (stop.offset<=edit.cursor+edit.composition.size()) caret=stop;
                    edit.offset=std::max(0.f,std::min(caret.x,std::max(edit.offset,caret.x-n.box.w+pad.Width()+2)));
                    x-=edit.offset;
                    if (lo==hi) Quad({x+caret.x,y+caret.y,1.5f,caret.height},foreground);
                    for (size_t i=1;i<layout.stops.size();++i)
                    {
                        auto a=layout.stops[i-1],b=layout.stops[i];
                        if (a.offset>=lo && a.offset<hi)
                            Quad({x+std::min(a.x,b.x),y+a.y,std::abs(a.x-b.x),a.height},0x803282de);
                        if (a.offset>=edit.cursor && a.offset<edit.cursor+edit.composition.size())
                            Quad({x+std::min(a.x,b.x),y+a.y+a.height-1,std::abs(a.x-b.x),1},foreground);
                    }
                }
                for (const auto& glyph:layout.glyphs)
                {
                    auto r=glyph.box;
                    r.x+=x;
                    r.y+=y;
                    Quad(r,foreground,glyph.mask);
                }
            }

            void Draw(VansUIIndex i)
            {
                auto& n=tree.nodes[i];
                if (n.visibility!=VansUIVisibility::Visible) return;
                const size_t saved=planes.size();
                auto colors=tree.Colors(i);
                float previous=opacity;
                opacity*=colors.opacity;
                transform=n.transform;
                Rect box{0,0,n.box.w,n.box.h};
                if (opacity>0)
                {
                    if (n.clip || (n.kind==Kind::Image && n.stretch==VansUIStretch::UniformToFill)) Clip(box,false);
                    if (n.ellipseClip) Clip(n.ellipse,true);
                    Panel(n,colors,box);
                    if (n.Text() && n.layout)
                    {
                        if (!n.clip && (n.layout->size.x>box.w || n.layout->size.y>box.h)) Clip(box,false);
                        Text(n,colors.foreground,i==tree.focus);
                    }
                    for (auto j=i+1;j<n.end;j=tree.nodes[j].end) Draw(j);
                }
                opacity=previous;
                planes.resize(saved);
            }
        };
    }

    void VansUITree::Paint()
    {
        std::shared_ptr<VansUIDrawFrame> result;
        for (auto& slot:framePool)
        {
            if (!slot) slot=std::make_shared<VansUIDrawFrame>();
            if (slot.use_count()==1) { result=slot; break; }
        }
        if (!result) result=std::make_shared<VansUIDrawFrame>();
        result->vertices.clear();
        result->ranges.clear();
        result->width=width;
        result->height=height;
        result->vertices.reserve(frame ? frame->vertices.size() : nodes.size()*12);
        result->ranges.reserve(frame ? frame->ranges.size() : nodes.size());
        clipPlanes.clear();
        VansUIPainter painter{*this,*result,clipPlanes,polygon,scratch};
        painter.Draw(0);
        frame=std::move(result);
        paint=false;
        ++stats.frames;
    }
}
