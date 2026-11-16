#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "../Common/CameraData.glsl"
#include "../Common/ModelData.glsl"
#include "../Common/VansDrawSubmission.glsl"
#include "../BRDF/BRDFData.glsl"
#include "../Decal/DecalReceiverFilter.glsl"

layout(set=0,binding=50) uniform sampler2D globalPBRTextures[];
#include "../Decal/PcgProjectedDecal.glsl"
#include "../Decal/PcgRoadDecalWeather.glsl"

layout(set=1,binding=0) uniform sampler2D gBuffer2Sampler;
layout(set=1,binding=1) uniform sampler2D gBuffer1Sampler;
layout(location=0) flat in vec4 roadOriginDepth;
layout(location=1) flat in vec3 roadEdge1;
layout(location=2) flat in vec3 roadEdge2;
layout(location=3) flat in vec4 roadUV01;
layout(location=4) flat in vec2 roadUV2;
layout(location=0) out vec4 outDecalColor;
layout(location=1) out vec4 outDecalNormal;
layout(location=2) out vec4 outDecalRoughness;

void main()
{
    VansDrawData drawData=VansGetDrawData();
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    vec4 surface=texelFetch(gBuffer2Sampler,pixel,0);
    // 在任何分支丢弃之前计算接收位置导数。
    vec3 dpdx=dFdx(surface.xyz),dpdy=dFdy(surface.xyz);
    if (surface.w<=0.0) discard;
    vec4 receiver=texelFetch(gBuffer1Sampler,pixel,0);
    int receiverID=DecodeDecalReceiverMaterialID(receiver.z);
    float receiverGroup=ModelBuffer.transforms[drawData.transformIndex].Position.w;
    if (!DecalReceiverMatches(receiverID,receiver.w,receiverGroup)) discard;
    vec3 response=DecalReceiverResponse(receiverID);
    if (all(equal(response,vec3(0.0)))) discard;

    VansPcgDecalTriangle triangle = VansPcgDecalTriangle(roadOriginDepth, roadEdge1, roadEdge2, roadUV01, roadUV2);
    VansPcgDecalProjection projected;
    if (!VansProjectPcgDecal(triangle, surface.xyz, dpdx, dpdy, projected)) discard;

    MaterialPayload material = materialDataBuffer.materials[drawData.materialIndex];
    VansPcgRoadDecalInputs sampled;
    if (!VansSamplePcgRoadDecal(triangle, projected, drawData.materialIndex,
        material.albedo.rgb, material.roughness, sampled)) discard;
    // Use the geometric normal so the existing Terrain ripple is not applied twice.
    VansPcgDecalModifier modifier = VansShadePcgRoadDecal(sampled,
        VansPcgDecalGeometricNormal(dpdx, dpdy), surface.xz, response);
    outDecalColor = modifier.color;
    outDecalNormal = modifier.normal;
    outDecalRoughness = modifier.roughness;
}
