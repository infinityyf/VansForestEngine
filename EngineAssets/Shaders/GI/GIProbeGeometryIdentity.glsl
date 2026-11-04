#ifndef GI_PROBE_GEOMETRY_IDENTITY_GLSL_INCLUDED
#define GI_PROBE_GEOMETRY_IDENTITY_GLSL_INCLUDED
#include "GIProbeGeometryTypes.glsl"
#ifndef GI_GEOMETRY_CACHE_ACCESS
#define GI_GEOMETRY_CACHE_ACCESS readonly
#endif
layout(set=1,binding=19,std430) GI_GEOMETRY_CACHE_ACCESS buffer GeometryIdentities
{
    GIProbeGeometryIdentity values[];
} geometryIdentities;
#endif
