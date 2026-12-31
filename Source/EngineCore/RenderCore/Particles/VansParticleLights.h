#pragma once
namespace VansGraphics
{
struct VansRenderSceneFrameSnapshot;
// Adds only explicitly authored lights to this immutable publication candidate.
void VansAppendParticleLights(VansRenderSceneFrameSnapshot& snapshot);
}
