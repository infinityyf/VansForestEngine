#include "VansUITree.h"
#include <cctype>

namespace VansRuntime
{
    namespace
    {
        using Point=VansUIPoint;
        struct VansUISegment { Point a,b; };
        struct VansUIPathReader
        {
            std::string_view s;
            std::vector<VansUISegment> lines;
            Point current{},start{},control{};
            bool winding=false;

            void Space()
            {
                auto p=s.find_first_not_of(" \r\n\t,");
                s.remove_prefix(p==s.npos ? s.size() : p);
            }
            bool Scalar(float& value)
            {
                Space();
                if (s.empty()) return false;
                auto parsed=std::from_chars(s.data(),s.data()+s.size(),value);
                if (parsed.ec!=std::errc{} || !std::isfinite(value) || std::abs(value)>65536) return false;
                s.remove_prefix(parsed.ptr-s.data());
                return true;
            }
            void Line(Point p)
            {
                if (p.x!=current.x || p.y!=current.y) lines.push_back({current,p});
                current=p;
            }
            bool Parse()
            {
                char cmd=0,prev=0;
                Space();
                if (s.size()>=2 && s[0]=='F')
                {
                    if (s[1]!='0' && s[1]!='1') return false;
                    winding=s[1]=='1';
                    s.remove_prefix(2);
                }
                for (;;)
                {
                    Space();
                    if (s.empty()) break;
                    if (std::isalpha(static_cast<unsigned char>(s.front()))) { cmd=s.front(); s.remove_prefix(1); }
                    if (!cmd || lines.size()>131072) return false;
                    bool relative=cmd>='a';
                    char op=char(std::toupper(cmd));
                    Point base=current,p{},a{},b{};
                    auto point=[&](Point& v) {
                        if (!Scalar(v.x) || !Scalar(v.y)) return false;
                        if (relative) { v.x+=base.x; v.y+=base.y; }
                        return true;
                    };
                    if (!prev && op!='M') return false;
                    switch (op)
                    {
                    case 'M':
                        if (!point(current)) return false;
                        start=current;
                        cmd=relative?'l':'L';
                        break;
                    case 'L': if (!point(p)) return false; Line(p); break;
                    case 'H': if (!Scalar(p.x)) return false; Line({p.x+(relative?base.x:0),base.y}); break;
                    case 'V': if (!Scalar(p.y)) return false; Line({base.x,p.y+(relative?base.y:0)}); break;
                    case 'Z': Line(start); cmd=0; break;
                    case 'S': case 'C':
                    {
                        if (op=='C') { if (!point(a)) return false; }
                        else a=prev=='C'||prev=='S' ? Point{2*base.x-control.x,2*base.y-control.y} : base;
                        if (!point(b) || !point(p)) return false;
                        control=b;
                        float length=std::hypot(a.x-base.x,a.y-base.y)+std::hypot(b.x-a.x,b.y-a.y)+std::hypot(p.x-b.x,p.y-b.y);
                        int steps=std::clamp(int(std::ceil(std::sqrt(length*4))),2,128);
                        for (int k=1;k<=steps;++k)
                        {
                            float t=float(k)/steps,u=1-t;
                            auto bezier=[=](float v0,float v1,float v2,float v3){return u*u*u*v0+3*u*u*t*v1+3*u*t*t*v2+t*t*t*v3;};
                            Line({bezier(base.x,a.x,b.x,p.x),bezier(base.y,a.y,b.y,p.y)});
                        }
                        break;
                    }
                    default: return false;
                    }
                    if (std::abs(current.x)>65536 || std::abs(current.y)>65536) return false;
                    prev=op;
                }
                return !lines.empty();
            }
        };
    }

    // 矢量图标只在实例化时栅格化。扫描线计算奇偶/非零绕数，4 倍采样保留细线。
    bool BuildVansUIPath(VansUINode& node,std::string& error)
    {
        VansUIPathReader reader{node.path};
        if (!reader.Parse()) { error="Invalid path data"; return false; }
        auto& edges=reader.lines;
        float x0=65536,y0=65536,x1=-65536,y1=-65536;
        for (auto e:edges)
            for (auto p:{e.a,e.b})
            {
                x0=std::min(x0,p.x); y0=std::min(y0,p.y);
                x1=std::max(x1,p.x); y1=std::max(y1,p.y);
            }
        const float stroke=node.stroke ? node.thickness*.5f : 0;
        x0=std::floor(x0-stroke);
        y0=std::floor(y0-stroke);
        const float w=std::ceil(x1+stroke)-x0,h=std::ceil(y1+stroke)-y0;
        if (w<1 || h<1 || w>4096 || h>4096 || w*h>4194304) { error="Invalid path extent"; return false; }
        const int scale=w*h>262144 ? 1 : 4;
        int width=int(w)*scale,height=int(h)*scale;
        if (size_t(height)*edges.size()>64000000) { error="Path too complex"; return false; }
        auto tile=std::make_shared<VansUITexture>();
        tile->width=width;
        tile->height=height;
        tile->pixels.resize(size_t(width)*height);
        std::vector<std::pair<float,int>> hits;
        for (int y=0;y<height;++y)
        {
            float scan=y0+(y+.5f)/scale;
            hits.clear();
            for (auto e:edges)
            {
                if ((e.a.y>scan)==(e.b.y>scan)) continue;
                float x=e.a.x+(scan-e.a.y)*(e.b.x-e.a.x)/(e.b.y-e.a.y);
                hits.emplace_back(x,e.a.y<e.b.y ? 1 : -1);
            }
            std::sort(hits.begin(),hits.end());
            int winding=0,from=0;
            auto row=tile->pixels.data()+size_t(y)*width;
            for (auto [x,delta]:hits)
            {
                int to=std::clamp(int(std::ceil((x-x0)*scale-.5f)),0,width);
                if (reader.winding ? winding!=0 : (winding&1)!=0) std::fill(row+from,row+to,255);
                from=to;
                winding+=delta;
            }
        }
        if (stroke>0)
        {
            auto outline=std::make_shared<VansUITexture>();
            outline->width=width;
            outline->height=height;
            outline->pixels.resize(tile->pixels.size());
            size_t budget=64000000;
            for (auto [a,b]:edges)
            {
                int left=std::max(0,int((std::min(a.x,b.x)-stroke-x0)*scale));
                int right=std::min(width,int(std::ceil((std::max(a.x,b.x)+stroke-x0)*scale)));
                int top=std::max(0,int((std::min(a.y,b.y)-stroke-y0)*scale));
                int bottom=std::min(height,int(std::ceil((std::max(a.y,b.y)+stroke-y0)*scale)));
                size_t area=size_t(right-left)*(bottom-top);
                if (area>budget) { error="Path stroke too complex"; return false; }
                budget-=area;
                float dx=b.x-a.x, dy=b.y-a.y, d2=dx*dx+dy*dy;
                if (d2<=0) continue;
                for (int y=top;y<bottom;++y)
                    for (int x=left;x<right;++x)
                    {
                        float px=x0+(x+.5f)/scale-a.x, py=y0+(y+.5f)/scale-a.y;
                        float t=std::clamp((px*dx+py*dy)/d2,0.f,1.f);
                        if (std::hypot(px-t*dx,py-t*dy)<=stroke) outline->pixels[size_t(y)*width+x]=255;
                    }
            }
            node.outline=outline;
        }
        node.texture=tile;
        node.textureBox={x0,y0,w,h};
        node.path.clear();
        return true;
    }
}
