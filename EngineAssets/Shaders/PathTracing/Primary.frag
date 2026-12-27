#version 460
layout(location=0) flat in uvec2 id;
layout(location=0) out uvec2 visibility;
layout(push_constant) uniform Primary { mat4 vp; vec2 offset; uint count, width; vec4 eye; } camera;
layout(set=0,binding=59,std430) buffer Layers { uvec2 z[]; };
void main()
{
    // Do not enable early depth tests. Every covered surface participates, including ties.
    uint p = uint(gl_FragCoord.y)*camera.width + uint(gl_FragCoord.x);
    uint d = floatBitsToUint(gl_FragCoord.z);
    uint old = atomicMax(z[p].x,d);
    if (old!=0u) atomicMax(z[p].y,min(old,d));
    gl_FragDepth = gl_FragCoord.z;
    visibility = id;
}
