#ifndef VANS_TRANSPARENCY_SELECTION_GLSL
#define VANS_TRANSPARENCY_SELECTION_GLSL

#include "TransparencyTransport.glsl"

// 与后续场景采集共用的真实选择缓冲。选择阶段只写 key，Capture 阶段才写 payload。
layout(std430, set=VANS_TRANSPARENCY_SET, binding=VANS_TRANSPARENCY_BINDING_FRONT_KEYS) buffer TransparencyFrontKeys
{
    uvec2 transparencyFrontKeys[];
};

bool TransparencyCandidateAfterPrevious(uvec2 candidate, uint pixel, uint rank)
{
    if (rank == 0u) return true;
    uvec2 previous = transparencyFrontKeys[pixel * VANS_TRANSPARENCY_FRONT_LAYER_COUNT + rank - 1u];
    return previous.x != VANS_TRANSPARENCY_EMPTY_KEY && previous.y != VANS_TRANSPARENCY_EMPTY_KEY &&
        TransparencyKeyLess(previous, candidate);
}

void TransparencySelectDepth(uvec2 candidate, uint pixel, uint rank)
{
    if (rank >= VANS_TRANSPARENCY_FRONT_LAYER_COUNT ||
        !TransparencyCandidateAfterPrevious(candidate, pixel, rank)) return;
    atomicMin(transparencyFrontKeys[pixel * VANS_TRANSPARENCY_FRONT_LAYER_COUNT + rank].x, candidate.x);
}

void TransparencySelectToken(uvec2 candidate, uint pixel, uint rank)
{
    if (rank >= VANS_TRANSPARENCY_FRONT_LAYER_COUNT ||
        !TransparencyCandidateAfterPrevious(candidate, pixel, rank)) return;
    uint slot = pixel * VANS_TRANSPARENCY_FRONT_LAYER_COUNT + rank;
    if (transparencyFrontKeys[slot].x == candidate.x)
        atomicMin(transparencyFrontKeys[slot].y, candidate.y);
}

uint TransparencySelectedLayer(uvec2 candidate, uint pixel)
{
    for (uint rank = 0u; rank < VANS_TRANSPARENCY_FRONT_LAYER_COUNT; ++rank)
        if (all(equal(transparencyFrontKeys[pixel * VANS_TRANSPARENCY_FRONT_LAYER_COUNT + rank], candidate)))
            return rank;
    return VANS_TRANSPARENCY_EMPTY_KEY;
}
#endif
