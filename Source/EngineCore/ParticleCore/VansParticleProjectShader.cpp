#include "VansParticleProjectShader.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include <cmath>
#include <limits>

namespace VansGraphics
{
bool VansParticleProjectShader::Pack(const Vans::VansSerializedValue& declarations,
    VansParticleShaderSlots& slots,std::string& error) const
{
    using Kind=Vans::VansSerializedValue::Kind;
    const auto fail=[&](const std::string& message){ error=message; return false; };
    if (declarations.kind!=Kind::Object || parameters.kind!=Kind::Object || declarations.objectFields.size()>4u*slots.size())
        return fail("Expected at most sixteen named components in four float4 slots.");
    for (const auto& [name,value] : parameters.objectFields)
        if (!Vans::FindObjectField(declarations,name)) return fail("Unknown material input "+name);
    unsigned used=0;
    VansParticleShaderSlots packed;
    packed.fill(glm::vec4(0));
    for (const auto& [name,decl] : declarations.objectFields)
    {
        const auto slot=Vans::ReadSerializedIntField(decl,"slot",-1);
        if (slot<0 || slot>=int64_t(slots.size())) return fail("Invalid slot for "+name);
        const auto* offset=Vans::FindObjectField(decl,"component");
        if (offset && offset->kind!=Kind::Int) return fail("Expected integer component for "+name);
        const auto component=offset ? offset->intValue : 0;
        const auto type=Vans::ReadSerializedStringField(decl,"type");
        const auto width=type=="float" ? 1 : type=="vec2" ? 2 :
            (type=="color" || type=="vec3") ? 3 : type=="vec4" ? 4 : 0;
        const auto* value=Vans::FindObjectField(parameters,name);
        if (!value) value=Vans::FindObjectField(decl,"value");
        if (!width || !value || (width>1 && (value->kind!=Kind::Array || value->arrayItems.size()!=size_t(width))))
            return fail("Shader input "+name+" requires "+type);
        if (component<0 || component>4-width) return fail("Shader input crosses a slot boundary: "+name);
        // No component means the entire original float4 is reserved.
        const unsigned laneMask=offset ? ((1u<<width)-1u)<<component : 15u;
        const unsigned mask=laneMask<<(4*slot);
        if (used&mask) return fail("Overlapping shader input "+name);
        used|=mask;
        const auto* lower=Vans::FindObjectField(decl,"min");
        const auto* upper=Vans::FindObjectField(decl,"max");
        const auto numeric=[](const auto& v){ return (v.kind==Kind::Float || v.kind==Kind::Int) &&
            std::isfinite(Vans::ReadSerializedNumber(v)); };
        if ((lower && !numeric(*lower)) || (upper && !numeric(*upper))) return fail("Invalid limits for "+name);
        for (int i=0;i<width;++i)
        {
            const auto& lane=width==1 ? *value : value->arrayItems[i];
            if (!numeric(lane)) return fail("Expected numeric "+name);
            const auto v=Vans::ReadSerializedNumber(lane);
            if (std::abs(v)>std::numeric_limits<float>::max() || (lower && v<Vans::ReadSerializedNumber(*lower)) ||
                (upper && v>Vans::ReadSerializedNumber(*upper))) return fail("Shader input out of range: "+name);
            packed[size_t(slot)][int(component)+i]=static_cast<float>(v);
        }
    }
    slots=packed;
    error.clear();
    return true;
}
}
