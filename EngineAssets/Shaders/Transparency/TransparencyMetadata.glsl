#ifndef VANS_TRANSPARENCY_METADATA_GLSL
#define VANS_TRANSPARENCY_METADATA_GLSL
#include "TransparencyRecordLayout.h"
layout(std430, set=VANS_TRANSPARENCY_SET, binding=VANS_TRANSPARENCY_BINDING_METADATA) buffer TransparencyMetadata
{
    uint transparencyMetadata[];
};
#endif
