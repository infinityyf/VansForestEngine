#version 450
#extension GL_GOOGLE_include_directive : require
#include "ReflectionProbeTreeVertex.glsl"
#include "../Tree/TreeBillboardViews.glsl"

layout(location = 0) in vec4 position;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec2 tileUV;
layout(location = 1) flat out uint tileIndex;
layout(location = 2) out vec3 worldPosition;
layout(location = 3) flat out mat3 normalMatrix;

void main()
{
    mat4 model = instances[gl_InstanceIndex].modelMatrix;
    vec3 anchor = treeDraw.anchorRadius.xyz;
    vec3 center = (model * vec4(anchor, 1.0)).xyz;
    vec3 delta = captureCamera.position.xyz - center;
    vec3 view = dot(delta, delta) > 1e-12 ? normalize(delta) : vec3(0.0, 0.0, 1.0);
    mat3 inverseModel = inverse(mat3(model));
    tileIndex = TreeBillboardSelectView(normalize(inverseModel * view), TreeBillboardViewCount);
    mat3 basis = TreeBillboardBasis(TreeBillboardDirection(tileIndex));
    vec3 right = mat3(model) * basis[0];
    vec3 up = mat3(model) * basis[1];
    right -= view * dot(right, view);
    up -= view * dot(up, view);
    vec3 root = -mat3(model) * anchor;
    root -= view * dot(root, view);
    vec3 rootOnImage = right * dot(-anchor, basis[0]) + up * dot(-anchor, basis[1]);
    worldPosition = center + right * position.x + up * position.y + root - rootOnImage;
    normalMatrix = transpose(inverseModel);
    tileUV = uv;
    gl_Position = captureCamera.viewProjection * vec4(worldPosition, 1.0);
}
