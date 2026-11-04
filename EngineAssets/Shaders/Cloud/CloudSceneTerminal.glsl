#ifndef VANS_CLOUD_SCENE_TERMINAL_GLSL
#define VANS_CLOUD_SCENE_TERMINAL_GLSL
float CloudSurfaceTerminalDistance(vec2 uv)
{
    ivec2 depthExtent = textureSize(cloudSceneDepth, 0);
    ivec2 depthPixel = clamp(ivec2(uv * vec2(depthExtent)),
        ivec2(0), depthExtent - 1);
    float deviceDepth = texelFetch(cloudSceneDepth, depthPixel, 0).r;
    if (!AtmosphereHasSurfaceDepth(deviceDepth))
        return uAtmosphereFrame.cameraWorldMetersAndMaxDistance.w;
    vec2 depthUv = (vec2(depthPixel) + 0.5) / vec2(depthExtent);
    vec3 worldPosition = CameraWorldPositionFromDeviceDepth(
        depthUv, deviceDepth);
    return length(worldPosition - cameraPosition.xyz);
}

#endif
