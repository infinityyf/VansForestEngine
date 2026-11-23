#include "VansEditorIconPainter.h"
#include "VansEditorTheme.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace VansGraphics
{
namespace
{
struct Painter
{
    ImDrawList* draw;
    ImVec2 origin;
    float scale;
    ImVec2 P(float x, float y) const { return {origin.x + x * scale, origin.y + y * scale}; }
    ImU32 C(unsigned rgb, float alpha=1.0f) const { return ImGui::GetColorU32(VansEditorTheme::FromSRGB(rgb,alpha)); }
    void Line(float x,float y,float u,float v,unsigned color,float width=1.0f) const
    { draw->AddLine(P(x,y),P(u,v),C(color),std::max(1.0f,width*scale)); }
    void Rect(float x,float y,float u,float v,unsigned top,unsigned bottom) const
    { draw->AddRectFilledMultiColor(P(x,y),P(u,v),C(top),C(top),C(bottom),C(bottom)); }
    void Edge(float x,float y,float u,float v,unsigned color=0x171717) const
    { draw->AddRect(P(x,y),P(u,v),C(color),0,0,std::max(1.0f,scale)); }
    void Circle(float x,float y,float r,unsigned color) const
    { draw->AddCircleFilled(P(x,y),r*scale,C(color),20); }
    void Poly(std::initializer_list<ImVec2> points,unsigned color) const
    {
        for (auto p:points) draw->PathLineTo(P(p.x,p.y));
        draw->PathFillConvex(C(color));
    }
    void Paper(unsigned top=0xE9E5D6,unsigned bottom=0x9C9B92) const
    {
        Rect(5,3,19,22,top,bottom); Edge(5,3,19,22);
        Line(6,4,17,4,0xFFFFFF); Line(6,4,6,20,0xDDE3E7);
    }
};
}
void DrawEditorIcon(VansEditorIcon icon,ImVec2 origin,float size,ImDrawList* drawList)
{
    if(size<=0) return;
    Painter p{drawList ? drawList : ImGui::GetWindowDrawList(),{std::floor(origin.x),std::floor(origin.y)},size/24.0f};
    switch(icon)
    {
    case VansEditorIcon::Folder:
        p.Rect(2,5,10,10,0xF8D46B,0xAC822D); p.Edge(2,5,10,10);
        p.Rect(2,8,21,21,0xD4AC45,0x967124); p.Edge(2,8,21,21);
        p.Poly({{4,11},{23,11},{20,21},{2,21}},0xE6BC51);
        p.Line(4,11,22,11,0xFFF0A9); p.Line(2,21,20,21,0x6C5325);
        p.Line(4,12,2,20,0xF4D77D); break;
    case VansEditorIcon::SaveAll:
        p.Rect(5,1,23,20,0xA797CE,0x5B4C8C); p.Edge(5,1,23,20);
        [[fallthrough]];
    case VansEditorIcon::Save:
        p.Rect(2,3,20,22,0x8CAAD3,0x3E6294); p.Edge(2,3,20,22);
        p.Line(3,4,19,4,0xD1DDEE); p.Rect(6,4,16,10,0xEBECE6,0xC4C6C6);
        p.Rect(13,5,15,9,0x383F49,0x303640); p.Rect(5,13,17,21,0xF4F2E4,0xB2B8BB);
        p.Line(7,16,15,16,0x7E8791); p.Line(7,18,15,18,0x7E8791); break;
    case VansEditorIcon::Refresh:
    {
        // 刷新使用成对循环箭头，与撤销/重做的单向历史箭头区分。
        for (int half=0; half<2; ++half)
        {
            const float start=-2.7f+half*3.14159265f;
            for (int i=0; i<=18; ++i)
            {
                const float angle=start+2.25f*float(i)/18.0f;
                p.draw->PathLineTo(p.P(12+7.5f*std::cos(angle),12+7.5f*std::sin(angle)));
            }
            p.draw->PathStroke(p.C(half==0 ? 0xA6C4B3 : 0x739E8B),0,2.6f*p.scale);
        }
        p.Poly({{21,5},{21,12},{14,9}},0xC2DCC9);
        p.Poly({{3,19},{3,12},{10,15}},0xA6C9B3);
        break;
    }
    case VansEditorIcon::Undo: case VansEditorIcon::Redo:
    {
        const bool flip=icon==VansEditorIcon::Redo;
        const float sign=flip?-1.0f:1.0f;
        const auto arc=[&](float y, unsigned color, float width)
        {
            for(int i=0;i<=18;++i)
            {
                const float a=-2.5f+4.4f*float(i)/18.0f;
                p.draw->PathLineTo(p.P(12+sign*7*std::cos(a),y+7*std::sin(a)));
            }
            p.draw->PathStroke(p.C(color),0,width*p.scale);
        };
        arc(13,0x202020,5);arc(12,0xB9BEC4,3);
        p.Poly({{12+sign*-10,7},{12+sign*-2,4},{12+sign*-3,12}},0xD4D8DB);
        break;
    }
    case VansEditorIcon::Cube:
        p.Poly({{3,6},{12,2},{22,6},{12,10}},0xC6E5FB);
        p.Poly({{3,6},{12,10},{12,22},{3,17}},0x7CBEEB);
        p.Poly({{12,10},{22,6},{22,17},{12,22}},0x3F85B8);
        p.Line(3,6,12,2,0xE4F5FF); p.Line(12,2,22,6,0xE4F5FF);
        p.Line(12,10,12,22,0x143D5C); p.Line(3,17,12,22,0x173C53);
        p.Line(12,22,22,17,0x173C53); break;
    case VansEditorIcon::Sphere:
        p.Circle(12,13,10,0x151515); p.Circle(12,12,9.5f,0xD7DDE0);
        p.Circle(12,12.5f,8.4f,0x515F70);
        for(int i=0;i<8;++i)
        {
            const unsigned v=0x70+unsigned(i)*14;
            p.Circle(11.3f-i*.24f,11.7f-i*.34f,7.5f-i*.72f,(v<<16)|((v+7)<<8)|(v+15));
        }
        p.Circle(8.7f,8.5f,1.8f,0xECF4F8); break;
    case VansEditorIcon::Texture:
        p.Rect(2,4,22,21,0xB2CADA,0x526270); p.Edge(2,4,22,21);
        p.Rect(4,6,20,19,0x91C8EE,0xC9DFE6); p.Circle(16,9,2,0xFFE7A0);
        p.Poly({{4,19},{9,11},{15,19}},0x637F49); p.Poly({{10,19},{16,13},{20,18},{20,19}},0x3F633A); break;
    case VansEditorIcon::Terrain:
        p.Poly({{1,21},{9,4},{17,21}},0x335731); p.Poly({{9,4},{11,17},{17,21}},0x6F934A);
        p.Poly({{9,21},{17,9},{24,21}},0x7D9D54); p.Poly({{6,10},{9,4},{12,10}},0xD7E1C5);
        p.Line(2,22,23,22,0xA7B681); break;
    case VansEditorIcon::Plant:
        for(int i=0;i<5;++i)
        {
            const float x=4.0f+i*4;
            p.Line(12,22,x,4.0f+(i%2)*5,0x6E9E3C,1.6f);
            p.Poly({{x,6.0f+(i%2)*5},{x-3,3.0f+(i%2)*5},{x-1,12.0f+(i%2)*3}},0xA9C941);
        }
        p.Line(3,22,22,22,0x395024,2); break;
    case VansEditorIcon::Raise: case VansEditorIcon::Lower: case VansEditorIcon::Smooth:
    case VansEditorIcon::Flatten: case VansEditorIcon::Noise:
    {
        p.Poly({{1,21},{8,8},{14,14},{18,5},{23,21}},0x50663B);
        p.Poly({{1,21},{8,8},{11,13},{8,18}},0xA7BE80);
        p.Poly({{11,21},{18,5},{23,21}},0x7A9855);
        p.Line(1,22,23,22,0xD2D7B8);
        if(icon==VansEditorIcon::Raise || icon==VansEditorIcon::Lower) {
            const bool up=icon==VansEditorIcon::Raise;
            p.Line(12,3,12,15,0xF5DF9A,2);
            if(up) p.Poly({{12,1},{7,7},{17,7}},0xFFF1BB);
            else p.Poly({{12,17},{7,11},{17,11}},0xFFF1BB);
        } else if(icon==VansEditorIcon::Flatten) {
            p.Rect(4,8,21,11,0xD6DEA8,0x8A9861); p.Line(3,7,22,7,0xF1EDC9,2);
        } else if(icon==VansEditorIcon::Smooth) {
            p.draw->PathLineTo(p.P(2,10));
            p.draw->PathBezierCubicCurveTo(p.P(7,3),p.P(16,16),p.P(23,8),12);
            p.draw->PathStroke(p.C(0xE2E8C1),0,1.5f*p.scale);
        } else {
            for(int i=0;i<6;++i) p.Rect(3+i*3,5+(i%3)*3,5+i*3,7+(i%3)*3,0xD4C58D,0x8E7F50);
        }
        break;
    }
    case VansEditorIcon::Paint:
        p.Poly({{8,14},{18,2},{22,4},{12,18}},0xD2B677);
        p.Line(11,13,20,3,0xF2DBA0,2);
        p.Poly({{7,13},{12,17},{9,21},{2,23},{4,17}},0xE3E2D5);
        p.Line(3,22,7,19,0x838B7D,2); break;
    case VansEditorIcon::Erase:
        p.Poly({{2,16},{13,3},{22,10},{12,22},{6,22}},0xC48B7E);
        p.Poly({{2,16},{7,11},{16,17},{12,22},{6,22}},0xDADDD6);
        p.Line(6,22,22,22,0x858E8C); break;
    case VansEditorIcon::BrushSmoothCircle: case VansEditorIcon::BrushLinearCircle:
    case VansEditorIcon::BrushSphere: case VansEditorIcon::BrushTip:
    case VansEditorIcon::BrushSoftSquare: case VansEditorIcon::BrushRidge:
    case VansEditorIcon::BrushCrater: case VansEditorIcon::BrushRocky:
    {
        // 固定形状图标，非笔刷算法或当前参数的采样预览。
        p.Rect(0,0,24,24,0x121212,0x121212);
        for(int ring=32;ring>=1;--ring) {
            const float radius=10.0f*float(ring)/32;
            const float t=1.0f-float(ring-1)/32;
            float light=t;
            if(icon==VansEditorIcon::BrushSmoothCircle) light=t*t*(3-2*t);
            if(icon==VansEditorIcon::BrushSphere) light=std::sqrt(t);
            if(icon==VansEditorIcon::BrushTip) light=t*t*t;
            if(icon==VansEditorIcon::BrushCrater) light=1-std::abs(t-.4f)*1.65f;
            const unsigned c=static_cast<unsigned>(std::clamp(light,0.0f,1.0f)*220)+18;
            const unsigned gray=c*0x010101;
            if(icon==VansEditorIcon::BrushSoftSquare) p.Rect(12-radius,12-radius,12+radius,12+radius,gray,gray);
            else if(icon==VansEditorIcon::BrushRidge) p.Rect(12-radius*.35f,2,12+radius*.35f,22,gray,gray);
            else p.Circle(12,12,radius,gray);
        }
        if(icon==VansEditorIcon::BrushRocky) {
            p.Circle(8,7,3,0x888888);p.Circle(16,10,4,0xBBBBBB);p.Circle(10,17,4,0x686868);
            p.Circle(7,12,2,0xD7D7D7);p.Circle(16,17,2,0xE4E4E4);
        }
        break;
    }
    case VansEditorIcon::Light:
        p.Circle(12,9,7,0xA9872B); p.Circle(12,8.5f,5.8f,0xFFE07A);
        p.Circle(10,7,2.5f,0xFFF8C4); p.Rect(9,15,15,19,0xBCBCA8,0x6F7068);
        p.Rect(10,20,14,22,0xA5A79C,0x555D59);
        for(int i=0;i<8;++i) {float a=i*0.785398f;p.Line(12+9*std::cos(a),9+9*std::sin(a),12+11*std::cos(a),9+11*std::sin(a),0xE9C964);}
        break;
    case VansEditorIcon::Play:
        p.Poly({{5,2},{22,12},{5,23}},0x203915); p.Poly({{6,3},{20,12},{6,21}},0x67C72C);
        p.Poly({{6,3},{20,12},{6,12}},0x9AE744); p.Line(6,4,6,20,0xC6F68B); break;
    case VansEditorIcon::Pause:
        p.Rect(5,3,9,22,0xE5E7E8,0x8F969C); p.Edge(5,3,9,22);
        p.Rect(15,3,19,22,0xE5E7E8,0x8F969C); p.Edge(15,3,19,22); break;
    case VansEditorIcon::Stop:
        p.Rect(4,4,21,21,0xE6E8EA,0x8B939B); p.Edge(4,4,21,21);
        p.Line(5,5,20,5,0xFFFFFF); break;
    case VansEditorIcon::Move:
        p.Line(12,3,12,22,0x83C5F3,2); p.Line(2,12,22,12,0x83C5F3,2);
        p.Poly({{12,1},{8,6},{16,6}},0xC0E9FF);p.Poly({{12,24},{8,19},{16,19}},0x78A6CA);
        p.Poly({{0,12},{5,8},{5,16}},0xC0E9FF);p.Poly({{24,12},{19,8},{19,16}},0x78A6CA); break;
    case VansEditorIcon::Rotate:
        p.draw->PathArcTo(p.P(12,12),8*p.scale,-1.4f,3.5f,20);p.draw->PathStroke(p.C(0xDD7D32),0,3*p.scale);
        p.Poly({{2,9},{1,17},{9,14}},0xF1B467);p.Circle(12,12,2,0xFFE1A0); break;
    case VansEditorIcon::Scale:
        p.Rect(4,5,19,20,0x548342,0x324D2A);p.Edge(4,5,19,20,0x86B75D);
        p.Line(5,19,19,5,0xA8DB7A,2);p.Rect(2,18,7,23,0xAACF80,0x588636);p.Rect(17,2,22,7,0xBCE293,0x6D993D);break;
    case VansEditorIcon::Camera:
        p.Rect(3,7,22,21,0xD5D8D6,0x7A8387);p.Edge(3,7,22,21);p.Rect(6,4,12,8,0xC4C8C4,0x969D9D);
        p.Circle(13,14,6,0x283139);p.Circle(13,14,4,0x597D94);p.Circle(12,13,2,0xB6D9E9);p.Rect(18,9,20,11,0xF3EBD0,0xD1C9A9);break;
    case VansEditorIcon::FrameSelection:
        p.Line(3,9,3,3,0xD7DCE0,2); p.Line(3,3,9,3,0xD7DCE0,2);
        p.Line(15,3,21,3,0xD7DCE0,2); p.Line(21,3,21,9,0xD7DCE0,2);
        p.Line(3,15,3,21,0x9CAAB3,2); p.Line(3,21,9,21,0x9CAAB3,2);
        p.Line(15,21,21,21,0x9CAAB3,2); p.Line(21,21,21,15,0x9CAAB3,2);
        p.Circle(12,12,2,0x93C9F3);
        break;
    case VansEditorIcon::Audio:
        p.Rect(2,9,7,17,0xCFD4D6,0x69737A);p.Edge(2,9,7,17);
        p.Poly({{7,9},{13,4},{13,22},{7,17}},0xD2D8D9);p.Line(13,4,13,22,0x77848C);
        for(int i=0;i<2;++i){p.draw->PathArcTo(p.P(12,13),(6+i*4)*p.scale,-.9f,.9f,12);p.draw->PathStroke(p.C(0x9DCEDA),0,1.5f*p.scale);}break;
    case VansEditorIcon::Lock: case VansEditorIcon::Unlock:
        p.draw->PathArcTo(p.P(icon==VansEditorIcon::Lock?12:8,9),5*p.scale,3.14159f,6.28318f,14);
        p.draw->PathStroke(p.C(0xC8CECA),0,2*p.scale);
        p.Line(icon==VansEditorIcon::Lock?7:3,9,icon==VansEditorIcon::Lock?7:3,13,0xB7C0BF,2);
        p.Line(icon==VansEditorIcon::Lock?17:13,9,icon==VansEditorIcon::Lock?17:13,13,0xB7C0BF,2);
        p.Rect(5,12,20,23,0xD7CFAD,0x9A937B);p.Edge(5,12,20,23);p.Circle(12,16,2,0x454A46);
        p.Line(12,17,12,20,0x454A46,2);break;
    case VansEditorIcon::Bone:
        p.Line(6,18,18,6,0xDDE4E3,4);
        p.Circle(4,17,3,0xDDE4E3);p.Circle(7,20,3,0xB6C1C1);
        p.Circle(17,4,3,0xEEF1E9);p.Circle(20,7,3,0xC3CDCB);
        p.Line(8,16,16,8,0xFFFFFF);break;
    case VansEditorIcon::Socket:
        p.Circle(12,12,8,0xBAA15C);p.Circle(12,12,5,0x313A40);
        p.Line(1,12,8,12,0xE4CC89,2);p.Line(16,12,23,12,0xE4CC89,2);
        p.Line(12,1,12,8,0xE4CC89,2);p.Line(12,16,12,23,0xE4CC89,2);p.Circle(12,12,2,0xD9E3E6);break;
    case VansEditorIcon::Particle:
        p.Poly({{12,2},{15,12},{12,22},{9,12}},0xE8BB64);
        p.Poly({{2,12},{12,9},{22,12},{12,15}},0xE8BB64);
        p.Circle(12,12,3,0xFFF3CE);p.Circle(3,3,2,0xD57B42);p.Circle(21,3,1.5f,0xEED891);
        p.Circle(3,22,1.5f,0xEED891);break;
    case VansEditorIcon::Grid: case VansEditorIcon::Scene:
        p.Rect(3,3,22,22,0x969F9E,0x646E71);p.Rect(4,4,21,21,0x303B3C,0x172324);
        for(int i=0;i<4;++i){p.Line(5+i*5,4,5+i*5,21,0xB8C5C4);p.Line(4,5+i*5,21,5+i*5,0xB8C5C4);}
        if(icon==VansEditorIcon::Scene){p.Poly({{8,10},{13,7},{18,10},{13,13}},0xB5D2A0);p.Poly({{8,10},{13,13},{13,19},{8,16}},0x6E9D55);p.Poly({{13,13},{18,10},{18,16},{13,19}},0x3D6D3B);}break;
    case VansEditorIcon::Spline:
        p.draw->AddBezierCubic(p.P(3,21),p.P(14,22),p.P(7,3),p.P(21,3),p.C(0xA0D3EE),2*p.scale);
        p.Rect(1,19,6,24,0xE3EFF6,0x7A94A8);p.Rect(18,1,23,6,0xE3EFF6,0x7A94A8);break;
    case VansEditorIcon::Magnet:
        p.draw->PathArcTo(p.P(12,12),7*p.scale,3.14159f,6.28318f,18);p.draw->PathStroke(p.C(0xD65042),0,4*p.scale);
        p.Rect(3,12,7,21,0xE5DBD5,0x90999E);p.Rect(17,12,21,21,0xE5DBD5,0x90999E);break;
    case VansEditorIcon::Node:
        p.Line(6,8,18,16,0xCEBB78,2);p.Line(6,18,18,16,0xCEBB78,2);
        p.Rect(2,3,10,11,0xA4BCD1,0x5F7484);p.Edge(2,3,10,11);p.Rect(2,15,10,23,0xB4CFA3,0x668D5B);p.Edge(2,15,10,23);
        p.Rect(15,11,23,20,0xCBB384,0x8A7148);p.Edge(15,11,23,20);break;
    case VansEditorIcon::Timeline:
        p.Rect(2,3,22,22,0xB0A38F,0x777064);p.Rect(4,6,21,20,0x292929,0x191919);
        p.Rect(5,8,16,11,0xB89454,0x987C45);p.Rect(10,14,20,17,0x719CA7,0x477381);p.Line(8,3,8,22,0xE8D89B);break;
    case VansEditorIcon::Screen:
        p.Rect(2,3,23,19,0xBDC4CC,0x6F7A87);p.Edge(2,3,23,19);p.Rect(4,5,21,17,0x6C99B2,0x365B7C);
        p.Rect(6,7,12,15,0xDDE5DA,0x9EB7B3);p.Line(14,8,19,8,0xDBE4EA);p.Line(14,11,19,11,0xDBE4EA);p.Rect(9,20,17,22,0xB0B7BF,0x5E6671);break;
    case VansEditorIcon::Script:
        p.Paper();p.Line(10,7,7,11,0x435B77,1.5f);p.Line(7,11,10,15,0x435B77,1.5f);
        p.Line(14,7,17,11,0x435B77,1.5f);p.Line(17,11,14,15,0x435B77,1.5f);p.Line(13,6,11,17,0xA16543);break;
    case VansEditorIcon::Console:
        p.Rect(2,3,23,22,0xAAAEB1,0x656B70);p.Edge(2,3,23,22);p.Rect(4,6,21,20,0x202A25,0x101512);
        p.Line(6,9,10,12,0xBAD5AC,1.5f);p.Line(10,12,6,15,0xBAD5AC,1.5f);p.Line(12,16,18,16,0xD0D4D0);break;
    case VansEditorIcon::Profiler:
        p.Rect(2,3,22,22,0xA5AFB6,0x5E6B76);p.Rect(4,5,20,20,0x1D262C,0x11171C);
        p.Rect(6,13,9,18,0xB3D674,0x5E8644);p.Rect(11,9,14,18,0xB3D674,0x5E8644);p.Rect(16,6,19,18,0xE7C269,0xA48041);break;
    case VansEditorIcon::Settings:
        for(int i=0;i<8;++i){float a=i*.785398f;p.Line(12+6*std::cos(a),12+6*std::sin(a),12+10*std::cos(a),12+10*std::sin(a),0xBEC2C5,4);}
        p.Circle(12,12,7,0xA6AEB6);p.Circle(12,12,3.5f,0x394049);p.Circle(11,11,2,0x5E707E);break;
    case VansEditorIcon::Search:
        p.Line(15,15,22,22,0xCDD6DC,3);p.Circle(10,10,8,0xBDCED8);p.Circle(10,10,6,0x313E47);p.Line(6,7,10,5,0x81A2B8);break;
    case VansEditorIcon::Document:
        p.Paper();for(int i=0;i<4;++i)p.Line(8,8+i*3,16,8+i*3,0x687581);break;
    }
}
}
