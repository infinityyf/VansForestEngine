// Integrate the finite part of a ray through each world-space medium. Four
// density intervals also define the distance distribution for in-scattering.
PT_SHARED_CALL float4 PTFogDepth(uint index, float3 o, float3 d, float end, out float2 interval)
{
    PTFogVolume v = frame.fog[index];
    bool height = v.medium.w > 0;
    float3 rel = o - frame.camera.xyz;
    float radius = height ? v.lighting.z : v.lighting.w;
    float center = -dot(d,rel);
    float disc = center*center + radius*radius - dot(rel,rel);
    interval = 0;
    if (disc <= 0) return 0;
    float reach = sqrt(disc);
    float a = max(0,center-reach), b = min(end,center+reach);
    float3 p = 0, q = 0;
    if (height)
    {
        // Bound an upward ray so short, dense layers are not undersampled.
        float top = v.shape.x + 16*v.shape.y;
        if (d.y > 1e-7) b = min(b,(top-o.y)/d.y);
        if (d.y < -1e-7) a = max(a,(top-o.y)/d.y);
    }
    else
    {
        p = mul(v.worldToLocal,float4(o,1)).xyz;
        q = mul((float3x3)v.worldToLocal,d);
        float3 inv = select(abs(q)>1e-20,rcp(q),1e20);
        float3 t0 = (-.5-p)*inv, t1 = (.5-p)*inv;
        float3 lo = min(t0,t1), hi = max(t0,t1);
        a = max(a,max(lo.x,max(lo.y,lo.z)));
        b = min(b,min(hi.x,min(hi.y,hi.z)));
    }
    if (b <= a) return 0;
    interval = float2(a,(b-a)*.25);
    float4 t = a + interval.y*float4(.5,1.5,2.5,3.5);
    float4 r = sqrt(max(0,dot(rel,rel)+t*(t-2*center)));
    float4 density;
    if (height)
    {
        float4 y = (o.y-v.shape.x + d.y*t)/v.shape.y;
        // Exact average exponential inside each interval, including ground crossings.
        float h = abs(d.y)*interval.y/v.shape.y;
        float4 lo = y-.5*h, hi = y+.5*h;
        density = h < .001 ? exp(-max(y,0)) :
            (min(hi,0)-min(lo,0)+exp(-max(lo,0))-exp(-max(hi,0)))/max(h,.001);
        density *= smoothstep(v.shape.z,v.shape.z+max(v.shape.w,1e-5),r);
        density *= 1-smoothstep(radius-max(v.lighting.w,1e-5),radius,r);
    }
    else
    {
        float4 edge = min((.5-abs(p.x+q.x*t))*v.shape.x,
            min((.5-abs(p.y+q.y*t))*v.shape.y,(.5-abs(p.z+q.z*t))*v.shape.z));
        density = smoothstep(0,max(v.shape.w,1e-6),edge) *
            (1-smoothstep(v.lighting.z,max(radius,v.lighting.z+.001),r));
    }
    return max(0,density) * (v.medium.x*interval.y);
}

PT_SHARED_CALL float PTFogTransmission(float3 o, float3 d, float end, uint skip)
{
    float tau = 0;
    [loop] for (uint i=0; i<uint(frame.sky.y); ++i)
    {
        float2 interval;
        if (i!=skip) tau += dot(PTFogDepth(i,o,d,end,interval),1);
    }
    return exp(-tau);
}

#if defined(PT_VISIBLE_VOLUME) && !defined(PT_CAMERA_VOLUME)
// A shorter segment cannot enter a medium the full ray missed. An interval
// with zero sampled density can still contribute on the prefix, so use geometry.
PT_SHARED_CALL float PTFogPrefix(float3 o, float3 d, float t, uint overlaps)
{
    float tau = 0;
    // Visit retained media in the same order as PTFogTransmission.
    [loop] while (overlaps)
    {
        uint i = firstbitlow(overlaps);
        overlaps &= overlaps-1u;
        float2 interval;
        tau += dot(PTFogDepth(i,o,d,t,interval),1);
    }
    return exp(-tau);
}

