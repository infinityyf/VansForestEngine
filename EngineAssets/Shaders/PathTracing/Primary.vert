#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_shader_16bit_storage : require

// Identical instance order, stream selection, index width and packed vertex layout to PTWorldTriangle.
struct Instance { mat4 objectToWorld; uvec4 geometry; mat4 toPrevious; };
struct Mesh { uvec4 offsets, formats; };
layout(set=0,binding=2,std430) readonly buffer Instances { Instance objects[]; };
layout(set=0,binding=3,std430) readonly buffer Vertices { uint16_t data[]; } vertices[];
layout(set=0,binding=4,std430) readonly buffer Indices { uint16_t data[]; } indices[];
layout(set=0,binding=5,std430) readonly buffer Layouts { Mesh meshes[]; };
layout(set=0,binding=58,std430) readonly buffer Bounds { float boxes[]; };
layout(push_constant) uniform Primary { mat4 vp; vec2 offset; uint count; uint width; vec4 eye; } camera;
layout(location=0) flat out uvec2 id;

vec3 position(uint mesh, uint index)
{
    Mesh m = meshes[mesh];
    bool narrow = m.formats.y != 0u;
    uint v = uint(indices[nonuniformEXT(mesh)].data[narrow ? index : 2u*index]);
    if (!narrow) v |= uint(indices[nonuniformEXT(mesh)].data[2u*index+1u]) << 16;
    uint first = (v*m.offsets.x+m.offsets.y)/2u;
    vec3 p;
    bool full = (m.formats.x & 1u) != 0u;
    for (uint i=0u; i<3u; ++i)
    {
        uint word = first + (full ? 2u*i : i);
        uint low = uint(vertices[nonuniformEXT(mesh)].data[word]);
        if (full) p[i] = uintBitsToFloat(low | (uint(vertices[nonuniformEXT(mesh)].data[word+1u]) << 16));
        else p[i] = unpackHalf2x16(low).x;
    }
    return p;
}

void main()
{
    uint instance = gl_InstanceIndex;
    uint index = gl_VertexIndex;
    vec3 world;
    if (instance < camera.count)
    {
        Instance item = objects[instance];
        // Widen projected edges slightly to veto unresolved subpixel occluders.
        // Shading still requires an interior intersection of the unexpanded triangle.
        uint first = index-index%3u;
        vec4 p[3];
        for (uint i=0u;i<3u;++i)
        {
            vec3 v = position(item.geometry.x,first+i);
            p[i] = camera.vp * (item.objectToWorld * vec4(v,1.0));
        }
        uint k = index%3u;
        vec4 clip = p[k];
        gl_Position = vec4(clip.x,-clip.y,1e-6,clip.w);
        gl_Position.xy += camera.offset*clip.w;
        id = uvec2(instance+1u,first/3u);
        if (min(p[0].w,min(p[1].w,p[2].w))>1e-5)
        {
            vec4 next = p[(k+1u)%3u], last = p[(k+2u)%3u];
            vec2 a = next.xy/next.w-clip.xy/clip.w;
            vec2 b = last.xy/last.w-clip.xy/clip.w;
            float crossAB = a.x*b.y-a.y*b.x;
            float la = length(a), lb = length(b);
            if (abs(crossAB)>1e-17)
            {
                // Move the corner out along both edge half-planes. Bound the miter at acute angles.
                float s = min(0.25/abs(crossAB),3.0/max(length(a*lb+b*la),1e-20))/float(camera.width);
                gl_Position.xy -= vec2(1,-1)*(a*lb+b*la)*s*clip.w;
                float shift = ((1.0-clip.w/next.w)*lb+(1.0-clip.w/last.w)*la)*s;
                gl_Position.z *= 1.0+clamp(shift,-0.01,0.01);
            }
        }
        return;
    }
    else
    {
        // An AABB only vetoes reuse. The actual terrain remains a procedural ray hit.
        id = uvec2(0);
        uint b = 6u*(instance-camera.count);
        vec3 lo = vec3(boxes[b], boxes[b+1], boxes[b+2]) - 0.001;
        vec3 hi = vec3(boxes[b+3], boxes[b+4], boxes[b+5]) + 0.001;
        if (all(greaterThanEqual(camera.eye.xyz,lo)) && all(lessThanEqual(camera.eye.xyz,hi)))
        {
            vec2 p = vec2((index<<1u)&2u,index&2u);
            gl_Position = vec4(2.0*p-1.0,1.0,1.0);
            return;
        }
        const uint corners[36] = uint[](0,1,2, 2,1,3, 4,5,6, 6,5,7, 0,1,4, 4,1,5,
            2,3,6, 6,3,7, 0,2,4, 4,2,6, 1,3,5, 5,3,7);
        world = mix(lo,hi,notEqual(uvec3(corners[index]) & uvec3(1,2,4),uvec3(0)));
    }
    vec4 clip = camera.vp * vec4(world,1.0);
    // Positive viewport. Reverse depth has no camera far cut and matches the ray's subpixel origin.
    gl_Position = vec4(clip.x,-clip.y,1e-6,clip.w);
    gl_Position.xy += camera.offset*clip.w;
}
