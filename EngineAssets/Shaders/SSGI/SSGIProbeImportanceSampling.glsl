#ifndef SSGI_PROBE_IMPORTANCE_SAMPLING_INCLUDED
#define SSGI_PROBE_IMPORTANCE_SAMPLING_INCLUDED
#include "SSGIClipmapLayout.h"

uint SSGI_ProbeSequenceHash(uint value)
{
    value=value*747796405u+2891336453u;
    uint word=((value>>((value>>28u)+4u))^value)*277803737u;
    return (word>>22u)^word;
}

uvec2 SSGI_ProbeFrameScramble(uint seed,uint frame)
{
    // 历史会决定下一帧PDF，必须打散跨帧序列与该状态的相关性。
    // 每锚点只计算一次；帧内仍保留定点R2分布，不截断512项或用float放大种子。
    uint key=seed^(frame*0x9e3779b9u);
    return uvec2(SSGI_ProbeSequenceHash(key),SSGI_ProbeSequenceHash(key^0xa511e9b3u));
}

vec2 SSGI_ProbeSampleUV(uvec2 scramble,uint ray)
{
    uvec2 sequence=scramble+ray*uvec2(0xc13fa9a9u,0x91e10da5u);
    return vec2(sequence >> 8u) * (1.0 / 16777216.0);
}

// The square is already distributed as cos(theta)/pi after this warp.
// A piecewise-constant density on the square therefore samples BRDF * lighting.
vec3 SSGI_ProbeCosineDirection(vec2 sampleUV)
{
    float phi = 6.283185307179586 * sampleUV.x;
    float radius = sqrt(sampleUV.y);
    return vec3(radius * cos(phi), radius * sin(phi), sqrt(max(0.0, 1.0 - sampleUV.y)));
}

uint SSGI_ProbeGuideBin(vec2 sampleUV)
{
    uvec2 cell = min(uvec2(sampleUV * float(SSGI_CLIPMAP_DIRECTION_RESOLUTION)), uvec2(SSGI_CLIPMAP_DIRECTION_RESOLUTION - 1u));
    return cell.y * SSGI_CLIPMAP_DIRECTION_RESOLUTION + cell.x;
}

vec3 SSGI_ProbeCosineGuideCenterDirection(uint bin)
{
    // 固定4x4余弦域中心；避免每像素/每锚点重复三角函数与开方。
    const vec4 planar=vec4(.25,.4330127019,.5590169944,.6614378278);
    const vec4 cosine=vec4(.9354143467,.7905694150,.6123724357,.3535533906);
    uint ring=bin/4u,column=bin&3u;float a=planar[ring];
    return vec3(column==0u || column==3u?a:-a,column<2u?a:-a,cosine[ring]);
}

float SSGI_ProbeCosineMeasureRatio(vec3 targetInFrame,uint bin)
{
    vec3 direction=SSGI_ProbeCosineGuideCenterDirection(bin);
    return max(dot(targetInFrame,direction),0.0)/direction.z;
}

void SSGI_ProbeGuideProbabilities(float luminance[SSGI_CLIPMAP_DIRECTION_COUNT],
    out float probabilities[SSGI_CLIPMAP_DIRECTION_COUNT])
{
    float sum = 0.0, known = 0.0;
    for (uint bin = 0u; bin < SSGI_CLIPMAP_DIRECTION_COUNT; ++bin)
        if (luminance[bin] >= 0.0 && !isnan(luminance[bin]) && !isinf(luminance[bin]))
        { sum += luminance[bin]; known += 1.0; }
    // Unknown directions use a neutral prior, not invented directional world L.
    float prior = known > 0.0 ? sum / known : 1.0;
    float total = sum + (float(SSGI_CLIPMAP_DIRECTION_COUNT) - known) * prior;
    for (uint bin = 0u; bin < SSGI_CLIPMAP_DIRECTION_COUNT; ++bin)
    {
        float value = luminance[bin];
        if (!(value >= 0.0) || isnan(value) || isinf(value)) value = prior;
        // Retain exploration even when yesterday's lighting was black.
        probabilities[bin] = total > 1e-8 ?
            0.1 / float(SSGI_CLIPMAP_DIRECTION_COUNT) + 0.9 * value / total :
            1.0 / float(SSGI_CLIPMAP_DIRECTION_COUNT);
    }
}

