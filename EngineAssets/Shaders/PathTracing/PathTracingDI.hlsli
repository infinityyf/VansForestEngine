// RTXDI reservoirs represent an index and a point on the light. Store the exact
// uniform random seed in uvData so replay also preserves coverage on emissive cards.
#include "Rtxdi/DI/Reservoir.hlsli"
#include "Rtxdi/Utils/ReservoirAddressing.hlsli"
#include "PathTracingDI.h"

[[vk::binding(35,0)]] StructuredBuffer<PTDIFrame> di;
[[vk::binding(36,0)]] StructuredBuffer<PTDIPixel> previousDI;
[[vk::binding(37,0)]] RWStructuredBuffer<PTDIPixel> currentDI;
struct PTDIStep { uint ordinal, resolve; };
[[vk::push_constant]] ConstantBuffer<PTDIStep> stepDI;

float2 PTDIFold(float2 p)
{
    return (1.0-abs(p.yx))*select(p>=0,1.0,-1.0);
}
uint PTDIEncode(float3 n)
{
    n /= dot(abs(n),1.0);
    uint2 u = uint2(round(saturate((n.z<0 ? PTDIFold(n.xy) : n.xy)*.5+.5)*65535));
    return u.x | (u.y<<16);
}
float3 PTDIDecode(uint packed)
{
    float2 p = float2(packed&65535,packed>>16)*(2.0/65535.0)-1.0;
    float3 n = float3(p,1-abs(p.x)-abs(p.y));
    if (n.z<0) n.xy = PTDIFold(p);
    return normalize(n);
}
struct PTDISurface
{
    float3 position, normal, face, tangent, bitangent, view;
    PTMaterial material;
    bool thin;
    PTLeaf foliage;
};
PTDISurface PTDIUnpack(PTDIPixel p, float3 camera)
{
    PTDISurface s = (PTDISurface)0;
    s.position = p.position;
    s.normal = PTDIDecode(p.surface.x);
    s.face = PTDIDecode(p.surface.y);
    PTBasis(s.normal,s.tangent,s.bitangent);
    float3 v = normalize(camera-s.position);
    s.view = float3(dot(s.tangent,v),dot(s.bitangent,v),dot(s.normal,v));
    s.material.baseColor = float3((p.surface.z>>uint3(0,10,20))&1023)/1023.0;
    s.material.roughness = f16tof32(p.surface.w);
    s.material.metallic = float((p.surface.w>>16)&255)/255;
    s.material.specular = float(p.surface.w>>24)/255;
    s.thin = (p.surface.z & 0x40000000u)!=0;
    if (s.thin)
    {
        // Thin foliage has no metallic lobe. Reuse that byte for its mask.
        uint4 geometry = instances[p.tag & 0xffffff].geometry;
        float mask = s.material.metallic;
        s.material.metallic = 0;
        if (geometry.z & PT_GRASS) s.foliage = PTGrassLeaf(mask);
        else s.foliage = PTResolveLeaf(leafMaterials[geometry.y],mask);
    }
    return s;
}
RTXDI_DIReservoir PTDIRead(PTDIPixel p)
{
    RTXDI_DIReservoir r = RTXDI_EmptyDIReservoir();
    r.lightData = p.reservoir.x; r.uvData = p.reservoir.y;
    r.weightSum = asfloat(p.reservoir.z); r.targetPdf = asfloat(p.reservoir.w);
    r.M = p.tag>>24;
    return r;
}

