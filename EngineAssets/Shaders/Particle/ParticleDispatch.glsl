layout(local_size_x=128) in;
struct Birth { vec4 positionSize; vec4 velocityAngle; vec4 color; vec4 timing; };
struct Instance { vec4 positionSize; vec4 color; vec4 angleFramePadding; };
layout(std430,set=0,binding=0) readonly buffer ParticleBirths { vec4 birthWords[]; };
layout(std430,set=0,binding=1) buffer ParticleSurfaces { Instance surfaces[]; };
#ifdef PARTICLE_EXPRESSION
#include "ParticleProgram.glsl"
#else
layout(std430,set=0,binding=2) readonly buffer ParticleProgramData { vec4 words[]; };
#endif
layout(std430,set=0,binding=3) buffer ParticleScratch { uint storage[]; };
struct ParticleParams
{
    float radiusScale;
    uint count, pageStart, pages;
    uint code, endCode, drawStart, drawCount;
    uint source, destination, blocks, sorted;
    uint inputKeys, outputKeys, span, baseCount;
    vec4 depth;
};
layout(push_constant) uniform DispatchParams { ParticleParams pushed; };

#if defined(PARTICLE_EXPRESSION) || defined(PARTICLE_BLOCK)
ParticleParams job;
uint LoadParticleGroup()
{
    job=pushed;
    if (pushed.pages!=0u) return gl_GlobalInvocationID.x;
    // One complete small job per workgroup. The view is shared, all page,
    // surface, sorting and draw offsets are local to this table entry.
    uint base=pushed.pageStart+4u*gl_WorkGroupID.x;
    vec4 header=words[base];
    uvec4 b=floatBitsToUint(words[base+1u]);
    uvec4 c=floatBitsToUint(words[base+2u]);
    uvec4 d=floatBitsToUint(words[base+3u]);
    job=ParticleParams(header.x,floatBitsToUint(header.y),floatBitsToUint(header.z),
        floatBitsToUint(header.w),b.x,b.y,b.z,b.w,c.x,c.y,c.z,c.w,d.x,d.y,d.z,d.w,pushed.depth);
    return gl_LocalInvocationID.x;
}
#else
#define job pushed
#endif

void WriteDraws(uint live)
{
    for (uint i=0;i<job.drawCount;++i)
    {
        uvec4 draw=floatBitsToUint(words[job.drawStart+i]);
        uint at=draw.w;
        storage[at]=draw.x;
        storage[at+1]=live;
        storage[at+2]=draw.y;
        storage[at+3]=draw.z;
        storage[at+4]=0;
    }
}
// A single workgroup can publish directly. Larger runs call the same copy
// after the cross-block scan/merge. Capture history uses unsorted order.
void PublishInstance(uint source,uint dest)
{
    if (job.sorted==0u && job.span!=0u)
        for (uint j=0u;j<6u;++j)
            storage[job.outputKeys+dest*6u+j]=storage[job.span+source*6u+j];
    surfaces[job.destination+dest]=surfaces[job.source+source];
}
bool Before(uvec2 a,uvec2 b)
{
    return a.x<b.x || (a.x==b.x && a.y<b.y);
}
uvec2 ReadKey(uint i)
{
    uint at=job.inputKeys+2*i;
    return uvec2(storage[at],storage[at+1]);
}
void WriteKey(uint start,uint i,uvec2 v)
{
    storage[start+2*i]=v.x;
    storage[start+2*i+1]=v.y;
}
