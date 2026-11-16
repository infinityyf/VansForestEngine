#ifndef VANS_PCG_RVT_DECAL_COMPOSITION_GLSL
#define VANS_PCG_RVT_DECAL_COMPOSITION_GLSL

#include "PcgDecalSurface.glsl"

VansPcgDecalModifier VansEmptyPcgDecalModifier()
{
    return VansPcgDecalModifier(vec4(0.0), vec4(0.0), vec4(0.0));
}

vec4 VansPremultiplyPcgDecal(vec4 value)
{
    return vec4(value.rgb * value.a, value.a);
}

// Both buckets lose the same coverage to the front contribution. Only the
// bucket owning that contribution receives its premultiplied payload.
void VansCompositePcgRvtDecal(inout VansPcgDecalModifier road, inout VansPcgDecalModifier material,
    VansPcgDecalModifier front, bool isRoad)
{
    vec3 remaining = 1.0 - vec3(front.color.a, front.normal.a, front.roughness.a);
    road = VansPcgDecalModifier(road.color * remaining.x, road.normal * remaining.y,
        road.roughness * remaining.z);
    material = VansPcgDecalModifier(material.color * remaining.x, material.normal * remaining.y,
        material.roughness * remaining.z);
    VansPcgDecalModifier contribution = VansPcgDecalModifier(VansPremultiplyPcgDecal(front.color),
        VansPremultiplyPcgDecal(front.normal), VansPremultiplyPcgDecal(front.roughness));
    if (isRoad)
    {
        road.color += contribution.color;
        road.normal += contribution.normal;
        road.roughness += contribution.roughness;
    }
    else
    {
        material.color += contribution.color;
        material.normal += contribution.normal;
        material.roughness += contribution.roughness;
    }
}

#endif
