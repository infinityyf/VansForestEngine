#ifndef VANS_TRANSPARENCY_RADIANCE_QUERY_GLSL
#define VANS_TRANSPARENCY_RADIANCE_QUERY_GLSL
#include "TransparencyQueryPayload.glsl"
#include "TransparencyQueryRay.glsl"
#include "TransparencyBackgroundQuery.glsl"

bool TransparencyRadianceQueryCandidate(TransparencyRadianceQueryPayload payload, VansTransparencySurfaceRecordGPU source,
    uvec2 pixel, inout float nearestDistance, inout uvec2 nearestKey, inout vec3 radiance,uint querySource)
{
    vec2 uv = (vec2(pixel)+0.5)/vec2(transparencyFrame.width,transparencyFrame.height);
    bool found = false;
    bool resident=querySource==VANS_TRANSPARENCY_QUERY_RESIDENT_RECORDS;
    TransparencyRetainedRange records=TransparencyRetainedRange(0u,0u,0u,0u,TRANSPARENCY_RANGE_EMPTY);
    TransparencySuffixRange range=TransparencySuffixRange(0u,0u,0u,0u);
    if(resident) records=TransparencyGetRetainedRange(pixel);
    else range=TransparencyGetSuffixRange(pixel);
    uint count=resident ? (records.status==TRANSPARENCY_RANGE_COMPLETE ? records.frontCount+records.protectedCount : 0u) : range.count;
    uint nextEntry=range.head;
    for (uint layer=0u; layer<count; ++layer)
    {
        uvec2 key;
        vec3 suffix;
        if(resident)
        {
            VansTransparencySurfaceRecordGPU candidate=TransparencyReadRetainedSurface(records,layer);
            key=uvec2(candidate.orderedDepth,candidate.stableToken);
        }
        uint entry=nextEntry;
        if (!resident) nextEntry=TransparencySuffixNextEntry(entry);
        if (!resident && !TransparencyReadSuffix(entry,key,suffix))
        {
            if (any(equal(key,uvec2(VANS_TRANSPARENCY_EMPTY_KEY)))) break;
            continue;
        }
        vec3 position = CameraWorldPositionFromDeviceDepth(uv,uintBitsToFloat(key.x));
        // A mip footprint is explicit. It must pass geometric validation; a
        // farther device depth at this UV alone is never a refracted hit.
        float viewDepth = abs((ViewMatrix*vec4(position,1.0)).z);
        float pixelWidth = 2.0*viewDepth/max(abs(ProjectionMatrix[1][1])*float(transparencyFrame.height),1.0e-5);
        float tolerance = pixelWidth*max(1.5,exp2(payload.fallbackAndLod.w));
        float distance;
        if (!TransparencyQueryRayCandidate(payload.positionAndMinimumDistance.xyz,
            payload.directionAndMaximumDistance.xyz,payload.positionAndMinimumDistance.w,
            min(payload.directionAndMaximumDistance.w,nearestDistance),position,tolerance,source.stableToken,key.y,distance)) continue;
        if (distance == nearestDistance && !TransparencyKeyLess(key,nearestKey)) continue;
        // 驻留记录直接重建该层后方颜色；共享同一实际前缀和严格可逆域。
        if(resident && !TransparencyReadResidentSuffix(records,pixel,uv,layer,suffix)) continue;
        vec3 local = suffix;
        nearestDistance = distance;
        nearestKey = key;
        radiance = local;
        found = true;
    }
    return found;
}

vec3 TransparencyFilterRadianceQuery(TransparencyRadianceQueryPayload payload,VansTransparencySurfaceRecordGPU source,vec2 uv,uint querySource,TransparencyTransport prefix)
{
    vec2 size = vec2(transparencyFrame.width,transparencyFrame.height);
    vec2 position = uv*size-0.5;
    vec2 fraction = fract(position);
    float span = max(1.0,exp2(payload.fallbackAndLod.w));
    vec3 value = vec3(0.0);
    for (uint tap=0u;tap<4u;++tap)
    {
        vec2 corner = vec2(tap&1u,tap>>1u);
        vec2 weights = mix(vec2(1.0)-fraction,fraction,corner);
        float weight = weights.x*weights.y;
        vec2 samplePosition = floor(position+(corner-fraction)*span+0.5);
        vec3 radiance = TransparencyQueryBackground(payload,prefix);
        if (all(greaterThanEqual(samplePosition,vec2(0.0))) && all(lessThan(samplePosition,size)))
        {
            float distance = payload.directionAndMaximumDistance.w;
            uvec2 key = uvec2(VANS_TRANSPARENCY_EMPTY_KEY);
            vec3 localRadiance;
            if(TransparencyRadianceQueryCandidate(payload,source,uvec2(samplePosition),distance,key,localRadiance,querySource))
                radiance=TransparencyApply(prefix,localRadiance);
        }
        value += weight*radiance;
    }
    return value;
}

vec3 TransparencyQueryRadiance(TransparencyRadianceQueryPayload payload, VansTransparencySurfaceRecordGPU source,uint querySource,TransparencyTransport prefix)
{
    vec3 fallback = TransparencyQueryBackground(payload,prefix);
    if (payload.policy.z >= 1.5 || payload.policy.w <= 0.0) return fallback;
    float nearest = payload.directionAndMaximumDistance.w;
    uvec2 nearestKey = uvec2(VANS_TRANSPARENCY_EMPTY_KEY);
    vec3 queried = fallback;
    bool found = false;
    if (payload.policy.z < 0.5)
    {
        if (any(lessThanEqual(payload.policy.xy,vec2(0.001))) || any(greaterThanEqual(payload.policy.xy,vec2(0.999)))) return fallback;
        return TransparencyFilterRadianceQuery(payload,source,payload.policy.xy,querySource,prefix);
    }
    else
    {
        // Same bounded screen-step density as the existing opaque trace.
        vec3 origin = payload.positionAndMinimumDistance.xyz;
        vec3 direction = payload.directionAndMaximumDistance.xyz;
        vec4 startClip = ProjectionMatrix*ViewMatrix*vec4(origin,1.0);
        vec4 endClip = ProjectionMatrix*ViewMatrix*vec4(origin+direction*nearest,1.0);
        if (startClip.w <= 1.0e-5 || endClip.w <= 1.0e-5) return fallback;
        vec2 start = startClip.xy/startClip.w*vec2(0.5,-0.5)+0.5;
        vec2 end = endClip.xy/endClip.w*vec2(0.5,-0.5)+0.5;
        int steps = int(clamp(ceil(length((end-start)*vec2(transparencyFrame.width,transparencyFrame.height))/6.0),8.0,48.0));
        vec2 hitUV = start;
        for (int step=0; step<=steps; ++step)
        {
            vec2 uv = mix(start,end,float(step)/float(steps));
            if (any(lessThanEqual(uv,vec2(0.001))) || any(greaterThanEqual(uv,vec2(0.999)))) break;
            bool hit = TransparencyRadianceQueryCandidate(payload,source,
                uvec2(uv*vec2(transparencyFrame.width,transparencyFrame.height)),nearest,nearestKey,queried,querySource);
            if (hit) hitUV = uv;
            found = hit || found;
        }
        if (found) queried = TransparencyFilterRadianceQuery(payload,source,hitUV,querySource,prefix);
    }
    return found ? queried : fallback;
}

#endif
