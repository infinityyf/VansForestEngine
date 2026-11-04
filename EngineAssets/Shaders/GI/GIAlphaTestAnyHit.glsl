// PBR coverage: base-color A. Cloth coverage: dedicated opacity R (slot 2).
// Cloth also uses any-hit for single-sided rejection; its solid interior need
// not fetch coverage when cutoff is zero. Blended materials remain excluded.
#include "GITraceGeometry.glsl"
hitAttributeEXT vec2 attribs;

#include "GIInstanceMaterial.glsl"

layout(set = 0, binding = 50) uniform sampler2D PBRTextures[];


void main()
{
    const uint instanceID = gl_InstanceID;
    const uint packedTextureIndex = instanceMaterialData.materials[instanceID].packedTextureIndex;
    if (packedTextureIndex == 0xFFFFFFFFu)
        return;

    GIInstanceMaterial material = instanceMaterialData.materials[instanceID];
    if (GIRejectMaterialFace(material, gl_HitKindEXT != gl_HitKindBackFacingTriangleEXT))
    {
        ignoreIntersectionEXT;
        return;
    }
    if (instanceMaterialData.materials[instanceID].alphaCutoff <= 0.0)
        return;

    const uint textureIndex = GICoverageTextureIndex(material);
    if (textureIndex >= 2048u)
        return;

    const uint modelIndex = giTraceInstances.instances[instanceID];
    const vec3 barycentrics = vec3(1.0 - attribs.x - attribs.y, attribs.x, attribs.y);
    const vec2 uv = GITraceInterpolatedAttribute(modelIndex,
        GITraceTriangle(modelIndex,uint(gl_PrimitiveID)),barycentrics,1u).xy;

    const vec4 coverageSample = textureLod(PBRTextures[nonuniformEXT(textureIndex)], uv, 0.0);
    if (GIRejectMaterialCoverage(material, coverageSample))
        ignoreIntersectionEXT;
}
