#include "Common.glsl"

vec4 SSRReflection(vec4 h)
{
    vec3 color = h.a > 1e-4 ? KarisInverseTonemap(h.rgb) / h.a : vec3(0.0);
    return vec4(color, h.a);
}
