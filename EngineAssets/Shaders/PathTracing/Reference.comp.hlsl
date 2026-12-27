#include "PathTracingScene.hlsli"
#include "PathTracingLeaf.hlsli"
#include "PathTracingDecal.hlsli"
#include "PathTracingDiffusion.hlsli"
#include "PathTracingHair.hlsli"
#include "PathTracingLights.hlsli"
// Keep support even for tiny emitters and texture/sky peaks missed by the power estimate.
static const float PTUniformMix = 1.0 / 32.0;
float PTLightMass(uint index)
{
#ifdef PT_WITH_REGIR
    // Reservoir and grid indices are GPU data. A stale entry must not index
    // either end of the current frame's compact CDF.
    if (index>=frame.path.z) return 0;
#endif
    float total = lightCdf[frame.path.z - 1u];
    float uniformMass = 1.0 / float(frame.path.w + 1u);
    if (index >= frame.path.w) uniformMass /= PT_SKY_CELLS;
    float previous = index > 0u ? lightCdf[index - 1u] : 0.0;
    float mass = total > 0.0 ? lerp(max(lightCdf[index] - previous, 0.0) / total, uniformMass, PTUniformMix) : uniformMass;
    // Reserve half of the proposals for authored lights in emissive-heavy scenes.
    if (frame.extent.w) mass = 0.5 * (mass + (index < frame.extent.w ? 1.0 / frame.extent.w : 0.0));
    return mass;
}
uint PTSelectLight(inout uint random, uint stratum = ~0u)
{
    float total = lightCdf[frame.path.z - 1u];
    float mixSample = PTRandom(random);
    float u = PTRandom(random);
    if (stratum < 2u)
    {
        // One draw per half of the power/uniform CDF. Use 23 random bits
        // plus one stratum bit so the last sample cannot round up to 1.
        u = (floor(u*8388608.0) + float(stratum)*8388608.0) * (1.0/16777216.0);
    }
    else if (frame.extent.w)
    {
        if (mixSample < 0.5) return min(uint(u * frame.extent.w),frame.extent.w-1u);
        mixSample = 2.0*mixSample - 1.0;
    }
    if (mixSample < PTUniformMix || !(total > 0.0))
    {
        uint index = min(uint(u * (frame.path.w + 1u)), frame.path.w);
        if (index == frame.path.w) index += uint(PTRandom(random) * PT_SKY_CELLS);
        return index;
    }
    uint low = 0u, high = frame.path.z - 1u;
    float threshold = u * total;
    while (low < high)
    {
        uint mid = low + (high - low) / 2u;
        if (lightCdf[mid] <= threshold) low = mid + 1u;
        else high = mid;
    }
    return low;
}
float PTAreaPdf(float mass, float distance2, float cosine, float area)
{
    return area > 0.0 && cosine > 0.0 ? mass * distance2 / (area * cosine) : 0.0;
}
float PTEmitterPdf(PTHit hit, float3 previous)
{
    PTInstanceGPU data = instances[hit.instance];
    if ((data.geometry.z & PT_GRASS) || data.geometry.w == 0u || hit.area <= 0.0 || frame.path.z == 0u) return 0.0;
    float3 difference = hit.position - previous;
    float distance2 = dot(difference, difference);
    float cosine = abs(dot(hit.geometricNormal, difference / sqrt(max(distance2, 1e-20))));
    uint index = frame.extent.w + data.geometry.w - 1u + hit.primitive;
    return PTAreaPdf(PTLightMass(index), distance2, cosine, hit.area);
}
struct PTLightSample { float3 direction, value, endpoint; float pdf, distance; bool competesWithBSDF; };
// Keep shared traversal, light and fog functions out of each inlined DI proposal.
PT_SHARED_CALL PTLightSample PTResolveLight(uint selected, float3 position, inout uint random, uint analyticSlot = ~0u, bool volume = false)
{
    PTLightSample result = (PTLightSample)0;
    result.distance = 1e30;
    result.pdf = PTLightMass(selected);
#ifdef PT_WITH_REGIR
    if (selected>=frame.path.z) return result;
#endif
    if (selected >= frame.path.w)
    {
        result.direction = PTSkyDirection(selected - frame.path.w, PTRandom2(random));
        result.value = PTSky(result.direction);
        result.pdf *= PT_SKY_CELLS / (4.0 * PT_PI);
        result.competesWithBSDF = true;
        return result;
    }
    float3 lightPosition, lightNormal;
    float area = 0.0, solidAnglePdf = 0;
    if (selected >= frame.extent.w)
    {
        uint instance = emitters[selected - frame.extent.w];
        PTInstanceGPU data = instances[instance];
        uint primitive = selected - frame.extent.w + 1u - data.geometry.w;
        float3 p, edge1, edge2;
        float2 uv0, uv1, uv2;
#ifdef PT_WITH_REGIR
        // The light power pass publishes geometry for the current frame slot.
        // Leave the sample, coverage, emission, PDF and visibility per path.
        uint count, stride;
        lightVolumes.GetDimensions(count,stride);
        uint base = frame.path.w + 4*(selected-frame.extent.w);
        if (base+3<count)
        {
            float4 va = lightVolumes[base], vb = lightVolumes[base+1];
            float4 vc = lightVolumes[base+2], uv = lightVolumes[base+3];
            p = va.xyz; edge1 = vb.xyz; edge2 = vc.xyz;
            uv0 = float2(va.w,vb.w); uv1 = uv.xy; uv2 = uv.zw;
        }
        else
#endif
        {
            uint3 tri = PTLocalEdges(data.geometry.x, primitive, p, edge1, edge2);
            uv0 = PTAttribute(data.geometry.x,tri.x,1).xy;
            uv1 = PTAttribute(data.geometry.x,tri.y,1).xy;
            uv2 = PTAttribute(data.geometry.x,tri.z,1).xy;
        }
        float2 u = PTRandom2(random);
        float s = sqrt(u.x);
        float2 bary = float2(s * (1.0 - u.y), s * u.y);
        float3 a, ab, ac, areaNormal;
        PTTransformEdges(data, p, edge1, edge2, a, ab, ac, areaNormal);
        lightPosition = a + (ab * bary.x + ac * bary.y);
        area = PTTriangleArea(areaNormal, lightNormal);
#ifdef PT_SECONDARY_COVERAGE
        float2 emitterUV = uv0*(1.0-bary.x-bary.y)+uv1*bary.x+uv2*bary.y;
        result.value = PTEmission(instance,emitterUV);
        if (!PTAlpha(instance,primitive,bary,random,true,emitterUV,true)) result.value = 0.0;
#else
        result.value = PTEmission(instance, uv0*(1.0-bary.x-bary.y)+uv1*bary.x+uv2*bary.y);
        if (!PTAlpha(instance, primitive, bary, random)) result.value = 0.0;
#endif
        result.competesWithBSDF = true;
    }
    else
    {
        PTLightGPU light = lights[analyticSlot == ~0u ? selected : analyticSlot];
        uint type = uint(light.positionType.w);
        result.value = light.radianceRange.rgb;
        if (light.parameters.z > 0.0) result.value *= SampleLightCookie(int(light.parameters.z)-1,position,0.0);
        if (type == 0u)
        {
            result.direction = light.directionOuter.xyz;
            return result;
        }
        lightPosition = light.positionType.xyz;
        if (type == 3u)
        {
            float3 center = lightPosition-position;
            float ratio = dot(center,center)/(light.radianceRange.w*light.radianceRange.w);
            float window = saturate(1.0-ratio*ratio);
            result.value *= window*window;
            float2 sampleUV = PTRandom2(random);
            float2 u = sampleUV*2-1;
            if (volume)
            {
                // At close range an area sample can carry unbounded 1/r^2 weight.
                // Draw a uniform azimuth along one axis, then uniform
                // sin(elevation) along the other at that azimuth. Since
                // dOmega = dAzimuth * dSinElevation, no area Jacobian remains.
                float2 halfSize = float2(light.rightWidth.w,light.upHeight.w);
                float2 offset = float2(dot(center,light.rightWidth.xyz),dot(center,light.upHeight.xyz));
                float z = abs(dot(center,light.directionOuter.xyz));
                bool swapAxes = halfSize.y>halfSize.x;
#if defined(PT_VISIBLE_VOLUME) && !defined(PT_CAMERA_VOLUME)
                // Across a strip's narrow axis the conditional sine span is
                // nearly constant. Near its plane beyond an end it can instead
                // collapse at the centre, so keep the long axis first there.
                float narrow = min(halfSize.x,halfSize.y);
                float wide = max(halfSize.x,halfSize.y);
                float along = abs(swapAxes ? offset.y : offset.x);
                if (wide>=2*narrow && (z>=2*narrow || along<=wide+z)) swapAxes = !swapAxes;
#endif
                float2 lo = offset-halfSize, hi = offset+halfSize;
                if (swapAxes) { lo=lo.yx; hi=hi.yx; }
                if (z>1e-5 && z<4*max(halfSize.x,halfSize.y) && all(lo<3*z) && all(hi>-3*z) &&
                    min(halfSize.x,halfSize.y)>1e-5*z)
                {
                    float2 angle = atan2(float2(lo.x,hi.x),z);
                    float x = z*tan(lerp(angle.x,angle.y,sampleUV.x));
                    float d2 = z*z+x*x;
                    float2 yBounds = float2(lo.y,hi.y);
                    float2 sine = yBounds*rsqrt(d2+yBounds*yBounds);
                    float h = lerp(sine.x,sine.y,sampleUV.y);
                    float y = h*sqrt(d2/max(1-h*h,1e-12));
                    float measure = (angle.y-angle.x)*(sine.y-sine.x);
                    if (measure>0)
                    {
                        u = clamp(((swapAxes ? float2(y,x) : float2(x,y))-offset)/halfSize,-1,1);
                        solidAnglePdf = rcp(measure);
                    }
                }
            }
            result.value *= PTRectEmission(light, 0.5 + u * float2(0.5, -0.5), max(0.0, light.parameters.x));
            lightPosition += light.rightWidth.xyz * (u.x * light.rightWidth.w) +
                light.upHeight.xyz * (u.y * light.upHeight.w);
            area = 4.0 * light.rightWidth.w * light.upHeight.w;
            lightNormal = light.directionOuter.xyz;
        }
        float3 difference = lightPosition - position;
        float distance2 = max(dot(difference, difference), 1e-12);
        result.direction = difference * rsqrt(distance2);
        result.distance = sqrt(distance2);
        result.endpoint = lightPosition;
        // Scene lights publish receiver-to-light axes and a finite-radius falloff.
        if (type != 3u)
        {
            float window = saturate(1.0-result.distance/light.radianceRange.w);
            result.value *= window*window;
            if (light.parameters.w > 0.0)
                result.value *= SampleIESProfile(int(light.parameters.w)-1, result.direction,
                    type == 2u ? light.directionOuter.xyz : float3(0,-1,0));
            if (type == 2u)
                result.value *= saturate((dot(result.direction,light.directionOuter.xyz)-light.directionOuter.w) /
                    max(light.parameters.x-light.directionOuter.w,1e-6));
            return result;
        }
        if (light.parameters.y < 0.5 && dot(lightNormal, -result.direction) <= 0.0) result.value = 0.0;
    }
    float3 difference = lightPosition - position;
    float distance2 = dot(difference, difference);
    result.distance = sqrt(max(distance2, 1e-20));
    result.direction = difference / result.distance;
    result.endpoint = PTOffset(lightPosition, lightNormal, -result.direction);
    float cosine = abs(dot(lightNormal, -result.direction));
    if (solidAnglePdf>0) result.pdf *= solidAnglePdf;
    else result.pdf = PTAreaPdf(result.pdf, distance2, cosine, area);
    return result;
}
// Keep DI reservoir evaluation in its original sampling domain. Continuation
// rays near a rectangle sample its solid angle to avoid rare 1/r^2 spikes.
#if defined(PT_RAY_QUEUE) || (defined(PT_VISIBLE_VOLUME) && !defined(PT_CAMERA_VOLUME))
PTLightSample PTTransportLight(uint index, float3 position, inout uint random)
{
    return PTResolveLight(index,position,random,~0u,true);
}
#else
#define PTTransportLight PTResolveLight
#endif
PTLightSample PTSampleLight(float3 position, inout uint random)
{
#ifdef PT_WITH_REGIR
    uint first = frame.sampling.w;
    bool hasLocal = frame.path.w > first;
    // Mix two unbiased estimates of local NEE 1:1. Keep the same MIS partition
    // on both BSDF hits and NEE. The RIS estimator weight is not a density.
    if (hasLocal && PTRandom(random)<0.5)
    {
        RTXDI_LightBufferRegion region = {first,frame.path.w-first,0,0};
        float3 jitter = float3(PTRandom2(random),PTRandom(random))-0.5;
        uint index; float weight;
        PTSampleLocalLight(position,jitter,PTRandom(random),region,index,weight);
        if (!(weight>0.0)) return (PTLightSample)0;
        PTLightSample choice = PTTransportLight(index,position,random);
        choice.value *= weight * PTLightMass(index);
        return choice;
    }
#endif
    uint selected = PTSelectLight(random);
    PTLightSample light = PTTransportLight(selected,position,random);
#ifdef PT_WITH_REGIR
    if (hasLocal && (selected<first || selected>=frame.path.w)) light.value *= 2.0;
#endif
    return light;
}
float3 PTLightVisibility(inout PTLightSample light, float3 origin, uint remaining, inout uint random, uint medium);
#include "PathTracingFog.hlsli"
float3 PTLightVisibility(inout PTLightSample light, float3 origin, uint remaining, inout uint random, uint medium)
{
    // Offset both endpoints. A shortened ray at an oblique angle can hit its own emitter.
    float3 shadow = light.distance < 1e29 ? light.endpoint - origin : light.direction;
    float maximum = light.distance < 1e29 ? 0.99999994 : 1e30;
    bool competes = light.competesWithBSDF;
    float3 visible = PTVisibility(origin,shadow,maximum,remaining,random,competes,medium);
    light.competesWithBSDF = competes;
    if (frame.sky.y && medium==~0u && PTMax(visible)>0)
        visible *= PTFogTransmission(origin,light.direction,light.distance,~0u);
    return visible;
}
float3 PTDirect(PTLightSample light, float3 origin, float3 extinction, float pdf, uint remaining, inout uint random, uint medium)
{
    float3 visibility = PTLightVisibility(light,origin,remaining,random,medium);
    return visibility * exp(-extinction * light.distance) * light.value / light.pdf *
        (light.competesWithBSDF ? PTMIS(light.pdf, pdf) : 1.0);
}
#ifdef PT_WITH_REGIR
#include "PathTracingDI.hlsli"
#include "PathTracingRelax.hlsli"
#if defined(PT_VISIBLE_VOLUME) && !defined(PT_CAMERA_VOLUME)
// 只由单样本 RR 的首命中预查路径调用。其他帧仍使用通用积分程序。
#define PT_FRONT_RR
#define PT_USE_RELAX false
#define PT_USE_RR true
#else
#define PT_USE_RELAX (di[0].forward.w>0)
#define PT_USE_RR (di[0].cameraSample.w)
#endif
#if !defined(PT_WITH_REPLAY) && !defined(PT_WITH_NRC) && !defined(PT_SHARC_QUERY) && !defined(PT_SHARC_UPDATE)
#define PT_LIGHTING_VIEWS
#ifdef PT_GBUFFER_PRIMARY
#include "PathTracingGBuffer.hlsli"
#elif defined(PT_RAY_QUEUE)
#include "PathTracingQueue.hlsli"
#endif
#ifdef PT_RASTER_PRIMARY
#include "PathTracingPrimary.hlsli"
#endif
#include "PathTracingCameraVolume.hlsli"

