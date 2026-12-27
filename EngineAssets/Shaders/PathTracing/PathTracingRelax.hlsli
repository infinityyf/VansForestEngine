// This software contains source code provided by NVIDIA Corporation.
#include "../../../External/NRD/Shaders/NRD.hlsli"

[[vk::binding(38,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> inputDiffuse;
[[vk::binding(39,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> inputSpecular;
[[vk::binding(40,0)]] [[vk::image_format("unknown")]] RWTexture2D<float4> packedNormal;
[[vk::binding(41,0)]] RWTexture2D<float> linearZ;
[[vk::binding(42,0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> motion;
[[vk::binding(43,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> outputDiffuse;
[[vk::binding(44,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> outputSpecular;
[[vk::binding(53,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> fogHistory;

// Cache the halo once for the group. Out-of-bounds samples have no coverage.
groupshared float4 ptFogTile[20*20];
void PTLoadFogTile(uint2 xy)
{
    int2 lane = int2(xy&7);
    int2 base = int2(xy)-lane-6;
    for (uint i=lane.y*8+lane.x;i<400;i+=64)
    {
        int2 at = base+int2(i%20,i/20);
        float4 sampleValue = 0;
        if (all(at>=0) && all(at<int2(frame.extent.xy))) sampleValue = radiance[at];
        ptFogTile[i] = sampleValue;
    }
    GroupMemoryBarrierWithGroupSync();
}

// Until composite, scene color holds only the current camera segment. Use its
// opacity instead of the motion and normals of the solid surface behind it.
void PTFilterFog(uint2 xy)
{
    float4 center = radiance[xy];
    if (center.w<=0) { fogHistory[xy] = 0; return; }
    float4 sum = 0;
    uint start = (xy.y&7)*20+(xy.x&7);
    [loop] for (int y=0;y<13;++y)
    [unroll] for (int x=0;x<13;++x)
    {
        float4 v = ptFogTile[start+y*20+x];
        float w = saturate(1-4*abs(v.w-center.w)/center.w);
        sum += v*(w*(7-abs(x-6))*(7-abs(y-6)));
    }
    // Normalize by optical coverage so a foreground silhouette stays sharp.
    float3 current = sum.rgb*(center.w/max(sum.w,1e-8));
    float4 prev = 0;
    if (frame.sky.z>0)
    {
        prev = fogHistory[xy];
        // With a fixed camera, wind or animation only changes some ray endpoints.
        if (frame.sky.w>0)
        {
            uint pixel = xy.y*frame.extent.x+xy.x;
            PTDIPixel a = currentDI[pixel], b = previousDI[pixel];
            if (((a.tag^b.tag)&0xffffff) || distance(a.position,b.position) >
                di[0].thresholds.x*distance(a.position,frame.camera.xyz)) prev = 0;
        }
    }
    float count = min(frame.sky.z,prev.w)+1;
    fogHistory[xy] = float4(lerp(prev.rgb,current,rcp(count)),count);
}

void PTMaterialFactors(PTDISurface s, out float3 d, out float3 f)
{
    NRD_MaterialFactors(s.normal,normalize(frame.camera.xyz-s.position),
        s.material.baseColor*(1-s.material.metallic),PTF0(s.material),s.material.roughness,d,f);
    // RELAX accumulates the second moment of the demodulated luminance.
    // Matched powers of two leave more headroom for glossy paths. Undo the
    // scale on the filtered delta only, never on hit distances or emission.
    d *= 4;
    f *= 32;
}

// Zero samples with a marked reservoir denotes a guide behind a pane.
// Cache queries use the unfiltered overload above.
void PTMaterialFactors(PTDIPixel p, PTDISurface s, out float3 d, out float3 f)
{
    PTMaterialFactors(s,d,f);
    if (!(p.tag>>24) && p.reservoir.w==~0u)
    {
        float3 filter = max(asfloat(p.reservoir.xyz),1e-5);
        d *= filter;
        f *= filter;
    }
}

// Diffusion exits and diffuse thin-leaf transmission have no specular lobe.
float3 PTDiffuseShare(PTMaterial m, float3 v, float3 l, float3 total, bool diffuseExit,
    bool hair, bool cloth, float3 clothDiffuse, float3 transmission)
{
    if (hair) return 0;
    if (diffuseExit || (!cloth && l.z<0)) return 1;
    float3 d = cloth ? clothDiffuse : PTDiffuse(m,v,l)*(1-transmission);
    return saturate(d/max(total,1e-20));
}

// The first BSDF sample is drawn from the mixture. Split the same path by the
// two lobe contributions at that direction. No extra camera path or lobe draw.
void PTIndirectSignals(uint pixel, float3 bounced, float3 diffuse, float hitT)
{
    uint2 xy = uint2(pixel%frame.extent.x,pixel/frame.extent.x);
    float4 d = 0, f = 0;
    if (stepDI.ordinal)
    {
        d = inputDiffuse[xy];
        f = inputSpecular[xy];
    }
    d.rgb += diffuse/frame.sampling.x;
    f.rgb += max(bounced-diffuse,0)/frame.sampling.x;
    float t = min(hitT,NRD_FP16_MAX);
    d.w = lerp(d.w,t,rcp(float(1+stepDI.ordinal)));
    f.w = stepDI.ordinal ? min(f.w,t) : t;
    inputDiffuse[xy] = d;
    inputSpecular[xy] = f;
}

float2 PTToUV(float4 clip) { return clip.xy/clip.w*float2(.5,-.5)+.5; }

void PTWriteMotion(uint pixel, float3 position, float4 previous)
{
    float4 prev = mul(di[0].previousVP,previous);
    float4 curr = mul(di[0].currentVP,float4(position,1));
    uint2 xy = uint2(pixel%frame.extent.x,pixel/frame.extent.x);
    // RG16F must not turn a near-plane crossing into an infinite motion vector.
    float2 delta = prev.w>0 && curr.w>0 ? PTToUV(prev)-PTToUV(curr) : float2(2,2);
    motion[xy] = all(abs(delta)<=NRD_FP16_MAX) ? delta : float2(2,2);
}

void PTDirectSignals(uint2 xy, PTDIPixel p, float3 direct, float3 diffuse, float hitT)
{
    float4 d = inputDiffuse[xy], f = inputSpecular[xy];
    float3 add = diffuse/frame.sampling.x;
    float weight = PTLuminance(add)/max(PTLuminance(d.rgb+add),1e-8);
    d.rgb += add;
    f.rgb += (direct-diffuse)/frame.sampling.x;
    d.w = lerp(d.w,min(hitT,NRD_FP16_MAX),weight);
    if (stepDI.ordinal+1 == frame.sampling.x)
    {
        // Sky, unlit surfaces and paths without a stable receiver stay raw.
        // RELAX rejects pixels beyond denoisingRange before consuming their guides.
        if (!p.surface.z)
        {
            linearZ[xy] = 1e6;
            packedNormal[xy] = 0;
            motion[xy] = 0;
            inputDiffuse[xy] = 0;
            inputSpecular[xy] = 0;
            return;
        }
        PTDISurface s = PTDIUnpack(p,frame.camera.xyz);
        float3 kd, ks;
        PTMaterialFactors(p,s,kd,ks);
        d = RELAX_FrontEnd_PackRadianceAndHitDist(min(d.rgb/kd,250.0),d.w,true);
        f = RELAX_FrontEnd_PackRadianceAndHitDist(min(f.rgb/ks,250.0),f.w,true);
        packedNormal[xy] = NRD_FrontEnd_PackNormalAndRoughness(s.normal,s.material.roughness,0);
        linearZ[xy] = dot(s.position-frame.camera.xyz,di[0].forward.xyz);
    }
    inputDiffuse[xy] = d;
    inputSpecular[xy] = f;
}

float3 PTComposite(uint2 xy, uint pixel)
{
    float3 color = accumulation[pixel].rgb/frame.sampling.x;
    if (frame.sky.y) color = max(0,color-radiance[xy].rgb)+fogHistory[xy].rgb;
    PTDIPixel p = currentDI[pixel];
    if (!p.surface.z) return color;
    float3 d, f;
    PTMaterialFactors(p,PTDIUnpack(p,frame.camera.xyz),d,f);
    // Add only the denoising delta. Unfiltered emission and mixed coverage remain
    // in the original FP32 sum. The original diagnostic buffer stays untouched.
    float3 diff = RELAX_BackEnd_UnpackRadiance(outputDiffuse[xy]).rgb-inputDiffuse[xy].rgb;
    float3 spec = RELAX_BackEnd_UnpackRadiance(outputSpecular[xy]).rgb-inputSpecular[xy].rgb;
    return max(color+d*diff+f*spec,0);
}
