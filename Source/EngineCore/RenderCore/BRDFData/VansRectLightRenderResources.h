#pragma once

#include <memory>

namespace VansGraphics
{
    class VansTexture;
    class VansVKCommandBuffer;

    class VansRectLightRenderResources
    {
    public:
        VansRectLightRenderResources();
        ~VansRectLightRenderResources();

        void Initialize(VansVKCommandBuffer& maintenance);
        void ReleaseAtIdle();

        VansTexture* LtcMatrix() const { return m_LtcMatrix.get(); }
        VansTexture* LtcAmplitude() const { return m_LtcAmplitude.get(); }
        VansTexture* EmissiveArray() const { return m_EmissiveArray.get(); }

    private:
        std::unique_ptr<VansTexture> m_LtcMatrix;
        std::unique_ptr<VansTexture> m_LtcAmplitude;
        std::unique_ptr<VansTexture> m_EmissiveArray;
    };
}
