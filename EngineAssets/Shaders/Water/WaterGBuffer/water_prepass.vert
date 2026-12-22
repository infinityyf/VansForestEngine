#version 450
#extension GL_GOOGLE_include_directive : require
#ifndef VANS_NO_PCG
#include "../../Common/PcgSplineFields.glsl"
#endif

layout(location = 0) in vec2 inMeshPos;
layout(push_constant) uniform WaterPatchPC
{
    vec2 patchWorldOrigin;
    float patchWorldSize;
    int lodLevel;
    float waterLevel;
    uint outerEdgeMask;
    vec2 padding;
} pc;

#include "water_surface_params.glsl"
#include "water_surface.glsl"

#ifndef VANS_NO_PCG
#include "river_wave_particles.glsl"
#endif

const uint EDGE_LEFT = 1u;
const uint EDGE_RIGHT = 2u;
const uint EDGE_DOWN = 4u;
const uint EDGE_UP = 8u;

float EdgeMorph(vec2 uv)
{
    float width = clamp(1.0 - params.geometryScale.y, 0.05, 0.95);
    float morph = 0.0;
    if ((pc.outerEdgeMask & EDGE_LEFT) != 0u)  morph = max(morph, 1.0 - smoothstep(0.0, width, uv.x));
    if ((pc.outerEdgeMask & EDGE_RIGHT) != 0u) morph = max(morph, smoothstep(1.0 - width, 1.0, uv.x));
    if ((pc.outerEdgeMask & EDGE_DOWN) != 0u)  morph = max(morph, 1.0 - smoothstep(0.0, width, uv.y));
    if ((pc.outerEdgeMask & EDGE_UP) != 0u)    morph = max(morph, smoothstep(1.0 - width, 1.0, uv.y));
    return morph;
}

CascadeSample SampleCascadeMaps(vec2 worldXZ, float coverage, int cascade,
                                float geometryFootprint,WaterFlowField flowField)
{
    float texelWorld = coverage / float(textureSize(displacementMap, 0).x);
    if (geometryFootprint <= 2.0 * texelWorld)
        return SampleCascadePoint(worldXZ, coverage, cascade,flowField);

    // 远处顶点以几何 footprint 对周期场做显式低通。它保留 cascade 中仍可解析
    // 的长波，同时抑制同一层里的短波走样，避免按最短波长整层截断。
    float offset = geometryFootprint * 0.35;
    CascadeSample s00 = SampleCascadePoint(worldXZ + vec2(-offset, -offset), coverage, cascade,flowField);
    CascadeSample s10 = SampleCascadePoint(worldXZ + vec2( offset, -offset), coverage, cascade,flowField);
    CascadeSample s01 = SampleCascadePoint(worldXZ + vec2(-offset,  offset), coverage, cascade,flowField);
    CascadeSample s11 = SampleCascadePoint(worldXZ + vec2( offset,  offset), coverage, cascade,flowField);

    CascadeSample result;
    result.displacement = (s00.displacement + s10.displacement
        + s01.displacement + s11.displacement) * 0.25;
    result.dPdx = (s00.dPdx + s10.dPdx + s01.dPdx + s11.dPdx) * 0.25;
    result.dPdz = (s00.dPdz + s10.dPdz + s01.dPdz + s11.dPdz) * 0.25;
    return result;
}

SurfaceData SampleSurface(vec2 worldXZ, float geometryPatchSize)
{
    SurfaceData result;
    result.displacement = vec3(0.0);
    result.dPdx = vec3(1.0, 0.0, 0.0);
    result.dPdz = vec3(0.0, 0.0, 1.0);
    float geometryFootprint = geometryPatchSize / float(max(params.geometryParams.y - 1, 1));
    int cascadeCount = params.geometryParams.z;
    WaterFlowField flowField=SampleFlowField(worldXZ);
    for (int cascade = 0; cascade < cascadeCount; ++cascade)
    {
        float coverage = params.spectrumScale.x * pow(params.spectrumScale.y, float(cascade));
        float kernelRadius=clamp(floor(params.waveParticleParams1.z*(12.0-float(cascade))/1.5+0.5),6.0,24.0);
        float upperWavelength = params.geometryParams.w==2 ? coverage*2.0*kernelRadius/256.0 : coverage;
        float frequencyWeight = smoothstep(
            0.5, 1.0, upperWavelength / max(2.0 * geometryFootprint, 1e-4));
        CascadeSample cascadeSample = SampleCascadeMaps(
            worldXZ, coverage, cascade, geometryFootprint,flowField);
        result.displacement += cascadeSample.displacement.xyz * frequencyWeight;
        result.dPdx += (cascadeSample.dPdx - vec3(1.0, 0.0, 0.0)) * frequencyWeight;
        result.dPdz += (cascadeSample.dPdz - vec3(0.0, 0.0, 1.0)) * frequencyWeight;
    }
    return result;
}

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out float outLinearDepth;