#endif
// A single shadow ray per segment, selected across overlapping media. Each
// proposal includes its own Beer factor. Evaluate the other media at that point.
[noinline] float3 PTFogSegment(float3 o, float3 d, float end, uint remaining, inout uint rng, out float transmission
#ifdef PT_WITH_REGIR
    , uint2 strata
#endif
)
{
#if defined(PT_VISIBLE_VOLUME) && !defined(PT_CAMERA_VOLUME)
    uint overlaps = 0;
#endif
    float tau = 0, total = 0;
    uint selected = ~0u;
    float4 bins = 0;
    float2 segment = 0;
    [loop] for (uint i=0; i<uint(frame.sky.y); ++i)
    {
        float2 interval;
        float4 depth = PTFogDepth(i,o,d,end,interval);
#if defined(PT_VISIBLE_VOLUME) && !defined(PT_CAMERA_VOLUME)
        overlaps |= uint(interval.y != 0) << (i & 31u);
#endif
        float optical = dot(depth,1);
        tau += optical;
        if (optical <= 0) continue;
        PTFogVolume v = frame.fog[i];
        if (PTMax(v.emission.xyz)<=0 && (!remaining || PTMax(v.albedo.xyz)<=0)) continue;
        float weight = optical<.0001 ? optical : 1-exp(-optical);
        total += weight;
        if (PTRandom(rng)*total < weight)
        {
            selected = i;
            segment = interval;
            bins = depth;
        }
    }
    transmission = exp(-tau);
    if (selected==~0u) return 0;
    float mass = dot(bins,1);
    float u = PTRandom(rng);
#ifdef PT_WITH_REGIR
    uint analytic = ~0u;
    uint localCount = frame.extent.w-frame.sampling.w;
    uint active = localCount;
    float closest = 0, distanceToRay = 0, theta0 = 0, span = 0;
    bool equiangular = false;
    if (strata.x<64)
    {
        u = min((strata.x+u)/64,0.99999994);
        if (localCount && remaining)
        {
            float choice = min((strata.y+PTRandom(rng))/64,0.99999994);
            // PTResolveLight has finite support for every analytic local light.
            // Only cull if the entire selected ray segment misses that support.
            // The power proposal below must use the same reduced stratum size.
            uint mask = 0;
            if (localCount<=32)
            {
                [loop] for (uint i=0;i<localCount;++i)
                {
                    PTLightGPU l = lights[frame.sampling.w+i];
                    float3 v = l.positionType.xyz-o;
                    float3 q = v-d*clamp(dot(v,d),segment.x,segment.x+4*segment.y);
                    if (dot(q,q)<=l.radianceRange.w*l.radianceRange.w*1.00001) mask |= 1u<<i;
                }
                active = countbits(mask);
            }
            if (active)
            {
                uint rank = min(active-1,uint(choice*active));
                if (mask)
                {
                    [loop] for (uint r=0;r<rank;++r) mask &= mask-1;
                    rank = firstbitlow(mask);
                }
                analytic = frame.sampling.w+rank;
            }
        }
        if (analytic!=~0u)
        {
            // Kulla and Fajardo: sample the angle subtended by the finite
            // segment around the selected light, keeping Beer sampling in MIS.
            float3 delta = lightVolumes[analytic].xyz-o;
            closest = dot(delta,d);
            distanceToRay = max(.001,length(delta-closest*d));
            theta0 = atan((segment.x-closest)/distanceToRay);
            span = atan((segment.x+4*segment.y-closest)/distanceToRay)-theta0;
            if (span>.25)
            {
                equiangular = u>=.5;
                u = frac(2*u);
            }
        }
    }
#endif
    float sampleDepth = mass<.0001 ? mass*u : -log(1-u*(1-exp(-mass)));
    float4 prefix = float4(0,bins.x,bins.x+bins.y,bins.x+bins.y+bins.z);
    uint k = min(3u,uint(dot(select(sampleDepth>=prefix.yzw,1.0,0.0),1)));
    float t = segment.x + segment.y*(k+saturate((sampleDepth-prefix[k])/max(bins[k],1e-20)));
#ifdef PT_WITH_REGIR
    if (span>.25)
    {
        if (equiangular)
        {
            t = clamp(closest+distanceToRay*tan(theta0+span*u),segment.x,segment.x+4*segment.y);
            float cell = (t-segment.x)/segment.y;
            k = min(3u,uint(cell));
            sampleDepth = prefix[k]+bins[k]*saturate(cell-k);
        }
        float angularPdf = distanceToRay/(span*((t-closest)*(t-closest)+distanceToRay*distanceToRay));
        float opticalPdf = bins[k]/segment.y*(mass<.0001 ? rcp(mass) : exp(-sampleDepth)/(1-exp(-mass)));
        total *= 2*opticalPdf/max(opticalPdf+angularPdf,1e-20);
    }
#endif
    float3 location = o+t*d;
    PTFogVolume fog = frame.fog[selected];
    float3 value = fog.emission.xyz/fog.medium.x;
    if (remaining && PTMax(fog.albedo.xyz)>0 && max(fog.lighting.x,fog.lighting.y)>0)
    {
        // One proposal per stratum. A single reservoir selects the shadow ray.
        // The global power draw and the uniform local draw share analytic lights.
        uint first = frame.sampling.w;
#ifdef PT_WITH_REGIR
        uint local = active;
#else
        uint local = frame.extent.w-first;
#endif
        float weightSum = 0;
        PTLightSample chosen = (PTLightSample)0;
        [loop] for (uint i=0;i<4;++i)
        {
            uint id;
            float density;
            if (i==0)
            {
                if (fog.lighting.y<=0 || frame.sky.x<=0) continue;
                id = frame.path.w+uint(PTRandom(rng)*PT_SKY_CELLS);
                density = 1.f/PT_SKY_CELLS;
            }
            else if (i==1)
            {
                if (!first) continue;
                id = uint(PTRandom(rng)*first);
                density = 1.f/first;
            }
            else
            {
                if (i==2)
                {
                    if (!local) continue;
#ifdef PT_WITH_REGIR
                    if (analytic != ~0u) id = analytic;
                    else id = first+min(local-1,uint(PTRandom(rng)*local));
#else
                    id = first+uint(PTRandom(rng)*local);
#endif
                }
                else
                {
                    if (first==frame.path.w) continue;
                    id = PTSelectLight(rng);
                    if (id<first || id>=frame.path.w) continue;
#ifdef PT_WITH_REGIR
                    // Empty segment support means even a power draw of a local
                    // analytic light is a null sample. Do not divide by zero.
                    if (!local && id<frame.extent.w) continue;
#endif
                }
                density = PTLightMass(id)+(id<frame.extent.w ? 1.f/local : 0);
            }
            PTLightSample light = PTTransportLight(id,location,rng);
            if (!(light.pdf>0) || PTMax(light.value)<=0) continue;
            float g = fog.medium.y;
            float h = max(1+g*g-2*g*dot(d,light.direction),1e-6);
            float phase = (1-g*g)*rsqrt(h)/(4*PT_PI*h);
            float scale = i==0 ? fog.lighting.y : fog.lighting.x;
            light.value *= fog.albedo.xyz * (phase*scale*PTLightMass(id)/(density*light.pdf));
            float w = PTLuminance(light.value);
            weightSum += w;
            if (PTRandom(rng)*weightSum < w) chosen = light;
        }
        float selectedWeight = PTLuminance(chosen.value);
        if (selectedWeight>0)
        {
            float3 vis = PTLightVisibility(chosen,location,remaining-1,rng,~0u);
            value += vis * chosen.value * (weightSum/selectedWeight);
        }
    }
#if defined(PT_VISIBLE_VOLUME) && !defined(PT_CAMERA_VOLUME)
    // Rounding at the far endpoint can put t slightly past end.
    float attenuation;
    if (frame.sky.y <= 32 && t <= end)
        attenuation = PTFogPrefix(o,d,t,overlaps & ~(1u << (selected & 31u)));
    else
        attenuation = PTFogTransmission(o,d,t,selected);
    return value * (total * attenuation);
#else
    return value * (total * PTFogTransmission(o,d,t,selected));
#endif
}
