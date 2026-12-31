#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "../Common/CameraData.glsl"
#include "../Common/ModelData.glsl"
#include "../Common/VansDrawSubmission.glsl"
#include "../Common/CustomMaterialData.glsl"
#include "../Decal/DecalReceiverFilter.glsl"

layout(set=0,binding=50) uniform sampler2D globalPBRTextures[];
#include "../Decal/PcgProjectedDecal.glsl"

layout(set=1,binding=0) uniform sampler2D gBuffer2Sampler;
layout(set=1,binding=1) uniform sampler2D gBuffer1Sampler;
layout(set=1,binding=2) uniform sampler2D normalSampler;
layout(location=0) flat in vec4 splineOriginDepth;
layout(location=1) flat in vec3 splineEdge1;
layout(location=2) flat in vec3 splineEdge2;
layout(location=3) flat in vec4 splineUV01;
layout(location=4) flat in vec2 splineUV2;
layout(location=5) flat in vec3 splineFadeRange;
layout(location=0) out vec4 outDecalColor;
layout(location=1) out vec4 outDecalNormal;
layout(location=2) out vec4 outDecalRoughness;

#define FOREST_TEXTURE_TABLE
#include "../Common/TangentNormal.glsl"
// @ForestSurface
void main()
{
    VansDrawData drawData=VansGetDrawData();
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    vec4 surface=texelFetch(gBuffer2Sampler,pixel,0);
    vec3 dpdx=dFdx(surface.xyz),dpdy=dFdy(surface.xyz);
    if (surface.w<=0.0) discard;
    vec4 receiver=texelFetch(gBuffer1Sampler,pixel,0);
    int receiverID=DecodeDecalReceiverMaterialID(receiver.z);
    vec3 response=DecalReceiverResponse(receiverID);
    if (all(equal(response,vec3(0.0)))) discard;
    float receiverGroup=ModelBuffer.transforms[drawData.transformIndex].Position.w;
    if (!DecalReceiverMatches(receiverID,receiver.w,receiverGroup)) discard;
    float minimumDot=ModelBuffer.transforms[drawData.transformIndex].Scale.w;
    if (!DecalNormalMatches(texelFetch(normalSampler,pixel,0).xyz,vec3(0.0,1.0,0.0),minimumDot)) discard;

    VansPcgDecalTriangle triangle = VansPcgDecalTriangle(splineOriginDepth, splineEdge1,
        splineEdge2, splineUV01, splineUV2);
    VansPcgDecalProjection projected;
    if (!VansProjectPcgDecal(triangle, surface.xyz, dpdx, dpdy, projected)) discard;

    CustomMaterialPayload material = customMaterialDataBuffer.materials[drawData.materialIndex];
    VansPcgDecalModifier modifier;
    if (!VansSamplePcgMaterialDecal(triangle, projected, splineFadeRange, surface.xyz, dpdx, dpdy,
        VansPcgDecalGeometricNormal(dpdx, dpdy), response, material.values, material.textureIndices, modifier)) discard;
    SurfaceData data = ForestSurface(drawData.materialIndex, projected.uv, surface.xyz,
        modifier.color.rgb, modifier.roughness.x, modifier.color.a, 1.0);
    modifier.roughness.x = data.roughness;
    outDecalColor = vec4(data.baseColor, data.opacity);
    outDecalNormal = modifier.normal;
    outDecalRoughness = modifier.roughness;
}
