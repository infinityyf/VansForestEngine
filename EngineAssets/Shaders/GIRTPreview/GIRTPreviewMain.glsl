#include "../GI/GIProbeCommon.glsl"
#include "../GI/GIProbeUpdateCommon.glsl"
#define GI_WORK_SET 0
#define GI_WORK_BINDING 9
#include "../GI/GIProbeWorkData.glsl"
#define GI_LAYOUT_SET 0
#define GI_LAYOUT_BINDING 10
#include "../GI/GIProbeLayoutData.glsl"
#ifdef GI_WORLD_ENABLED
#define GI_WORLD_SET 1
#include "../GIWorld/GIWorldScatterData.glsl"
#endif

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer HitPositionBuffer
{
    float values[];
} hitPositionBuffer;

layout(set = 0, binding = 1, std430) readonly buffer HitNormalBuffer
{
    f16vec4 values[];
} hitNormalBuffer;

layout(set = 0, binding = 2, std430) readonly buffer HitPBRBuffer
{
    f16vec4 values[];
} hitPBRBuffer;

layout(set = 0, binding = 3, std430) readonly buffer DirectLightBuffer
{
    f16vec4 values[];
} directLightBuffer;

layout(set = 0, binding = 4, rgba16f) readonly uniform image3D raySummaryImage;
layout(set = 0, binding = 5) uniform sampler2DArray irradianceAtlas;
layout(set = 0, binding = 6) uniform sampler2DArray visibilityAtlas;
#include "../GI/GIProbeStateData.glsl"
layout(set = 0, binding = 7, std430) readonly buffer ProbeStateBuffer
{
    GIProbeState states[];
} probeStates;
layout(set = 0, binding = 8, rgba32f) writeonly uniform image2D outputImage;

layout(push_constant) uniform PreviewConstants
{
    vec4 gridParams;       // xyz = grid dimensions, w = rays per probe
    vec4 selectionParams;  // x = mode, y = z slice, z = ray index, w = exposure
    vec4 displayParams;    // x = signed world-position scale
	vec4 updateParams;     // x = update frame, yz = reserved, w = rays per complete probe
} preview;

vec3 TonemapPositive(vec3 value, float exposure)
{
    value = max(value * exposure, vec3(0.0));
    return value / (vec3(1.0) + value);
}

vec3 EncodeSigned(vec3 value)
{
    return vec3(0.5) + 0.5 * value / (vec3(1.0) + abs(value));
}

