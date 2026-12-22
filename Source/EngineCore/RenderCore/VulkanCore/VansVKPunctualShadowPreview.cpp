#include "VansVKPunctualShadowPreview.h"
#include "../VansRenderDiagnostics.h"

#include "VansDescriptorSetLayouts.h"
#include "VansRenderPass.h"
#include "VansTexture.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include "../ShadowCore/VansPunctualShadowTypes.h"
#include "../VansShaderManager.h"
#include "../VansRenderRuntimeConfig.h"

#include <stdexcept>

namespace VansGraphics
{
    VansVKPunctualShadowPreview::VansVKPunctualShadowPreview() = default;
    VansVKPunctualShadowPreview::~VansVKPunctualShadowPreview() = default;

    void VansVKPunctualShadowPreview::Initialize(VansVKCommandBuffer& maintenance)
    {
        if (!VansGraphics::kRenderDiagnostics) return;
        constexpr int previewAtlasResolution = 512;
        m_Preview = std::make_unique<VansTexture>();
        m_Preview->InitTextureWithoutData(maintenance,
            previewAtlasResolution * static_cast<int>(VANS_PUNCTUAL_SHADOW_ATLAS_COUNT),
            previewAtlasResolution, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D,
            false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

        m_Preview->GetImage().SetAllocationDiagnosticName("Debug/PunctualShadowPreview");
        m_Shader = VansShaderManager::Get().FindComputeShader("PunctualShadowDebug");
        VansDescriptorSetLayoutFactory::CreateAndAllocate_PunctualShadowDebug(
            m_Layout, m_Sets, VansCommandRecordingConfig::MaximumFramesInFlight);
        if (m_Sets.size() != VansCommandRecordingConfig::MaximumFramesInFlight)
            throw std::runtime_error("Punctual shadow debug frame descriptor allocation failed");
    }

    void VansVKPunctualShadowPreview::ReleaseAtIdle()
    {
        if (m_Layout != VK_NULL_HANDLE)
        {
            auto* descriptors = VansVKDescriptorManager::GetInstance();
            descriptors->DestroyDescriptorSet(m_Sets);
            descriptors->ReleaseDescriptorSetLayout(m_Layout);
        }
        m_Preview.reset();
        m_Shader = nullptr;
    }

    bool VansVKPunctualShadowPreview::Record(
        VansVKCommandBuffer& commands, std::uint32_t slot, VansRenderPassManager& passes)
    {
        if (!m_Shader)
            return false;

        auto& image = m_Preview->GetImage();
        const VkDescriptorSet set = m_Sets[slot];
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        // Raw D32 sampling requires a non-comparison sampler.
        descriptors->WriteImageDescriptor(set, PUNCTUAL_SHADOW_DEBUG_BINDING_ATLAS,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            passes.GetPunctualShadowRawDescriptorInfos(passes.GetCascadeShadowSampler()));
        descriptors->WriteImageDescriptor(set, PUNCTUAL_SHADOW_DEBUG_BINDING_RESULT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->CommitDescriptorUpdates();

        commands.EnsureComputeShader(*m_Shader, {m_Layout});
        commands.DispatchCompute(*m_Shader,
            (static_cast<uint32_t>(m_Preview->GetWidth()) + 7u) / 8u,
            (static_cast<uint32_t>(m_Preview->GetHeight()) + 7u) / 8u, 1, {set});
        return true;
    }

    VansVKImage* VansVKPunctualShadowPreview::Output() const
    {
        return m_Preview ? &m_Preview->GetImage() : nullptr;
    }
}
