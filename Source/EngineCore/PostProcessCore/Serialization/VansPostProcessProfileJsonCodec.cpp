#include "VansPostProcessProfileJsonCodec.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include <limits>
#include <type_traits>

namespace VansGraphics
{
Vans::VansSerializedValue VansPostProcessProfileJsonCodec::Encode(const VansPostProcessProfile& profile)
{
    using Value=Vans::VansSerializedValue;
    Value root=Value::Object({});
    for(const auto& field:VansPostProcessFields())
    {
        auto* group=Vans::FindObjectField(root,field.section);
        if(!group)
        {
            root.objectFields.emplace_back(field.section,Value::Object({}));
            group=&root.objectFields.back().second;
        }
        group->objectFields.emplace_back(field.key,std::visit([](auto scalar)
        {
            using Type=decltype(scalar);
            if constexpr(std::is_same_v<Type,bool>) return Value::Bool(scalar);
            else if constexpr(std::is_same_v<Type,float>) return Value::Float(scalar);
            else return Value::Int(scalar);
        },field.Read(profile)));
    }
    return root;
}
bool VansPostProcessProfileJsonCodec::Decode(const Vans::VansSerializedValue& root,
    const std::filesystem::path& path,VansPostProcessProfile& profile,std::string& error)
{
    using Value=Vans::VansSerializedValue;
    error.clear();
    const auto fail=[&](const std::string& field,const char* reason)
    {error=path.string()+": postProcess/"+field+" "+reason;return false;};
    if(root.kind!=Value::Kind::Object)return fail("","must be an object");
    VansPostProcessProfile decoded;
    // 缺省值只来自 Profile；有值时严格采用唯一当前字段和类型。
    for(const auto& group:root.objectFields)
    {
        bool known=false;
        for(const auto& field:VansPostProcessFields())if(group.first==field.section){known=true;break;}
        if(!known)return fail(group.first,"is unknown");
        if(group.second.kind!=Value::Kind::Object)return fail(group.first,"must be an object");
        for(const auto& entry:group.second.objectFields)
        {
            const VansPostProcessField* definition=nullptr;
            for(const auto& field:VansPostProcessFields())
                if(group.first==field.section && entry.first==field.key){definition=&field;break;}
            const auto pointer=group.first+"/"+entry.first;
            if(!definition)return fail(pointer,"is unknown");
            const auto& input=entry.second;
            bool accepted=std::visit([&](auto member)
            {
                using Type=std::decay_t<decltype(decoded.*member)>;
                if constexpr(std::is_same_v<Type,bool>)
                {
                    if(input.kind!=Value::Kind::Bool)return false;
                    decoded.*member=input.boolValue;
                }
                else if constexpr(std::is_same_v<Type,float>)
                {
                    if(input.kind==Value::Kind::Float)decoded.*member=static_cast<float>(input.floatValue);
                    else if(input.kind==Value::Kind::Int)decoded.*member=static_cast<float>(input.intValue);
                    else return false;
                }
                else
                {
                    if(input.kind!=Value::Kind::Int || input.intValue<std::numeric_limits<int32_t>::min()
                        || input.intValue>std::numeric_limits<int32_t>::max())return false;
                    decoded.*member=static_cast<int32_t>(input.intValue);
                }
                return true;
            },definition->member);
            if(!accepted)return fail(pointer,"has an invalid type");
        }
    }
    if(!VansValidatePostProcessProfile(decoded,error))
    {error=path.string()+": postProcess/"+error;return false;}
    profile=std::move(decoded);
    return true;
}
}
