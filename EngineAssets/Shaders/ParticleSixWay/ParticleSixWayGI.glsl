#extension GL_EXT_control_flow_attributes : require
// World-space volume receiver. Read radiance, not the cosine-filtered surface irradiance.
#include "../GI/GIRegionCapacity.h"
#include "../GI/GIProbeStateData.glsl"
layout(set=2,binding=0) uniform sampler2DArray particleRadiance[GI_MAX_REGION_COUNT];
layout(set=2,binding=1) uniform sampler2DArray particleVisibility[GI_MAX_REGION_COUNT];
layout(set=2,binding=2,std430) readonly buffer ParticleProbeState
{
    GIProbeState states[];
} particleStates[GI_MAX_REGION_COUNT];
#define GI_LOAD_PROBE_STATE_AT_ADDRESS(region,index) particleStates[nonuniformEXT(region)].states[index]
#define GI_LAYOUT_SET 2
#define GI_LAYOUT_BINDING 3
#include "../GI/GIProbeLayoutData.glsl"
#include "../GI/GIProbeCommon.glsl"
#define GI_BLEND_REGION_COUNT GI_LayoutRegionCount()
#define GI_BLEND_REGION_MIN(region) GI_LayoutRegionMin(region).xyz
#define GI_BLEND_REGION_SIZE(region) GI_LayoutRegionSize(region).xyz
#define GI_BLEND_REGION_FADE(region) GI_LayoutRegionTrace(region).y
#define GI_BLEND_REGION_PRIORITY(region) GI_LayoutRegionTrace(region).z
// Scope the receiver to world probes even when a higher-priority local
// volume overlaps the smoke. Other receivers retain the default predicate.
#define GI_BLEND_REGION_ALLOWED(region) GI_LayoutRegionUsesWorld(region)
#include "../GI/GIRegionSelection.glsl"

// RGB in [+X,+Y,+Z,-X,-Y,-Z] order. The first w is the uncovered sky fraction.
// 小面片在顶点取样。跨越探针间距或区域淡出边界的面片按片元位置取样，
// 避免四角的遮挡与区域权重直接插值到墙面另一侧。
#ifndef VANS_PARTICLE_GI_FRAGMENT
layout(location=6) out vec4 particleIndirect[6];
bool ParticleRequiresLocalGI(vec3 center, vec3 extent, float span)
{
    uint count = min(GI_LayoutRegionCount(), GI_MAX_REGION_COUNT);
    for (uint i = 0u; i < count; ++i)
    {
        if (!GI_LayoutRegionUsesWorld(i)) continue;
        vec4 grid = GI_LayoutRegionMin(i);
        vec3 lo = grid.xyz, size = GI_LayoutRegionSize(i).xyz;
        GI_LayoutBlendBounds(i, lo, size);
        vec3 margin = min(center - lo, lo + size - center);
        if (any(lessThan(margin, -extent))) continue;
        float fade = max(GI_LayoutRegionTrace(i).y, 0.0);
        if (span > grid.w || any(lessThanEqual(margin - extent, vec3(fade)))) return true;
    }
    return false;
}
#endif

// All fine/coarse candidates share a billboard frame. Encode each of the
// 14 directions once, keeping tile offsets and visibility per probe.
struct ParticleQuadrature
{
    vec2 axes[6];
    vec2 corners[8];
};

vec2 ParticleProbeTexel(vec3 direction)
{
    return GI_OctahedralEncode(direction) * float(GI_RADIANCE_INTERIOR_RES) + float(GI_ATLAS_BORDER);
}

ParticleQuadrature ParticleProbeDirections(mat3 basis)
{
    ParticleQuadrature q;
    [[unroll]] for (int axis = 0; axis < 3; ++axis)
    {
        q.axes[axis] = ParticleProbeTexel(basis[axis]);
        q.axes[axis+3] = ParticleProbeTexel(-basis[axis]);
    }
    [[unroll]] for (int corner = 0; corner < 8; ++corner)
    {
        bvec3 neg = notEqual(ivec3(corner) & ivec3(1,2,4), ivec3(0));
        q.corners[corner] = ParticleProbeTexel(basis * mix(vec3(0.577350269), vec3(-0.577350269), neg));
    }
    return q;
}

vec3 ParticleProbeRadiance(uint region, vec2 texel, ivec2 tile, int layer, vec2 inverseSize)
{
    vec2 uv = GI_AtlasUVFromTileIndex(tile, texel, GI_RADIANCE_OCTA_RES, inverseSize);
    return max(textureLod(particleRadiance[nonuniformEXT(region)], vec3(uv, float(layer)), 0.0).rgb, vec3(0));
}

// Each axis has weight 1/15. Each corner has weight 3/40 shared by three lobes.
void ParticleIntegrateProbe(uint region, ParticleQuadrature q, ivec2 tile, int layer, vec2 inverseSize,
    float weight, inout vec3 coefficients[6])
{
    [[unroll]] for (int axis = 0; axis < 6; ++axis)
        coefficients[axis] += (weight / 15.0) * ParticleProbeRadiance(region, q.axes[axis], tile, layer, inverseSize);
    [[unroll]] for (int corner = 0; corner < 8; ++corner)
    {
        bvec3 neg = notEqual(ivec3(corner) & ivec3(1,2,4), ivec3(0));
        vec3 light = (weight / 40.0) * ParticleProbeRadiance(region, q.corners[corner], tile, layer, inverseSize);
        coefficients[neg.x ? 3 : 0] += light;
        coefficients[neg.y ? 4 : 1] += light;
        coefficients[neg.z ? 5 : 2] += light;
    }
}