struct PTDIEvaluation
{
    PTLightSample light;
    float3 value;
    float pdf, target;
};
PTDIEvaluation PTDIEvaluate(PTDISurface s, uint index, uint seed, uint analyticSlot = ~0u)
{
    PTDIEvaluation e = (PTDIEvaluation)0;
    e.light = PTResolveLight(index,s.position,seed,analyticSlot);
    float3 l = e.light.direction;
    float side = dot(l,s.face);
    if (e.light.pdf>0 && (s.thin ? side*dot(l,s.normal)>0 : side>0) && PTMax(e.light.value)>0)
    {
        float3 local = float3(dot(l,s.tangent),dot(l,s.bitangent),dot(l,s.normal));
        // The stream estimates a sum over light indices. Cancel only the discrete
        // mass, retaining the light-domain Jacobian and the original BSDF MIS split.
        if (s.thin) e.value = PTEvaluateLeaf(s.foliage,s.material,s.view,local,e.pdf);
        else e.value = PTEvaluateBSDF(s.material,s.view,local,e.pdf);
        e.value *= PTLightMass(index);
        float mis = e.light.competesWithBSDF ? PTMIS(e.light.pdf,e.pdf) : 1;
        e.target = PTLuminance(e.value*e.light.value)*(mis/e.light.pdf);
    }
    // Preserve support when a light moves, an animated emission changes, or a
    // back-facing proposal becomes useful at another surface. Never add this to RGB.
    e.target = max(e.target,1e-9);
    return e;
}
// RTXDI unpacks the sample as UNORM16x2. Recover the exact integer seed
// used by PTResolveLight, including the coverage draw on emissive cards.
typedef PTDISurface RAB_Surface;
typedef float RAB_LightSample;
float RAB_SamplePolymorphicLight(uint index, PTDISurface surface, float2 uv)
{
    uint2 bits = uint2(round(uv*65535));
    return PTDIEvaluate(surface,index,bits.x | (bits.y<<16)).target;
}
float RAB_GetLightSampleTargetPdfForSurface(float target, PTDISurface surface) { return target; }
#include "Rtxdi/Utils/Math.hlsli"
#include "Rtxdi/DI/PairwiseStreaming.hlsli"

void PTDIStream(inout RTXDI_DIReservoir r, PTDISurface s, uint index, float inverse, inout uint rng)
{
    uint seed = PTRandomBits(rng);
    float target = PTDIEvaluate(s,index,seed).target;
    if (RTXDI_StreamSample(r,index,0.0,PTRandom(rng),target,inverse)) r.uvData = seed;
}
RTXDI_DIReservoir PTDIInitial(PTDISurface s, inout uint rng)
{
    RTXDI_DIReservoir r = RTXDI_EmptyDIReservoir();
    uint first = frame.sampling.w;
    if (first<frame.path.w)
    {
        RTXDI_LightBufferRegion region = {first,frame.path.w-first,0,0};
        float3 jitter = float3(PTRandom2(rng),PTRandom(rng))-.5;
        RTXDI_LocalLightSelectionContext ctx = PTLocalContext(s.position,jitter,region);
        uint draws = di[0].counts.x;
        // A few authored lights can disappear among thousands of emissive triangles.
        // When a dedicated stratum covers analytic lights, use ReGIR only for
        // triangles. Analytic draws from the grid are null samples, not retries.
        uint analytic = frame.extent.w-first;
        uint reserved = frame.extent.w<frame.path.w ? min(draws/2,analytic) : 0;
        [loop] for (uint i=0;i<draws;++i)
        {
            uint index; float weight; RAB_LightInfo light;
            float u = PTRandom(rng);
            if (i<reserved)
            {
                index = first+min(uint((i+u)*analytic/reserved),analytic-1);
                weight = analytic;
            }
            else RTXDI_SelectNextLocalLight(ctx,u,light,index,weight);
            float inverse = weight / (draws-reserved);
            if (reserved && index<frame.extent.w) inverse = i<reserved ? weight/reserved : 0;
            PTDIStream(r,s,index,inverse,rng);
        }
    }
    if (first) PTDIStream(r,s,0,1,rng);
    uint skyDraws = uint(di[0].thresholds.w);
    [loop] for (uint n=0;n<skyDraws;++n)
    {
        uint sky = frame.path.w+uint(PTRandom(rng)*PT_SKY_CELLS);
        PTDIStream(r,s,sky,float(PT_SKY_CELLS)/skyDraws,rng);
    }
    // Each stratum was normalized independently. This is one new estimate, not
    // one camera path per candidate. Continuation already samples the BSDF.
    RTXDI_FinalizeResampling(r,1,1);
    r.M = 1;
    return r;
}

