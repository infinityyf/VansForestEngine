#ifndef GI_PROBE_COMMON_GLSL_INCLUDED
#define GI_PROBE_COMMON_GLSL_INCLUDED

#include "../Common/Common.glsl"

#include "GIProbeAtlasLayout.h"

// 两个单位法线分别描述接收几何和材质积分半球；不能用 Normal Map 改变候选偏移/遮挡。
struct GIReceiverNormals
{
    vec3 geometric;
    vec3 shading;
};

float GI_VolumeFade(vec3 worldPos, vec3 volumeMin, vec3 volumeSize, float fadeDistance)
{
    if (fadeDistance <= 1e-4)
        return 1.0;

    vec3 volumeMax = volumeMin + volumeSize;
    vec3 distToEdge = min(worldPos - volumeMin, volumeMax - worldPos);
    float edgeDist = min(min(distToEdge.x, distToEdge.y), distToEdge.z);
    return smoothstep(0.0, fadeDistance, edgeDist);
}

bool GI_IsInsideVolume(vec3 worldPos, vec3 volumeMin, vec3 volumeSize)
{
    vec3 volumeMax = volumeMin + volumeSize;
    return all(greaterThanEqual(worldPos, volumeMin)) &&
           all(lessThanEqual(worldPos, volumeMax));
}

uint GI_ProbeAtlasLinearIndex(ivec3 probeIndex, ivec3 probeCounts)
{
    return uint(probeIndex.z * (probeCounts.x * probeCounts.y) +
        probeIndex.y * probeCounts.x + probeIndex.x);
}

ivec2 GI_AtlasTileIndex(uint probeLinearIndex, int probesPerRow)
{
    uint safeProbesPerRow = uint(max(probesPerRow, 1));
    return ivec2(
        int(probeLinearIndex % safeProbesPerRow),
        int(probeLinearIndex / safeProbesPerRow));
}

vec2 GI_AtlasUVFromTileTexel(
    uint probeLinearIndex,
    vec2 tileTexel,
    int probesPerRow,
    int tileResolution,
    vec2 inverseAtlasSize)
{
    ivec2 tileIndex = GI_AtlasTileIndex(probeLinearIndex, probesPerRow);
    return (vec2(tileIndex * tileResolution) + tileTexel) * inverseAtlasSize;
}

vec2 GI_AtlasUVFromTileIndex(
    ivec2 tileIndex,
    vec2 tileTexel,
    int tileResolution,
    vec2 inverseAtlasSize)
{
    return (vec2(tileIndex * tileResolution) + tileTexel) * inverseAtlasSize;
}

#include "GIOctahedral.glsl"

vec2 GI_VisibilityAtlasUV(ivec3 probeIndex, vec3 direction, ivec3 probeCounts, ivec2 atlasSize)
{
    int probesPerRow = max(atlasSize.x / GI_VISIBILITY_OCTA_RES, 1);
    uint probeLinearIndex = GI_ProbeAtlasLinearIndex(probeIndex, probeCounts);
    vec2 tile = GI_OctahedralEncode(normalize(direction)) * float(GI_VISIBILITY_INTERIOR_RES) +
        float(GI_ATLAS_BORDER);
    return GI_AtlasUVFromTileTexel(probeLinearIndex, tile, probesPerRow,
        GI_VISIBILITY_OCTA_RES, 1.0 / vec2(atlasSize));
}

vec2 GI_IrradianceAtlasUV(ivec3 probeIndex, vec3 direction, ivec3 probeCounts, ivec2 atlasSize)
{
    int probesPerRow = max(atlasSize.x / GI_IRRADIANCE_OCTA_RES, 1);
    uint probeLinearIndex = GI_ProbeAtlasLinearIndex(probeIndex, probeCounts);
    vec2 tile = GI_OctahedralEncode(normalize(direction)) * float(GI_IRRADIANCE_INTERIOR_RES) +
        float(GI_ATLAS_BORDER);
    return GI_AtlasUVFromTileTexel(probeLinearIndex, tile, probesPerRow,
        GI_IRRADIANCE_OCTA_RES, 1.0 / vec2(atlasSize));
}

// 接收点已在寻址前沿法线偏移一次；距离矩与距离比较必须使用同一原点。
float GI_EvaluateProbeVisibilityMoments(vec2 moments, float receiverDistance)
{
    float meanSquared = moments.x * moments.x;
    // RG32F 两个近等量相减时保留舍入误差尺度，不能按 probe 间距伪造几何方差。
    float variance = max(moments.y - meanSquared, max(moments.y, meanSquared) * 1e-6);
    float delta = max(receiverDistance - moments.x, 0.0);
    if (delta <= 0.0) return 1.0;
    float probability = variance / (variance + delta * delta);
    return probability * probability;
}

