#pragma once
#include "../../ParticleCore/VansParticleAsset.h"
#include "../../ParticleCore/VansParticleProjectShader.h"
#include "../GeometryCore/VansGeometryKey.h"
#include <array>
#include <memory>
#include <vector>

namespace VansGraphics
{
class VansTexture;
struct VansParticleMeshBinding
{
    VansGeometryKey geometry;
    std::uint32_t stride=0;
    std::uint32_t vertices=0;
    float radius=0;
};
struct VansParticleTextureBindings
{
    std::array<VansTexture*, static_cast<std::size_t>(VansParticleTextureSlot::Count)> slots{};
    std::shared_ptr<const VansParticleShaderSlots> projectParameters;
    std::shared_ptr<const VansParticleMeshBinding> mesh;
    VansTexture* operator[](VansParticleTextureSlot slot) const { return slots[static_cast<std::size_t>(slot)]; }
};
// 主线程完成资产依赖解析；RT 只消费这份只读绑定，不访问源文件或组件。
struct VansParticleRenderAsset
{
    std::shared_ptr<const VansParticleAsset> definition;
    // First flat output per emitter, including disabled entries so that history keys stay stable.
    std::vector<std::uint32_t> firstOutput;
    std::vector<VansParticleTextureBindings> textures;
};
}