bool PTDICompatible(PTDIPixel a, PTDIPixel b, float3 eye)
{
    if (!(b.tag>>24) || ((a.tag^b.tag)&0xffffff)) return false;
    if (dot(PTDIDecode(a.surface.x),PTDIDecode(b.surface.x))<di[0].thresholds.y) return false;
    float z = distance(a.position,eye);
    if (abs(z-distance(b.position,eye))>z*di[0].thresholds.x) return false;
    return abs(f16tof32(a.surface.w)-f16tof32(b.surface.w))<.1;
}
int PTDITranslate(uint index, bool toPrevious)
{
    uint oldCount = di[0].counts.w;
    uint from = toPrevious ? frame.extent.w : oldCount;
    uint to = toPrevious ? oldCount : frame.extent.w;
    // The triangle and sky suffix is stable within the same scene geometry.
    if (index>=from) return int(index-from+to);
    int2 pair = di[0].remap[index];
    return toPrevious ? pair.x : pair.y;
}
float PTDISourceWeight(PTDIPixel src, float3 camera, RTXDI_DIReservoir selected)
{
    // The stored reservoir targets unoccluded radiance. Match that support in
    // the balance weights, then trace current visibility once in PTDIResolve.
    PTDISurface s = PTDIUnpack(src,camera);
    return PTDIEvaluate(s,RTXDI_GetDIReservoirLightIndex(selected),selected.uvData).target;
}

