// 前两段轮换 half4 局部源项，第三段存 half4 积分。两次调度之间用当前源项和积分两段合存 float4。
// 光照阶段每组覆盖同一深度的 8×8 列。屏障后每列一组，沿视线做 64 段扫描。
[[vk::binding(56,0)]] RWStructuredBuffer<uint2> cameraVolume;
groupshared float4 ptSlices[64];

uint2 PTVolumeSize()
{
    uint tile = max(di[0].volumeTile,1u);
    return (frame.extent.xy+tile-1)/tile;
}
uint PTColumn(uint2 at) { return 64*(at.y*PTVolumeSize().x+at.x); }
float PTVolumeDepth(float slice)
{
    float t = slice/64;
    return di[0].volumeReach*t*t*t;
}
float PTVolumeSlice(float depth)
{
    return 64*pow(saturate(depth/di[0].volumeReach),1.0/3.0);
}
uint2 PTVolumePack(float4 v)
{
    uint4 h = f32tof16(clamp(v,0,65504));
    return h.xy | (h.zw<<16);
}
float4 PTVolumeUnpack(uint index)
{
    uint2 v = cameraVolume[index];
    return f16tof32(uint4(v&65535,v>>16));
}

float PTVolumeDensity(PTFogVolume fog, float3 pos, float t)
{
    if (fog.medium.w>0)
    {
        float density = exp(-max(0,(pos.y-fog.shape.x)/fog.shape.y));
        density *= smoothstep(fog.shape.z,fog.shape.z+max(fog.shape.w,1e-5),t);
        return density*(1-smoothstep(fog.lighting.z-max(fog.lighting.w,1e-5),fog.lighting.z,t));
    }
    float3 edge = (.5-abs(mul(fog.worldToLocal,float4(pos,1)).xyz))*fog.shape.xyz;
    return smoothstep(0,max(fog.shape.w,1e-6),min(edge.x,min(edge.y,edge.z)))*
        (1-smoothstep(fog.lighting.z,max(fog.lighting.w,fog.lighting.z+.001),t));
}

void PTVolumePhase(inout PTLightSample l, float3 dir, PTFogVolume fog, float factor)
{
    float g = fog.medium.y;
    float h = max(1+g*g-2*g*dot(dir,l.direction),1e-6);
    l.value *= fog.albedo.xyz*((1-g*g)*rsqrt(h)*factor/(4*PT_PI*h*l.pdf));
}

// 小灯集离散求和。近场矩形灯按方向采样，远场保留面积密度。天空单独采样，功率提议覆盖发光三角形。
// 大灯集用相同的功率提议覆盖解析灯。小灯集单独求遮挡，其余候选重采样一次。
float3 PTVolumeLight(float3 pos, float3 dir, PTFogVolume fog, uint skyCell, inout uint rng)
{
    float3 value = fog.emission.xyz/fog.medium.x;
    if (!frame.path.x || PTMax(fog.albedo.xyz)<=0) return value;
    uint count = frame.extent.w<=32 ? frame.extent.w : 0;
    // 解析灯逐灯查询，避免把天空和自发光的重采样状态带进遮挡循环。
    [loop] for (uint i=0;i<count;++i)
    {
        if (i>=frame.sampling.w)
        {
            float3 delta = lights[i].positionType.xyz-pos;
            float r = lights[i].radianceRange.w;
            if (dot(delta,delta)>r*r*1.00001) continue;
        }
        PTLightSample l = PTResolveLight(i,pos,rng,~0u,true);
        if (!(l.pdf>0) || PTMax(l.value)<=0) continue;
        PTVolumePhase(l,dir,fog,PTLightMass(i)*fog.lighting.x);
        value += PTLightVisibility(l,pos,frame.path.x-1,rng,~0u)*l.value;
    }
    float total = 0;
    PTLightSample chosen = (PTLightSample)0;
    [loop] for (uint i=count;i<count+5;++i)
    {
        uint id = i;
        float factor;
        if (i<count+4)
        {
            if (frame.sky.x<=0 || fog.lighting.y<=0) continue;
            // 四个方向共用一次可见性查询，每项只承担四分之一的天空积分。
            uint quadrant = i-count;
            uint shift = ((quadrant&1)*(PT_SKY_WIDTH/2)) | ((quadrant>>1)*(PT_SKY_CELLS/2));
            id = frame.path.w+(skyCell^shift);
            factor = PTLightMass(id)*(PT_SKY_CELLS/4)*fog.lighting.y;
        }
        else
        {
            if (frame.path.w==count) continue;
            id = PTSelectLight(rng);
            if (id<count || id>=frame.path.w) continue;
            factor = fog.lighting.x;
        }
        PTLightSample l = PTResolveLight(id,pos,rng,~0u,true);
        if (!(l.pdf>0) || PTMax(l.value)<=0) continue;
        PTVolumePhase(l,dir,fog,factor);
        float w = PTLuminance(l.value);
        total += w;
        if (PTRandom(rng)*total<w) chosen = l;
    }
    float weight = PTLuminance(chosen.value);
    if (weight>0)
    {
        float3 visible = PTLightVisibility(chosen,pos,frame.path.x-1,rng,~0u);
        value += visible*chosen.value*(total/weight);
    }
    return value;
}

