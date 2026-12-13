#include "VansPostProcessCompositor.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <type_traits>
#include <glm/gtc/matrix_inverse.hpp>

namespace VansGraphics
{
bool VansCompilePostProcessFieldMask(const std::vector<std::string>& keys,
    std::vector<std::size_t>& result,std::string& error)
{
    std::vector<std::size_t> next;
    const auto& fields=VansPostProcessFields();
    for(const auto& key:keys)
    {
        const auto field=std::find_if(fields.begin(),fields.end(),[&](const auto& f)
        {return key==std::string(f.section)+"."+f.key;});
        if(field==fields.end()){error="Unknown post-process override field: "+key;return false;}
        const auto index=static_cast<std::size_t>(field-fields.begin());
        if(std::find(next.begin(),next.end(),index)!=next.end())
        {error="Duplicate post-process override field: "+key;return false;}
        next.push_back(index);
    }
    std::sort(next.begin(),next.end());
    result=std::move(next);error.clear();return true;
}

VansPostProcessPatch VansFullPostProcessPatch(const VansPostProcessProfile& values)
{
    VansPostProcessPatch patch;patch.values=values;
    patch.fields.resize(VansPostProcessFields().size());
    std::iota(patch.fields.begin(),patch.fields.end(),std::size_t(0));return patch;
}

float VansPostProcessVolumeWeight(const VansPostProcessVolumeGeometry& volume,
    const glm::mat4& model,const glm::vec3& camera)
{
    if(!std::isfinite(volume.weight) || volume.weight<=0)return 0;
    if(volume.shape==VansPostProcessVolumeShape::Unbound)return std::clamp(volume.weight,0.0f,1.0f);
    float distance=0.0f;
    if(volume.shape==VansPostProcessVolumeShape::Sphere)
    {
        // A sphere stays spherical under nonuniform actor scale; its largest
        // axis sets its world radius. Blend distance is always in world metres.
        const float scale=std::max({glm::length(glm::vec3(model[0])),glm::length(glm::vec3(model[1])),glm::length(glm::vec3(model[2]))});
        if(!std::isfinite(scale)||scale<=0)return 0;
        distance=std::max(0.0f,glm::length(camera-glm::vec3(model[3]))-volume.radius*scale);
    }
    else
    {
    const float determinant=glm::determinant(model);
    if(!std::isfinite(determinant)||std::abs(determinant)<1e-8f)return 0;
    const glm::vec3 local=glm::vec3(glm::inverse(model)*glm::vec4(camera,1));
    const glm::vec3 closest=glm::clamp(local,-volume.halfExtents,volume.halfExtents);
    distance=glm::length(camera-glm::vec3(model*glm::vec4(closest,1)));
    }
    if(!std::isfinite(distance))return 0;
    const float blend=distance<=1e-5f?1.0f:volume.blendDistance>0?
        std::clamp(1.0f-distance/volume.blendDistance,0.0f,1.0f):0.0f;
    return blend*std::clamp(volume.weight,0.0f,1.0f);
}

VansPostProcessCompositor::Contribution* VansPostProcessCompositor::Find(
    const std::string& owner,std::uint64_t token,std::string& error)
{
    const auto found=std::find_if(m_Contributions.begin(),m_Contributions.end(),
        [&](const auto& c){return token!=0 && c.token==token && c.owner==owner;});
    if(found==m_Contributions.end()){error="Stale or foreign post-process contribution";return nullptr;}
    error.clear();return &*found;
}

bool VansPostProcessCompositor::Begin(const std::string& owner,std::int32_t priority,
    std::uint64_t& token,std::string& error)
{
    token=0;
    if(owner.empty() || m_Contributions.size()>=MaximumTransientContributions ||
        m_Serial==std::numeric_limits<std::uint64_t>::max() ||
        std::any_of(m_Contributions.begin(),m_Contributions.end(),[&](const auto& c){return c.owner==owner;}))
    {error="Post-process contribution owner or capacity unavailable";return false;}
    Contribution c;c.owner=owner;c.priority=priority;c.token=++m_Serial;
    token=c.token;m_Contributions.push_back(std::move(c));error.clear();return true;
}

bool VansPostProcessCompositor::Update(const std::string& owner,std::uint64_t token,
    VansPostProcessPatch patch,float weight,std::string& error)
{
    auto* c=Find(owner,token,error);if(!c)return false;
    if(!std::isfinite(weight)||weight<0||weight>1||!VansValidatePostProcessProfile(patch.values,error))
    {if(error.empty())error="Invalid post-process contribution weight";return false;}
    for(auto index:patch.fields)if(index>=VansPostProcessFields().size())
    {error="Invalid compiled post-process field";return false;}
    if(!std::is_sorted(patch.fields.begin(),patch.fields.end())||
        std::adjacent_find(patch.fields.begin(),patch.fields.end())!=patch.fields.end())
    {error="Compiled post-process fields must be ordered and unique";return false;}
    if(patch.focusTargetWorld)
        for(int i=0;i<3;++i)if(!std::isfinite((*patch.focusTargetWorld)[i]))
        {error="Invalid post-process focus target";return false;}
    c->patch=std::move(patch);c->weight=weight;c->fade=false;c->writeOrder=++m_WriteOrder;return true;
}

bool VansPostProcessCompositor::UpdateFade(const std::string& owner,std::uint64_t token,
    std::array<float,4> color,std::string& error)
{
    auto* c=Find(owner,token,error);if(!c)return false;
    for(float value:color)if(!std::isfinite(value)||value<0)
    {error="Invalid post-process fade color or opacity";return false;}
    if(color[3]>1){error="Invalid post-process fade opacity";return false;}
    c->fade=true;c->fadeColor=color;c->writeOrder=++m_WriteOrder;return true;
}

bool VansPostProcessCompositor::Release(const std::string& owner,std::uint64_t token,std::string& error)
{
    if(!Find(owner,token,error))return false;
    m_Contributions.erase(std::remove_if(m_Contributions.begin(),m_Contributions.end(),
        [&](const auto& c){return c.token==token;}),m_Contributions.end());return true;
}
void VansPostProcessCompositor::Clear(){m_Contributions.clear();}

bool VansPostProcessCompositor::Resolve(const VansPostProcessProfile& authoring,
    std::vector<VansPostProcessLayer>& layers,const glm::mat4& worldToView,
    VansPostProcessProfile& output,std::string& error) const
{
    for(const auto& c:m_Contributions)if(!c.fade)
        layers.push_back({&c.patch,c.weight,VansPostProcessLayerStage::Transient,c.priority,"",c.writeOrder});
    std::sort(layers.begin(),layers.end(),[](const auto& a,const auto& b)
    {if(a.stage!=b.stage)return a.stage<b.stage;if(a.priority!=b.priority)return a.priority<b.priority;
        if(a.writeOrder!=b.writeOrder)return a.writeOrder<b.writeOrder;return a.stableId<b.stableId;});
    auto result=authoring;
    const auto& fields=VansPostProcessFields();
    const auto sampleFloat=[&](const VansPostProcessPatch& patch,const VansPostProcessField& field,
        float VansPostProcessProfile::* member)
    {
        if(member==&VansPostProcessProfile::m_FocusDistance && patch.focusTargetWorld)
            return std::clamp(-(worldToView*glm::vec4(*patch.focusTargetWorld,1)).z,field.minimum,field.maximum);
        return patch.values.*member;
    };
    for(std::size_t layerIndex=0;layerIndex<layers.size();++layerIndex)
    {
        const auto& layer=layers[layerIndex];
        if(layer.stage==VansPostProcessLayerStage::Camera)
        {
            std::size_t end=layerIndex+1;
            while(end<layers.size() && layers[end].stage==VansPostProcessLayerStage::Camera && layers[end].priority==layer.priority)++end;
            for(std::size_t index=0;index<fields.size();++index)
                std::visit([&](auto member)
                {
                    using T=std::decay_t<decltype(result.*member)>;
                    float total=0,sum=0,best=0;T selected=result.*member;
                    for(std::size_t i=layerIndex;i<end;++i)
                    {
                        const auto& c=layers[i];
                        if(!c.patch||!std::isfinite(c.weight)||c.weight<=0||
                            !std::binary_search(c.patch->fields.begin(),c.patch->fields.end(),index))continue;
                        const float w=std::clamp(c.weight,0.0f,1.0f);total+=w;
                        if constexpr(std::is_same_v<T,float>)
                        {
                            sum+=sampleFloat(*c.patch,fields[index],member)*w;
                        }
                        else if(w>=best){best=w;selected=c.patch->values.*member;}
                    }
                    if constexpr(std::is_same_v<T,float>)result.*member=(result.*member)*std::max(1.0f-total,0.0f)+sum/std::max(total,1.0f);
                    else if(total>0 && best>=std::max(1.0f-total,0.0f))result.*member=selected;
                },fields[index].member);
            layerIndex=end-1;continue;
        }
        if(!layer.patch || !std::isfinite(layer.weight)||layer.weight<=0)continue;
        const float alpha=std::clamp(layer.weight,0.0f,1.0f);
        for(auto index:layer.patch->fields)
        {
            if(index>=fields.size())continue;
            const auto& f=fields[index];
            std::visit([&](auto member)
            {
                using T=std::decay_t<decltype(result.*member)>;
                if constexpr(std::is_same_v<T,float>)
                {
                    const float value=sampleFloat(*layer.patch,f,member);
                    result.*member+=(value-result.*member)*alpha;
                }
                else if(alpha>=0.5f)result.*member=layer.patch->values.*member;
            },f.member);
        }
    }
    const Contribution* fade=nullptr;
    for(const auto& c:m_Contributions)if(c.fade && (!fade||c.priority>fade->priority||
        (c.priority==fade->priority && c.writeOrder>fade->writeOrder)))fade=&c;
    if(fade)
    {
        result.m_TimelineFadeColorR=fade->fadeColor[0];result.m_TimelineFadeColorG=fade->fadeColor[1];
        result.m_TimelineFadeColorB=fade->fadeColor[2];result.m_TimelineFadeOpacity=fade->fadeColor[3];
    }
    if(!VansValidatePostProcessProfile(result,error))return false;
    output=std::move(result);error.clear();return true;
}
}
