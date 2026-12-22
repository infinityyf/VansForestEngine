#ifndef GI_PROBE_GEOMETRY_TYPES_GLSL
#define GI_PROBE_GEOMETRY_TYPES_GLSL
// identity.w 是最近一次完整几何提交的非零帧号；失败追踪保留旧帧号。
struct GIProbeGeometryIdentity { vec4 basePosition,traceOffset;uvec4 identity;uvec4 emitters[2]; };
// 同一世界采样原点重复刷新使用同一散射样本，调度序号不参与随机输入。
uint GI_ProbeOriginSeed(vec3 origin)
{
    uvec3 bits=floatBitsToUint(origin);uint value=bits.x^(bits.y*0x9e3779b9u)^(bits.z*0x85ebca6bu);
    value=(value^(value>>16u))*0x7feb352du;value=(value^(value>>15u))*0x846ca68bu;
    return value^(value>>16u);
}
bool GI_GeometryOriginMatches(GIProbeGeometryIdentity previous,uint probe,vec3 base,vec3 offset)
{
    return previous.identity.w!=0u && previous.identity.x==probe &&
        all(equal(previous.basePosition.xyz,base)) && all(equal(previous.traceOffset.xyz,offset));
}
#endif
