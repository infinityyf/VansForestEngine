#version 460
layout(location=0) flat in uint caseIndex;
layout(set=0,binding=0,std430) buffer Output { uint fragments[]; } result;
void main()
{
    uint base=caseIndex*5u;
    uvec2 pixel=uvec2(gl_FragCoord.xy);
    atomicAdd(result.fragments[base],1u);
    atomicMin(result.fragments[base+1u],pixel.x);
    atomicMin(result.fragments[base+2u],pixel.y);
    atomicMax(result.fragments[base+3u],pixel.x);
    atomicMax(result.fragments[base+4u],pixel.y);
}
