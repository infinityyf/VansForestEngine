#ifndef VANS_TRANSPARENCY_FRAME_GLSL
#define VANS_TRANSPARENCY_FRAME_GLSL
#include "TransparencyRecordLayout.h"

// Metadata 的前 96 B；同一帧按录制顺序在 GPU 上更新。
layout(std430, set=VANS_TRANSPARENCY_SET, binding=VANS_TRANSPARENCY_BINDING_PARAMETERS) readonly buffer TransparencyParameters
{
    VansTransparencyCaptureParamsGPU transparencyFrame;
};
#endif
