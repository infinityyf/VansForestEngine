#include "../Common/TangentNormal.glsl"
#include "ReflectionProbeCaptureMaterial.glsl"
#include "ReflectionProbeCaptureLighting.glsl"
#include "../BRDF/TreeLeafData.glsl"

layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(location = 2) in vec2 fragUV;
layout(location = 3) in vec3 worldTangent;
layout(location = 4) in vec3 worldBitangent;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform CaptureDraw
{
    mat4 model;
    vec4 albedo;
    vec4 emissive;
    vec4 params;
} drawData;

#ifdef CLOTH_PROBE_CAPTURE
#define CLOTH_TEXTURE_SET 2
#include "../Cloth/ClothSurface.glsl"
#endif

void main()
{
    vec3 geometricNormal = normalize(worldNormal);
    float footprint = max(length(dFdx(worldPosition)), length(dFdy(worldPosition)));
#ifdef CLOTH_PROBE_CAPTURE
    int mi = int(round(drawData.params.w));
    MaterialPayload material = materialDataBuffer.materials[mi];
    ClothMaterialPayload cloth = GetClothMaterialPayload(mi);
    vec3 V = normalize(captureCamera.position.xyz - worldPosition);
    ClothSampledSurface surface = SampleClothSurface(material.albedo, material.roughness,
        material.ao, cloth, fragUV, 0.0, worldNormal, worldTangent, worldBitangent,
        gl_FrontFacing, V);
    vec3 N = surface.shading.normal;
    vec3 direct = vec3(0.0);
    if (captureSun.directionIntensity.w > 0.0)
    {
        vec3 diffuse, specular;
        DirectBRDF_Cloth(surface.shading, cloth, surface.tangent, captureSun.directionIntensity.xyz, diffuse, specular);
        direct = (diffuse + specular) * captureSun.color.rgb * captureSun.directionIntensity.w *
            DirectionalShadow(worldPosition, worldNormal);
    }
    for (int i = 0; i < capturePunctual.info.x; ++i)
    {
        vec3 L;
        vec3 radiance = CapturePunctualRadiance(i, worldPosition, N, geometricNormal, footprint, false, L);
        if (!any(greaterThan(radiance, vec3(0.0)))) continue;
        vec3 diffuse, specular;
        DirectBRDF_Cloth(surface.shading, cloth, surface.tangent, L, diffuse, specular);
        direct += (diffuse + specular) * radiance;
    }
#ifndef VANS_NO_RECT_LIGHT
    // 布料的离线反弹沿既有 diffuse 契约，面积几何和发光分布与实时路径共用。
    for (int i = 0; i < capturePunctual.info.w; ++i)
        direct += surface.shading.albedo * ClothDiffuseReflectanceScale(max(dot(N, V), 1e-4), cloth) *
            (vec3(1.0) - cloth.transmittanceRoughness.rgb) *
            CaptureRectDiffuseRadiance(i, worldPosition, N, geometricNormal, footprint);
#endif
    float NoV = max(dot(N, V), 1e-4);
    vec3 tau = cloth.transmittanceRoughness.rgb;
    // Probe capture records outgoing radiance without recursive specular IBL,
    // matching this pass's existing diffuse-bounce contract.
      vec3 indirect = surface.shading.albedo * ClothDiffuseReflectanceScale(NoV, cloth) *
          (vec3(1.0) - tau) * SampleIndirectDiffuseRadiance(worldPosition, N);
    if (Max3Cloth(tau) > 0.0)
        indirect += tau * GI_BlendRegionLighting(worldPosition, GIReceiverNormals(-N, -N), 0.0);
    outColor = vec4(max(direct + indirect * surface.ao, vec3(0.0)), 1.0);
#else
    int materialIndex = int(round(drawData.params.w));
    if (drawData.params.x > 0.5)
    {
        vec3 emissive = drawData.emissive.rgb;
        if (materialIndex >= 0)
            emissive *= texture(globalPBRTextures[nonuniformEXT(materialIndex * 5)], fragUV).rgb;
        outColor = vec4(max(emissive, vec3(0.0)), 1.0);
        return;
    }

    vec3 baseColor = max(drawData.albedo.rgb, vec3(0.0));
    float roughness = clamp(drawData.params.y, 0.045, 1.0);
    float metallic = clamp(drawData.params.z, 0.0, 1.0);
    vec3 dielectricF0 = vec3(0.04);
    vec3 N = normalize(worldNormal);

    if (materialIndex >= 0)
    {
        int mi = nonuniformEXT(materialIndex);
        MaterialPayload material = materialDataBuffer.materials[mi];
        vec4 baseColorTexel = texture(globalPBRTextures[nonuniformEXT(mi * 5)], fragUV);
        if (baseColorTexel.a < material.alphaCutoff) discard;
        baseColor = max(material.albedo.rgb * baseColorTexel.rgb, vec3(0.0));
        vec4 metallicTexel = texture(globalPBRTextures[nonuniformEXT(mi * 5 + 2)], fragUV);
        metallic = clamp(material.metallic * metallicTexel.r, 0.0, 1.0);
        dielectricF0 = VansPbrDielectricF0(VansResolvePbrSpecular(material.albedo.w, metallicTexel.g));
        roughness = clamp(material.roughness *
            texture(globalPBRTextures[nonuniformEXT(mi * 5 + 3)], fragUV).r, 0.045, 1.0);

        vec3 tangentNormal = VansDecodeTangentNormal(texture(globalPBRTextures[nonuniformEXT(mi * 5 + 1)], fragUV).xyz);
        vec3 T = worldTangent - N * dot(worldTangent, N);
        vec3 B = worldBitangent - N * dot(worldBitangent, N);
        float tangentLength2 = dot(T, T);
        float bitangentLength2 = dot(B, B);
        if (tangentLength2 > 1e-6 && bitangentLength2 > 1e-6)
            N = normalize(mat3(T * inversesqrt(tangentLength2),
                B * inversesqrt(bitangentLength2), N) * tangentNormal);
    }

#ifndef VANS_NO_FOLIAGE_TRANSMISSION
    if (materialIndex >= 0 && VansHasSubsurfaceTexture(materialDataBuffer.materials[materialIndex].albedo.w))
    {
        vec4 subsurface = texture(globalPBRTextures[nonuniformEXT(materialIndex * 5 + 4)], fragUV);
        TreeLeafMaterialPayload leaf = GetTreeLeafMaterialPayload(materialIndex);
        CaptureFoliage foliage = CaptureFoliage(subsurface.rgb * leaf.subsurfaceColorAndStrength.rgb * leaf.subsurfaceColorAndStrength.a,
            leaf.scattering.x, leaf.scattering.y, leaf.scattering.z, true);
        outColor = vec4(max(ShadeCaptureSurface(worldPosition, geometricNormal, N, baseColor, roughness, 0.0,
            subsurface.a, footprint, foliage, 1.0, dielectricF0), vec3(0.0)), 1.0);
        return;
    }
#endif
    vec3 radiance = ShadeCapturePbr(worldPosition, geometricNormal, N, baseColor, roughness, metallic, 1.0, footprint, dielectricF0);
    outColor = vec4(max(radiance + drawData.emissive.rgb, vec3(0.0)), 1.0);
#endif
}
