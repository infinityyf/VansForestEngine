#pragma once

#include "Serialization/VansSerializedValue.h"
#include "VansShaderProgramKind.h"

#include <map>
#include <optional>
#include <string_view>

namespace Vans
{
enum class VansShaderFieldType
{
    Bool, Int, Float, Enum, Vec2, Vec3, Vec4, Color, HDRColor, Texture2D, SkinProfile
};

struct VansShaderField
{
    std::string key, label, group, semantic;
    VansShaderFieldType type = VansShaderFieldType::Float;
    std::uint32_t line = 0;
    std::uint32_t width = 1;
    std::uint32_t arraySize = 0;
    // 数值以 32 位字寻址，纹理以独立索引寻址。两者都由声明顺序生成。
    std::uint32_t offset = 0, stride = 1;
    std::optional<double> minimum, maximum;
    std::vector<std::string> choices;
    std::string sampling, fallback;
    VansSerializedValue defaultValue;

    bool IsTexture() const { return type == VansShaderFieldType::Texture2D; }
    bool Validate(const VansSerializedValue& value, std::string& error) const;
    bool CanTransferTo(const VansShaderField& destination) const;
};

// 逻辑用途和光栅状态属于入口。文件路径只参与编译，不作为持久引用。
struct VansShaderProgram
{
    std::string usage;
    VansShaderProgramKind kind = VansShaderProgramKind::Graphics;
    std::uint32_t line = 0;
    std::map<std::string, std::string> stages;
    // 表面入口复用引擎拥有的阶段接口、附件和固定状态。
    std::string prototype;
    std::string instanceLayout;
    std::vector<std::string> outputs, blends;
    std::string cull = "back", frontFace = "counterClockwise";
    bool depthTest = true, depthWrite = true;
    std::uint32_t pushBytes = 0;
};

struct VansShaderAuthoringAsset
{
    std::string surface;
    std::vector<VansShaderField> fields;
    std::vector<VansShaderProgram> programs;
    // 目标档裁掉的作者字段仍可验证源资产，不进入有效值、脚本接口或 GPU 布局。
    std::vector<VansShaderField> inactiveFields;
    // 从可证明的字段和表达式推导。各消费端只检查自己实际需要的输入。
    bool standardCoverage = false;
    bool standardVoxelInputs = false;
    bool fixedSurface = false;
    bool hasCoverage = false;
    std::string body;
    std::uint32_t bodyLine = 0;
    std::uint32_t parameterWords = 0, textureCount = 0;
    // 共享索引分别来自基础行、辅助行、发丝行或独立绘制行。
    std::uint32_t FieldTableColumn() const;
    bool BuildFieldLayout(std::string& error);
    const VansShaderField* FindField(std::string_view key) const;
    const VansShaderProgram* FindProgram(std::string_view usage) const;
};

inline std::string ShaderProgramId(const std::string& guid, const std::string& usage)
{
    return guid + "/" + usage;
}

bool ParseShaderSource(std::string_view source, VansShaderAuthoringAsset& asset, std::string& error);
bool ReadShaderAuthoringAsset(const VansSerializedValue& root, VansShaderAuthoringAsset& asset, std::string& error);
}
