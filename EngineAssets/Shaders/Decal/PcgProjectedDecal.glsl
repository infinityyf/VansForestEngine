#ifndef VANS_PCG_PROJECTED_DECAL_GLSL
#define VANS_PCG_PROJECTED_DECAL_GLSL
#include "../Common/TangentNormal.glsl"

#include "PcgDecalSurface.glsl"

// The caller supplies globalPBRTextures and the world-space sampling footprint.
// Raster and RVT callers choose their footprints independently.
struct VansPcgDecalTriangle
{
    vec4 originDepth;
    vec3 edge1;
    vec3 edge2;
    vec4 uv01;
    vec2 uv2;
};

struct VansPcgDecalProjection
{
    vec2 uv;
    vec2 uvDx;
    vec2 uvDy;
    vec2 uvEdge1;
    vec2 uvEdge2;
};

bool VansProjectPcgDecal(VansPcgDecalTriangle triangle, vec3 position,
    vec3 positionDx, vec3 positionDy, out VansPcgDecalProjection projected)
{
    // The proxy bounds raster coverage. The original strip projects along -Y.
    vec3 local = position - triangle.originDepth.xyz;
    float determinantXZ = triangle.edge1.x * triangle.edge2.z - triangle.edge1.z * triangle.edge2.x;
    if (abs(determinantXZ) < 1e-8)
        return false;
    vec2 bary = vec2(local.x * triangle.edge2.z - local.z * triangle.edge2.x,
        triangle.edge1.x * local.z - triangle.edge1.z * local.x) / determinantXZ;
    if (any(lessThan(bary, vec2(0.0))) || bary.x + bary.y > 1.0)
        return false;
    float below = bary.x * triangle.edge1.y + bary.y * triangle.edge2.y - local.y;
    if (below < 0.0 || below > triangle.originDepth.w)
        return false;

    projected.uvEdge1 = triangle.uv01.zw - triangle.uv01.xy;
    projected.uvEdge2 = triangle.uv2 - triangle.uv01.xy;
    projected.uv = triangle.uv01.xy + bary.x * projected.uvEdge1 + bary.y * projected.uvEdge2;
    vec2 baryDx = vec2(positionDx.x * triangle.edge2.z - positionDx.z * triangle.edge2.x,
        triangle.edge1.x * positionDx.z - triangle.edge1.z * positionDx.x) / determinantXZ;
    vec2 baryDy = vec2(positionDy.x * triangle.edge2.z - positionDy.z * triangle.edge2.x,
        triangle.edge1.x * positionDy.z - triangle.edge1.z * positionDy.x) / determinantXZ;
    projected.uvDx = baryDx.x * projected.uvEdge1 + baryDx.y * projected.uvEdge2;
    projected.uvDy = baryDy.x * projected.uvEdge1 + baryDy.y * projected.uvEdge2;
    return true;
}

bool VansPcgDecalAxes(VansPcgDecalTriangle triangle, VansPcgDecalProjection projected,
    out vec3 directionU, out vec3 directionV)
{
    vec2 duv1 = projected.uvEdge1;
    vec2 duv2 = projected.uvEdge2;
    float determinantUV = duv1.x * duv2.y - duv1.y * duv2.x;
    if (abs(determinantUV) < 1e-8)
        return false;
    directionU = (triangle.edge1 * duv2.y - triangle.edge2 * duv1.y) / determinantUV;
    directionV = (triangle.edge2 * duv1.x - triangle.edge1 * duv2.x) / determinantUV;
    return true;
}

bool VansSamplePcgRoadDecal(VansPcgDecalTriangle triangle, VansPcgDecalProjection projected,
    int materialIndex, vec3 colorFactor, float roughnessFactor, out VansPcgRoadDecalInputs sampled)
{
    if (!VansPcgDecalAxes(triangle, projected, sampled.directionU, sampled.directionV))
        return false;

    int firstTexture = materialIndex * 5;
    sampled.albedo = colorFactor * textureGrad(globalPBRTextures[nonuniformEXT(firstTexture)],
        projected.uv, projected.uvDx, projected.uvDy).rgb;
    sampled.tangentNormal = VansDecodeTangentNormal(textureGrad(globalPBRTextures[nonuniformEXT(firstTexture + 1)],
        projected.uv, projected.uvDx, projected.uvDy).xyz);
    sampled.roughness = roughnessFactor * textureGrad(globalPBRTextures[nonuniformEXT(firstTexture + 3)],
        projected.uv, projected.uvDx, projected.uvDy).r;
    sampled.coverage = smoothstep(0.0, 0.06, projected.uv.x) *
        (1.0 - smoothstep(0.94, 1.0, projected.uv.x));
    return true;
}

