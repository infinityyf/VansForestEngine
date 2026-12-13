#include "VansScenePostProcessComponentConfig.h"
#include "../AssetCore/VansAssetReference.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Vans
{
bool VansReadPostProcessVolumeData(const VansSerializedValue& data,
    VansScenePostProcessVolumeConfig& result,std::string& error)
{
    using V=VansSerializedValue;
    if(data.kind!=V::Kind::Object){error="PostProcessVolume data must be an object";return false;}
    VansScenePostProcessVolumeConfig c;
    std::vector<std::string> fields;
    for(const auto& item:data.objectFields)
    {
        const auto& key=item.first;const auto& v=item.second;
        if(key=="scope")
        {
            if(v.kind!=V::Kind::String || (v.stringValue!="Spatial" && v.stringValue!="Camera"))
            {error="PostProcessVolume.scope must be Spatial or Camera";return false;}
            c.cameraScope=v.stringValue=="Camera";
        }
        else if(key=="focusTarget")
        {
            const auto* identity=FindObjectField(v,"entityGuid");
            VansAssetGuid parsed;
            if(v.kind!=V::Kind::Object||v.objectFields.size()!=1||!identity||identity->kind!=V::Kind::String||
                (!identity->stringValue.empty()&&!VansAssetGuid::TryParse(identity->stringValue,parsed)))
            {error="PostProcessVolume.focusTarget must be an exact entityGuid reference";return false;}
            c.focusTargetEntityGuid=identity->stringValue;
        }
        else if(key=="profile")
        {
            if(!TryReadOptionalAssetGuidReference(v,c.profile))
            {error="PostProcessVolume.profile must be an exact GUID reference";return false;}
        }
        else if(key=="fields")
        {
            if(v.kind!=V::Kind::Array){error="PostProcessVolume.fields must be an array";return false;}
            for(const auto& field:v.arrayItems)
            {
                if(field.kind!=V::Kind::String){error="PostProcessVolume.fields must contain strings";return false;}
                fields.push_back(field.stringValue);
            }
        }
        else if(key=="shape")
        {
            if(v.kind!=V::Kind::String){error="PostProcessVolume.shape must be Box, Sphere or Unbound";return false;}
            if(v.stringValue=="Box")c.geometry.shape=VansGraphics::VansPostProcessVolumeShape::Box;
            else if(v.stringValue=="Sphere")c.geometry.shape=VansGraphics::VansPostProcessVolumeShape::Sphere;
            else if(v.stringValue=="Unbound")c.geometry.shape=VansGraphics::VansPostProcessVolumeShape::Unbound;
            else {error="Unknown PostProcessVolume.shape";return false;}
        }
        else if(key=="halfExtentsMeters")
        {
            if(v.kind!=V::Kind::Array || v.arrayItems.size()!=3)
            {error="PostProcessVolume.halfExtentsMeters must have three values";return false;}
            for(int i=0;i<3;++i)
            {
                const auto& x=v.arrayItems[i];
                if(x.kind!=V::Kind::Float && x.kind!=V::Kind::Int)
                {error="PostProcessVolume extents must be finite numbers";return false;}
                const auto n=ReadSerializedNumber(x);
                if(!std::isfinite(n)||n<=0||n>1000000)
                {error="PostProcessVolume extents must be positive and bounded";return false;}
                c.geometry.halfExtents[i]=static_cast<float>(n);
            }
        }
        else if(key=="priority")
        {
            if(v.kind!=V::Kind::Int || v.intValue<std::numeric_limits<std::int32_t>::min() ||
                v.intValue>std::numeric_limits<std::int32_t>::max())
            {error="PostProcessVolume.priority must be a 32-bit integer";return false;}
            c.priority=static_cast<std::int32_t>(v.intValue);
        }
        else if(key=="radiusMeters"||key=="blendDistanceMeters"||key=="weight")
        {
            if(v.kind!=V::Kind::Float && v.kind!=V::Kind::Int)
            {error="PostProcessVolume."+key+" must be a number";return false;}
            const double n=ReadSerializedNumber(v);
            if(!std::isfinite(n)||n<0||n>(key=="weight"?1.0:1000000.0)||(key=="radiusMeters"&&n==0))
            {error="PostProcessVolume."+key+" is outside its finite range";return false;}
            if(key=="radiusMeters")c.geometry.radius=static_cast<float>(n);
            else if(key=="blendDistanceMeters")c.geometry.blendDistance=static_cast<float>(n);
            else c.geometry.weight=static_cast<float>(n);
        }
        else {error="Unknown PostProcessVolume field: "+key;return false;}
    }
    if(!VansGraphics::VansCompilePostProcessFieldMask(fields,c.overrideFields,error))return false;
    if(!c.focusTargetEntityGuid.empty() && std::find(fields.begin(),fields.end(),"dof.focusDistance")==fields.end())
    {error="Tracking focus requires the dof.focusDistance override field";return false;}
    result=std::move(c);error.clear();return true;
}
VansSerializedValue VansDefaultPostProcessVolumeData()
{
    using V=VansSerializedValue;
    const VansScenePostProcessVolumeConfig c;
    return V::Object({{"profile",V::Object({{"guid",V::String("")}})},
        {"fields",V::Array({})},{"scope",V::String("Spatial")},{"shape",V::String("Box")},
        {"focusTarget",V::Object({{"entityGuid",V::String("")}})},
        {"halfExtentsMeters",V::Array({V::Float(c.geometry.halfExtents.x),V::Float(c.geometry.halfExtents.y),V::Float(c.geometry.halfExtents.z)})},
        {"radiusMeters",V::Float(c.geometry.radius)},{"blendDistanceMeters",V::Float(c.geometry.blendDistance)},
        {"weight",V::Float(c.geometry.weight)},{"priority",V::Int(c.priority)}});
}
}