float4 PTPreviousPoint(PTHit hit, PTInstanceGPU instance)
{
    float mode = instance.toPrevious[3][3];
    if (!mode) return 0;
    float3 p = hit.position;
    if (mode < 0)
    {
        uint mesh = instance.geometry.x;
        p = PTInterpolate(mesh,PTTriangle(mesh,hit.primitive),hit.bary,0,true).xyz;
    }
    return float4(mul(instance.toPrevious,float4(p,1)).xyz,1);
}
bool PTDIReproject(float4 previous, out uint2 at)
{
    at = 0;
    float4 clip = mul(di[0].previousVP,previous);
    // Reject invalid projective coordinates before the float-to-uint conversion.
    // An unordered UV passes both of the old outside-rectangle comparisons.
    if (!(clip.w>0) || !all(isfinite(clip.xyw))) return false;
    float2 uv = clip.xy/clip.w*float2(.5,-.5)+.5;
    if (!all(uv>=0) || !all(uv<1)) return false;
    at = uint2(uv*frame.extent.xy);
    return all(at<frame.extent.xy);
}
void PTDITemporal(PTDIPixel p, float4 previous, PTDISurface s, inout RTXDI_DIReservoir r, inout uint rng)
{
    uint2 at;
    if (!di[0].counts.z || !PTDIReproject(previous,at)) return;
    p.position = previous.xyz; // Compare depth in the previous frame's world space.
    float3 eye = di[0].previousCamera.xyz;
    PTDIPixel prev = previousDI[at.y*frame.extent.x+at.x];
    if (!PTDICompatible(p,prev,eye)) return;
#if !defined(PT_WITH_REPLAY) && !defined(PT_WITH_NRC) && !defined(PT_SHARC_QUERY) && !defined(PT_SHARC_UPDATE)
    // Permute only valid, equally old histories. A neighboring sample must
    // never revive a disocclusion or change the history length at this pixel.
    // Multiple camera samples share the previous reservoir bank. Keep their
    // exact reprojection; the permutation is for single-sample RELAX only.
    // Keep direct-only HDR identical with and without indirect replay.
    if (frame.path.x>1 && frame.sampling.x==1 && di[0].forward.w>0 && !di[0].diagnostics.y && !s.thin)
    {
        uint key = (frame.sequence.x+stepDI.ordinal)*2891336453u ^ frame.sequence.y ^ frame.sampling.z;
        int2 q = int2(at);
        RTXDI_ApplyPermutationSampling(q,PTRandomBits(key));
        if (all(q>=0) && all(q<int2(frame.extent.xy)))
        {
            PTDIPixel candidate = previousDI[uint(q.y)*frame.extent.x+uint(q.x)];
            if ((candidate.tag>>24)==(prev.tag>>24) && PTDICompatible(p,candidate,eye))
                prev = candidate;
        }
    }
#endif
    RTXDI_DIReservoir old = PTDIRead(prev);
    old.M = min(old.M,float(di[0].counts.z));
    if (di[0].diagnostics.y)
    {
        // Limit the history of affected receivers independently of the sampled
        // light. Selecting the history limit from the winner would bias MIS.
        float3 lo = di[0].changedMin.xyz, hi = di[0].changedMax.xyz;
        if ((all(s.position>=lo) && all(s.position<=hi)) || (all(previous.xyz>=lo) && all(previous.xyz<=hi)))
            old.M = min(old.M,2.0);
    }
    int mapped = PTDITranslate(RTXDI_GetDIReservoirLightIndex(old),false);
    float target = 0;
    if (mapped>=0 && RTXDI_IsValidDIReservoir(old))
    {
        old.lightData = uint(mapped)|RTXDI_DIReservoir_LightValidBit;
        target = PTDIEvaluate(s,mapped,old.uvData).target;
    }
    r.weightSum *= r.targetPdf; // unfinalize the single fresh estimate
    bool selected = RTXDI_CombineDIReservoirs(r,old,PTRandom(rng),target);
    // A winning source already stores its own unoccluded target for this
    // exact seed and surface. Only a fresh winner needs the reverse lookup.
    float past = selected ? old.targetPdf : 0;
    uint index = RTXDI_GetDIReservoirLightIndex(r);
    int oldIndex = selected ? -1 : PTDITranslate(index,true);
    if (oldIndex>=0)
    {
        // Analytic emitters have no competing BSDF hit. Their discrete mass
        // cancels, but the old position, radiance and area Jacobian must match.
        // Stable IDs can move between slots even if both packed tables are byte-identical.
        uint bank = di[0].diagnostics.y ? frame.extent.w : 0u;
        uint slot = index<frame.extent.w ? bank+uint(oldIndex) : ~0u;
        past = PTDIEvaluate(PTDIUnpack(prev,eye),index,r.uvData,slot).target;
    }
    RTXDI_FinalizeResampling(r,selected ? past : r.targetPdf,r.targetPdf+old.M*past);
}
PTDIPixel PTPackSurface(PTHit hit, PTMaterial material)
{
    PTDIPixel p = (PTDIPixel)0;
    p.tag = hit.instance;
    p.position = hit.position;
    uint3 c = uint3(round(saturate(material.baseColor)*1023));
    bool thin = (instances[hit.instance].geometry.z & (PT_LEAF | PT_GRASS)) != 0;
    if (thin) material.metallic = saturate(material.leafMask);
    p.surface = uint4(PTDIEncode(hit.normal),PTDIEncode(hit.geometricNormal),
        c.x|(c.y<<10)|(c.z<<20)|(thin ? 0xc0000000u : 0x80000000u), f32tof16(material.roughness) |
        (uint(round(material.metallic*255))<<16) | (uint(round(material.specular*255))<<24));
    return p;
}
void PTDIStart(inout PTDIPixel p, float4 previous, inout uint rng)
{
    PTDISurface s = PTDIUnpack(p,frame.camera.xyz);
    RTXDI_DIReservoir r = PTDIInitial(s,rng);
    PTDITemporal(p,previous,s,r,rng);
    p.tag |= uint(r.M)<<24;
    p.reservoir = uint4(r.lightData,r.uvData,asuint(r.weightSum),asuint(r.targetPdf));
}

