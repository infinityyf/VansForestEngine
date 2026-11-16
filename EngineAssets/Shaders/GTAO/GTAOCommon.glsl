#ifndef FOREST_GTAO_COMMON_GLSL
#define FOREST_GTAO_COMMON_GLSL

// Horizon integration and depth weighting adapted from Intel XeGTAO.
// Copyright (C) 2016-2021, Intel Corporation. SPDX-License-Identifier: MIT
// See LICENSE.XeGTAO.txt in this directory.
// ForestEngine convention: camera forward is -Z, depth is positive, UV Y is down.
layout(push_constant) uniform GTAOParameters
{
    float radiusMeters;
    float falloffFraction;
    float sampleDistributionPower;
    float depthMipSamplingOffset;
    int sliceCount;
    int stepsPerSide;
    int sourceMip;
    int mipCount;
} gtaoParams;

// 半分辨率接收点每隔两个内部像素。远处尽量保留三个接收点的搜索尺度，
// 并限制世界半径，避免把远隔的表面当作接触遮挡。
float GTAOEffectiveRadius(float depth, float focalLengthPixels)
{
    const float targetRadiusPixels = 6.0;
    const float maximumRadiusMeters = 2.0;
    float screenRadiusMeters = targetRadiusPixels * depth / max(focalLengthPixels, 1.0);
    return max(gtaoParams.radiusMeters, min(screenRadiusMeters, maximumRadiusMeters));
}

uint GTAOPackEdges(vec4 edges)
{
    uvec4 bits = uvec4(round(clamp(edges, 0.0, 1.0) * 3.0));
    return (bits.x << 6) | (bits.y << 4) | (bits.z << 2) | bits.w;
}
#endif