layout(location = 4) out vec2 outWorldXZ;


layout(location=8) out vec3 outTransitionDelta;
layout(location=9) out vec2 outRiverBaseGradient;
layout(location = 7) out vec2 outRiverGeometryFilter;

void main()
{
    float morph = EdgeMorph(inMeshPos);
    vec2 meshPosition = inMeshPos;
    if (morph > 0.0)
    {
        float cells = float(params.geometryParams.y - 1);
        vec2 parentGrid = floor(inMeshPos * cells * 0.5) * 2.0 / cells;
        meshPosition = mix(inMeshPos, parentGrid, morph);
    }
    vec2 worldXZ = pc.patchWorldOrigin + meshPosition * pc.patchWorldSize;
#ifdef VANS_NO_PCG
    const vec3 blend=vec3(0);
    const bool river=false;
#else
    vec3 blend=PcgWaterBlend(worldXZ);
    float riverHeight;vec2 riverVelocity;
    bool river=blend.x>0 && PcgRiverSurface(worldXZ,riverHeight,riverVelocity);
    if(!river)blend=vec3(0);
#endif
    outRiverGeometryFilter=vec2(pc.patchWorldSize/float(max(params.geometryParams.y-1,1)),
        pc.lodLevel+1<params.geometryParams.x?morph:0);
    outTransitionDelta=vec3(0);outRiverBaseGradient=vec2(0);
    SurfaceData surface;
    vec3 worldPosition;
#ifndef VANS_NO_PCG
    if(river)
    {
        float footprint=pc.patchWorldSize/float(max(params.geometryParams.y-1,1));
        vec3 wave=RiverWaveHeightGradient(worldXZ,footprint,vec2(0));
        if(morph>0 && pc.lodLevel+1<params.geometryParams.x)
            wave=mix(wave,RiverWaveHeightGradient(worldXZ,footprint*params.geometryScale.w,vec2(0)),morph);
        vec2 gradient=PcgRiverHeightGradient(worldXZ,riverHeight)+wave.yz;
        outRiverBaseGradient=gradient;
        surface=SampleRiverSurface(worldXZ,riverVelocity,PcgRiverProperties(worldXZ));
        surface.dPdx.y+=gradient.x;surface.dPdz.y+=gradient.y;
        worldPosition=vec3(worldXZ.x,riverHeight+wave.x,worldXZ.y)+surface.displacement;
    }
#endif
    if(blend.x<1)
    {
        SurfaceData ocean=SampleSurface(worldXZ,pc.patchWorldSize);
        if(morph>0 && pc.lodLevel+1<params.geometryParams.x)
        {
            SurfaceData parent=SampleSurface(worldXZ,pc.patchWorldSize*params.geometryScale.w);
            ocean.displacement=mix(ocean.displacement,parent.displacement,morph);
            ocean.dPdx=mix(ocean.dPdx,parent.dPdx,morph);
            ocean.dPdz=mix(ocean.dPdz,parent.dPdz,morph);
        }
        vec3 oceanPosition=vec3(worldXZ.x,pc.waterLevel,worldXZ.y)+ocean.displacement;
        if(river)
        {
            // 对完整位置求导：水位差、垂直浪高和水平 choppiness 都要包含权重的乘积法则项。
            vec3 delta=worldPosition-oceanPosition;
            outTransitionDelta=delta;
            surface.dPdx=mix(ocean.dPdx,surface.dPdx,blend.x)+delta*blend.y;
            surface.dPdz=mix(ocean.dPdz,surface.dPdz,blend.x)+delta*blend.z;
            worldPosition=mix(oceanPosition,worldPosition,blend.x);
        }
        else {surface=ocean;worldPosition=oceanPosition;}
    }
    vec4 viewPosition = params.waterViewMatrix * vec4(worldPosition, 1.0);
    outWorldPos = worldPosition;
    outLinearDepth = -viewPosition.z;
    outWorldXZ = worldXZ;


    gl_Position = params.waterVPMatrix * vec4(worldPosition, 1.0);
}
