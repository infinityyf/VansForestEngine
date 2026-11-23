#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace VansRuntime { class VansUIDocument; }

namespace VansGraphics
{
class IVansVKPreviewTextureSink;
class VansRenderSystem;

// The document tree is laid out by RuntimeUI on Main before Render is requested.
class VansVKUIDocumentPreview final
{
public:
    ~VansVKUIDocumentPreview();
    void* Texture() const;

    static std::shared_ptr<VansVKUIDocumentPreview> Render(VansRenderSystem& renderer,
        std::shared_ptr<IVansVKPreviewTextureSink> sink,
        std::shared_ptr<VansRuntime::VansUIDocument> document, std::string owner,
        std::uint32_t width, std::uint32_t height, std::string& error);
    static void ShutdownDocumentRenderer(VansRenderSystem& renderer,
        const std::shared_ptr<VansRuntime::VansUIDocument>& document);
    static void Retire(VansRenderSystem& renderer, std::shared_ptr<VansVKUIDocumentPreview> preview);

private:
    struct Resource;
    class RenderTransaction;
    explicit VansVKUIDocumentPreview(std::unique_ptr<Resource> resource);

    std::unique_ptr<Resource> m_Resource;
};
}
