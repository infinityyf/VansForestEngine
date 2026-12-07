#ifndef GTAO_GRASS_OCCLUSION_GLSL
#define GTAO_GRASS_OCCLUSION_GLSL
// GTAO 主 pass 的薄叶材质估计：R/G 分别保留正反半球可见度。
// 透视校正的屏幕线段深度区间与有限厚度相交，避免四个世界空间点跳过薄叶。
const float GTAO_GRASS_LEAF_THICKNESS=0.04;
const float GTAO_GRASS_SOLID_THICKNESS=0.25;
// 接收点准备属于AO；同一半球的8条射线共享原表达式计算结果。
struct GTAOGrassReceiver
{
    vec3 origin;
    vec3 normal;
    vec3 start;
    vec2 startNDC;
    vec2 uv;
    float nearDepth;
    float reciprocalStart;
    ivec2 size;
};
bool GTAOPrepareGrassReceiver(sampler2D positions,vec3 origin,vec3 N,out GTAOGrassReceiver receiver)
{
    receiver.origin=origin;
    receiver.normal=N;
    receiver.start=(ViewMatrix*vec4(origin+N*0.005,1.0)).xyz;
    receiver.nearDepth=max(NearPlane,0.001);
    if(-receiver.start.z<=receiver.nearDepth) return false;
    vec4 clipStart=ProjectionMatrix*vec4(receiver.start,1.0);
    receiver.startNDC=clipStart.xy/clipStart.w;
    receiver.uv=receiver.startNDC*vec2(0.5,-0.5)+0.5;
    if(any(lessThan(receiver.uv,vec2(0))) || any(greaterThanEqual(receiver.uv,vec2(1)))) return false;
    receiver.reciprocalStart=-1.0/receiver.start.z;
    receiver.size=textureSize(positions,0);
    return true;
}
float GTAOGrassRayOcclusion(sampler2D positions,sampler2D materials,sampler2D linearDepth,
    GTAOGrassReceiver receiver,vec3 direction)
{
    const float radius=1.0;
    vec3 delta=mat3(ViewMatrix)*direction*radius;
    float extent=delta.z>0.0?min(1.0,(-receiver.nearDepth-receiver.start.z)/delta.z):1.0;
    vec3 end=receiver.start+delta*extent;
    vec4 clipEnd=ProjectionMatrix*vec4(end,1.0);
    vec2 uvDelta=(clipEnd.xy/clipEnd.w-receiver.startNDC)*vec2(0.5,-0.5);
    float screenExtent=1.0;
    for(int axis=0;axis<2;++axis)
    {
        if(uvDelta[axis]>1e-6) screenExtent=min(screenExtent,(1.0-receiver.uv[axis])/uvDelta[axis]);
        if(uvDelta[axis]<-1e-6) screenExtent=min(screenExtent,-receiver.uv[axis]/uvDelta[axis]);
    }
    float reciprocalEnd=mix(receiver.reciprocalStart,-1.0/end.z,screenExtent);
    uvDelta*=screenExtent;
    vec2 pixelTravel=abs(uvDelta*vec2(receiver.size));
    int steps=clamp(int(ceil(max(pixelTravel.x,pixelTravel.y))),1,12);
    float blocked=0.0;
    // Adjacent segments share one boundary; preserve the original reciprocal expression.
    float nextDepth=1.0/mix(receiver.reciprocalStart,reciprocalEnd,0.0);
    for(int step=0;step<steps;++step)
    {
        float t0=float(step)/float(steps),t1=float(step+1)/float(steps);
        float z0=nextDepth,z1=1.0/mix(receiver.reciprocalStart,reciprocalEnd,t1);
        nextDepth=z1;
        vec2 sampleUV=receiver.uv+uvDelta*(0.5*(t0+t1));
        ivec2 pixel=clamp(ivec2(sampleUV*vec2(receiver.size)),ivec2(0),receiver.size-1);
        // mip0 is the same positive position.w. Reject before loading unused world xyz.
        float depth=texelFetch(linearDepth,pixel,0).r;
        float minimum=min(z0,z1),maximum=max(z0,z1);
        if(!(depth>0.0 && maximum>depth+0.003 && minimum<depth+GTAO_GRASS_SOLID_THICKNESS)) continue;
        // Fetch both survivors together; avoid a depth -> material -> position dependency chain.
        vec3 surfaceDelta=texelFetch(positions,pixel,0).xyz-receiver.origin;
        int material=int(round(texelFetch(materials,pixel,0).z));
        float thickness=material==MATERIAL_ID_GRASS?GTAO_GRASS_LEAF_THICKNESS:GTAO_GRASS_SOLID_THICKNESS;
        if(material==MATERIAL_ID_GRASS && !(minimum<depth+thickness)) continue;
        if(dot(surfaceDelta,surfaceDelta)<0.0004 || abs(dot(surfaceDelta,receiver.normal))<0.005) continue;
        float distance=length(surfaceDelta);
        if(distance>=radius) continue;
        float separation=max(minimum-depth,0.0);
        float weight=(1.0-smoothstep(radius*0.5,radius,distance))*
            (1.0-smoothstep(thickness*0.5,thickness,separation));
        blocked=max(blocked,weight);
        if(blocked>=0.999) break;
    }
    return blocked;
}
float GTAOGrassHemisphereAO(sampler2D positions,sampler2D materials,sampler2D linearDepth,vec3 origin,vec3 N)
{
    GTAOGrassReceiver receiver;
    if(!GTAOPrepareGrassReceiver(positions,origin,N,receiver)) return 1.0;
    vec3 T=normalize(cross(abs(N.y)<0.99?vec3(0,1,0):vec3(1,0,0),N));
    vec3 B=cross(N,T);
    float occlusion=0.0;
    for(int ray=0;ray<8;++ray)
    {
        float u=(float(ray)+0.5)/8.0;
        float angle=float(ray)*2.39996323;
        vec3 direction=(T*cos(angle)+B*sin(angle))*sqrt(u)+N*sqrt(1.0-u);
        occlusion+=GTAOGrassRayOcclusion(positions,materials,linearDepth,receiver,direction);
    }
    return clamp(1.0-occlusion/8.0,0.0,1.0);
}
#endif
