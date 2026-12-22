#include "VansRectLightRenderResources.h"

#include "../LTC/LTCData.h"
#include "../VulkanCore/VansTexture.h"
#include "VansLightFrameTypes.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace VansGraphics
{
    VansRectLightRenderResources::VansRectLightRenderResources() = default;
    VansRectLightRenderResources::~VansRectLightRenderResources() = default;

    void VansRectLightRenderResources::Initialize(VansVKCommandBuffer& maintenance)
    {
        const auto floatToHalf = [](float value) -> uint16_t
        {
            uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            const uint32_t sign = (bits >> 16) & 0x8000u;
            const int32_t exponent = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
            const uint32_t mantissa = bits & 0x7FFFFFu;
            if (exponent < -10)
                return static_cast<uint16_t>(sign);
            if (exponent <= 0)
            {
                const uint32_t shift = 14 - exponent;
                const uint32_t rounded = (mantissa | 0x800000u) + (1u << (shift - 1));
                return static_cast<uint16_t>(sign | (rounded >> shift));
            }
            if (exponent >= 31)
                return static_cast<uint16_t>(sign | 0x7C00u);

            // Rounding carry advances the encoded exponent, including overflow to infinity.
            const uint32_t rounded = (mantissa + 0x1000u) >> 13;
            return static_cast<uint16_t>(sign | ((static_cast<uint32_t>(exponent) << 10) + rounded));
        };

        constexpr int kSize = LTC::kLUTSize;
        constexpr size_t kCount = LTC::kLUTFloats;
        std::vector<uint16_t> half1(kCount), half2(kCount);
        for (size_t i = 0; i < kCount; ++i)
        {
            half1[i] = floatToHalf(LTC::kLTC1[i]);
            half2[i] = floatToHalf(LTC::kLTC2[i]);
        }

        m_LtcMatrix = std::make_unique<VansTexture>();
        m_LtcMatrix->LoadFromMemory(maintenance,
            half1.data(), half1.size() * sizeof(uint16_t),
            kSize, kSize, VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

        m_LtcAmplitude = std::make_unique<VansTexture>();
        m_LtcAmplitude->LoadFromMemory(maintenance,
            half2.data(), half2.size() * sizeof(uint16_t),
            kSize, kSize, VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

        m_EmissiveArray = std::make_unique<VansTexture>();
        m_EmissiveArray->InitTextureArray(maintenance,
            256, 256, VANS_MAX_RECT_EMISSION_TEXTURES, VK_FORMAT_R8G8B8A8_SRGB, /*generateMip=*/true,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        m_EmissiveArray->GetImage().SetAllocationDiagnosticName("Lighting/Rect/EmissionArray");
    }

    void VansRectLightRenderResources::ReleaseAtIdle()
    {
        m_EmissiveArray.reset();
        m_LtcAmplitude.reset();
        m_LtcMatrix.reset();
    }
}
