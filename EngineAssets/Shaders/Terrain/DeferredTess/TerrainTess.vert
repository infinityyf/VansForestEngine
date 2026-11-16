#version 450
#extension GL_GOOGLE_include_directive : require

#include "../../Common/CameraData.glsl"
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec3 inNormal;

layout(location = 3) in vec2 instanceOffset;
layout(location = 4) in float instanceScale;
layout(location = 5) in uint instanceEdgeFlags;
layout(location = 6) in vec2 instanceMorphRange;
layout(location = 7) in vec2 instanceHeightBounds;

layout(location = 0) out vec2 vsOutLocalXZ;
layout(location = 1) out vec2 vsOutOffset;
layout(location = 2) out float vsOutScale;
layout(location = 3) flat out uint vsOutEdgeFlags;
layout(location = 4) out vec2 vsOutMorphRange;
layout(location = 5) flat out uint vsOutClipMask;

uint TerrainOutsideClipPlanes(vec2 worldXZ)
{
    vec4 lower = VPMatrix * vec4(worldXZ.x, instanceHeightBounds.x, worldXZ.y, 1.0);
    vec4 upper = VPMatrix * vec4(worldXZ.x, instanceHeightBounds.y, worldXZ.y, 1.0);
    // Bound roundoff using the magnitudes before cancellation in the clip transform.
    float maxHeight = max(abs(instanceHeightBounds.x), abs(instanceHeightBounds.y));
    vec3 scale = abs(VPMatrix[0].xyw) * abs(worldXZ.x) + abs(VPMatrix[1].xyw) * maxHeight +
        abs(VPMatrix[2].xyw) * abs(worldXZ.y) + abs(VPMatrix[3].xyw);
    vec2 guard = (scale.xy + scale.z) * 0.000004 + vec2(0.001);
    bvec4 outside = lessThan(max(lower.wwww + vec4(lower.xy, -lower.xy),
        upper.wwww + vec4(upper.xy, -upper.xy)), -guard.xyxy);
    uvec4 bits = uvec4(outside) * uvec4(1u, 2u, 4u, 8u);
    return bits.x | bits.y | bits.z | bits.w;
}

void main()
{
    gl_Position = vec4(vec3(inPos), 1.0);
    vsOutLocalXZ = vec2(inPos.xz);
    vsOutOffset = instanceOffset;
    vsOutScale = instanceScale;
    vsOutEdgeFlags = instanceEdgeFlags;
    vsOutMorphRange = instanceMorphRange;
    vsOutClipMask = TerrainOutsideClipPlanes(vsOutLocalXZ * instanceScale + instanceOffset);
}
