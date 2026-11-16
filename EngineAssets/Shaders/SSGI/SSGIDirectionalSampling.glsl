#ifndef SSGI_DIRECTIONAL_SAMPLING_GLSL
#define SSGI_DIRECTIONAL_SAMPLING_GLSL
#include "../GI/GIOctahedral.glsl"
// 完整 8x8 角域参考；16 像素布点是待实景比较的参数，不代表已接受。
const uint SSGI_DIRECTIONAL_COUNT=64u;
const uint SSGI_DIRECTIONAL_TILE_SIZE=16u;
// 八面体 fold 两侧分别用球面三角形面积积分，四象限镜像，面积总和为 4π。
const float SSGI_DIRECTIONAL_SOLID_ANGLE[16]=float[](
    0.14069290106, 0.23159693202, 0.18760899700, 0.10531181652,
    0.23159693202, 0.28723574278, 0.19914400839, 0.18760899700,
    0.18760899700, 0.19914400839, 0.28723574278, 0.23159693202,
    0.10531181652, 0.18760899700, 0.23159693202, 0.14069290106
);
vec3 SSGI_DirectionalDirection(uint direction)
{
    return GI_OctahedralDecode((vec2(direction%8u,direction/8u)+0.5)/8.0);
}
float SSGI_DirectionalSolidAngle(uint direction)
{
    uvec2 p=uvec2(direction%8u,direction/8u);
    p=uvec2(p.x<4u?3u-p.x:p.x-4u,p.y<4u?3u-p.y:p.y-4u);
    return SSGI_DIRECTIONAL_SOLID_ANGLE[p.y*4u+p.x];
}
#endif
