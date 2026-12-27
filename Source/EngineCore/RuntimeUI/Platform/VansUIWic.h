#pragma once
#include "../Public/VansUIDrawFrame.h"

namespace VansRuntime
{
    VansUITexturePtr DecodeVansUIImage(const void* data, size_t size, uint32_t targetWidth = 0, uint32_t targetHeight = 0);
}
