// Private to SceneMediaBackground. Never sample the reduced transport for a
// transparent prefix, which has a different upper bound than the opaque ray.
layout(push_constant) uniform VolumeScreenParameters
{
    vec4 offsets;
    vec4 settings; // threshold, accepted history weight, full width and height
} screenVolume;

#ifdef VANS_SVT_INTEGRATE
layout(set=2,binding=0,rgba16f) uniform writeonly image2D svtTransport;
layout(set=2,binding=1,rgba16f) uniform writeonly image2D svtInterval;
#else
layout(set=2,binding=0,rgba16f) uniform readonly image2D svtTransport;
layout(set=2,binding=1,rgba16f) uniform readonly image2D svtInterval;
layout(set=2,binding=2,rgba16f) uniform readonly image2D svtPrevious;
layout(set=2,binding=3,rgba16f) uniform readonly image2D svtPreviousInterval;
#endif

// Binary16 holds all eight instance bits exactly. Out-of-range distances use
// the original integration path, with no saturation of the actual ray length.
vec4 VolumeFootprint(vec3 ray,float terminal)
{
    uint mask=0u;
    float first=terminal,last=0.0;
    for (uint i=0u;i<svt.counts.x;++i)
    {
        VolumeInstance v=svt.items[i];
        if (v.grid.w!=0u) continue;
        float lo=0.0,hi=terminal;
        if (!VolumeBoundsSegment(v.toLocal,cameraPosition.xyz,ray,v.lower.xyz,v.upper.xyz,lo,hi)) continue;
        first=min(first,lo);
        last=max(last,hi);
        mask|=1u<<i;
    }
    return vec4(min(first,65000.),last,min(terminal,65000.),float(mask));
}

#ifdef VANS_SVT_INTEGRATE
void main()
{
    ivec2 p=ivec2(gl_GlobalInvocationID.xy);
    ivec2 extent=imageSize(svtTransport);
    if (any(greaterThanEqual(p,extent))) return;
    vec2 uv=(vec2(p)+.5+screenVolume.offsets.xy)/vec2(extent);
    ivec2 pixel=min(ivec2(uv*screenVolume.settings.zw),ivec2(screenVolume.settings.zw)-1);
    vec3 ray;
    float end;
    bool surface;
    BackgroundRay(pixel,uv,ray,end,surface);
    vec4 span=VolumeFootprint(ray,end);
    vec4 value=vec4(0);
    if (span.y>65000.) span=vec4(0);
    if (span.w!=0.)
    {
        vec3 s,tau,gridS,gridTau;
        ExtractBaseMediaInterval(uv,ray,0.,end,s,tau);
        ExtractGridMediaInterval(uv,ray,0.,end,gridS,gridTau);
        // Factor out the original full grid. Neutral extinction gives scalar T.
        // Store signed incremental radiance and SVT-only optical depth.
        float depth=clamp(tau.x-gridTau.x,0.,80.);
        value=vec4(s-gridS*exp(-depth),depth);
        if (any(isnan(value)) || any(greaterThan(abs(value),vec4(65000.))))
        {
            span=vec4(0);
            value=vec4(0);
        }
    }
    imageStore(svtTransport,p,value);
    imageStore(svtInterval,p,span);
}
#else

vec4 LinearTransport(vec4 value)
{
    return vec4(value.rgb,exp(-value.a));
}

float MaxComponent(vec4 v)
{
    return max(max(v.x,v.y),max(v.z,v.w));
}

// Reproject a point in the actual smoke interval. Reject disocclusions and
// animation changes, clamp against current support, and never accumulate history.
vec4 ReprojectTransport(vec3 ray,vec4 span,vec4 now,vec4 low,vec4 high,ivec2 size)
{
    float weight=screenVolume.settings.y;
    if (weight<=0.) return now;
    vec3 world=cameraPosition.xyz+ray*(.5*(span.x+span.y));
    vec4 clip=LastVPMatrix*vec4(world,1.);
    if (clip.w<=1.e-5) return now;
    vec2 uv=clip.xy/clip.w*vec2(.5,-.5)+.5;
    vec2 q=uv*vec2(size)-screenVolume.offsets.zw-.5;
    ivec2 origin=ivec2(floor(q));
    if (any(lessThan(origin,ivec2(0))) || any(greaterThanEqual(origin+1,size))) return now;
    float distanceToPoint=length((LastViewMatrix*vec4(world,1.)).xyz);
    float tolerance=max(.01,.015*distanceToPoint);
    vec2 f=fract(q);
    vec4 history=vec4(0);
    for (int y=0;y<=1;++y)
    for (int x=0;x<=1;++x)
    {
        ivec2 p=origin+ivec2(x,y);
        vec4 old=imageLoad(svtPreviousInterval,p);
        if (old.w!=span.w || abs(.5*(old.x+old.y)-distanceToPoint)>tolerance ||
            abs((old.y-old.x)-(span.y-span.x))>tolerance ||
            abs(old.z-span.z)>max(.02,.02*span.z)) return now;
        vec2 w=mix(1.-f,f,vec2(x,y));
        history+=w.x*w.y*LinearTransport(imageLoad(svtPrevious,p));
    }
    // Advection inside the clip is independent of camera velocity. Restrict
    // the previous frame to a small fraction of the local transport contrast.
    float delta=MaxComponent(abs(history-now));
    float limit=clamp(.1*MaxComponent(high-low),.0005,.003);
    weight*=1.-smoothstep(.25*limit,limit,delta);
    return mix(now,clamp(history,low,high),weight);
}

bool ResolveVolumeScreen(vec2 uv,vec3 ray,float end,out ParticipatingMediaPath path)
{
    vec4 span=VolumeFootprint(ray,end);
    if (span.y>65000.) return false;
    vec4 value=vec4(0,0,0,1);
    if (span.w!=0.)
    {
        ivec2 size=imageSize(svtTransport);
        vec2 coord=uv*vec2(size)-.5-screenVolume.offsets.xy;
        ivec2 origin=ivec2(floor(coord));
        vec2 f=fract(coord);
        vec4 sum=vec4(0),low=vec4(65504.),high=vec4(-65504.);
        float support=0.;
        // Depth-aware weights in ray metres. A mismatched medium or missing
        // support means the pixel must be marched, even for a thin silhouette.
        vec3 tolerance=max(vec3(.005),span.xyz*vec3(.015,.015,.01));
        for (int y=0;y<=1;++y)
        for (int x=0;x<=1;++x)
        {
            ivec2 p=clamp(origin+ivec2(x,y),ivec2(0),size-1);
            vec4 other=imageLoad(svtInterval,p);
            vec2 w=mix(1.-f,f,vec2(x,y));
            vec3 error=abs(other.xyz-span.xyz)/tolerance;
            float disagreement=max(error.x,max(error.y,error.z));
            if (other.w!=span.w || disagreement>=1.) return false;
            float k=w.x*w.y*(1.-disagreement*disagreement);
            vec4 sampleValue=LinearTransport(imageLoad(svtTransport,p));
            low=min(low,sampleValue);
            high=max(high,sampleValue);
            sum+=k*sampleValue;
            support+=k;
        }
        if (support<.65 || MaxComponent(high-low)>screenVolume.settings.x) return false;
        value=ReprojectTransport(ray,span,sum/support,low,high,size);
    }
    ExtractGridMediaInterval(uv,ray,0.,end,path.scattering,path.opticalDepth);
    path.scattering=max(path.scattering*value.a+value.rgb,vec3(0));
    path.opticalDepth-=vec3(log(max(value.a,1.e-35)));
    path.cloudOnlyOpticalDepth=0.;
    return true;
}
#endif
