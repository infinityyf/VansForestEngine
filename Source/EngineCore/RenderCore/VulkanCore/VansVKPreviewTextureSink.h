#pragma once

#include "VansVKImage.h"

#include <cstdint>
#include <string>

namespace VansGraphics
{
// UI adapters register opaque handles. The backend owns the native image and retires it
// after the last overlay that can sample it.
class IVansVKPreviewTextureSink
{
public:
    virtual ~IVansVKPreviewTextureSink() = default;
    virtual std::uint64_t RegisterTexture(std::string owner, VansVKImage& image,
        VkSampler sampler, VkImageView imageView, VkImageLayout layout, void*& texture,
        std::uint32_t mipLevel = 0) = 0;
    virtual void ReleaseTextureNow(std::uint64_t& registration) = 0;
};
}
