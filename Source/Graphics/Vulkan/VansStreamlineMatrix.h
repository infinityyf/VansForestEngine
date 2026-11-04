#pragma once

#include <glm/glm.hpp>
#include <sl_consts.h>

namespace VansGraphics
{
    // GLM 使用列向量；SDK 的组合和相机辅助函数使用行向量，须转换为转置变换。
    // GLM 的一列直接成为 SDK 的一行，而不是只把同一数学矩阵重排为 row-major。
    inline sl::float4x4 ToStreamlineRowVectorMatrix(const glm::mat4& value)
    {
        sl::float4x4 result{};
        for (std::uint32_t row=0;row<4;++row)
            result[row]=sl::float4(value[row][0],value[row][1],value[row][2],value[row][3]);
        return result;
    }
}