#ifdef PT_VISIBLE_VOLUME
#include "PathTracingFront.hlsli"
#endif

void PTBuildCameraVolume(uint3 id)
{
    uint2 column = id.xy, size = PTVolumeSize();
    if (any(column >= size)) return;
    uint z = id.z, index = PTColumn(column)+z;
    uint bankSize = size.x*size.y*64;
#if defined(PT_VISIBLE_VOLUME) && defined(PT_CAMERA_VOLUME)
    if (z>=PTRequiredSlices(column)) return;
#endif
    float2 uv = (column+.5)/size;
    float4 world = mul(frame.inverseViewProjection,float4(uv*float2(2,-2)+float2(-1,1),1,1));
    float3 dir = normalize(world.xyz/world.w-frame.camera.xyz);
    float lo = PTVolumeDepth(z), hi = PTVolumeDepth(z+1);
    uint seed = index*747796405u+frame.sampling.z;
    // 独立随机平移的低差异序列，沿深度和等立体角天空分层。
    float phase = float(frame.sequence.x&4095);
    float offset = frac(PTRandom(seed)+phase*.618033989);
    uint2 sky = uint2(frac(PTRandom2(seed)+phase*float2(.754877666,.569840296))*
        float2(PT_SKY_WIDTH,PT_SKY_HEIGHT));
    uint skyCell = sky.x+sky.y*PT_SKY_WIDTH;
    uint rng = PTRandomBits(seed) ^ (frame.sequence.x*2891336453u) ^ frame.sequence.y;
    // Stratify within this slice, not across its boundaries. Evaluate
    // extinction and lighting at the same position, including mixed media.
    float sigma = 0;
    float3 source = 0;
    [loop] for (uint j=0;j<4;++j)
    {
        float t = lerp(lo,hi,frac(offset+.25*j));
        float3 pos = frame.camera.xyz+t*dir;
        float density = 0;
        uint selected = 0;
        [loop] for (uint i=0;i<uint(frame.sky.y);++i)
        {
            PTFogVolume fog = frame.fog[i];
            float extinction = fog.medium.x*PTVolumeDensity(fog,pos,t);
            density += extinction;
            if (PTRandom(rng)*density<extinction) selected=i;
        }
        if (density>0)
        {
            uint cell = (skyCell+j*491)%PT_SKY_CELLS;
            source += density*PTVolumeLight(pos,dir,frame.fog[selected],cell,rng);
            sigma += density;
        }
    }
    if (sigma>0)
    {
        source /= sigma;
        sigma *= .25;
        // 只重投影未积分的局部源项。积分前缀随观察原点变化，不能直接重用。
        if (di[0].diagnostics.w)
        {
            float3 center = frame.camera.xyz+(.5*(lo+hi))*dir;
            float4 clip = mul(di[0].previousVP,float4(center,1));
            float2 prior = PTToUV(clip);
            float depth = length(center-di[0].previousCamera.xyz);
            if (clip.w>0 && all(prior>=0) && all(prior<1) &&
                dot(center-di[0].previousCamera.xyz,dir)>.999*depth && depth<di[0].volumeReach)
            {
                uint layer = min(uint(PTVolumeSlice(depth)),63u);
                // 在原深度层内双线性重投影。越界或消光不符的权重不计入历史样本数。
                float2 coord = prior*size-.5;
                int2 base = int2(floor(coord));
                float2 f = frac(coord);
                float4 history = 0;
                [unroll] for (int i=0;i<4;++i)
                {
                    int2 d = int2(i&1,i>>1);
                    int2 at = base+d;
                    if (all(at>=0) && all(at<int2(size)))
                    {
                        float4 v = PTVolumeUnpack(stepDI.ordinal*bankSize+PTColumn(uint2(at))+layer);
                        float2 w = lerp(1-f,f,float2(d));
                        if (abs(v.w-sigma)<.15*sigma) history += float4(v.rgb,1)*(w.x*w.y);
                    }
                }
                if (history.w>0)
                {
                    // RR 不使用后续的相机雾累积。静态视点多留一段局部历史。
                    float limit = frame.sky.w>0 && (!di[0].cameraSample.w || frame.sky.z<=0) ? 6 : 12;
                    float samples = min(float(di[0].diagnostics.w),min(float(frame.sequence.x),limit));
                    source = (source+samples*history.rgb)/(1+samples*history.w);
                }
            }
        }
    }
    // Each invocation owns one entry in both output banks. Leave the
    // previous source bank untouched until all reprojections have finished.
    cameraVolume[(1-stepDI.ordinal)*bankSize+index] = asuint(source.xy);
    cameraVolume[2*bankSize+index] = asuint(float2(source.z,sigma));
}

