#ifndef VANS_CAMERA_RECONSTRUCTION_GLSL
#define VANS_CAMERA_RECONSTRUCTION_GLSL
vec3 CameraViewPositionFromDeviceDepth(vec2 uv,float deviceDepth)
{
    vec2 ndc=uv*2.0-1.0;
    ndc.y*=-1.0;
    vec4 viewPosition=InverseProjectionMatrix*vec4(ndc,deviceDepth,1.0);
    viewPosition/=max(abs(viewPosition.w),1.0e-6);
    return viewPosition.xyz;
}
vec3 CameraWorldPositionFromDeviceDepth(vec2 uv,float deviceDepth)
{
    return (InverseViewMatrix*vec4(CameraViewPositionFromDeviceDepth(uv,deviceDepth),1.0)).xyz;
}
#endif