vec4 ParticleProbeGeometry(uint region, uint probe, uint sourceCell)
{
    ivec3 counts = ivec3(GI_LayoutRegionWord(region,2u).xyz);
    vec3 minimum = GI_LayoutRegionMin(region).xyz;
    vec3 size = GI_LayoutRegionSize(region).xyz;
    if (sourceCell != GI_INVALID_ADDRESS)
        return GI_CandidatePositionAndRange(region, probe, sourceCell, counts, minimum, size);
    // Regular grids do not require per-probe topology. Match the visibility
    // producer's cell diagonal for scrolling and stationary clipmaps.
    ivec3 offset = GI_LayoutRegionScrolls(region) ? ivec3(GI_LayoutRingOffset(region)) : ivec3(0);
    vec3 logical = vec3(GI_LayoutRegularCoordinate(probe, counts, offset));
    vec3 spacing = size / vec3(counts);
    return vec4(minimum + (logical + 0.5) * spacing, length(spacing));
}

float ParticleProbeLayer(uint region, GIProbeCandidates candidates, vec3 position, ParticleQuadrature q,
    out vec3 coefficients[6],out float visibleFraction)
{
    visibleFraction=0.0;
    for (int i = 0; i < 6; ++i) coefficients[i] = vec3(0.0);
    ivec3 dimensions = textureSize(particleRadiance[nonuniformEXT(region)], 0);
    ivec2 grid = dimensions.xy / GI_RADIANCE_OCTA_RES;
    uint capacity = uint(grid.x * grid.y);
    if (capacity == 0u) return 0.0;
    float eligible = 0.0, published = 0.0;
    for (int i = 0; i < 8; ++i)
    {
        uint probe = candidates.probes[i];
        float weight = candidates.weights[i];
        if (probe == GI_INVALID_ADDRESS || weight <= 0.0) continue;
        eligible += weight;
        uint physical = GI_AtlasPhysicalProbe(region, probe);
        if (physical == GI_INVALID_ADDRESS || physical / capacity >= uint(dimensions.z)) continue;
        GIProbeState state = GI_LOAD_PROBE_STATE_AT_ADDRESS(region, GI_ProbeStateAddressFromAtlas(probe, physical));
        if (state.metadata.x != 1u) continue;
        if (!GI_ProbeContributes(state)) { eligible -= weight; continue; }
        // Visibility attenuates radiance only. Never normalize a blocked probe back to full brightness.
        published += weight;
        vec4 geometry = ParticleProbeGeometry(region, probe, candidates.sourceCell);
        vec3 delta = position - (geometry.xyz + state.traceOffsetAndBackface.xyz);
        float distanceToProbe = length(delta);
        ivec2 tile = GI_AtlasTileIndex(physical % capacity, grid.x);
        int layer = int(physical / capacity);
        float visibility = distanceToProbe <= 1e-6 ? 1.0 :
            GI_EvaluateProbeVisibilityTile(particleVisibility[nonuniformEXT(region)], tile, layer,
                delta / distanceToProbe, distanceToProbe / max(geometry.w, 1e-6),
                1.0 / vec2(grid * GI_VISIBILITY_OCTA_RES));
        visibleFraction+=weight*visibility;
        if (visibility > 0.0)
            ParticleIntegrateProbe(region, q, tile, layer, 1.0 / vec2(dimensions.xy), weight * visibility, coefficients);
    }
    if (published <= 0.0) return 0.0;
    visibleFraction/=published;
    for (int i = 0; i < 6; ++i) coefficients[i] /= published;
    return published / max(eligible, published);
}

void ParticleSampleIndirect(vec3 position, mat3 basis, out vec4 particleIndirect[6])
{
    for (int i = 0; i < 6; ++i) particleIndirect[i] = vec4(0.0);
    uint order[GI_MAX_REGION_COUNT];
    float coverage[GI_MAX_REGION_COUNT];
    uint count = GI_SelectRegions(position, order, coverage);
    ParticleQuadrature q = ParticleProbeDirections(basis);
    float remaining = 1.0, sky = 1.0, visible=0.0;
    for (uint slot = 0u; slot < count && remaining > 0.0; ++slot)
    {
        uint region = order[slot];
        GIProbeCandidateLayers layers = GI_GatherProbeCandidateLayers(region,
            ivec3(GI_LayoutRegionWord(region,2u).xyz), position, vec3(0),
            GI_LayoutRegionMin(region).xyz, GI_LayoutRegionSize(region).xyz, 0.0);
        vec3 fine[6], coarse[6];
        float fineVisibility=0.0,coarseVisibility=0.0;
        float fineWeight = (1.0 - layers.coarseWeight) * ParticleProbeLayer(region, layers.fine, position, q, fine, fineVisibility);
        float share = coverage[slot] * remaining;
        for (int i = 0; i < 6; ++i) particleIndirect[i].rgb += fine[i] * (fineWeight * share);
        float coarseWeight = 0.0;
        if (fineWeight < 1.0 && layers.coarseWeight > 0.0)
        {
            coarseWeight = (1.0 - fineWeight) * ParticleProbeLayer(region, layers.coarse, position, q, coarse, coarseVisibility);
            for (int i = 0; i < 6; ++i) particleIndirect[i].rgb += coarse[i] * (coarseWeight * share);
        }
        visible+=share*(fineWeight*fineVisibility+coarseWeight*coarseVisibility);
        remaining -= share * (fineWeight + coarseWeight);
        sky *= 1.0 - coverage[slot];
    }
    particleIndirect[0].w = min(sky, max(0.0, remaining));
    particleIndirect[1].w = clamp(1.0-remaining,0.0,1.0);
    particleIndirect[2].w = visible;
}
