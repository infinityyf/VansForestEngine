#pragma once

#include "../../AssetCore/Serialization/VansSerializedValue.h"
#include <memory>
#include <string>
#include <vector>

namespace VansGraphics
{
// 在资产编译边界内解析连线。运行时只消费专门化后的发射器定义。
class VansParticleGraphProgram
{
public:
    using Value = Vans::VansSerializedValue;
    static Value Catalog();
    static std::shared_ptr<const VansParticleGraphProgram> Compile(
        const Value& graph, Value& definition);
    void RestoreSource(Value& definition) const;
    size_t ExpressionCount() const { return m_ExpressionCount; }
    size_t BindingCount() const { return m_Inputs.size(); }
private:
    struct Input
    {
        uint32_t node;
        std::string field;
        Value authored;
    };
    Value m_Source;
    std::vector<Input> m_Inputs;
    size_t m_ExpressionCount = 0;
};
}