float GI_EvaluateProbeVisibilityTile(sampler2DArray visibilityAtlas, ivec2 tileIndex, int layer,
    vec3 direction, float receiverDistance, vec2 inverseAtlasSize)
{
    vec2 tile = GI_OctahedralEncode(direction) * float(GI_VISIBILITY_INTERIOR_RES) + float(GI_ATLAS_BORDER);
    vec2 moments = textureLod(visibilityAtlas,
        vec3(GI_AtlasUVFromTileIndex(tileIndex, tile, GI_VISIBILITY_OCTA_RES, inverseAtlasSize),float(layer)), 0.0).rg;
    return GI_EvaluateProbeVisibilityMoments(moments, receiverDistance);
}

#ifdef GI_LOAD_PROBE_STATE_AT_ADDRESS
// 两类布局共用完全相同的单 probe 贡献规则：空间权重 × 朝向 × DDGI 可见性。
bool GI_AccumulateProbeIrradiance(uint region, uint probe, sampler2DArray irradiance, sampler2DArray visibility,
    vec3 probePosition, vec3 worldPos, vec3 samplePos, GIReceiverNormals normals, float spatialWeight, float depthRange, ivec2 tileGrid, bool neighbor,
    inout vec3 sum, inout float weightSum, inout vec3 previousSum, inout float previousWeightSum)
{
    if (spatialWeight <= 0.0) return false;
#ifdef GI_REQUEST_TRANSPORT_PROBE
    GI_REQUEST_TRANSPORT_PROBE(region,probe);
#endif
    uint physical=probe;
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    physical=GI_AtlasPhysicalProbe(region,probe);if(physical==0xffffffffu)return false;
#endif
    int layer=int(physical)/max(tileGrid.x*tileGrid.y,1);
    uint local=physical%uint(max(tileGrid.x*tileGrid.y,1));
    uint stateAddress = probe;
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    stateAddress = GI_ProbeStateAddressFromAtlas(probe,physical);
#endif
    GIProbeState state = GI_LOAD_PROBE_STATE_AT_ADDRESS(region,stateAddress);
    if (state.metadata.x != 1u) return false; // 首次完整发布之前，图集尚无可读数据。
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    if(GI_LayoutIsFixedWorld() && state.metadata.w!=GI_ProbeSlotGenerationAtPhysical(physical))return false;
#endif
    if (!GI_ProbeContributes(state)) return !neighbor; // 墙内 probe 不可作为邻域补位证据。
    ivec2 tile = GI_AtlasTileIndex(local, tileGrid.x);
    vec3 tracedPosition = probePosition + state.traceOffsetAndBackface.xyz;
    vec3 delta = samplePos - tracedPosition;
    float distance = length(delta);
    if(neighbor && distance>depthRange)return false;
    vec3 direction = distance > 0.0 ? delta / distance : -normals.geometric;
    // 偏移点仅用于遮挡；它越过近表面 Probe 时不能翻转真实表面的朝向。
    vec3 surfaceToProbe = tracedPosition - worldPos;
    float surfaceDistanceSquared = dot(surfaceToProbe, surfaceToProbe);
    float surfaceCosine = surfaceDistanceSquared > 0.0 ?
        dot(surfaceToProbe, normals.geometric) * inversesqrt(surfaceDistanceSquared) : 1.0;
    float facing = clamp(surfaceCosine * 0.5 + 0.5, 0.0, 1.0);
    float momentsVisibility = GI_EvaluateProbeVisibilityTile(
        visibility, tile, layer, direction, distance / max(depthRange, 1e-6), 1.0 / vec2(tileGrid * GI_VISIBILITY_OCTA_RES));
    vec2 visibilityWeight = vec2(momentsVisibility);
#ifdef GI_RECEIVER_VISIBILITY
    if(neighbor)
    {
        if(!GI_ReceiverNeighborProbeVisibility(region, probe, momentsVisibility, facing*facing, visibilityWeight))
            return false;
    }
    else visibilityWeight = GI_ReceiverProbeVisibility(region, probe, momentsVisibility);
#endif
    // 先压低弱可见/背向贡献，再做空间插值。否则亮 Probe 的微小跨墙权重仍会抬亮整个平面。
    // 正权重保留数值下限以避免立方下溢；精确遮挡的零权重必须保持为零。
    vec2 weight = facing * facing * visibilityWeight;
    weight = max(weight, vec2(1e-6)) * vec2(greaterThan(weight, vec2(0.0)));
    weight *= min(vec2(1.0), weight * weight * 25.0);
    weight *= spatialWeight;
    vec2 irradianceTexel = GI_OctahedralEncode(normals.shading) * float(GI_IRRADIANCE_INTERIOR_RES) + float(GI_ATLAS_BORDER);
    vec3 value = textureLod(irradiance, vec3(GI_AtlasUVFromTileIndex(tile, irradianceTexel,
        GI_IRRADIANCE_OCTA_RES, 1.0 / vec2(tileGrid * GI_IRRADIANCE_OCTA_RES)),float(layer)), 0.0).rgb;
    value = max(value, vec3(0.0));
    sum += value * weight.x;
    weightSum += weight.x;
    previousSum += value * weight.y;
    previousWeightSum += weight.y;
    return true;
}

#include "GIProbeCandidates.glsl"

