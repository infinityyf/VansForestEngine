#include "VansParticleAuthoringControls.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "imgui.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace VansGraphics::InspectorControls
{
namespace
{
using namespace Vans;
using Value = VansSerializedValue;
using Color = std::array<float,4>;
float Number(const Value& item, const char* field, float fallback=0.f)
{
    const auto* value = FindObjectField(item,field);
    return value ? float(ReadSerializedNumber(*value,fallback)) : fallback;
}
float Time(const Value& key) { return Number(key,"t"); }
Color Components(const Value& key, bool gradient)
{
    Color result{1,1,1,1};
    if (!gradient) result[0]=Number(key,"value");
    else if (auto* rgba=FindObjectField(key,"color"); rgba && rgba->arrayItems.size()==4)
        for (int i=0;i<4;++i) result[i]=float(ReadSerializedNumber(rgba->arrayItems[i]));
    return result;
}
Value Key(float t, bool gradient, const Color& c)
{
    if (!gradient) return Value::Object({{"t",Value::Float(t)},{"value",Value::Float(c[0])}});
    return Value::Object({{"t",Value::Float(t)},{"color",Value::Array({
        Value::Float(c[0]),Value::Float(c[1]),Value::Float(c[2]),Value::Float(c[3])})}});
}
ImU32 Swatch(const Color& color)
{
    return ImGui::ColorConvertFloat4ToU32({color[0],color[1],color[2],color[3]});
}
}

bool ParticleCurveFieldVisible(const Value& curve, std::string_view field)
{
    const auto mode=ReadSerializedStringField(curve,"mode");
    if (field=="keys") return mode=="Curve";
    if (field=="minKeys" || field=="maxKeys") return mode=="RandomBetweenCurves";
    if (field=="value") return mode=="Constant";
    if (field=="min" || field=="max") return mode=="RandomBetween";
    if (field=="randomDistribution" || field=="randomBias")
        return (mode=="RandomBetween" || mode=="RandomBetweenCurves") &&
            (field!="randomBias" || ReadSerializedStringField(curve,"randomDistribution")!="Uniform");
    return true;
}

void SeedParticleCurve(Value& curve)
{
    for (auto name : {"keys","minKeys","maxKeys"})
    {
        auto* track=FindObjectField(curve,name);
        if (!track || !track->arrayItems.empty() || !ParticleCurveFieldVisible(curve,name)) continue;
        const std::string_view key=name;
        const float v=Number(curve,key=="keys" ? "value" : key=="minKeys" ? "min" : "max",1);
        *track=Value::Array({Key(0,false,{v}),Key(1,false,{v})});
    }
}

int InsertParticleKey(Value& track, bool gradient, float time, float limit)
{
    if (!std::isfinite(time) || time<0 || time>limit) return -1;
    auto& keys=track.arrayItems;
    const auto at=std::lower_bound(keys.begin(),keys.end(),time,[](const Value& k,float t){return Time(k)<t;});
    const int index=int(at-keys.begin());
    if ((at!=keys.end() && Time(*at)-time<1e-6f) ||
        (at!=keys.begin() && time-Time(at[-1])<1e-6f)) return -1;
    Color value{1,1,1,1};
    if (!keys.empty())
    {
        value=Components(at==keys.begin() ? *at : at[-1],gradient);
        if (at!=keys.begin() && at!=keys.end())
        {
            const auto next=Components(*at,gradient);
            const auto mix=(time-Time(at[-1]))/(Time(*at)-Time(at[-1]));
            for (int i=0;i<4;++i) value[i]+=(next[i]-value[i])*mix;
        }
    }
    keys.insert(at,Key(time,gradient,value));
    return index;
}

bool DrawParticleTrack(Value& track, bool gradient, float limit, bool signedValue)
{
    auto& keys=track.arrayItems;
    auto* storage=ImGui::GetStateStorage();
    const auto selection=ImGui::GetID("##activeKey");
    int selected=std::clamp(storage->GetInt(selection),0,std::max(0,int(keys.size())-1));
    const float unit=ImGui::GetFontSize();
    const ImVec2 origin=ImGui::GetCursorScreenPos();
    const float width=std::max(unit*3,ImGui::GetContentRegionAvail().x)-unit;
    const float height=unit*(gradient ? 2.2f : 5.0f);
    const float x=origin.x+unit*.5f, y=origin.y+unit*.5f;
    ImGui::InvisibleButton("##track",{width+unit,height+unit});
    const bool down=ImGui::IsItemActive();
    const bool hovered=ImGui::IsItemHovered();
    const ImVec2 mouse=ImGui::GetMousePos();
    float end=limit>1 ? std::min(limit,keys.empty() ? 1.f : std::max(1.f,Time(keys.back())*1.15f)) : limit;
    float low=0,high=1;
    if (!gradient)
        for (const auto& key:keys)
        {
            const float v=Number(key,"value");
            low=std::min(low,v*1.15f);
            high=std::max(high,v*1.15f);
        }
    // Keep the transform fixed while dragging an extremum.
    const auto lock=[&](const char* id,float v){
        const auto tag=ImGui::GetID(id);
        if (!down || ImGui::IsItemActivated()) storage->SetFloat(tag,v);
        return storage->GetFloat(tag,v);
    };
    end=lock("##end",end); low=lock("##low",low); high=lock("##high",high);
    const auto pos=[&](const Value& k){
        return ImVec2(x+width*Time(k)/end,y+height*(gradient ? 1.f : (high-Number(k,"value"))/(high-low)));};
    auto* d=ImGui::GetWindowDrawList();
    d->AddRectFilled({x,y},{x+width,y+height},ImGui::GetColorU32(ImGuiCol_FrameBg),3);
    if (gradient)
    {
        const float cell=height/4;
        for (int row=0;row<4;++row)
            for (int col=row%2;col*cell<width;col+=2)
                d->AddRectFilled({x+col*cell,y+row*cell},{x+std::min(width,(col+1)*cell),y+(row+1)*cell},IM_COL32(95,98,104,255));
    }
    else for (int i=1;i<4;++i)
        d->AddLine({x,y+height*i/4},{x+width,y+height*i/4},ImGui::GetColorU32(ImGuiCol_Border));
    int hit=-1;
    float distance=unit*unit*.36f;
    for (int i=0;i<=int(keys.size()) && !keys.empty();++i)
    {
        const auto& a=keys[std::max(0,i-1)];
        const auto& b=keys[std::min(int(keys.size())-1,i)];
        auto p=pos(a),q=pos(b);
        if (!i) p.x=x;
        if (i==int(keys.size())) q.x=x+width;
        if (gradient)
        {
            auto l=Swatch(Components(a,true)),r=Swatch(Components(b,true));
            d->AddRectFilledMultiColor({p.x,y},{q.x,y+height},l,r,r,l);
        }
        else d->AddLine(p,q,IM_COL32(91,203,226,255),2);
        if (i==int(keys.size())) break;
        const auto dx=q.x-mouse.x,dy=q.y-mouse.y;
        const float ds=dx*dx+dy*dy;
        if (ds<=distance) {hit=i;distance=ds;}
    }
    const float cursor=std::clamp((mouse.x-x)/width,0.f,1.f)*end;
    if (hovered) ImGui::SetTooltip(u8"t = %.4g%s  双击插入，拖动调整",cursor,limit>1 ? " s" : "");
    if (ImGui::IsItemActivated()) storage->SetInt(ImGui::GetID("##drag"),hit);
    if (down && hit>=0 && ImGui::IsItemActivated()) storage->SetInt(selection,selected=hit);
    if (hovered && hit<0 && ImGui::IsMouseDoubleClicked(0))
    {
        const int index=InsertParticleKey(track,gradient,cursor,limit);
        if (index>=0) {storage->SetInt(selection,index);return true;}
    }
    for (int i=0;i<int(keys.size());++i)
    {
        auto p=pos(keys[i]);
        d->AddCircleFilled(p,unit*.34f,IM_COL32(20,26,36,255));
        d->AddCircleFilled(p,unit*.24f,i==selected ? IM_COL32(255,190,72,255) : IM_COL32_WHITE);
    }
    if (keys.empty())
        return ImGui::SmallButton(u8"添加首个关键帧") && InsertParticleKey(track,gradient,0,limit)>=0;
    const float left=selected ? std::nextafter(Time(keys[selected-1]),limit) : 0;
    const float right=selected+1<int(keys.size()) ? std::nextafter(Time(keys[selected+1]),0.f) : limit;
    float t=Time(keys[selected]);
    Color c=Components(keys[selected],gradient);
    bool changed=false;
    if (down && storage->GetInt(ImGui::GetID("##drag"),-1)==selected && ImGui::IsMouseDragging(0))
    {
        t=cursor;
        if (!gradient) c[0]=high-(mouse.y-y)/height*(high-low);
        changed=true;
    }
    ImGui::SetNextItemWidth(-unit*3);
    changed|=ImGui::DragFloat(limit>1 ? "s" : "t",&t,.001f,0,limit,"%.5g");
    ImGui::SetNextItemWidth(-unit*3);
    if (gradient) changed|=ImGui::ColorEdit4(u8"颜色",c.data(),ImGuiColorEditFlags_Float|ImGuiColorEditFlags_HDR);
    else changed|=ImGui::DragFloat(u8"数值",&c[0],.01f);
    if (changed && left<=right && std::isfinite(t))
    {
        if (!signedValue) for (auto& v:c) v=std::max(v,0.f);
        c[3]=std::clamp(c[3],0.f,1.f);
        keys[selected]=Key(std::clamp(t,left,right),gradient,c);
    }
    ImGui::BeginDisabled(keys.size()<=1);
    if (ImGui::SmallButton(u8"删除此点") && keys.size()>1)
    {
        keys.erase(keys.begin()+selected);
        changed=true;
    }
    ImGui::EndDisabled();
    return changed;
}
}
