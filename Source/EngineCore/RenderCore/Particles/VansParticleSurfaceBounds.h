#pragma once
#include "../../ParticleCore/VansParticleInstanceData.h"
#include "../../ParticleCore/VansParticleEmitter.h"
#include "../VansRenderBounds.h"

namespace VansGraphics
{
    // 在当前视图投影速度或光束轴，只修改本视图待上传的副本。
    bool VansProjectParticleAxis(const VansParticleRendererConfig& config, const glm::mat4& view,
        const glm::vec3& axis, VansParticleInstanceData& instance);

    // Reads the exact immutable instance bytes uploaded by RenderSystem. No
    // simulation, rendering, sorting or shader parameters are changed.
    VansRenderOBB VansBuildParticleSurfaceBounds(const VansParticleRendererConfig& config,
        const void* instanceBytes, std::uint32_t instanceCount, const glm::mat4& view, float meshRadius=0);
}
