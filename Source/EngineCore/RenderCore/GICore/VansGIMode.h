#pragma once

#include <string_view>

namespace VansGraphics
{
    // 同一 GI 配置 owner 选择初始化路径；省略字段保持既有项目行为。
    enum class VansGIMode { ClipmapDDGI, FixedWorldDDGI };

    inline constexpr const char* VansGIModeName(VansGIMode mode)
    {
        return mode == VansGIMode::FixedWorldDDGI ? "fixedWorldDDGI" : "clipmapDDGI";
    }

    inline bool VansParseGIMode(std::string_view value, VansGIMode& mode)
    {
        if (value == "clipmapDDGI") mode = VansGIMode::ClipmapDDGI;
        else if (value == "fixedWorldDDGI") mode = VansGIMode::FixedWorldDDGI;
        else return false;
        return true;
    }
}