// 发布比例只由空间候选和发布身份决定，与 RGB 和遮挡支持分离。
struct GIProbeLighting { vec3 irradiance; float support; float published; vec3 visibilityCorrection; };
// 空间权重、朝向、图集积分约定不变；可见性来源由调用者明确选择。
GIProbeLighting GI_SampleCandidateIrradianceAtlas(uint region, ivec3 counts,
    sampler2DArray irradiance, sampler2DArray visibility, vec3 worldPos, GIReceiverNormals normals,
    vec3 volumeMin, vec3 volumeSize, float volumeWeight,GIProbeCandidates candidates)
{
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    // Gather resolved these same regular-grid bounds before forming its IDs.
    // Cell candidates need no regular-grid context or repeated region inference.
    if(candidates.sourceCell==0xffffffffu)GI_LayoutQueryBounds(region,counts,volumeMin,volumeSize);
#endif
    // 图集页的行列由物理纹理决定，不能从逻辑探针总数推导数组层地址。
    ivec2 tileGrid = textureSize(irradiance, 0).xy / GI_IRRADIANCE_OCTA_RES;
    vec3 sum = vec3(0.0);
    float weightSum = 0.0;
    vec3 previousSum = vec3(0.0);
    float previousWeightSum = 0.0;
    float spatialSum = 0.0, publishedSum = 0.0;
    for (uint i = 0u; i < 8u; ++i)
    {
        if (candidates.probes[i] == 0xffffffffu) continue;
        spatialSum += candidates.weights[i];
        vec4 geometry=GI_CandidatePositionAndRange(region,candidates.probes[i],candidates.sourceCell,
            counts,volumeMin,volumeSize);
        bool published = GI_AccumulateProbeIrradiance(region, candidates.probes[i], irradiance, visibility,
            geometry.xyz, worldPos, candidates.samplePosition, normals, candidates.weights[i],geometry.w,
            tileGrid, candidates.neighbor, sum, weightSum, previousSum, previousWeightSum);
        if (published) publishedSum += candidates.weights[i];
    }
    // 已知遮挡的零权重不能被未遮挡的基础估计恢复。未知候选仍由上面的距离矩
    // 估计参与；合法黑色与发布身份分离，零光照不会触发其他区域或天空补光。
    vec3 current = weightSum > 0.0 ? sum / weightSum * volumeWeight * INV_PI : vec3(0.0);
    vec3 previous = previousWeightSum > 0.0 ? previousSum / previousWeightSum * volumeWeight * INV_PI : vec3(0.0);
    return GIProbeLighting(current, weightSum,
        spatialSum > 0.0 ? clamp(publishedSum / spatialSum, 0.0, 1.0) : 0.0, current - previous);
}

GIProbeLighting GI_SampleProbeIrradianceAtlas(uint region, ivec3 counts,
    sampler2DArray irradiance, sampler2DArray visibility, vec3 worldPos, GIReceiverNormals normals,
    vec3 volumeMin, vec3 volumeSize, float normalBias, float volumeWeight)
{
    GIProbeCandidateLayers layers=GI_GatherProbeCandidateLayers(region,counts,worldPos,normals.geometric,
        volumeMin,volumeSize,normalBias);
    GIProbeLighting fine=GI_SampleCandidateIrradianceAtlas(region,counts,irradiance,visibility,
        worldPos,normals,volumeMin,volumeSize,volumeWeight,layers.fine);
    if(layers.coarseWeight<=0.0)return fine;
    GIProbeLighting coarse=GI_SampleCandidateIrradianceAtlas(region,counts,irradiance,visibility,
        worldPos,normals,volumeMin,volumeSize,volumeWeight,layers.coarse);
    // 每层独立完成可见性与积分后才混合结果，不能先平均不同原点的距离矩。
    return GIProbeLighting(mix(fine.irradiance,coarse.irradiance,layers.coarseWeight),
        mix(fine.support,coarse.support,layers.coarseWeight),mix(fine.published,coarse.published,layers.coarseWeight),
        mix(fine.visibilityCorrection,coarse.visibilityCorrection,layers.coarseWeight));
}

GIProbeLighting GI_SampleProbeIrradianceAtlasVisible(uint region, ivec3 counts,
    sampler2DArray irradiance, sampler2DArray visibility, vec3 worldPos, GIReceiverNormals normals,
    vec3 volumeMin, vec3 volumeSize, float normalBias, float fadeDistance)
{
#ifdef GI_PROBE_LAYOUT_DATA_GLSL
    GI_LayoutQueryBounds(region, counts, volumeMin, volumeSize);
#endif
    if (!GI_IsInsideVolume(worldPos, volumeMin, volumeSize)) return GIProbeLighting(vec3(0), 0, 0, vec3(0));
    return GI_SampleProbeIrradianceAtlas(region, counts, irradiance, visibility,
        worldPos, GIReceiverNormals(normalize(normals.geometric), normalize(normals.shading)), volumeMin, volumeSize, normalBias,
        GI_VolumeFade(worldPos, volumeMin, volumeSize, fadeDistance));
}
#endif
#endif