void PTIntegrateCameraVolume(uint2 xy)
{
    uint2 column = xy>>3, size = PTVolumeSize();
    uint z = (xy.x&7)+8*(xy.y&7), index = PTColumn(column)+z;
    uint bankSize = size.x*size.y*64;
    uint current = (1-stepDI.ordinal)*bankSize+index;
#if defined(PT_VISIBLE_VOLUME) && defined(PT_CAMERA_VOLUME)
    // 未覆盖层不读旧值，仍发布零历史并参加整列扫描。所有线程都必须到达屏障。
    float4 local = 0;
    if (z<PTRequiredSlices(column))
        local = asfloat(uint4(cameraVolume[current],cameraVolume[2*bankSize+index]));
#else
    float4 local = asfloat(uint4(cameraVolume[current],cameraVolume[2*bankSize+index]));
#endif
    cameraVolume[current] = PTVolumePack(local);
    float opacity = 1-exp(-local.w*(PTVolumeDepth(z+1)-PTVolumeDepth(z)));
    float4 prefix = float4(local.rgb*opacity,opacity);
    ptSlices[z] = prefix;
    // 结合律前缀扫描。先读完上一层，再统一写入；不假设硬件 wave 宽度。
    [unroll] for (uint stride=1;stride<64;stride*=2)
    {
        GroupMemoryBarrierWithGroupSync();
        float4 front = ptSlices[z>=stride ? z-stride : 0];
        GroupMemoryBarrierWithGroupSync();
        if (z>=stride) prefix = front+(1-front.w)*prefix;
        ptSlices[z] = prefix;
    }
    cameraVolume[2*bankSize+index] = PTVolumePack(prefix);
}

bool PTCameraScattering(float3 dir, float depth, float opacity, out float3 source)
{
    source = 0;
    if (opacity<=0) return true;
    uint2 size = PTVolumeSize();
    float2 uv = PTToUV(mul(di[0].currentVP,float4(frame.camera.xyz+dir,1)));
    float2 coord = uv*size-.5;
    int2 base = int2(floor(coord));
    float2 f = frac(coord);
    uint z = min(63u,uint(PTVolumeSlice(depth)));
    float dz = saturate((depth-PTVolumeDepth(z))/max(1e-8,PTVolumeDepth(z+1)-PTVolumeDepth(z)));
    float4 sum = 0;
    [unroll] for (int i=0;i<4;++i)
    {
        int2 d = int2(i&1,i>>1);
        uint at = 128*size.x*size.y+PTColumn(uint2(clamp(base+d,0,int2(size)-1)))+z;
        float4 a = z ? PTVolumeUnpack(at-1) : 0;
        float4 b = PTVolumeUnpack(at);
        float2 w = lerp(1-f,f,float2(d));
        sum += lerp(a,b,dz)*(w.x*w.y);
    }
    // 亚体素薄雾或边缘完全漏采时保留原路径积分，禁止把非零覆盖变成黑色。
    if (sum.w<=1e-7) return false;
    source = sum.rgb*(opacity/sum.w);
    return true;
}
