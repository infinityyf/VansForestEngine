#version 450
#extension GL_GOOGLE_include_directive : require

#include "../../Common/CameraData.glsl"
#define TERRAIN_MATERIAL_DISPLACEMENT
#include "../TerrainCommon.glsl"

layout(triangles, equal_spacing, cw) in;

layout(location = 0) in vec2 tcsOutLocalXZ[];
layout(location = 1) patch in vec2 tcsPatchOffset;
layout(location = 2) patch in float tcsPatchScale;
layout(location = 3) patch in uint tcsPatchEdgeFlags;
layout(location = 4) patch in vec2 tcsPatchMorphRange;
layout(location = 5) in vec3 tcsShadowWorldPosition[];

layout(location = 0) out vec2 outUV;
layout(location = 1) out vec3 outWorldPos;
layout(location = 2) out vec4 motionCurrentClip;
layout(location = 3) out vec4 motionPreviousClip;
layout(location = 4) out vec2 outHeightDetailGradient;
layout(location = 5) out float outShadowHeightOffset;

void main()
{
    vec2 localXZ =
        gl_TessCoord.x * tcsOutLocalXZ[0] +
        gl_TessCoord.y * tcsOutLocalXZ[1] +
        gl_TessCoord.z * tcsOutLocalXZ[2];

    vec2 heightUV;
    float worldHeight;
    vec3 worldPos = TerrainBuildWorldPosition(
        localXZ,
        tcsPatchOffset,
        tcsPatchScale,
        tcsPatchEdgeFlags,
        tcsPatchMorphRange,
        heightUV,
        worldHeight);

    gl_Position = VPMatrix * vec4(worldPos, 1.0);
    motionCurrentClip = UnjitteredVPMatrix * vec4(worldPos, 1.0);
    motionPreviousClip = LastUnjitteredVPMatrix * vec4(worldPos, 1.0);
    outUV = heightUV;
    outWorldPos = worldPos;
    outHeightDetailGradient = TerrainMaterialHeightGradient(worldPos);
    // CSM casts the original triangle, without TES resampling or material displacement.
    float shadowHeight = dot(gl_TessCoord, vec3(tcsShadowWorldPosition[0].y,
        tcsShadowWorldPosition[1].y, tcsShadowWorldPosition[2].y));
    outShadowHeightOffset = worldPos.y - shadowHeight;
}