float VansPcgDecalEdgeNoiseHash(vec2 p)
{
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float VansPcgDecalEdgeNoise(vec2 p)
{
    vec2 cell = floor(p);
    vec2 fraction = fract(p);
    fraction = fraction * fraction * (3.0 - 2.0 * fraction);
    return mix(mix(VansPcgDecalEdgeNoiseHash(cell), VansPcgDecalEdgeNoiseHash(cell + vec2(1.0, 0.0)), fraction.x),
        mix(VansPcgDecalEdgeNoiseHash(cell + vec2(0.0, 1.0)), VansPcgDecalEdgeNoiseHash(cell + vec2(1.0, 1.0)), fraction.x),
        fraction.y);
}

bool VansSamplePcgMaterialDecal(VansPcgDecalTriangle triangle, VansPcgDecalProjection projected,
    vec3 fadeRange, vec3 position, vec3 positionDx, vec3 positionDy, vec3 geometricNormal, vec3 response,
    vec4 materialValues[8], ivec4 textureIndices, out VansPcgDecalModifier modifier)
{
    float edgeFade = 1.0;
    float sideFadeFraction = materialValues[3].y;
    if (sideFadeFraction > 0.0)
        edgeFade = min(edgeFade, clamp(min(projected.uv.x, 1.0 - projected.uv.x) / sideFadeFraction, 0.0, 1.0));
    float endFadeMeters = materialValues[3].z;
    if (endFadeMeters > 0.0 && fadeRange.z > 0.0 && fadeRange.y != 0.0)
    {
        float alongMeters = clamp((projected.uv.y - fadeRange.x) * fadeRange.y, 0.0, 1.0) * fadeRange.z;
        edgeFade = min(edgeFade, clamp(min(alongMeters, fadeRange.z - alongMeters) / endFadeMeters, 0.0, 1.0));
    }

    float noiseStrength = materialValues[3].w;
    int noiseIndex = int(round(materialValues[5].x));
    if (edgeFade > 0.0 && edgeFade < 1.0 && noiseStrength > 0.0)
    {
        float noiseScale = materialValues[4].x;
        vec2 noiseUV = position.xz * noiseScale;
        float noise = noiseIndex >= 0 ?
            textureGrad(globalPBRTextures[nonuniformEXT(noiseIndex)], noiseUV,
                positionDx.xz * noiseScale, positionDy.xz * noiseScale).r :
            VansPcgDecalEdgeNoise(noiseUV);
        edgeFade = clamp(edgeFade + (noise - 0.5) * noiseStrength * 4.0 * edgeFade * (1.0 - edgeFade), 0.0, 1.0);
    }
    edgeFade = edgeFade * edgeFade * (3.0 - 2.0 * edgeFade);

    if (materialValues[2].y >= 0.5)
    {
        projected.uv = projected.uv.yx;
        projected.uvDx = projected.uvDx.yx;
        projected.uvDy = projected.uvDy.yx;
        projected.uvEdge1 = projected.uvEdge1.yx;
        projected.uvEdge2 = projected.uvEdge2.yx;
    }
    float crossScale = materialValues[2].w;
    projected.uv.y = projected.uv.y * crossScale + materialValues[3].x;
    projected.uvDx.y *= crossScale;
    projected.uvDy.y *= crossScale;
    projected.uvEdge1.y *= crossScale;
    projected.uvEdge2.y *= crossScale;
    vec3 directionU;
    vec3 directionV;
    if (!VansPcgDecalAxes(triangle, projected, directionU, directionV))
        return false;

    vec4 colorSample = textureGrad(globalPBRTextures[nonuniformEXT(textureIndices.x)],
        projected.uv, projected.uvDx, projected.uvDy);
    vec4 normalSample = textureGrad(globalPBRTextures[nonuniformEXT(textureIndices.y)],
        projected.uv, projected.uvDx, projected.uvDy);
    vec4 roughnessSample = textureGrad(globalPBRTextures[nonuniformEXT(textureIndices.z)],
        projected.uv, projected.uvDx, projected.uvDy);
    vec3 fourthSample = textureGrad(globalPBRTextures[nonuniformEXT(textureIndices.w)],
        projected.uv, projected.uvDx, projected.uvDy).rgb;
    bool coverageIsAO = materialValues[2].z >= 0.5;
    vec3 coverageMask = coverageIsAO ? vec3(1.0) : fourthSample;
    vec3 coverage = DecalAttributeCoverage(vec3(colorSample.a, normalSample.a, roughnessSample.a),
        coverageMask, materialValues[0].a, materialValues[1].yzw, response) * edgeFade;
    if (all(lessThanEqual(coverage, vec3(0.0))))
        return false;

    mat3 tangentFrame = VansPcgDecalTangentFrame(geometricNormal, directionU, directionV);
    vec3 normalWS = DecalSafeNormal(tangentFrame * (normalSample.rgb * 2.0 - 1.0), geometricNormal);
    modifier.color = vec4(clamp(materialValues[0].rgb * colorSample.rgb, 0.0, 1.0), coverage.x);
    modifier.normal = vec4(normalWS, coverage.y);
    // G is AO and B is its coverage selector before fixed-function blending.
    modifier.roughness = vec4(clamp(materialValues[1].x * roughnessSample.r, 0.0, 1.0),
        coverageIsAO ? fourthSample.r : 0.0, coverageIsAO ? 1.0 : 0.0, coverage.z);
    return true;
}

#endif
