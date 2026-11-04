#ifndef VANS_TRANSPARENCY_RAIN_PARAMETERS_GLSL
#define VANS_TRANSPARENCY_RAIN_PARAMETERS_GLSL
#include "TransparencyRainTransportLayout.h"
#include "TransparencyMetadata.glsl"
layout(std430,set=0,binding=VANS_TRANSPARENCY_RAIN_BINDING_PARAMETERS) readonly buffer RainTransportParameters
{
    VansTransparencyRainHeaderGPU header;
#include "../PostProcess/DepthOfField/DepthOfFieldParameterFields.glsl"
} rainTransport;
bool RainSourceOverflow() { return transparencyMetadata[rainTransport.header.stateOffset+1u]!=0u; }
#endif
