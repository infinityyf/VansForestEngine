#pragma once
#include "../../ParticleCore/VansParticleInstanceData.h"
#include "../../ParticleCore/VansParticleEmitter.h"
#include "../VansRenderBounds.h"

namespace VansGraphics
{
    // Reads the exact immutable instance bytes uploaded by RenderSystem. No
    // simulation, rendering, sorting or shader parameters are changed.
    VansRenderOBB VansBuildParticleSurfaceBounds(const VansParticleRendererConfig& config,
        const void* instanceBytes, std::uint32_t instanceCount, const glm::mat4& view);
}
