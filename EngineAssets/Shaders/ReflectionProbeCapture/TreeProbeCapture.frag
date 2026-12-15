#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "../Common/TangentNormal.glsl"
#include "ReflectionProbeTreeMaterial.glsl"

layout(location = 0) in vec2 surfaceUV;
layout(location = 1) in vec3 worldPosition;
layout(location = 2) in vec3 worldNormal;
layout(location = 3) in vec3 worldTangent;
layout(location = 4) in vec3 worldBitangent;
layout(location = 0) out vec4 outColor;

void main()
{
    float footprint = max(length(dFdx(worldPosition)), length(dFdy(worldPosition)));
    int materialIndex = treeDraw.material.x;
    MaterialPayload material = materialDataBuffer.materials[materialIndex];
    TreeLeafMaterialPayload leaf = GetTreeLeafMaterialPayload(materialIndex);
    bool isLeaf = treeDraw.material.y != 0;
    int slot = materialIndex * 5;
    vec4 color = texture(globalPBRTextures[nonuniformEXT(slot)], surfaceUV);
    if (isLeaf && color.a < clamp(leaf.scattering.w, 0.0, 1.0)) discard;
    vec3 normalTexel = VansDecodeTangentNormal(texture(globalPBRTextures[nonuniformEXT(slot + 1)], surfaceUV).rgb);
    float metallic = material.metallic * texture(globalPBRTextures[nonuniformEXT(slot + 2)], surfaceUV).r;
    vec4 roughness = texture(globalPBRTextures[nonuniformEXT(slot + 3)], surfaceUV);
    vec4 ao = texture(globalPBRTextures[nonuniformEXT(slot + 4)], surfaceUV);
    bool packedMask = roughness.r < 0.02 && ao.r < 0.02 && max(roughness.g, ao.g) > 0.02;
    float translucencyMask = ao.g > 0.001 ? ao.g : 1.0;
    float translucency = isLeaf ? clamp(translucencyMask * leaf.subsurfaceColorAndStrength.a, 0.0, 1.0) : 0.0;
    vec3 geometric = normalize(worldNormal);
    vec3 normal = normalize(mat3(normalize(worldTangent), normalize(worldBitangent), geometric) * normalTexel);
    if (!gl_FrontFacing) { geometric = -geometric; normal = -normal; }
    outColor = ShadeCaptureTree(worldPosition, geometric, normal, material.albedo.rgb * color.rgb,
        material.roughness * (packedMask ? 1.0 - roughness.a : roughness.r), isLeaf ? 0.0 : metallic,
        material.ao * (packedMask ? ao.g : ao.r), translucency, footprint, leaf, 1.0);
}
