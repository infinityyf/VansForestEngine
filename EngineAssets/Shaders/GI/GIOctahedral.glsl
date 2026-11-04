#ifndef GI_OCTAHEDRAL_GLSL_INCLUDED
#define GI_OCTAHEDRAL_GLSL_INCLUDED
vec2 GI_SignNotZero(vec2 v)
{
    return vec2(v.x >= 0.0 ? 1.0 : -1.0,
        v.y >= 0.0 ? 1.0 : -1.0);
}

vec2 GI_OctahedralEncode(vec3 n)
{
    n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
    vec2 p = n.xz;
    if (n.y < 0.0)
        p = (1.0 - abs(p.yx)) * GI_SignNotZero(p);
    return p * 0.5 + 0.5;
}

vec3 GI_OctahedralDecode(vec2 e)
{
    vec2 f = e * 2.0 - 1.0;
    vec3 n = vec3(f.x, 1.0 - abs(f.x) - abs(f.y), f.y);
    if (n.y < 0.0)
        n.xz = (1.0 - abs(n.zx)) * GI_SignNotZero(n.xz);
    return normalize(n);
}

#endif
