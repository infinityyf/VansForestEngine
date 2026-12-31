#pragma once
#include "../AssetCore/Serialization/VansSerializedValue.h"
#include <array>
#include <glm/glm.hpp>
#include <string>

namespace VansGraphics
{
// 16 字节几何头后有四个 float4 参数槽。捕获身份固定从第 80 字节开始。
using VansParticleShaderSlots=std::array<glm::vec4,4>;
struct VansParticleProjectShader
{
    std::string forwardGuid, captureGuid, pathTracingGuid;
    std::string detailGuid,maskGuid;
    Vans::VansSerializedValue parameters=Vans::VansSerializedValue::Object({});
    bool Pack(const Vans::VansSerializedValue& declarations, VansParticleShaderSlots& slots,
        std::string& error) const;
};
}
