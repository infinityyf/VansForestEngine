#pragma once

#include "../VansRenderTexturePreviewView.h"

#include <filesystem>
#include <memory>
#include <string>

namespace VansGraphics
{
class IVansRenderFrameTextureBinding;
class IVansVKPreviewTextureSink;
class VansRenderSystem;
class VansVKDevice;

class VansVKRenderTexturePreview final
{
public:
    struct Cache;
    struct Status
    {
        std::string message = "pending";
        std::uint64_t frameSerial = 0;
    };

    VansVKRenderTexturePreview(VansVKDevice& device, VansRenderSystem& renderSystem,
        std::shared_ptr<IVansVKPreviewTextureSink> registry,
        std::filesystem::path shaderRoot, std::filesystem::path artifactRoot);
    ~VansVKRenderTexturePreview();

    std::shared_ptr<Cache> CreateCache() const;
    std::shared_ptr<IVansRenderFrameTextureBinding> CreateFrameBinding(
        std::shared_ptr<Cache> cache, const std::string& key, const VansRenderTexturePreviewViewSpec& view,
        std::uint64_t generation) const;
    Status ReadStatus(const Cache& cache) const;
    void RetireCache(std::shared_ptr<Cache> cache) const;

private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
