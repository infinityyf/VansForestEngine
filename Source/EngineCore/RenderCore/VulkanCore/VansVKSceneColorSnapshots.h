#pragma once

#include <vulkan/vulkan.h>
#include <array>

namespace VansGraphics
{
    class VansVKCommandBuffer;
    class VansVKImage;
    struct VansFrameSubmitNode;

    enum class VansSceneColorSnapshotStage
    {
        BeforeIndependentSurface,
        RawSurfaceRadiance,
        ViewBackground,
        Count
    };

    class VansVKSceneColorSnapshots
    {
    public:
        void BeginFrame();
        void RecordRaw(VansVKImage& raw, VansVKCommandBuffer& command)
        { Record(VansSceneColorSnapshotStage::RawSurfaceRadiance, raw, raw, command); }
        void Record(VansSceneColorSnapshotStage stage, VansVKImage& source, VansVKImage& target,
            VansVKCommandBuffer& command);
        void AppendRawSurfaceUse(VansFrameSubmitNode& node) const;
        void AppendViewBackgroundUse(VansFrameSubmitNode& node) const;

    private:
        struct Publication
        {
            VkImage source = VK_NULL_HANDLE;
            VkImage target = VK_NULL_HANDLE;
        };
        std::array<Publication, static_cast<std::size_t>(VansSceneColorSnapshotStage::Count)> m_Publications{};
    };
}
