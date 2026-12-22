#pragma once
#include <cstdint>

namespace VansGraphics
{
    // normal、albedo/roughness、material、position/depth、motion、树内定向可见度。地形 CSM 高度差复用 material.r。
    inline constexpr std::uint32_t VansGBufferColorAttachmentCount=6;
}
