#pragma once
#include "../../ParticleCore/VansParticleRuntime.h"

namespace VansGraphics
{
// Main-thread handoff only. A scene observes the open graph weakly. The renderer
// consumes the same immutable simulation pages as it does for a scene component.
struct VansParticleScenePreview
{
    std::shared_ptr<const VansParticleAsset> asset;
    std::shared_ptr<const VansParticleFrameData> data;
    uint32_t generation=1;
    bool volume=false;
    bool solo=false;
};
}
