#ifndef VANS_CUSTOM_TRANSPARENT_SURFACE_GLSL
#define VANS_CUSTOM_TRANSPARENT_SURFACE_GLSL
#include "../Common/CustomMaterialData.glsl"

// Forward 与 Capture 共用的唯一材质求值；只返回未加雾的直通 RGB 与覆盖率。
vec4 EvaluateCustomTransparentSurface()
{
    CustomMaterialPayload material = customMaterialDataBuffer.materials[VansGetDrawData().materialIndex];
    return vec4(material.values[0].rgb, clamp(material.values[1].x, 0.0, 1.0));
}
#endif
