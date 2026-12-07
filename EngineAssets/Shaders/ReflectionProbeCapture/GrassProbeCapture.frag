#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "ReflectionProbeCaptureLighting.glsl"
#include "ReflectionProbeGrassDraw.glsl"
#include "../Grass/GrassSurfaceNormal.glsl"

layout(location = 0) in vec2 surfaceUV;
layout(location = 1) in vec3 surfaceNormal;
layout(location = 2) in vec3 worldPosition;
layout(location = 0) out vec4 outColor;
layout(set = 3, binding = 0) uniform sampler2D grassAlbedo;
layout(set = 3, binding = 1) uniform sampler2D grassNormal;
layout(set = 3, binding = 2) uniform sampler2D grassRoughness;
layout(set = 3, binding = 3) uniform sampler2D grassTranslucency;
layout(set = 3, binding = 4) uniform sampler2D grassAO;

float CaptureGrassAlphaThreshold(float mip)
{
    // A minified alpha mask measures the fraction of a probe texel covered by grass.
    const uint bayer[16] = uint[16](0u, 8u, 2u, 10u, 12u, 4u, 14u, 6u,
        3u, 11u, 1u, 9u, 15u, 7u, 13u, 5u);
    uvec2 pixel = uvec2(gl_FragCoord.xy) & 3u;
    float coverage = (float(bayer[pixel.y * 4u + pixel.x]) + 0.5) / 16.0;
    return mix(0.5, coverage, smoothstep(1.0, 3.0, mip));
}

void main()
{
    vec3 dx = dFdx(worldPosition), dy = dFdy(worldPosition);
    vec3 toProbe = captureCamera.position.xyz - worldPosition;
    mat3 frame = GrassTangentFrame(surfaceNormal, dx, dy, dFdx(surfaceUV), dFdy(surfaceUV));
    vec3 normal = GrassMappedNormal(frame, texture(grassNormal, surfaceUV).rgb,
        grassDraw.skinAndMaterial.z, GrassIsBackFace(frame[2], dx, dy, toProbe));
    float roughness = clamp(texture(grassRoughness, surfaceUV).r, 0.045, 1.0);
    vec3 nx = dFdx(normal), ny = dFdy(normal);
    roughness = sqrt(clamp(roughness * roughness + min(0.5 * (dot(nx, nx) + dot(ny, ny)), 0.18), 0.002025, 1.0));
    vec4 color = texture(grassAlbedo, surfaceUV);
    float ao = mix(1.0, clamp(texture(grassAO, surfaceUV).r, 0.0, 1.0), grassDraw.skinAndMaterial.w);
    float transmission = clamp(texture(grassTranslucency, surfaceUV).r * grassDraw.lighting.x, 0.0, 1.0);
    if (color.a < CaptureGrassAlphaThreshold(textureQueryLod(grassAlbedo, surfaceUV).x))
        discard;
    CaptureFoliage foliage = CaptureFoliage(color.rgb * transmission, 0.35, max(roughness, 0.4), 1.0, true);
    vec3 radiance = ShadeCaptureSurface(worldPosition, frame[2], normal, color.rgb, roughness, 0.0,
        ao * clamp(grassDraw.lighting.y, 0.0, 2.0), max(length(dx), length(dy)), foliage, 1.0, vec3(0.04));
    outColor = vec4(max(radiance, vec3(0.0)), 1.0);
}
