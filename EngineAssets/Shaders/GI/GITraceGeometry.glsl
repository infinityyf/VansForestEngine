#ifndef GI_TRACE_GEOMETRY_GLSL
#define GI_TRACE_GEOMETRY_GLSL
// All GI hit stages read the actual BLAS vertex/index layouts.
#ifndef GI_TRACE_MESH_SET
#define GI_TRACE_MESH_SET 0
#endif
layout(set=GI_TRACE_MESH_SET,binding=3,std430) readonly buffer TraceVertices { uint16_t words[]; } giTraceVertices[];
layout(set=GI_TRACE_MESH_SET,binding=4,std430) readonly buffer TraceIndices { uint16_t words[]; } giTraceIndices[];
layout(set=GI_TRACE_MESH_SET,binding=5,std430) readonly buffer TraceInstances { uint instances[]; } giTraceInstances;
struct GITraceMeshLayout { uvec4 offsets; uvec4 formats; };
layout(set=GI_TRACE_MESH_SET,binding=14,std430) readonly buffer TraceMeshLayouts { GITraceMeshLayout meshes[]; } giTraceMeshLayouts;

uvec3 GITraceTriangle(uint mesh,uint primitive)
{
    uvec3 result;
    for(uint i=0u;i<3u;++i)
    {
        uint index=primitive*3u+i;
        bool halfIndex=giTraceMeshLayouts.meshes[mesh].formats.y!=0u;
        // 16 位末尾索引可能只剩两个字节，不能通过越界的 32 位读取得它。
        uint low=uint(giTraceIndices[nonuniformEXT(mesh)].words[halfIndex?index:index*2u]);
        result[i]=halfIndex?low:(low|(uint(giTraceIndices[nonuniformEXT(mesh)].words[index*2u+1u])<<16u));
    }
    return result;
}
vec3 GITraceAttribute(uint mesh,uint vertex,uint attributeIndex)
{
    GITraceMeshLayout meshLayout=giTraceMeshLayouts.meshes[mesh];
    uint offset=meshLayout.offsets[attributeIndex+1u];
    if(offset==0xffffffffu || meshLayout.offsets.x==0u) return vec3(0.0);
    bool full=(meshLayout.formats.x&(1u<<attributeIndex))!=0u;
    uint address=vertex*meshLayout.offsets.x+offset;
    vec3 result=vec3(0.0);
    uint count=attributeIndex==1u?2u:3u;
    for(uint i=0u;i<count;++i)
    {
        uint byteOffset=address+i*(full?4u:2u);
        uint word=uint(giTraceVertices[nonuniformEXT(mesh)].words[byteOffset/2u]);
        if(full)word|=uint(giTraceVertices[nonuniformEXT(mesh)].words[byteOffset/2u+1u])<<16u;
        result[i]=full?uintBitsToFloat(word):unpackHalf2x16(word).x;
    }
    return result;
}
vec3 GITraceInterpolatedAttribute(uint mesh,uvec3 triangle,vec3 bary,uint attributeIndex)
{
    return GITraceAttribute(mesh,triangle.x,attributeIndex)*bary.x+
        GITraceAttribute(mesh,triangle.y,attributeIndex)*bary.y+
        GITraceAttribute(mesh,triangle.z,attributeIndex)*bary.z;
}
#endif
