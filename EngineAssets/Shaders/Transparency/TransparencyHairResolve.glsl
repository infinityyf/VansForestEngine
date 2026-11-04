#ifndef VANS_TRANSPARENCY_HAIR_RESOLVE_GLSL
#define VANS_TRANSPARENCY_HAIR_RESOLVE_GLSL
#include "TransparencyHairTransport.glsl"
layout(set=1, binding=1) uniform sampler2D transparencyHairLighting;

// Hair 前端保存近层 alpha 加权的相机空间光照统计量，包含逐片元介质前缀。
// 它不是 raw radiance，不能再次应用表面前缀，也不对浓雾透射率求逆。
// 全部发丝以真实 depth/token/FP32 tau 参与排序，共用现有 ShortCut 均值近似。
TransparencyTransport TransparencyEvaluateHairInCameraSpace(VansTransparencySurfaceRecordGPU record,uvec2 pixel)
{
    vec4 accumulation = texelFetch(transparencyHairLighting,ivec2(pixel),0);
    return TransparencyHairMeanTransport(accumulation,uintBitsToFloat(record.payloadIndex));
}
#endif
