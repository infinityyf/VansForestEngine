#ifndef VANS_RAIN_CAPTURE_PARAMETERS_GLSL
#define VANS_RAIN_CAPTURE_PARAMETERS_GLSL
layout(push_constant) uniform RainCaptureParameters
{
    uint firstToken; uint sourceMode; uint x; uint y; uint width; uint height;
} rainCapture;
#endif
