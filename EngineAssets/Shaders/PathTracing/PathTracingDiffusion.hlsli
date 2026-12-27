// Normalized Burley diffusion. Radius is sampled from a 1:3 mixture of
// exponentials of means d and 3d. The common 1/(8*pi) cancels in the ratio.
float3 PTBurleyProfile(float r, float3 d)
{
    float3 e = exp(-r/(3.0*d));
    return e*(1.0+e*e)/(d*max(r,1e-9));
}
float PTProjectedPdf(float3 offset, float3 axis, float3 n, float3 d)
{
    float r = length(cross(offset,axis));
    return abs(dot(axis,n))*dot(PTBurleyProfile(r,d),float3(1,1,1)/3.0);
}
// Probe the original instance only. Other objects in the chord must neither
// receive the sample nor occlude transport internal to this material.
bool PTSampleDiffusion(inout PTHit hit, inout PTMaterial m, PTSkin skin, PTInstanceGPU data, inout uint random)
{
    uint base = PTTextureBase(data);
    bool slab = (data.geometry.z & PT_SUBSURFACE) != 0u;
    float thickness = 0.0;
    float3 d = 0.001*skin.controls.x*skin.shape.rgb/float3(1,3,5);
    if (slab)
    {
        PTPBR p = pbrMaterials[data.geometry.y & 0xffffu];
        d = 0.001*max(p.factors.x,0.01)*max(p.albedoSpecular.rgb,0.005);
        thickness = 0.001*max(p.factors.y,0.0)*PTTexture(base+2u,hit.uv).r;
    }
    d = max(1e-5,d);
    float extent = 36.0*PTMax(d);
    float3 x,y,z = hit.geometricNormal;
    PTBasis(z,x,y);
    float axisChoice = PTRandom(random);
#ifdef PT_WITH_REGIR
    // Tangent chords frequently miss a smooth cheek. Keep all three axes in
    // the proposal and use the very same mixture in the projected density.
    const float normalMass = slab ? 0.5 : 0.875;
    float sideMass = 0.5*(1.0-normalMass);
    float3 axis = axisChoice < normalMass ? z : (axisChoice < normalMass+sideMass ? x : y);
#else
    float3 axis = axisChoice < 0.5 ? z : (axisChoice < 0.75 ? x : y);
#endif
    float3 u,v;
    PTBasis(axis,u,v);
    float radius = d[min(2u,uint(PTRandom(random)*3.0))];
    radius *= PTRandom(random) < 0.25 ? 1.0 : 3.0;
    radius *= -log(max(PTRandom(random),1e-8));
    if (radius >= extent) return false;
    float angle = 2.0*PT_PI*PTRandom(random);
    float halfChord = sqrt(max(0.0,extent*extent-radius*radius));
    float3 disk = radius*(cos(angle)*u+sin(angle)*v);
    RayDesc ray;
    ray.Origin = hit.position+disk-axis*halfChord;
    ray.Direction = axis; ray.TMin = 0.0; ray.TMax = 2.0*halfChord;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> probe;
    probe.TraceRayInline(scene,RAY_FLAG_NONE,0xffu,ray);
    uint count = 0, primitive = 0;
    float2 bary = 0;
    float along = 0;
#ifdef PT_WITH_REGIR
    float weightSum = 0, chosenWeight = 1;
#endif
    while (probe.Proceed())
    {
        if (probe.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE || probe.CandidateInstanceIndex() != hit.instance) continue;
        ++count;
#ifdef PT_WITH_REGIR
        float offset = (probe.CandidateTriangleRayT()-halfChord)/PTMax(d);
        // A distant exit on the other side must retain non-zero probability.
        float weight = slab ? 1.0 : rcp(1.0+offset*offset);
        weightSum += weight;
        if (PTRandom(random)*weightSum < weight)
        {
            chosenWeight = weight;
#else
        if (PTRandom(random)*count < 1.0)
        {
#endif
            primitive = probe.CandidatePrimitiveIndex();
            bary = probe.CandidateTriangleBarycentrics();
            along = probe.CandidateTriangleRayT()-halfChord;
        }
    }
    if (!count) return false;
    float3 a,ab,ac,areaNormal,n;
    uint3 tri = PTWorldEdges(data,primitive,a,ab,ac,areaNormal);
    if (!(PTTriangleArea(areaNormal,n)>0.0)) return false;
    // Preserve sub-millimetre offsets even hundreds of metres from the world origin.
    float3 delta = disk+axis*along;
    PTWorldEdges(data,hit.primitive,a,ab,ac,areaNormal);
    if (dot(z,areaNormal) < 0.0) n = -n;
#ifdef PT_WITH_REGIR
    float pdf = normalMass*PTProjectedPdf(delta,z,n,d) +
        sideMass*(PTProjectedPdf(delta,x,n,d)+PTProjectedPdf(delta,y,n,d));
#else
    float pdf = 0.5*PTProjectedPdf(delta,z,n,d) +
        0.25*(PTProjectedPdf(delta,x,n,d)+PTProjectedPdf(delta,y,n,d));
#endif
    if (!(pdf > 0.0)) return false;

    // The opposite side of a thin slab uses part of the same diffuse budget.
    // Its integrated profile is the tail beyond the measured wall thickness.
    float transmit = 1.0;
    if (!slab) transmit = saturate(skin.surface.w*skin.controls.y*
        lerp(1.0,PTSurfaceTexture(base+5u,hit).r,saturate(skin.profile.y)));
    float depthScale = max(0.05,skin.controls.z);
    float r = length(delta);
    float3 share = 1.0;
    if (slab && dot(n,z) < 0.0) return false;
    if (dot(n,z) < 0.0)
    {
        float depth = dot(delta,z);
        r = sqrt(max(0.0,r*r+depth*depth*(depthScale*depthScale-1.0)));
        share = transmit;
    }
    else if (transmit > 0.0)
    {
        // Generic SSS has an authored optical thickness even for an open sheet.
        // A second physical wall, if present, supplies the actual visibility origin.
        ray.Origin = slab ? hit.position+delta : hit.position;
        ray.Direction = slab ? -n : -z;
        ray.TMin = 1e-6; ray.TMax = slab ? max(extent,thickness) : extent;
        probe.TraceRayInline(scene,RAY_FLAG_NONE,0xffu,ray);
        while (probe.Proceed())
            if (probe.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
                probe.CandidateInstanceIndex() == hit.instance && probe.CandidatePrimitiveIndex() != (slab ? primitive : hit.primitive))
                probe.CommitNonOpaqueTriangleHit();
        bool wall = probe.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
        if (wall || slab)
        {
            if (!slab) thickness = probe.CommittedRayT()*depthScale;
            float3 e = exp(-thickness/(3.0*d));
            float3 tail = 0.25*transmit*e*(3.0+e*e);
            share -= tail;
            if (slab)
            {
                float p = min(0.95,PTMax(tail));
                if (PTRandom(random) < p)
                {
                    if (wall) delta -= n*probe.CommittedRayT();
                    n = -n;
                    r = sqrt(r*r+thickness*thickness);
                    share = 1.0/p;
                }
                else share /= 1.0-p;
            }
        }
    }
    uint mesh = instances[hit.instance].geometry.x;
    float2 uv = PTInterpolate(mesh,tri,bary,1).xy;
    float3 entry = saturate(PTTexture(base,uv).rgb);
    float3 tint = sqrt(m.baseColor*entry);
    if (!slab) tint = lerp(m.baseColor,tint,saturate(skin.shape.w))*saturate(skin.scatter.rgb);
#ifdef PT_WITH_REGIR
    m.baseColor = tint*share*PTBurleyProfile(r,d)*(weightSum/chosenWeight/pdf);
#else
    m.baseColor = tint*share*PTBurleyProfile(r,d)*(float(count)/pdf);
#endif
    hit.position += delta;
    hit.normal = hit.geometricNormal = n;
    return true;
}