void main()
{
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    ivec3 grid = max(ivec3(preview.gridParams.xyz), ivec3(1));
    if (pixel.x >= grid.x || pixel.y >= grid.y)
        return;

    const uint sliceArea = uint(grid.x * grid.y);
    const bool fixedWorld = GI_LayoutIsFixedWorld();
    int zSlice = clamp(int(preview.selectionParams.y), 0, grid.z - 1);
    if (preview.selectionParams.y < 0.0)
    {
        for (uint entry = 0u; entry < giProbeWork.header.x; ++entry)
        {
            const uvec4 work = giProbeWork.entries[entry].scheduling;
            if ((work.w & GI_WORK_DEFERRED) != 0u)
                continue;
            // Fixed World queues logical probes, while the preview is indexed by resident atlas slots.
            const uint slot = fixedWorld ? GI_AtlasPhysicalProbe(giProbeWork.header.z, work.x) : work.x;
            if (slot >= sliceArea * uint(grid.z))
                continue;
            zSlice = int(slot / sliceArea);
            break;
        }
    }
    int raysPerActiveProbe = max(int(giProbeWork.header.y), 1);
    int rayIndex = clamp(int(preview.selectionParams.z), 0, raysPerActiveProbe - 1);
    int mode = int(preview.selectionParams.x);
    float exposure = max(preview.selectionParams.w, 0.001);
    int probeIndex = zSlice * grid.x * grid.y + pixel.y * grid.x + pixel.x;
    if (fixedWorld)
    {
        uint logical=GI_ProbeLogicalAtSlot(uint(probeIndex));
        if(logical==GI_INVALID_ADDRESS){imageStore(outputImage,pixel,vec4(0));return;}
        probeIndex=int(logical);
    }
    if (GI_LayoutRegionIsSparse(giProbeWork.header.z) && uint(probeIndex) >= GI_LayoutProbeCount(giProbeWork.header.z))
    { imageStore(outputImage, pixel, vec4(0.0)); return; }
    uint activeLinear = GI_FindWorkEntry(uint(probeIndex));
    bool activeProbe = activeLinear != 0xffffffffu;
    if (!activeProbe) activeLinear = 0u;
    if(activeProbe)
    {
        activeProbe=(giProbeWork.entries[activeLinear].scheduling.w&GI_WORK_DEFERRED)==0u;
        raysPerActiveProbe = int(GI_WorkRayCount(activeLinear));
        activeProbe = activeProbe && raysPerActiveProbe > 0;
    }
    rayIndex = min(rayIndex, raysPerActiveProbe - 1);
    uint sampleIndex = GI_WorkRayOffset(activeLinear) + uint(rayIndex);

    // Raw ray-tracing buffers exist only for the current work list.  A
    // black cell therefore means "not updated this frame", never a synthetic
    // zero normal/position that could be mistaken for valid data.
    if (!activeProbe && mode <= 6)
    {
        imageStore(outputImage, pixel, vec4(0.0, 0.0, 0.0, 1.0));
        return;
    }

    float hitT = activeProbe ? hitPositionBuffer.values[sampleIndex] : -1.0;
    vec4 hitPosition = vec4(0.0);
    if (activeProbe)
    {
        uvec4 work = giProbeWork.entries[activeLinear].scheduling;
        vec3 direction = GI_ProbeRayDirection(uint(rayIndex), uint(raysPerActiveProbe));
        vec3 origin = GI_LayoutProbePosition(giProbeWork.header.z, work.x, grid,
            GI_LayoutRegionMin(giProbeWork.header.z).xyz, GI_LayoutRegionSize(giProbeWork.header.z).xyz / vec3(grid));
        origin += probeStates.states[GI_ProbeStateAddress(giProbeWork.header.z,uint(probeIndex))].traceOffsetAndBackface.xyz;
        hitPosition = vec4(hitT >= 0.0 ? origin + direction * hitT : direction, hitT >= 0.0 ? 1.0 : 0.0);
    }
    vec4 hitNormal = activeProbe ? vec4(hitNormalBuffer.values[sampleIndex]) : vec4(0.0);
    vec4 hitPBR = activeProbe ? vec4(hitPBRBuffer.values[sampleIndex]) : vec4(0.0);
    vec4 directLight = activeProbe ? vec4(directLightBuffer.values[sampleIndex]) : vec4(0.0);
    ivec2 irradianceSize = textureSize(irradianceAtlas, 0).xy;
    ivec2 visibilitySize = textureSize(visibilityAtlas, 0).xy;
    uint physical=GI_AtlasPhysicalProbe(giProbeWork.header.z,probeIndex);
    uint pageCapacity=uint((irradianceSize.x/GI_IRRADIANCE_OCTA_RES)*(irradianceSize.y/GI_IRRADIANCE_OCTA_RES));
    uint local=physical%pageCapacity;float layer=float(physical/pageCapacity);
    vec3 direction=vec3(0,1,0);
    vec2 oct=GI_OctahedralEncode(direction);
    vec4 probeIrradiance=vec4(0);vec2 probeDistanceMoments=vec2(0);
    if(physical!=0xffffffffu)
    {
        probeIrradiance=textureLod(irradianceAtlas,vec3(GI_AtlasUVFromTileIndex(
            GI_AtlasTileIndex(local,irradianceSize.x/GI_IRRADIANCE_OCTA_RES),
            oct*float(GI_IRRADIANCE_INTERIOR_RES)+1.0,GI_IRRADIANCE_OCTA_RES,1.0/vec2(irradianceSize)),layer),0);
        probeDistanceMoments=textureLod(visibilityAtlas,vec3(GI_AtlasUVFromTileIndex(
            GI_AtlasTileIndex(local,visibilitySize.x/GI_VISIBILITY_OCTA_RES),
            oct*float(GI_VISIBILITY_INTERIOR_RES)+1.0,GI_VISIBILITY_OCTA_RES,1.0/vec2(visibilitySize)),layer),0).rg;
    }
    GIProbeState probeState = GIProbeState(vec4(0),vec4(0),uvec4(0));
    uint stateAddress=GI_ProbeStateAddress(giProbeWork.header.z,uint(probeIndex));
    if(stateAddress!=GI_INVALID_ADDRESS)probeState=probeStates.states[stateAddress];

    vec3 color = vec3(0.0);
    if (mode == 0)
    {
        // 当前活动 Probe 的完整 ray batch 命中率。不能读取
        // raySummaryImage 的最后写入值：那只代表某一条未定义顺序的射线，
        // 会把单射线结果误标为 Probe 统计。
        float hitCount = 0.0;
        for (int localRay = 0; localRay < raysPerActiveProbe; ++localRay)
        {
            uint batchIndex = GI_WorkRayOffset(activeLinear) + uint(localRay);
            hitCount += (hitPositionBuffer.values[batchIndex] >= 0.0 ? 1.0 : 0.0);
        }
        color = vec3(1.0 - hitCount / float(raysPerActiveProbe));
    }
    else if (mode == 1)
    {
        color = vec3(clamp(hitPosition.w, 0.0, 1.0));
    }
    else if (mode == 2)
    {
        color = EncodeSigned(hitPosition.xyz * max(preview.displayParams.x, 0.0001));
    }
    else if (mode == 3)
    {
        color = clamp(hitNormal.xyz * 0.5 + 0.5, 0.0, 1.0);
    }
    else if (mode == 4)
    {
        color = clamp(hitPBR.rgb, 0.0, 1.0);
    }
    else if (mode == 5)
    {
        color = vec3(clamp(hitPBR.a, 0.0, 1.0));
    }
    else if (mode == 6)
    {
#ifdef GI_WORLD_ENABLED
        // 仍显示合成后的射线辐射；负有效性仅有主光照，固定射线没有照明。
        if(directLight.w>0.0)
            directLight.rgb+=gwScatterEvents[sampleIndex].rgb;
#endif
        color = TonemapPositive(directLight.rgb, exposure);
    }
    else if (mode == 7)
    {
		color = TonemapPositive(probeIrradiance.rgb, exposure);
    }
    else if (mode == 8)
    {
		color = vec3(clamp(probeDistanceMoments.x / max(preview.displayParams.z, 1e-4), 0.0, 1.0));
    }
    else if (mode == 9)
    {
		float variance = max(probeDistanceMoments.y - probeDistanceMoments.x * probeDistanceMoments.x, 0.0);
		color = vec3(clamp(sqrt(variance) / max(preview.displayParams.z, 1e-4), 0.0, 1.0));
    }
    else if (mode == 10)
    {
		color = vec3(clamp(probeState.relocationAndConfidence.w, 0.0, 1.0));
    }
    else
    {
		color = probeState.metadata.x == 1u ? vec3(0.15, 0.95, 0.2) : vec3(0.95, 0.75, 0.1);
    }

    imageStore(outputImage, pixel, vec4(color, 1.0));
}
