#ifndef VANS_REFLECTION_CAPTURE_CAMERA_GLSL
#define VANS_REFLECTION_CAPTURE_CAMERA_GLSL

#ifndef REFLECTION_CAPTURE_SET
#define REFLECTION_CAPTURE_SET 1
#endif

layout(set = REFLECTION_CAPTURE_SET, binding = 0) uniform CaptureCamera
{
    mat4 viewProjection;
    mat4 inverseViewProjection;
    vec4 position;
} captureCamera;

#endif