// One jittered camera sample with several conditional continuations. Keep
// the direct-light reservoir and camera fog common to all branches.
static const uint PTSheetBranches = 16;
struct PTBranchBatch
{
    uint index, count;
    bool primarySheet;
};
struct PTContribution
{
    float3 radiance, noisy, diffuse, directView, indirectView;
    float specDistance;
    bool rear;
    float3 position;
    float4 previous;
};
static PTBranchBatch ptBatch;
static PTContribution ptContribution;
groupshared PTContribution ptPartials[64];
// Only a primary hit can create a batch. Every continuation starts
// from the same camera seed, including stochastic cutouts and fog.
// Save the state just before the per-branch RNG split.
struct PTCameraVertex {
    PTHit hit;
    PTMaterial material;
    uint random;
    float3 source;
    float3 transmittance;
};
static PTCameraVertex ptCameraVertex;
#ifdef PT_FRONT_RR
bool PTBranchSampling() { return false; }
#else
bool PTBranchSampling() { return stepDI.resolve==PT_BRANCH_PASS; }
#endif
[[vk::binding(54,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> directView;
[[vk::binding(55,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> indirectView;
#endif

bool PTCompactLightSet() { return frame.extent.w>0 && frame.extent.w<=32; }

// Read a conservative candidate set. Without storage use the full small set.
uint PTWorldMask(float3 position, uint analytic)
{
#ifdef PT_WITH_REGIR
    uint n, stride;
    lightVolumes.GetDimensions(n,stride);
    uint table = frame.path.w + 4u*(frame.path.w-analytic);
    if (analytic > frame.sampling.w && table+256u <= n && all(isfinite(position.xz)))
    {
        float2 anchor = floor(lights[frame.sampling.w].positionType.xz*0.5);
        uint2 cell = uint2(clamp(floor(position.xz*0.5)-anchor+16.0,0.0,31.0));
            return asuint(lightVolumes[table+cell.y*8u+(cell.x>>2)])[cell.x&3u] & (~0u >> (32u-analytic));
    }
#endif
    return ~0u >> (32u-analytic);
}

// Resample at the actual scattering point, including displaced skin
// exits. Keep the original PDF for MIS and trace one shadow ray.
[noinline] PTLightSample PTSampleSurfaceLight(float3 position, float3 normal, float3 face,
    float3 tangent, float3 bitangent, PTMaterial material, float3 view, bool diffuseExit,
    bool cardPath, PTFiber fiber, inout uint rng)
{
    PTLightSample best = (PTLightSample)0;
    float sum = 0, selected = 0;
    // For a small authored light set, integrate its discrete index exactly.
    // Keep one random point per area light and an independent power estimate
    // for the sky and emissive triangles. An analytic power draw is a null
    // sample, not a retry. Preserve the original light PDF for BSDF MIS.
    uint analytic = frame.extent.w;
    bool compact = PTCompactLightSet();
    // Walk light IDs in order. Keep exact radius rejection before any RNG.
    uint mask = compact ? PTWorldMask(position,analytic) : 0;
#ifdef PT_FRONT_RR
    // The dedicated analytic half of PTSelectLight always contributes zero
    // here. Across both strata a sky/emitter index has expected count
    // 4 * PTLightMass(index), as before. Keep .25 below and the MIS density.
    uint count = compact ? countbits(mask)+2u : 8u;
#else
    uint count = compact ? countbits(mask)+4 : 8;
#endif
    [loop] for (uint i=0; i<count; ++i)
    {
        PTLightSample l;
        if (compact)
        {
            uint index;
            bool localLight = mask!=0u;
            if (!localLight)
            {
#ifdef PT_FRONT_RR
                index = PTSelectLight(rng,i+2u-count);
#else
                index = PTSelectLight(rng);
#endif
                if (index<analytic) continue;
            }
            else
            {
                index = firstbitlow(mask);
                mask &= mask-1u;
                if (index>=frame.sampling.w)
                {
                    float3 delta = lights[index].positionType.xyz-position;
                    float range = lights[index].radianceRange.w;
                    if (dot(delta,delta)>range*range*1.00001) continue;
                }
            }
            l = PTTransportLight(index,position,rng);
            l.value *= localLight ? PTLightMass(index) : .25;
        }
        else
        {
            l = PTSampleLight(position,rng);
            l.value *= rcp(float(count));
        }
        if (l.pdf<=0) continue;
        float score;
        if (fiber.energy>0)
        {
            // The fibre response already includes projected area. TT and
            // higher orders have support behind the card.
            float pdf;
            float3 bsdf = PTEvaluateFiber(fiber,l.direction,pdf);
            float mis = l.competesWithBSDF ? PTMIS(l.pdf,pdf) : 1.0;
            score = PTLuminance(l.value*bsdf)*(mis/l.pdf);
        }
        else if (cardPath)
        {
            // The receiver after a card may be any material. Use incident
            // light here and evaluate its actual BSDF only for the winner.
            score = PTLuminance(l.value)/l.pdf;
        }
        else
        {
            if (dot(l.direction,face)<=0) continue;
            float3 local = float3(dot(l.direction,tangent),dot(l.direction,bitangent),dot(l.direction,normal));
            if (local.z<=0) continue;
            float pdf = local.z/PT_PI;
            float3 bsdf;
            if (diffuseExit) bsdf = PTDiffuse(material,view,local);
            else bsdf = PTEvaluateBSDF(material,view,local,pdf);
            float mis = l.competesWithBSDF ? PTMIS(l.pdf,pdf) : 1.0;
            score = PTLuminance(l.value*bsdf)*(mis/l.pdf);
        }
        sum += score;
        if (PTRandom(rng)*sum < score) { best = l; selected = score; }
    }
    if (selected>0) best.value *= sum/selected;
    return best;
}
#ifdef PT_WITH_REPLAY
#include "PathTracingReplay.hlsli"
#endif
#endif
#ifdef PT_WITH_NRC
#include "PathTracingNRC.hlsli"
#define PTTraining (stepDI.resolve == 3)
#elif defined(PT_SHARC_UPDATE) || defined(PT_SHARC_QUERY)
#include "PathTracingSHaRC.hlsli"
#define PTTraining SHARC_UPDATE
#else
#define PTTraining false
#endif
#ifdef PT_SHEET_TRANSPORT
// Emission is already included. The remaining straight branch needs no BSDF sample.
bool PTThroughTerminalSheet(PTHit hit, PTInstanceGPU data, float3 direction, inout float3 origin,
    inout float3 throughput, inout uint sheets, inout uint maxBounces)
{
    if (sheets>=PTMaxSheets || !(data.geometry.z & PT_GLASS)) return false;
    float cosine = saturate(-dot(direction,hit.normal));
    PTGlass pane = PTResolveGlass(hit,PTResolveMaterial(hit),cosine);
    if (!pane.thin) return false;
    throughput *= PTSheetTransmittance(pane,cosine);
    if (!(PTMax(throughput)>0.0)) return false;
    ++sheets;
    ++maxBounces;
    origin = PTOffset(hit.position,hit.geometricNormal,direction);
    return true;
}
#endif

#ifdef PT_LIGHTING_VIEWS
// Randomly shifted R3 lattice for lobe choice and its 2D direction.
// All arithmetic before conversion is unsigned to preserve the low bits.
float3 PTLeafSequence(uint pixel)
{
    uint index = frame.sequence.x+stepDI.ordinal;
    uint2 xy = uint2(pixel%frame.extent.x,pixel/frame.extent.x);
    uint tile = (xy.y>>2)*frame.extent.x+(xy.x>>2);
    uint shift = tile*747796405u+frame.sampling.z*277803737u+0xb21e3ccdu;
    uint3 offset;
    offset.x = PTRandomBits(shift);
    offset.y = PTRandomBits(shift);
    offset.z = PTRandomBits(shift);
    uint3 v = offset+index*uint3(3518319155u,2882110345u,2360945575u);
    // Digitally shift a (0,4,3) base-2 net. Each 2x2 also covers
    // every quarter of each marginal, including the leaf lobe draw.
    uint3 digits = (xy.x&1u)*uint3(7,14,14) ^ (xy.y&1u)*uint3(9,9,7)
        ^ ((xy.x>>1)&1u)*uint3(1,8,8) ^ ((xy.y>>1)&1u)*uint3(2,4,12);
    return float3((v^(digits<<28u))>>8u)*(1.0/16777216.0);
}
#endif

float3 PTIntegrate(uint pixel, float3 origin, float3 direction, inout uint random, out float4 guide, out float4 albedo)
{
#ifdef PT_WITH_REGIR
    PTDIPixel primaryDI = (PTDIPixel)0;
    float4 previousPoint = 0;
    float3 emission = 0, diffuseFraction = 0, primaryResult = 0, diffuseDirect = 0;
    float secondaryHit = NRD_FP16_MAX;
    bool reflectedPrimary = false;
    float primaryR = 0;
#ifdef PT_LIGHTING_VIEWS
    // The emitter or sky reached by a first BSDF sample is direct lighting,
    // just like the same light reached by NEE. Split before shading hit two.
    float3 firstLight = 0;
    bool splitLight = false;
    bool rearSurface = false;
    float3 paneFilter = 1;
#endif
#endif
    // Replay and fresh paths must use the same accumulation order before any reuse.
    precise float3 result = 0.0;
    float3 throughput = 1.0, previousPosition = origin;
    float3 indirectScale = 1.0;
    float previousPdf = 0.0;
    bool previousDelta = true;
    float3 extinction = 0.0, scattering = 0.0;
    uint medium = ~0u;
    float etaScale = 1.0;
    guide = float4(0, 0, 0, 1e30); albedo = 0.0;
    uint maxBounces = frame.path.x;
#ifdef PT_SHEET_TRANSPORT
    uint sheets = 0;
#ifdef PT_WITH_REGIR
    bool primaryPane = false;
#endif
#endif
#ifdef PT_SHARC_UPDATE
    SharcState cache = (SharcState)0;
    SharcInit(cache);
#elif defined(PT_SHARC_QUERY)
    float previousRoughness = 0;
#endif
#ifdef PT_WITH_NRC
    NrcContext ctx = PTNeuralContext(pixel,PTTraining ? neural.trainingDimensions.x : frame.extent.x);
    NrcPathState cache = NrcCreatePathState(neural,PTTraining ? PTRandom(random) : 0);
    if (PTTraining) maxBounces = neural.maxPathVertices;
#endif
#ifdef PT_RAY_RESUME
    {
        uint4 q0 = ptWork.Load4(ptResumeAddress), q1 = ptWork.Load4(ptResumeAddress+16);
        uint4 q2 = ptWork.Load4(ptResumeAddress+32), q3 = ptWork.Load4(ptResumeAddress+48);
        uint4 q4 = ptWork.Load4(ptResumeAddress+64);
        origin = asfloat(q0.xyz); direction = asfloat(q1.xyz); random = q1.w;
        throughput = asfloat(q2.xyz); previousPdf = asfloat(q2.w);
        reflectedPrimary = (q3.w & 1u)!=0; previousDelta = (q3.w & 2u)!=0;
        result = accumulation[pixel].xyz; primaryResult = result;
        if (di[0].forward.w>0) { diffuseFraction = asfloat(q3.xyz); emission = result; }
        else emission = asfloat(q3.xyz);
        indirectScale = asfloat(q4.xyz); primaryR = asfloat(q4.w);
        primaryDI = currentDI[pixel]; previousPosition = primaryDI.position;
        uint2 xy = uint2(pixel%frame.extent.x,pixel/frame.extent.x);
        guide = normalDepth[xy]; albedo = albedoRoughness[xy];
    }
    // A resumed packet always starts after the first scattering event.
#define PT_CAMERA_VERTEX false
    for (uint bounce = 1u; bounce <= maxBounces; ++bounce)
#else
#define PT_CAMERA_VERTEX (!bounce)
    for (uint bounce = 0u; bounce <= maxBounces; ++bounce)
#endif
    {
        bool roulette = bounce && bounce >= frame.path.y;
#ifdef PT_SHEET_TRANSPORT
        // Each real scattering vertex gets exactly one continuation decision.
        roulette = !sheets && bounce && bounce-(maxBounces-frame.path.x) >= frame.path.y;
#endif
#ifdef PT_RAY_RESUME
        if (bounce==1) roulette=false;
#endif
#ifdef PT_WITH_NRC
        roulette = roulette && NrcCanUseRussianRoulette(cache);
#endif
        if (roulette)
        {
            float survive = clamp(PTMax(throughput) * etaScale, 0.05, 0.95);
#if defined(PT_WITH_REGIR) && !defined(PT_WITH_REPLAY) && !defined(PT_WITH_NRC) && !defined(PT_SHARC_QUERY) && !defined(PT_SHARC_UPDATE)
            // Give the 32 pixels in each 8x4 tile distinct roulette strata.
            // Per-path jitter and the random permutation keep each draw uniform.
            float u = PTRandom(random);
            if (di[0].cameraSample.z && bounce<=2)
            {
                // Avoid rare, very large contributions in the first two SR bounces.
                if (!PT_USE_RR) survive = max(survive,.5);
                uint2 at = uint2(pixel%frame.extent.x,pixel/frame.extent.x);
                uint tile = (at.y>>2u)*frame.extent.x + (at.x>>3u);
                uint draw = (tile*0x9e3779b9u) ^ ((frame.sequence.x+stepDI.ordinal)*0x85ebca6bu) ^
                    (frame.sequence.y*0xc2b2ae35u) ^ (frame.sampling.z+0xd1b54a35u);
                draw ^= (bounce-1)*0x27d4eb2du;
                uint lane = ((at.x&7)*13+(at.y&3)*8)&31;
                // Preserve the 8x4 pixel permutation for each continuation.
                // A shared survival stratum would kill every ray at once.
                uint shift = (PTRandomBits(draw)&31) ^ ((ptBatch.index*21)&31);
                u = min((float(lane^shift)+u)/32,0.99999994);
            }
            if (u>=survive) break;
#else
            if (PTRandom(random) >= survive) break;
#endif
            throughput /= survive;
        }
#if defined(PT_RAY_QUEUE) && !defined(PT_RAY_RESUME)
        // The first roulette draw belongs to the producer. The consumer reads
        // the original pixel's DI, guide images and accumulated radiance.
        bool relax = di[0].forward.w>0;
        if (bounce==1 && (di[0].diagnostics.z&4u) && primaryDI.surface.z &&
            medium==~0u && etaScale==1 && all(previousPosition==primaryDI.position) &&
            (!relax || (!previousDelta && primaryR==0 && all(result==emission) &&
                all(diffuseDirect==0) && all(indirectScale==1))))
        {
            PTAppendRay(pixel,PTQueueBin(direction,reflectedPrimary));
            uint record = PTQueueAddress(pixel);
            ptWork.Store4(record,uint4(asuint(origin),0u));
            ptWork.Store4(record+16,uint4(asuint(direction),random));
            ptWork.Store4(record+32,asuint(float4(throughput,previousPdf)));
            uint flags = (previousDelta ? 2u : 0u) | (reflectedPrimary ? 1u : 0u);
            ptWork.Store4(record+48,uint4(asuint(relax ? diffuseFraction : emission),flags));
            ptWork.Store4(record+64,asuint(float4(indirectScale,primaryR)));
            currentDI[pixel] = primaryDI;
            return result;
        }
#endif
        PTHit hit;
#ifdef PT_WITH_REGIR
        bool found;
#ifdef PT_LIGHTING_VIEWS
        bool reuse = PT_CAMERA_VERTEX && ptBatch.index>=PT_BRANCH_WIDTH;
        if (reuse)
        {
            hit=ptCameraVertex.hit;
            found=true;
            random=ptCameraVertex.random;
        }
        else
#endif
#ifdef PT_FRONT_RR
        if (PT_CAMERA_VERTEX)
            found=PTReadFront(pixel,direction,random,hit);
        else
#endif
#ifdef PT_RASTER_PRIMARY
        if (!bounce && di[0].diagnostics.z && PTPrimaryHit(pixel,origin,direction,hit)) found = true;
        else
#endif
#ifdef PT_GBUFFER_PRIMARY
        if (!bounce && di[0].diagnostics.z && PTGBufferHit(pixel,origin,direction,hit)) found=true;
        else
#endif
            found = PTTrace(origin, direction, 1e30, false, random, hit, false, medium,
#ifdef PT_LIGHTING_VIEWS
                (bounce==sheets && sheets<=2 && PTBranchSampling()) ||
#endif
                (PT_CAMERA_VERTEX && !PTTraining), bounce==maxBounces
#ifdef PT_LIGHTING_VIEWS
                ,bounce==sheets && sheets<2 && PTBranchSampling()
#endif
            );

#else
        bool found = PTTrace(origin, direction, 1e30, false, random, hit, false, medium);
#endif
        float3 fogSource = 0;
#ifdef PT_LIGHTING_VIEWS
        if (reuse)
        {
            result=ptCameraVertex.source;
            throughput=ptCameraVertex.transmittance;
        }
        else
#endif
        if (frame.sky.y && medium==~0u)
        {
            float transmittance = 1;
#ifdef PT_WITH_REGIR
            uint2 strata = ~0u;
            if (PT_CAMERA_VERTEX && !PTTraining)
            {
                // Randomize a complete 8x8 stratum permutation independently
                // for optical depth and the local-light draw. Keep sub-bin jitter.
                uint x = pixel%frame.extent.x, y = pixel/frame.extent.x;
                uint a = x^y;
                uint lane = ((a&1)<<5) | ((y&1)<<4) | ((a&2)<<2) | ((y&2)<<1) | ((a&4)>>1) | ((y&4)>>2);
                uint seed = ((y>>3)*frame.extent.x+(x>>3))*0x9e3779b9u ^
                    (frame.sequence.x+stepDI.ordinal)*0x85ebca6bu ^ frame.sequence.y ^ frame.sampling.z;
                uint shift = PTRandomBits(seed);
                strata = (uint2(lane,lane*23)+uint2(shift,shift>>16))&63;
            }
#endif
#ifdef PT_LIGHTING_VIEWS
            bool useGrid = PT_CAMERA_VERTEX && found && di[0].volumeTile;
            if (useGrid)
            {
                transmittance = PTFogTransmission(origin,direction,hit.distance,~0u);
                useGrid = PTCameraScattering(direction,hit.distance,1-transmittance,fogSource);
            }
            // Sky rays traverse the whole medium. Stratify optical distance
            // and local-light selection without replacing the far density bins.
            if (PT_CAMERA_VERTEX && !found && di[0].volumeTile)
            {
                [loop] for (uint draw=0;draw<4;++draw)
                {
                    fogSource += PTFogSegment(origin,direction,1e30,maxBounces,random,transmittance,strata);
                    strata = (strata+uint2(16,17))&63;
                }
                fogSource *= throughput*.25;
            }
            else if (!useGrid)
#endif
            fogSource = throughput * PTFogSegment(origin,direction,found ? hit.distance : 1e30,
                maxBounces-bounce,random,transmittance
#ifdef PT_WITH_REGIR
                ,strata
#endif
            );
#ifdef PT_WITH_REGIR
            if (PT_CAMERA_VERTEX && !PTTraining && PT_USE_RELAX
#ifdef PT_LIGHTING_VIEWS
                && !ptBatch.index
#endif
#ifdef PT_WITH_REPLAY
                && !replay.again
#endif
            )
            {
                uint2 xy = uint2(pixel%frame.extent.x,pixel/frame.extent.x);
                float4 fog = float4(fogSource,1-transmittance)/frame.sampling.x;
                if (stepDI.ordinal) fog += radiance[xy];
                radiance[xy] = min(fog,NRD_FP16_MAX);
            }
#endif
            result += fogSource;
            throughput *= transmittance;
        }
        if (!found)
        {
            float lightPdf = PTLightMass(frame.path.w + PTSkyCell(direction)) * (PT_SKY_CELLS / (4.0 * PT_PI));
            result += throughput * PTSky(direction) * (previousDelta ? 1.0 : PTMIS(previousPdf, lightPdf));
#ifdef PT_LIGHTING_VIEWS
            if (bounce==1) { firstLight = result-fogSource; splitLight = true; }
#endif
#ifdef PT_WITH_REPLAY
            if (bounce==1) replay.direct = result-emission-fogSource;
#endif
#ifdef PT_WITH_NRC
            NrcUpdateOnMiss(cache);
#endif
            break;
        }
#ifdef PT_WITH_REGIR
        if (bounce==1) secondaryHit = hit.distance;
#ifdef PT_LIGHTING_VIEWS
        if (rearSurface && secondaryHit==NRD_FP16_MAX) secondaryHit = hit.distance;
#endif
#endif
        if (PTMax(scattering) > 0.0)
        {
            float t = PTFreeFlight(extinction,scattering,hit.distance,throughput,random);
            if (t < hit.distance)
            {
                if (bounce == maxBounces || PTMax(throughput) <= 0.0) break;
                origin += direction*t;
                previousPosition = origin;
                previousPdf = 1.0/(4.0*PT_PI);
                previousDelta = false;
                PTLightSample light = PTSampleLight(origin,random);
                if (light.pdf > 0.0 && PTMax(light.value) > 0.0)
                    result += throughput*previousPdf*PTDirect(light,origin,extinction,previousPdf,maxBounces-bounce-1u,random,medium);
                direction = PTUniformSphere(PTRandom2(random));
#ifdef PT_SHEET_TRANSPORT
                sheets = 0;
#endif
                continue;
            }
        }
        else throughput *= exp(-extinction * hit.distance);
        PTInstanceGPU data = instances[hit.instance];
#ifdef PT_WITH_REGIR
        if (bounce == maxBounces)
        {
            float density = previousDelta ? 0.0 : PTEmitterPdf(hit,previousPosition);
            result += throughput * PTEmission(hit.instance,hit.uv) * (previousDelta ? 1.0 : PTMIS(previousPdf,density));
#ifdef PT_LIGHTING_VIEWS
            if (bounce==1) { firstLight = result-fogSource; splitLight = true; }
#endif
#ifdef PT_WITH_REPLAY
            if (bounce==1) replay.direct = result-emission-fogSource;
#endif
#ifdef PT_SHEET_TRANSPORT
            if (PTThroughTerminalSheet(hit,data,direction,origin,throughput,sheets,maxBounces)) continue;
#endif
            break;
        }
#endif
        PTMaterial material;
#ifdef PT_LIGHTING_VIEWS
        if (reuse) material=ptCameraVertex.material;
        else
#endif
        {
            if (data.geometry.x == ~0u) material = PTTerrainMaterial(hit, direction, PTTextureBase(data));
            else material = PTResolveMaterial(hit);
            if (frame.sequence.w) PTApplyDecals(hit, material, direction);
#ifdef PT_LIGHTING_VIEWS
            if (PT_CAMERA_VERTEX)
            {
                ptCameraVertex.hit=hit;
                ptCameraVertex.material=material;
                ptCameraVertex.source=result;
                ptCameraVertex.transmittance=throughput;
                ptCameraVertex.random=random;
            }
#endif
        }
#ifndef PT_RAY_RESUME
        if (bounce == 0u) { guide = float4(hit.normal, hit.distance); albedo = float4(material.baseColor, material.roughness); }
#endif
        float emitterPdf = previousDelta ? 0.0 : PTEmitterPdf(hit, previousPosition);
        float coverage = 1;
#ifdef PT_LIGHTING_VIEWS
        bool splitPane = bounce==sheets && sheets<2 && PTBranchSampling() && PTIsSheet(hit.instance);
        if (splitPane) coverage = saturate(customMaterials[data.geometry.y].values[0].w *
            PTSurfaceTexture(PTTextureBase(data),hit).a);
#endif
        result += throughput * coverage * PTEmission(hit.instance, hit.uv) * (previousDelta ? 1.0 : PTMIS(previousPdf, emitterPdf));
#ifdef PT_LIGHTING_VIEWS
        if (bounce==1) { firstLight = result-fogSource; splitLight = true; }
#endif
#ifdef PT_WITH_REPLAY
        if (bounce==1) replay.direct = result-emission-fogSource;
#endif
        if ((instances[hit.instance].geometry.z & PT_UNLIT) != 0u) break;
        // maxBounces 计散射次数；终端射线仍收集发光/天空，镜面不会因一次散射预算变黑。
        if (bounce == maxBounces)
        {
#ifndef PT_WITH_REGIR
#ifdef PT_SHEET_TRANSPORT
            if (PTThroughTerminalSheet(hit,data,direction,origin,throughput,sheets,maxBounces)) continue;
#endif
#endif
            break;
        }
#ifdef PT_WITH_REGIR
        if (!PTTraining && PT_CAMERA_VERTEX && !(data.geometry.z & PT_GLASS))
        {
            primaryDI = PTPackSurface(hit,material);
            bool guideMotion = PT_USE_RELAX && stepDI.ordinal+1==frame.sampling.x;
            if (di[0].counts.z || guideMotion) previousPoint = PTPreviousPoint(hit,data);
            if (guideMotion
#ifdef PT_LIGHTING_VIEWS
                && !ptBatch.index
#endif
            ) PTWriteMotion(pixel,hit.position,previousPoint);
            emission = result;
        }
#endif
#ifdef PT_LIGHTING_VIEWS
        // Straight transmission preserves the camera direction. Filter only
        // the first ordinary receiver's scattering. Primary emission, the
        // pane reflection and all pre-receiver fog stay out of this signal.
        if (sheets && bounce==sheets && sheets<=2 && ptBatch.count>1 &&
            !(data.geometry.z & (PT_GLASS|PT_LEAF|PT_GRASS|PT_HAIR|PT_CLOTH|PT_SKIN|PT_SUBSURFACE)))
        {
            rearSurface = true;
            secondaryHit = NRD_FP16_MAX;
            primaryDI = PTPackSurface(hit,material);
            // M=0 excludes this guide from DI reuse. The unused reservoir
            // holds the RGB filter to remodulate after RELAX at this pixel.
            primaryDI.reservoir = uint4(asuint(paneFilter),~0u);
            emission = result;
            ptContribution.rear = true;
            ptContribution.position = hit.position;
            ptContribution.previous = PTPreviousPoint(hit,data);
        }
#endif
        // Grass micro-occlusion and authored indirect strength affect only a subsequent
        // scattering event. Direct samples and the BSDF hit of the same light must agree.
        throughput *= indirectScale;
        indirectScale = 1.0;
#ifdef PT_WITH_NRC
        // Emission belongs to the incoming segment. The cache owns reflected direct
        // and indirect light only, so the immediate return precedes local NEE.
        bool special = (data.geometry.z & (PT_SKIN|PT_SUBSURFACE|PT_HAIR|PT_GLASS|PT_CLOTH|PT_LEAF)) != 0;
        NrcProgressState progress = PTNeuralHit(ctx,cache,hit,material,-direction,bounce,special,throughput,result);
        if (progress == NrcProgressState::TerminateImmediately) break;
#endif
#ifdef PT_SHARC_UPDATE
        // Push the incoming segment to older vertices. Only reflected lighting
        // belongs to this vertex, so neither emission nor fog is stored twice.
        bool storeVertex = PTCacheSurface(data,material,medium);
        if (storeVertex)
        {
            SharcUpdateMiss(PTCacheParameters(),cache,result);
            SharcSetThroughput(cache,throughput);
            result = 0;
            throughput = 1;
        }
#elif defined(PT_SHARC_QUERY)
        // Avoid reconstructing grazing-angle specular energy from diffuse cache entries.
        if (bounce && !previousDelta && previousRoughness>=.35 && dot(-direction,hit.normal)>.45 &&
            PTCacheSurface(data,material,medium))
        {
            SharcParameters p = PTCacheParameters();
            uint level = HashGridGetLevel(hit.position,p.hashGridParameters);
            float voxel = HashGridGetVoxelSize(level,p.hashGridParameters);
            float a = previousRoughness*previousRoughness;
            float spread = 2*hit.distance*sqrt(.5*a*a/max(1e-6,1-a*a));
            if (min(spread,hit.distance)>voxel)
            {
                float3 cached;
                InterlockedAdd(cacheStats[0],1);
                if (SharcGetCachedRadiance(p,PTCacheHit(hit,material),cached,false) && all(isfinite(cached)))
                {
                    result += throughput*max(0,cached);
                    InterlockedAdd(cacheStats[1],1);
                    break;
                }
            }
        }
        previousRoughness = material.roughness;
#endif
        bool diffuseExit = false;
        float noV = dot(-direction,hit.normal);
        if (data.geometry.z & (PT_SKIN | PT_SUBSURFACE))
        {
            uint base = PTTextureBase(data);
            uint index = data.geometry.y & 0xffffu;
            bool skinSurface = (data.geometry.z & PT_SKIN) != 0u;
            PTSkin skin = (PTSkin)0;
            float amount;
            if (skinSurface)
            {
                skin = skinMaterials[index];
                amount = saturate(skin.scatter.w*PTSurfaceTexture(base+4u,hit).r);
            }
            else amount = saturate(pbrMaterials[index].factors.z);
            float p = amount*clamp(1.0-PTSpecularProbability(material,noV),0.05,0.95);
            diffuseExit = PTRandom(random) < p;
            if (diffuseExit)
            {
                if (!PTSampleDiffusion(hit,material,skin,data,random)) break;
                throughput *= amount/p;
            }
            else
            {
                // Choose once for both NEE and continuation so their conditional PDFs match.
                if (skinSurface)
                    material.roughness = clamp(material.roughness*(PTRandom(random) < skin.lobe.w ? skin.lobe.x : skin.lobe.y),0.045,1.0);
                material.baseColor *= 1.0-amount;
                throughput /= 1.0-p;
            }
        }
        float3 tangent, bitangent;
        bool cloth = false;
#ifdef PT_WITH_CLOTH
        cloth = (data.geometry.z & PT_CLOTH) != 0u;
        PTCloth fabric = (PTCloth)0;
        if (cloth)
        {
            float3 n;
            BuildClothOpticalFrame(hit.normal, -direction, hit.fiber, n, tangent, bitangent);
            fabric = PTResolveCloth(clothMaterials[data.geometry.y], material.roughness, PTTexture(PTTextureBase(data) + 4u, hit.uv).r);
        }
        else
#endif
            PTBasis(hit.normal, tangent, bitangent);
        float3 view = float3(dot(-direction, tangent), dot(-direction, bitangent), noV);
        bool dielectric = (data.geometry.z & PT_GLASS) != 0u;
        bool grass = (data.geometry.z & PT_GRASS) != 0u;
        bool leaf = (data.geometry.z & (PT_LEAF | PT_GRASS)) != 0u;
        PTLeaf foliage = (PTLeaf)0;
        if (grass) foliage = PTGrassLeaf(material.leafMask);
        else if (leaf) foliage = PTResolveLeaf(leafMaterials[data.geometry.y], material.leafMask);
        PTGlass glass = (PTGlass)0;
        if (dielectric) glass = PTResolveGlass(hit, material, view.z);
#ifdef PT_LIGHTING_VIEWS
        if (PT_CAMERA_VERTEX && PTBranchSampling())
        {
            // Keep one camera sample and one primary DI solve. The first
            // and second sheet splits leave at least four transmitted paths.
            if (splitPane)
            {
                ptBatch.primarySheet = true;
                ptBatch.count = PTSheetBranches;
            }
            else if (!(data.geometry.z & (PT_GLASS|PT_LEAF|PT_GRASS|PT_HAIR|PT_SKIN|PT_SUBSURFACE|PT_CLOTH)))
                ptBatch.count = material.roughness<.42 ? 8 : 4;
            // Preserve all primary coverage draws. Only the subsequent
            // scattering dimensions are randomized independently.
            if (ptBatch.index)
            {
                random ^= ptBatch.index*0x9e3779b9u;
                PTRandomBits(random);
            }
        }
#endif
        bool hair = (data.geometry.z & PT_HAIR) != 0u;
        PTFiber fiber = (PTFiber)0;
        if (hair) fiber = PTPrepareFiber(hit, material, -direction);
#ifdef PT_WITH_REGIR
        // R is the achromatic reflection mass integrated over the fibre
        // cross section. It is positive for hair and zero for other surfaces.
        if (PT_CAMERA_VERTEX) primaryR = fiber.center.x + fiber.sides.x;
#endif
        bool signalVertex = PT_CAMERA_VERTEX;
#ifdef PT_LIGHTING_VIEWS
        signalVertex = signalVertex || (rearSurface && bounce==sheets);
#endif
        float3 clothDiffuse = 0;
#if defined(PT_WITH_REGIR) && !defined(PT_RAY_RESUME)
        if (!PTTraining && bounce==0 && !dielectric && !cloth && !hair && !(data.geometry.z & (PT_SKIN | PT_SUBSURFACE)))
        {
#ifdef PT_WITH_REPLAY
            if (replay.again) random = replay.old.x;
            else
            {
                PTDIStart(primaryDI,previousPoint,random);
                PTReplayStart(pixel,primaryDI,previousPoint,random);
            }
#else
#ifdef PT_LIGHTING_VIEWS
            // The surface is identical. Only branch zero owns the DI reservoir.
            if (!ptBatch.index)
#endif
                PTDIStart(primaryDI,previousPoint,random);
#endif
        }
        else
#endif
        {
            PTLightSample light;
#ifdef PT_WITH_REGIR
            // A rare, high-weight analytic draw at the next vertex is
            // visible through the card even when the next material is skin.
            bool cardPath = (hair || (primaryR>0 && bounce==1)) && PTCompactLightSet();
            bool panePath = false;
#ifdef PT_SHEET_TRANSPORT
            // Evaluate local proposals on both continuations and on the
            // scattering vertex behind a transparent primary.
            if (PT_CAMERA_VERTEX) primaryPane = dielectric && glass.thin;
            panePath = (primaryPane || sheets>0 || (dielectric && glass.thin)) && PTCompactLightSet();
            if (panePath && (dielectric || leaf || cloth)) cardPath=true;
#endif
#ifdef PT_LIGHTING_VIEWS
            // RR has one continuation per pixel. Its ordinary second hit still
            // needs the small-light-set estimator used by cooperative paths.
            bool secondary = bounce && ptBatch.count>1 && !dielectric && !leaf && !cloth && !hair && PTCompactLightSet();
#if defined(PT_RAY_QUEUE) || defined(PT_FRONT_RR)
            secondary = secondary || (bounce && di[0].cameraSample.w>0 && !dielectric && !leaf && !cloth && !hair && PTCompactLightSet());
#endif
#else
            bool secondary = false;
#endif
            if (cardPath || panePath || secondary || (PT_CAMERA_VERTEX && (data.geometry.z & (PT_SKIN | PT_SUBSURFACE))))
                light = PTSampleSurfaceLight(hit.position,hit.normal,hit.geometricNormal,
                    tangent,bitangent,material,view,diffuseExit,cardPath,fiber,random);
            else
#endif
                light = PTSampleLight(hit.position, random);
            float geoCosine = dot(hit.geometricNormal, light.direction);
            if (light.pdf > 0.0 && PTMax(light.value) > 0.0 && (dielectric || cloth || leaf || hair || geoCosine > 0.0))
            {
                float3 local = float3(dot(light.direction, tangent), dot(light.direction, bitangent), dot(light.direction, hit.normal));
                float bsdfPdf;
                float3 value;
                if (diffuseExit)
                {
                    bsdfPdf = saturate(local.z)/PT_PI;
                    value = PTDiffuse(material,view,local);
                }
                else if (hair) value = PTEvaluateFiber(fiber,light.direction,bsdfPdf);
                else if (dielectric) value = PTEvaluateGlass(glass, material.roughness, view, local, bsdfPdf);
                else if (leaf) value = PTEvaluateLeaf(foliage, material, view, local, bsdfPdf);
#ifdef PT_WITH_CLOTH
                else if (cloth) value = PTEvaluateCloth(fabric, material, view, local, bsdfPdf, clothDiffuse);
#endif
                else value = PTEvaluateBSDF(material, view, local, bsdfPdf);
                if (PTMax(value) > 0.0 && (hair || local.z * geoCosine > 0.0))
                {
                    float3 shadowOrigin = PTOffset(hit.position, hit.geometricNormal, light.direction);
                    bool crossBoundary = dielectric && !glass.thin && local.z < 0.0;
                    float3 sigma = crossBoundary ? (hit.entering ? glass.extinction : 0.0) : extinction;
                    uint interior = crossBoundary ? (hit.entering ? hit.instance : ~0u) : medium;
                    result += coverage * throughput * value * PTDirect(light,shadowOrigin,sigma,bsdfPdf,maxBounces-bounce-1u,random,interior);
#ifdef PT_WITH_REGIR
                    if (signalVertex && primaryDI.surface.z && PT_USE_RELAX)
                        diffuseDirect = (result-emission)*PTDiffuseShare(material,view,local,value,
                            diffuseExit,hair,cloth,clothDiffuse,foliage.tau);
#endif
                }
            }
        }
#ifdef PT_WITH_NRC
        if (progress == NrcProgressState::TerminateAfterDirectLighting) break;
#endif
#ifdef PT_SHARC_UPDATE
        if (storeVertex)
        {
            bool proceed = SharcUpdateHit(PTCacheParameters(),cache,PTCacheHit(hit,material),result,PTRandom(random));
            result = 0;
            if (!proceed) break;
        }
#endif
        PTBSDFSample bsdf;
        if (diffuseExit)
        {
            bsdf.direction = PTCosineHemisphere(PTRandom2(random));
            bsdf.pdf = bsdf.direction.z/PT_PI;
            bsdf.weight = PTDiffuse(material,view,bsdf.direction)/max(bsdf.pdf,1e-12);
            bsdf.delta = false;
        }
        else if (hair) bsdf = PTSampleFiber(fiber,random);
#ifdef PT_LIGHTING_VIEWS
        else if (splitPane)
        {
            // Straight through a cutout and straight through a covered pane
            // share the same ray. Integrate their sum. Reflection only exists
            // on the covered part. Keep the competing BSDF PDF for MIS.
            // Bisect the remaining straight stratum once more at a second
            // pane. Later interfaces retain ordinary coverage and roulette.
            bool reflectPane = ptBatch.index<ptBatch.count-(ptBatch.count>>(1+sheets));
            bsdf = PTSampleGlass(glass,material.roughness,view,random,reflectPane ? 1 : 0);
            if (reflectPane) bsdf.weight *= 2*coverage*PTGlassFresnel(glass,view.z);
            else
            {
                float3 filter = lerp(1.0,PTSheetTransmittance(glass,view.z),coverage);
                paneFilter *= filter;
                bsdf.weight = 2*filter;
            }
        }
#endif
        else if (dielectric) bsdf = PTSampleGlass(glass, material.roughness, view, random);
        else if (leaf)
        {
            float3 stratified = -1;
#ifdef PT_LIGHTING_VIEWS
            if (PT_CAMERA_VERTEX && foliage.probability>0) stratified = PTLeafSequence(pixel);
#endif
            bsdf = PTSampleLeaf(foliage, material, view, random, stratified);
        }
#ifdef PT_WITH_CLOTH
        else if (cloth) bsdf = PTSampleCloth(fabric, material, view, random, clothDiffuse);
#endif
#ifdef PT_WITH_REGIR
        else
        {
            bsdf = PTSampleBSDF(material, view, random);
            if (signalVertex) reflectedPrimary = bsdf.sampledSpecular;
        }
#else
        else bsdf = PTSampleBSDF(material, view, random);
#endif
#ifdef PT_WITH_REGIR
        if (signalVertex && primaryDI.surface.z && PT_USE_RELAX)
        {
            primaryResult = result;
            if (!bsdf.delta)
                diffuseFraction = PTDiffuseShare(material,view,bsdf.direction,bsdf.weight*bsdf.pdf,
                    diffuseExit,hair,cloth,clothDiffuse,foliage.tau);
        }
#endif
#ifdef PT_WITH_NRC
        NrcSetBrdfPdf(cache,max(bsdf.pdf,1e-12));
#endif
        throughput *= bsdf.weight;
        if (PTMax(throughput) <= 0.0 || any(!isfinite(throughput))) break;
        if ((grass || data.geometry.x == ~0u) && bounce + 1u < maxBounces)
        {
            float scale = material.terrainAO;
            if (grass)
            {
                float ao = PTTexture(PTTextureBase(data) + 4u, hit.uv).r;
                scale = lerp(1.0, saturate(ao), f16tof32(data.geometry.w)) * f16tof32(data.geometry.w >> 16u);
            }
            float3 fraction = 1.0;
            if (bsdf.direction.z > 0.0)
            {
                float3 diffuse = PTDiffuse(material, view, bsdf.direction) * (1.0 - foliage.tau);
                fraction = saturate(diffuse / max(bsdf.weight * bsdf.pdf, 1e-12));
            }
            indirectScale += (scale - 1.0) * fraction;
        }
#ifdef PT_SHEET_TRANSPORT
        if (dielectric && glass.thin && bsdf.direction.z < 0.0)
        {
            if (sheets >= PTMaxSheets) break;
            ++sheets;
            ++maxBounces;
            // Keep direction and previous light PDF unchanged, including through stacked panes.
            origin = PTOffset(hit.position,hit.geometricNormal,direction);
            continue;
        }
        sheets = 0;
#endif
        direction = hair ? bsdf.direction : tangent * bsdf.direction.x + bitangent * bsdf.direction.y + hit.normal * bsdf.direction.z;
        if (!hair && dot(hit.geometricNormal, direction) * bsdf.direction.z <= 0.0) break;
        bool transmitted = dielectric && bsdf.direction.z < 0.0;
        if (transmitted && !glass.thin)
        {
            medium = hit.entering ? hit.instance : ~0u;
            extinction = hit.entering ? glass.extinction : 0.0;
            scattering = hit.entering ? glass.scattering : 0.0;
            etaScale *= glass.eta * glass.eta;
        }
        // A straight-through pane does not remove the previous NEE competitor.
        if (!transmitted || !glass.thin)
        {
            previousPosition = hit.position; previousPdf = bsdf.pdf; previousDelta = bsdf.delta;
        }
        origin = PTOffset(hit.position, hit.geometricNormal, direction);
    }
#ifdef PT_SHARC_UPDATE
    SharcUpdateMiss(PTCacheParameters(),cache,result);
    return 0;
#endif
#ifdef PT_WITH_REGIR
#ifdef PT_WITH_NRC
    NrcWriteFinalPathInfo(ctx,cache,throughput,result);
    if (PTTraining) return 0;
    if (di[0].forward.w>0 && cache.queryBufferIndex!=~0u)
    {
        uint3 packed = uint3(round(saturate(diffuseFraction)*1023.0));
        lobeShare[NrcCalculateQueryPathIndex(neural.frameDimensions,ctx.pixelIndex,stepDI.ordinal,neural.samplesPerPixel)]
            = packed.x | (packed.y << 10) | (packed.z << 20);
    }
#endif
#ifdef PT_LIGHTING_VIEWS
    if (di[0].diagnostics.x)
    {
        float3 boundary = splitLight ? firstLight : result;
        ptContribution.directView = primaryDI.surface.z && !rearSurface ? max(boundary-emission,0) : 0;
        ptContribution.indirectView = primaryDI.surface.z && !rearSurface ? max(result-boundary,0) : 0;
    }
#endif
#ifdef PT_WITH_REPLAY
    if (PTReplayEnd(pixel,primaryDI,emission,result,diffuseFraction,secondaryHit,primaryResult,diffuseDirect)) return 0;
#else
#ifdef PT_LIGHTING_VIEWS
    // A sheet stores the final transmitted guide. Ordinary surfaces keep
    // the one reservoir produced before the first BSDF continuation.
    if (ptBatch.primarySheet ? ptBatch.index+1==ptBatch.count : !ptBatch.index)
#endif
        currentDI[pixel] = primaryDI;
#endif
    if (PT_USE_RR)
    {
        // RR and RELAX are exclusive. RR binds the first four storage slots to
        // FP16 albedos, FP16 world normal/roughness and an FP32 reflection length.
        uint2 xy = uint2(pixel%frame.extent.x,pixel/frame.extent.x);
        float3 kd = 0, ks = 0;
        if (primaryDI.surface.z)
        {
            PTDISurface surface = PTDIUnpack(primaryDI,frame.camera.xyz);
            kd = surface.material.baseColor*(1-surface.material.metallic);
            ks = _NRD_EnvironmentTerm_Rtg(PTF0(surface.material),abs(surface.view.z),surface.material.roughness);
            if (primaryR>0)
            {
                // Card materials have no GGX F0. Use the integrated R
                // lobe for RR and the effective tint for the remaining mass.
                ks = primaryR;
                kd *= 1-primaryR;
            }
        }
        inputDiffuse[xy] = float4(kd,1);
        inputSpecular[xy] = float4(ks,1);
        packedNormal[xy] = float4(guide.xyz,albedo.w);
        // No distance is preferable to tagging a diffuse sample or a shadow ray.
        linearZ[xy] = reflectedPrimary && secondaryHit<NRD_FP16_MAX ? secondaryHit : 0;
    }
    if (PT_USE_RELAX)
    {
        float3 signal = primaryDI.surface.z ? max(result-emission,0) : 0;
        float3 diffuse = diffuseDirect+max(result-primaryResult,0)*diffuseFraction;
#ifdef PT_LIGHTING_VIEWS
        ptContribution.noisy = signal;
        ptContribution.diffuse = diffuse;
        if (primaryDI.surface.z && (ptBatch.count==1 || reflectedPrimary))
            ptContribution.specDistance = secondaryHit;
#else
        PTIndirectSignals(pixel,signal,diffuse,secondaryHit);
#endif
    }
#endif
    return result;
}
#undef PT_CAMERA_VERTEX
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID
#ifdef PT_LIGHTING_VIEWS
    , uint lane : SV_GroupIndex
#endif
)
{
#ifdef PT_CAMERA_VOLUME
#ifdef PT_VISIBLE_VOLUME
    if (stepDI.resolve==PT_VOLUME_CLEAR_PASS) { PTClearLimits(id.xy); return; }
    if (stepDI.resolve==PT_VOLUME_FRONT_PASS) { PTCollectFront(id.xy); return; }
    if (stepDI.resolve==PT_VOLUME_BOUNDS_PASS) { PTExpandLimits(id.xy); return; }
#endif
    if (stepDI.resolve==PT_VOLUME_LIGHT_PASS) { PTBuildCameraVolume(id); return; }
    if (stepDI.resolve==PT_VOLUME_SCAN_PASS) { PTIntegrateCameraVolume(id.xy); return; }
#else
    uint2 dimensions = frame.extent.xy;
#ifdef PT_SHARC_UPDATE
    dimensions = (dimensions + cacheFrame.counts.y - 1u)/cacheFrame.counts.y;
#endif
#ifdef PT_WITH_NRC
    g_nrcMode = PTTraining ? NrcMode::Update : NrcMode::Query;
    if (PTTraining) dimensions = neural.trainingDimensions;
#endif
#if defined(PT_WITH_REGIR) && !defined(PT_RAY_QUEUE)
    // All lanes participate in boundary tiles before any lane can exit.
    if (stepDI.resolve==1 && frame.sky.y && PT_USE_RELAX && stepDI.ordinal+1==frame.sampling.x)
        PTLoadFogTile(id.xy);
#endif
#ifdef PT_RAY_RESUME
    if (stepDI.resolve!=PT_RESUME_PASS) return;
    {
        uint index;
        if (!PTResumePixel(id.x>>3u,lane,index)) return;
        ptResumeAddress=PTQueueAddress(index);
        id.xy=uint2(index%dimensions.x,index/dimensions.x);
    }
#elif defined(PT_RAY_QUEUE)
    if (stepDI.resolve!=0) return;
#elif defined(PT_DI_RESOLVE)
    if (stepDI.resolve!=1 && stepDI.resolve!=2) return;
#endif
#ifdef PT_LIGHTING_VIEWS
    bool cooperative = PTBranchSampling();
    uint member = cooperative ? lane%PT_BRANCH_WIDTH : 0;
    if (cooperative) id.x /= PT_BRANCH_WIDTH;
    bool activePixel = all(id.xy<dimensions);
    // Edge lanes in a cooperative batch must still reach every group barrier.
    if (!cooperative && !activePixel) return;
#else
    if (any(id.xy >= dimensions)) return;
#endif
    uint pixel = id.y * dimensions.x + id.x;
#ifdef PT_WITH_NRC
    if (stepDI.resolve==4) { PTNeuralResolve(id.xy,pixel); return; }
#endif
#ifdef PT_WITH_REGIR
    uint first = stepDI.ordinal, end = first + 1u, previous = first;
#ifndef PT_RAY_QUEUE
    if (stepDI.resolve==2)
    {
        radiance[id.xy] = float4(PTComposite(id.xy,pixel),1);
        return;
    }
#ifndef PT_DI_RESOLVE
    if (stepDI.resolve==1)
#endif
    {
        uint rng = pixel * 747796405u + (frame.sequence.x + first) * 2891336453u +
            frame.sequence.y * 277803737u + frame.sampling.z + 0x9e3779b9u;
        PTRandomBits(rng);
        float4 resolved = accumulation[pixel];
        float3 diffuse;
        float hitT;
        float3 direct = PTDIResolve(id.xy,pixel,rng,diffuse,hitT);
#ifdef PT_LIGHTING_VIEWS
        if (di[0].diagnostics.x)
            directView[id.xy] = min(directView[id.xy]+float4(direct/frame.sampling.x,0),NRD_FP16_MAX);
#endif
        resolved.rgb += direct;
        accumulation[pixel] = resolved;
        if (PT_USE_RELAX)
        {
            if (frame.sky.y && end==frame.sampling.x) PTFilterFog(id.xy);
            PTDirectSignals(id.xy,currentDI[pixel],direct,diffuse,hitT);
        }
        else if (end == frame.sampling.x)
        {
            // RR 需要逐像素的当前帧信号。预先扩散间接光峰值或叠加表面历史会使噪点形成稳定色块。
            radiance[id.xy] = float4(resolved.rgb / float(end), 1.0);
        }
        return;
    }
#endif
#else
    uint first = 0u, end = frame.sampling.x, previous = frame.sampling.y;
#endif
#ifndef PT_DI_RESOLVE
    float3 sum = 0.0;
    uint processed = 0u;
    float4 guide = 0.0, albedo = 0.0;
    for (uint sample = first; sample < end; ++sample)
    {
#ifdef PT_RAY_RESUME
        uint random = 0;
        float3 direction = 0;
#else
        uint random = pixel * 747796405u + (frame.sequence.x + sample) * 2891336453u +
            frame.sequence.y * 277803737u + frame.sampling.z;
        PTRandomBits(random);
        if (PTTraining) random ^= 0x9e3779b9u;
#ifdef PT_WITH_REGIR
        float2 offset = PTRandom2(random);
        if (!PTTraining && di[0].cameraSample.z) offset = di[0].cameraSample.xy;
        float2 uv = (float2(id.xy) + offset) / float2(dimensions);
#else
        float2 uv = (float2(id.xy) + PTRandom2(random)) / float2(dimensions);
#endif
        // CameraReconstruction.glsl uses top-left framebuffer UV and Y-up NDC.
        float2 ndc = uv * float2(2.0, -2.0) + float2(-1.0, 1.0);
        float4 world = mul(frame.inverseViewProjection, float4(ndc, 1.0, 1.0));
        float3 direction = normalize(world.xyz / world.w - frame.camera.xyz);
#endif
#ifdef PT_WITH_REPLAY
        uint cameraSeed = random;
        [loop] do
        {
            random = cameraSeed;
            sum += PTIntegrate(pixel,frame.camera.xyz,direction,random,guide,albedo);
        } while (replay.again);
#elif defined(PT_LIGHTING_VIEWS)
        uint cameraSeed = random;
        ptBatch = (PTBranchBatch)0;
        ptBatch.count = activePixel ? 1 : 0;
#if defined(PT_RAY_QUEUE) || defined(PT_FRONT_RR)
        ptContribution = (PTContribution)0;
        ptContribution.specDistance = NRD_FP16_MAX;
        ptContribution.radiance = PTIntegrate(pixel,frame.camera.xyz,direction,random,guide,albedo);
        PTContribution total = ptContribution;
#else
        PTContribution total = (PTContribution)0;
        total.specDistance = NRD_FP16_MAX;
        // Fixed rounds keep all 8x8 group barriers uniform, even when
        // neighboring pixels have different branch counts.
        uint rounds = cooperative ? PTSheetBranches/PT_BRANCH_WIDTH : 1;
        [loop] for (uint round=0; round<rounds; ++round)
        {
            uint firstIndex = round*PT_BRANCH_WIDTH;
            if (firstIndex<ptBatch.count)
            {
                ptBatch.index = firstIndex+member;
                ptContribution = (PTContribution)0;
                ptContribution.specDistance = NRD_FP16_MAX;
                random = cameraSeed;
                ptContribution.radiance = PTIntegrate(pixel,frame.camera.xyz,direction,random,guide,albedo);
                if (cooperative) ptPartials[lane] = ptContribution;
                else total = ptContribution;
            }
            if (cooperative)
            {
                GroupMemoryBarrierWithGroupSync();
                // A single writer sums in original path order, including
                // the last valid rear motion through stochastic coverage.
                if (member==0)
                {
                    [unroll] for (uint j=0;j<PT_BRANCH_WIDTH;++j)
                    {
                        if (firstIndex+j>=ptBatch.count) break;
                        PTContribution v = ptPartials[lane+j];
                        total.radiance += v.radiance;
                        total.noisy += v.noisy;
                        total.diffuse += v.diffuse;
                        total.directView += v.directView;
                        total.indirectView += v.indirectView;
                        total.specDistance = min(total.specDistance,v.specDistance);
                        if (v.rear) PTWriteMotion(pixel,v.position,v.previous);
                    }
                }
                GroupMemoryBarrierWithGroupSync();
            }
        }
#endif
        if (!activePixel || member) return;
        sum += total.radiance/ptBatch.count;
        if (PT_USE_RELAX)
            PTIndirectSignals(pixel,total.noisy/ptBatch.count,total.diffuse/ptBatch.count,total.specDistance);
        if (di[0].diagnostics.x)
        {
            float4 d = float4(total.directView/ptBatch.count,1)/frame.sampling.x;
            float4 b = float4(total.indirectView/ptBatch.count,1)/frame.sampling.x;
            if (stepDI.ordinal) { d += directView[id.xy]; b += indirectView[id.xy]; }
            directView[id.xy] = min(d,NRD_FP16_MAX);
            indirectView[id.xy] = min(b,NRD_FP16_MAX);
        }
#else
        sum += PTIntegrate(pixel, frame.camera.xyz, direction, random, guide, albedo);
#endif
        ++processed;
    }
    if (PTTraining) return;
    uint count = previous + processed;
    float3 total = sum + (previous > 0u ? accumulation[pixel].rgb : 0.0);
    accumulation[pixel] = float4(total, float(count));
#ifndef PT_WITH_REGIR
    radiance[id.xy] = float4(total / float(count), 1.0);
#endif
    if (end == frame.sampling.x && frame.sampling.x > 0u)
    {
        normalDepth[id.xy] = guide;
        albedoRoughness[id.xy] = albedo;
    }
#endif
#endif
}
