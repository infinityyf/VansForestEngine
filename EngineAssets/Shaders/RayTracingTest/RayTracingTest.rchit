#version 460
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_shader_16bit_storage : require
#extension GL_EXT_shader_explicit_arithmetic_types : require
#extension GL_GOOGLE_include_directive : enable
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_scalar_block_layout : require

#include "../Common/Common.glsl"

#include "../GI/GITraceGeometry.glsl"
layout(location = 0) rayPayloadInEXT RayTracePayload prd;
hitAttributeEXT vec2 attribs;

#include "../GI/GIInstanceMaterial.glsl"

layout(set = 0, binding = 10, std430) readonly buffer InstanceGIEmissionBuffer
{
    vec4 emissionScale[];
} instanceGIEmissionData;

layout(set = 0, binding = 50) uniform sampler2D PBRTextures[];

#define ALBEDO_INDEX 0
#define NORMAL_INDEX 1
#define METALLIC_INDEX 2
#define ROUGHNESS_INDEX 3
#define AO_INDEX 4

void main()
{
    prd.hitDistance = gl_HitTEXT;
    prd.albedoRoughness = vec4(0.0);
    prd.emissiveRadiance = vec4(0.0);
    uint instanceID = gl_InstanceID;
    bool frontFace = gl_HitKindEXT != gl_HitKindBackFacingTriangleEXT;
    float facing = GIProbeHitFacing(instanceMaterialData.materials[instanceID], frontFace);
    uint primitiveID = gl_PrimitiveID;

    uint modelIndex = giTraceInstances.instances[instanceID];
    uvec3 triangle = GITraceTriangle(modelIndex,primitiveID);
    vec3 barycentrics = vec3(1.0 - attribs.x - attribs.y, attribs.x, attribs.y);
    vec3 normal = GITraceInterpolatedAttribute(modelIndex,triangle,barycentrics,2u);
    if(dot(normal,normal)<1e-12)
    {
        vec3 a=GITraceAttribute(modelIndex,triangle.x,0u);
        vec3 b=GITraceAttribute(modelIndex,triangle.y,0u);
        vec3 c=GITraceAttribute(modelIndex,triangle.z,0u);
        normal=cross(b-a,c-a);
    }
    mat3 normalMat = transpose(mat3(gl_WorldToObjectEXT));
    vec3 worldNormal = normalize(normalMat * normal);
    if (!frontFace)
        worldNormal = -worldNormal;

    // xyz 保留着色法线；w 仅记录封闭不透明实体的正背面证据。
    prd.normalHit = vec4(worldNormal, facing);

    // texture/material payloads are emitted one per TLAS instance.  modelIndex
    // identifies a shared BLAS and is therefore wrong whenever a mesh has more
    // than one material instance.
    uint packedTextureIndex = instanceMaterialData.materials[instanceID].packedTextureIndex;
    uint textureIndex = packedTextureIndex & GI_TEXTURE_INDEX_MASK;
    bool pureEmissive = (packedTextureIndex & GI_PURE_EMISSIVE_FLAG) != 0u;
    bool pbrEmissive = (packedTextureIndex & GI_PBR_EMISSIVE_FLAG) != 0u;
    bool cloth = (packedTextureIndex & GI_CLOTH_FLAG) != 0u;
    vec2 uv = GITraceInterpolatedAttribute(modelIndex,triangle,barycentrics,1u).xy;

    // 非 PBR 材质在 CPU 收集阶段写入 0xFFFFFFFF。这里给中性材质兜底，
    // 避免越界访问 bindless texture array 导致 GPU device lost。
    prd.emissiveRadiance = vec4(0.0);
    if (packedTextureIndex == 0xFFFFFFFFu || (textureIndex + AO_INDEX) >= 2048u)
    {
        prd.albedoRoughness = vec4(0.5, 0.5, 0.5, 1.0);
        return;
    }

    vec4 albedo = texture(PBRTextures[nonuniformEXT(textureIndex + ALBEDO_INDEX)], uv);
    float metallic = cloth ? 0.0 : clamp(texture(PBRTextures[nonuniformEXT(textureIndex + METALLIC_INDEX)], uv).r, 0.0, 1.0);
    float roughness = texture(PBRTextures[nonuniformEXT(textureIndex + ROUGHNESS_INDEX)], uv).r;
    if (cloth)
    {
        albedo.rgb *= instanceMaterialData.materials[instanceID].clothDiffuseRoughness.rgb;
        roughness *= instanceMaterialData.materials[instanceID].clothDiffuseRoughness.a;
    }
    prd.albedoRoughness = vec4(pureEmissive ? vec3(0.0) : albedo.rgb * (1.0 - metallic), roughness);
    if (pureEmissive)
    {
        prd.emissiveRadiance = vec4(
            texture(PBRTextures[nonuniformEXT(textureIndex)], uv).rgb * instanceGIEmissionData.emissionScale[instanceID].rgb,
            instanceGIEmissionData.emissionScale[instanceID].w);
    }
    else if (pbrEmissive)
    {
        prd.emissiveRadiance = vec4(
            texture(PBRTextures[nonuniformEXT(textureIndex + AO_INDEX)], uv).rgb * instanceGIEmissionData.emissionScale[instanceID].rgb,
            instanceGIEmissionData.emissionScale[instanceID].w);
    }
}
