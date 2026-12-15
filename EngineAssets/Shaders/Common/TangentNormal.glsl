#ifndef VANS_TANGENT_NORMAL_GLSL
#define VANS_TANGENT_NORMAL_GLSL
// Vulkan RG8 and BC5 views supply zero for the absent B component.
// Tangent XYZ uses encoded positive Z. Signed object-space billboards and
// coverage decals have their own RGBA decoding and never enter this path.
vec3 VansDecodeTangentNormal(vec3 encoded)
{
    vec2 xy = encoded.rg * 2.0 - 1.0;
    float z = encoded.b == 0.0 ? sqrt(max(0.0, 1.0 - dot(xy, xy))) : encoded.b * 2.0 - 1.0;
    return vec3(xy, z);
}
#endif