float3 PTDIResolve(uint2 xy, uint pixel, inout uint rng, out float3 diffuse, out float hitT)
{
    diffuse = 0;
    hitT = 65504;
    PTDIPixel p = currentDI[pixel];
    if (!(p.tag>>24)) return 0;
    PTDISurface s = PTDIUnpack(p,frame.camera.xyz);
    RTXDI_DIReservoir r = PTDIRead(p);

    uint neighbors[8];
    uint count = 0;
    float angle = PTRandom(rng)*2*PT_PI;
    [loop] for (uint i=0;i<di[0].counts.y;++i)
    {
        float phi = angle+i*2.39996323;
        float radius = di[0].thresholds.z*sqrt((i+PTRandom(rng))/di[0].counts.y);
        int2 offset = int2(round(float2(cos(phi),sin(phi))*radius));
        int2 at = int2(xy)+offset;
        if (!any(offset) || any(at<0) || any(at>=int2(frame.extent.xy))) continue;
        uint index = uint(at.y)*frame.extent.x+uint(at.x);
        PTDIPixel other = currentDI[index];
        if (!PTDICompatible(p,other,frame.camera.xyz)) continue;
        neighbors[count++] = index;
    }
    if (count && di[0].counts.y==1)
    {
        // A single neighbor needs only the winning sample's source score.
        // Keep the original balance estimator and its random sequence.
        PTDIPixel other = currentDI[neighbors[0]];
        RTXDI_DIReservoir candidate = PTDIRead(other);
        float target = PTDIEvaluate(s,RTXDI_GetDIReservoirLightIndex(candidate),candidate.uvData).target;
        float centerM = r.M;
        r.weightSum *= r.targetPdf*centerM;
        bool selected = RTXDI_CombineDIReservoirs(r,candidate,PTRandom(rng),target);
        float w = selected ? candidate.targetPdf : PTDISourceWeight(other,frame.camera.xyz,r);
        RTXDI_FinalizeResampling(r,selected ? w : r.targetPdf,centerM*r.targetPdf+w*candidate.M);
    }
    else if (count)
    {
        RTXDI_DIReservoir result = RTXDI_EmptyDIReservoir();
        [loop] for (uint n=0;n<count;++n)
        {
            PTDIPixel other = currentDI[neighbors[n]];
            RTXDI_StreamNeighborWithPairwiseMIS(result,PTRandom(rng),PTDIRead(other),
                PTDIUnpack(other,frame.camera.xyz),r,s,count);
        }
        RTXDI_StreamCanonicalWithPairwiseStep(result,PTRandom(rng),r,s);
        RTXDI_FinalizeResampling(result,1,float(count));
        r = result;
    }
    PTDIEvaluation e = PTDIEvaluate(s,RTXDI_GetDIReservoirLightIndex(r),r.uvData);
    if (!(r.weightSum>0) || PTMax(e.value)<=0) return 0;
    float3 origin = PTOffset(s.position,s.face,e.light.direction);
    float3 scale = r.weightSum*PTDirect(e.light,origin,0,e.pdf,frame.path.x-1,rng,~0u);
    // Visibility has already consumed its random draws. Keep the distance
    // guide even for blocked lights, but skip fog and lobe splitting at zero.
    hitT = e.light.distance;
    if (all(scale==0)) return 0;
    if (frame.sky.y)
    {
        float3 ray = s.position - frame.camera.xyz;
        scale *= PTFogTransmission(frame.camera.xyz,normalize(ray),length(ray),~0u);
    }
    float3 local = float3(0,0,dot(e.light.direction,s.normal));
    float3 front = PTDiffuse(s.material,s.view,local)*(1-s.foliage.tau)*PTLightMass(RTXDI_GetDIReservoirLightIndex(r));
    diffuse = (s.thin && local.z<0 ? e.value : min(e.value,front))*scale;
    return e.value*scale;
}
