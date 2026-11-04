#ifndef VANS_TRANSPARENCY_HAIR_TRANSPORT_GLSL
#define VANS_TRANSPARENCY_HAIR_TRANSPORT_GLSL
#include "TransparencyRecords.glsl"
TransparencyTransport TransparencyHairMeanTransport(vec4 accumulation,float opticalDepth)
{
    if (accumulation.a <= 0.0001) return TransparencyIdentity();
    float transmission = exp(-opticalDepth);
    return TransparencyTransport(accumulation.rgb/accumulation.a*(1.0-transmission),vec3(transmission));
}
// 查询直接消费采集的局部 C；T 继续来自完整 FP32 光学厚度，不逆解相机域均值。
TransparencyTransport TransparencyEvaluateHairInLocalSpace(VansTransparencySurfaceRecordGPU record)
{
    TransparencyTransport surface = TransparencyUnpackSurface(record);
    surface.transmittance = vec3(exp(-uintBitsToFloat(record.payloadIndex)));
    return surface;
}
#endif
