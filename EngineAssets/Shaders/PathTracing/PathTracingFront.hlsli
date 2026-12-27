// 先保存实际主射线的完整命中和覆盖随机状态。连续浮点量不量化。
// 第三段扫描结果之后是一列一个深度上限，再之后是逐像素首点。
uint PTLimitBase() { uint2 s=PTVolumeSize(); return 192u*s.x*s.y; }
uint PTFrontBase(uint pixel)
{
    uint2 s=PTVolumeSize();
    return PTLimitBase()+s.x*s.y+PT_FRONT_WORDS*pixel;
}
#ifdef PT_CAMERA_VOLUME
// 光照之前第三段尚无本帧的积分数据。借用开头 (w+1)*(h+1) 项，
// 保存投影左上角在 [-1,w-1]×[-1,h-1] 的深度上限。两段历史始终不动。
uint PTBinIndex(uint2 size, uint2 cell)
{
    return 128u*size.x*size.y+cell.y*(size.x+1)+cell.x;
}
void PTClearLimits(uint2 xy)
{
    uint2 s=PTVolumeSize();
    if (all(xy<=s)) cameraVolume[PTBinIndex(s,xy)]=0;
}
void PTCollectFront(uint2 xy)
{
    if (any(xy>=frame.extent.xy)) return;
    uint pixel=xy.y*frame.extent.x+xy.x;
    // 该入口只接受样本 0，与 Reference.comp.hlsl 的相机采样顺序保持一致。
    uint random=pixel*747796405u+frame.sequence.x*2891336453u+frame.sequence.y*277803737u+frame.sampling.z;
    PTRandomBits(random);
    float2 offset=PTRandom2(random);
    if (di[0].cameraSample.z) offset=di[0].cameraSample.xy;
    float2 uv=(float2(xy)+offset)/float2(frame.extent.xy);
    float4 world=mul(frame.inverseViewProjection,float4(uv*float2(2,-2)+float2(-1,1),1,1));
    float3 direction=normalize(world.xyz/world.w-frame.camera.xyz);
    PTHit h;
    bool found=PTTrace(frame.camera.xyz,direction,1e30,false,random,h,false,~0u,true,!frame.path.x,false);
    uint at=PTFrontBase(pixel);
    uint flags=(found?1u:0u)|(h.entering?2u:0u)|(h.bypassed?4u:0u);
    // PTTrace 在此禁用 splitPane。只有头发和布料写 fiber，
    // 两者在 PathTracingTriangle 中均排除 UV 梯度，故可共用四个原始浮点分量。
    bool fiber=any(asuint(h.fiber)!=0u);
    if (fiber) flags|=8u;
    cameraVolume[at]=uint2(flags,random);
    cameraVolume[at+1]=asuint(direction.xy);
    cameraVolume[at+2]=asuint(float2(direction.z,h.distance));
    // 未命中走独立的四次天空分层积分，不读取相机雾网格。
    if (!found) return;
    cameraVolume[at+3]=uint2(h.instance,h.primitive);
    cameraVolume[at+4]=asuint(h.bary);
    cameraVolume[at+5]=asuint(h.position.xy);
    cameraVolume[at+6]=asuint(float2(h.position.z,h.area));
    cameraVolume[at+7]=asuint(h.geometricNormal.xy);
    cameraVolume[at+8]=asuint(float2(h.geometricNormal.z,h.normal.z));
    cameraVolume[at+9]=asuint(h.normal.xy);
    cameraVolume[at+10]=asuint(h.uv);
    uint4 extra=fiber?uint4(asuint(h.fiber),0u):asuint(h.uvGrad);
    cameraVolume[at+11]=extra.xy;
    cameraVolume[at+12]=extra.zw;
    // 与散射读取使用同一投影和边界规则，额外保留两个深度层供重投影。
    uint2 size=PTVolumeSize();
    float2 projected=PTToUV(mul(di[0].currentVP,float4(frame.camera.xyz+direction,1)));
    int2 base=int2(floor(projected*size-.5));
    uint end=min(64u,3u+uint(PTVolumeSlice(h.distance)));
    uint2 cell=uint2(clamp(base,-1,int2(size)-1)+1);
    InterlockedMax(cameraVolume[PTBinIndex(size,cell)].x,end);
}
void PTExpandLimits(uint2 column)
{
    uint2 size=PTVolumeSize();
    if (any(column>=size)) return;
    uint end=0;
    // 原来的双线性四列写入再外扩一列，等价于每轴读取 [c-2,c+1]。
    // 存储索引已经加一。每列只计算一次，全部 64 层复用。
    [unroll] for(int y=-1;y<=2;++y)
    [unroll] for(int x=-1;x<=2;++x)
    {
        uint2 at=uint2(clamp(int2(column)+int2(x,y),0,int2(size)));
        end=max(end,cameraVolume[PTBinIndex(size,at)].x);
    }
    cameraVolume[PTLimitBase()+column.y*size.x+column.x]=uint2(end,0);
}
uint PTRequiredSlices(uint2 column)
{
    return cameraVolume[PTLimitBase()+column.y*PTVolumeSize().x+column.x].x;
}
#else
bool PTReadFront(uint pixel,out float3 direction,out uint random,out PTHit h)
{
    uint at=PTFrontBase(pixel);
    uint2 flags=cameraVolume[at];
    random=flags.y;
    float2 zt=asfloat(cameraVolume[at+2]);
    direction=float3(asfloat(cameraVolume[at+1]),zt.x);
    h=(PTHit)0;
    h.bypassed=(flags.x&4u)!=0;
    if (!(flags.x&1u)) return false;
    h.distance=zt.y;
    uint2 pair=cameraVolume[at+3];
    h.instance=pair.x;
    h.primitive=pair.y;
    h.bary=asfloat(cameraVolume[at+4]);
    float2 za=asfloat(cameraVolume[at+6]);
    h.position=float3(asfloat(cameraVolume[at+5]),za.x);
    h.area=za.y;
    float2 normals=asfloat(cameraVolume[at+8]);
    h.geometricNormal=float3(asfloat(cameraVolume[at+7]),normals.x);
    h.normal=float3(asfloat(cameraVolume[at+9]),normals.y);
    h.uv=asfloat(cameraVolume[at+10]);
    float4 extra=asfloat(uint4(cameraVolume[at+11],cameraVolume[at+12]));
    if (flags.x&8u) h.fiber=extra.xyz;
    else h.uvGrad=extra;
    h.entering=(flags.x&2u)!=0;
    return true;
}
#endif
