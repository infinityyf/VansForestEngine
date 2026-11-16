#ifndef TREE_SHADOW_BILLBOARD_GLSL
#define TREE_SHADOW_BILLBOARD_GLSL

#include "TreeBillboardViews.glsl"

vec3 TreeShadowBillboardPosition(mat4 model, vec3 lightDirection, vec3 anchor,
    vec2 vertex, out uint tileIndex)
{
    vec3 direction = normalize(lightDirection);
    mat3 basis = mat3(model);
    vec3 localDirection = normalize(inverse(basis) * direction);
    tileIndex = TreeBillboardSelectView(localDirection, TreeBillboardViewCount);
    mat3 capture = TreeBillboardBasis(TreeBillboardDirection(tileIndex));
    vec3 right = basis * capture[0];
    vec3 up = basis * capture[1];
    right -= direction * dot(right, direction);
    up -= direction * dot(up, direction);
    vec3 center = (model * vec4(anchor, 1)).xyz;
    vec3 root = -basis * anchor;
    root -= direction * dot(root, direction);
    vec3 rootOnImage = right * dot(-anchor, capture[0]) + up * dot(-anchor, capture[1]);
    return center + right * vertex.x + up * vertex.y + root - rootOnImage;
}

#endif