void SSGI_ProbeGuideStrata(float probabilities[SSGI_CLIPMAP_DIRECTION_COUNT],
    out uint strata[SSGI_CLIPMAP_RAY_COUNT])
{
    strata[0] = 0xffffu;
    // 每次细分预测能量最大的可分层。面积而非预测亮度决定积分权重，
    // 因而过时或错误的guide只影响方差，不改变完整余弦域的期望。
    for (uint count = 1u; count < SSGI_CLIPMAP_RAY_COUNT; ++count)
    {
        uint parent = 0u;
        float parentMass = -1.0;
        bool parentOversized=false;
        for (uint index = 0u; index < count; ++index)
        {
            if (bitCount(strata[index]) < 2) continue;
            float mass = 0.0;
            for (uint bin = 0u; bin < SSGI_CLIPMAP_DIRECTION_COUNT; ++bin)
                if ((strata[index] & (1u << bin)) != 0u) mass += probabilities[bin];
            bool oversized=uint(bitCount(strata[index]))>SSGI_CLIPMAP_MAX_STRATUM_BINS;
            if ((oversized && !parentOversized) || (oversized==parentOversized && mass>parentMass))
            { parentMass=mass;parent=index;parentOversized=oversized; }
        }
        uint remaining = strata[parent], selected = 0u;
        uint minimumBins=max(1u,uint(bitCount(remaining))>SSGI_CLIPMAP_MAX_STRATUM_BINS?
            uint(bitCount(remaining))-SSGI_CLIPMAP_MAX_STRATUM_BINS:1u);
        float selectedMass = 0.0;
        for (uint rank = 0u; rank < SSGI_CLIPMAP_DIRECTION_COUNT - 1u; ++rank)
        {
            uint best = 0u;
            float highest = -1.0;
            for (uint bin = 0u; bin < SSGI_CLIPMAP_DIRECTION_COUNT; ++bin)
                if ((remaining & (1u << bin)) != 0u && probabilities[bin] > highest)
                { highest = probabilities[bin]; best = bin; }
            selected |= 1u << best;
            remaining ^= 1u << best;
            selectedMass += highest;
            uint selectedBins=uint(bitCount(selected));
            if(selectedBins>=minimumBins && (selectedMass>=parentMass*.5 ||
                selectedBins>=SSGI_CLIPMAP_MAX_STRATUM_BINS || bitCount(remaining)==1))break;
        }
        strata[parent] = selected;
        strata[count] = remaining;
    }
}

vec2 SSGI_ProbeStratumUV(vec2 randomUV, uint stratum)
{
    float index = randomUV.x * float(bitCount(stratum));
    uint rank = uint(index);
    for (uint bin = 0u; bin < SSGI_CLIPMAP_DIRECTION_COUNT; ++bin)
    {
        if ((stratum & (1u << bin)) == 0u) continue;
        if (rank == 0u)
        {
            vec2 within = vec2(fract(index), randomUV.y);
            // cell+within的float加法可能把末格端点舍入为1；保持开区间，
            // 避免生成精确地平线后无法与余弦域反变换一致。
            return min((vec2(bin % SSGI_CLIPMAP_DIRECTION_RESOLUTION, bin / SSGI_CLIPMAP_DIRECTION_RESOLUTION) + within) /
                float(SSGI_CLIPMAP_DIRECTION_RESOLUTION),vec2(uintBitsToFloat(0x3f7fffffu)));
        }
        --rank;
    }
    return randomUV;
}

#endif
