// eta is n_transmitted / n_incident. View points away from the interface, with positive local Z.
// Thin panes collapse internal reflections to one reflection and one straight-through event.
struct PTGlass
{
    float eta;
    float3 tint, extinction, scattering, beer;
    float reflection;
    float f0Override;
    bool thin;
};
// Uniform RGB channel mixture. Both a collision and survival to the boundary
// use their marginal probability, including channels with zero extinction.
float PTFreeFlight(float3 sigmaT, float3 sigmaS, float limit, inout float3 weight, inout uint random)
{
    float rate = sigmaT[uint(PTRandom(random)*3.0)];
    float t = rate > 0.0 ? -log(1.0-PTRandom(random))/rate : limit;
    float3 tr = exp(-sigmaT*min(t,limit));
    float3 density = t < limit ? tr*sigmaT : tr;
    weight *= tr * (t < limit ? sigmaS : 1.0) / max(dot(density,1.0/3.0),1e-30);
    return t;
}
float PTDielectricFresnel(float cosine, float eta)
{
    cosine = saturate(cosine);
    if (eta == 1.0) return 0.0;
    float sinT2 = (1.0 - cosine * cosine) / (eta * eta);
    if (sinT2 >= 1.0) return 1.0;
    float cosT = sqrt(1.0 - sinT2);
    float s = (cosine - eta * cosT) / (cosine + eta * cosT);
    float p = (eta * cosine - cosT) / (eta * cosine + cosT);
    return 0.5 * (s * s + p * p);
}
float PTGlassFresnel(PTGlass glass, float cosine)
{
    float f = PTDielectricFresnel(cosine, glass.eta);
    if (f == 1.0) return f;
    if (glass.f0Override >= 0.0) f = PTFresnel(glass.f0Override.xxx, cosine).x;
    f = saturate(f * glass.reflection);
    return glass.thin ? 2.0 * f / (1.0 + f) : f;
}
// p = 2r/(1+r) is the clear sheet reflection probability. A round trip
// crosses the Beer filter twice. The following are RGB weights conditional
// on sampling reflection with p, or straight transmission with 1-p.
float3 PTSheetWeight(PTGlass glass, float p, bool reflected)
{
    float r=p/(2.0-p);
    float3 b2=glass.beer*glass.beer;
    float3 inv=rcp(max(1.0-r*r*b2,1e-12));
    if (reflected)
        return p==1.0 ? 1.0 : .5*(1.0+r)*(1.0+(1.0-r)*(1.0-r)*b2*inv);
    return glass.tint*glass.beer*((1.0-r*r)*inv);
}
float3 PTSheetTransmittance(PTGlass glass, float cosine)
{
    float p=PTGlassFresnel(glass,cosine);
    return (1.0-p)*PTSheetWeight(glass,p,false);
}
// GGX VNDF times the directional Jacobian. For radiance transport, transmission
// carries an additional 1 / eta^2, which cancels at a matching exit interface.
float3 PTEvaluateGlass(PTGlass glass, float roughness, float3 view, float3 light, out float pdf)
{
    pdf = 0.0;
    bool reflected = light.z > 0.0;
    if (roughness <= 0.0 || view.z <= 0.0 || light.z == 0.0 ||
        (!reflected && (glass.thin || glass.eta == 1.0))) return 0.0;
    float3 h = normalize(view + (reflected ? 1.0 : glass.eta) * light);
    if (h.z < 0.0) h = -h;
    float vh = dot(view, h), lh = dot(light, h);
    if (vh <= 0.0 || lh * light.z <= 0.0) return 0.0;
    float alpha = max(roughness * roughness, 1e-4);
    float normalDensity = PTGGXD(h, alpha) * PTGGXG1(view.z, alpha) * vh / view.z;
    float f = PTGlassFresnel(glass, glass.thin ? view.z : vh);
    if (reflected)
        pdf = f * normalDensity / (4.0 * vh);
    else
    {
        float d = lh + vh / glass.eta;
        pdf = (1.0 - f) * normalDensity * abs(lh) / max(d * d, 1e-30);
    }
    float3 weight = glass.thin ? PTSheetWeight(glass,f,reflected) :
        (reflected ? 1.0 : glass.tint / (glass.eta * glass.eta));
    return weight * (pdf * PTGGXG1(abs(light.z), alpha));
}
PTBSDFSample PTSampleGlass(PTGlass glass, float roughness, float3 view, inout uint random, int branch = -1)
{
    PTBSDFSample s = (PTBSDFSample)0;
    bool smooth = roughness <= 0.0 || (glass.eta == 1.0 && glass.f0Override < 0.0);
    float3 h = float3(0, 0, 1);
    if (!smooth) h = PTSampleVisibleGGX(view, max(roughness * roughness, 1e-4), PTRandom2(random));
    float f = PTGlassFresnel(glass, glass.thin ? view.z : dot(view, h));
    bool reflected = branch<0 ? PTRandom(random)<f : branch==1;
    if (reflected) s.direction = reflect(-view, h);
    else if (glass.thin || glass.eta == 1.0) s.direction = -view;
    else s.direction = refract(-view, h, 1.0 / glass.eta);
    if (reflected ? s.direction.z <= 0.0 : s.direction.z >= 0.0) return (PTBSDFSample)0;
    s.delta = smooth || (!reflected && (glass.thin || glass.eta == 1.0));
    if (s.delta)
    {
        s.pdf = reflected ? f : 1.0 - f;
        s.weight = glass.thin ? PTSheetWeight(glass,f,reflected) :
            (reflected ? 1.0 : glass.tint / (glass.eta * glass.eta));
    }
    else
    {
        float3 value = PTEvaluateGlass(glass, roughness, view, s.direction, s.pdf);
        s.weight = s.pdf > 0.0 ? value / s.pdf : 0.0;
    }
    return s;
}
