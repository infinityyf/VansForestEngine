// A thin leaf partitions energy between front reflection and back transmission.
// The wrapped part scatters diffusely, the forward lobe uses a projected GGX density.
struct PTLeaf { float3 tau; float probability, wrap, alpha; };
PTLeaf PTResolveLeaf(PTLeafPayload p, float mask)
{
    PTLeaf f;
    f.tau = saturate(p.subsurface.rgb * saturate(p.subsurface.a * mask));
    f.probability = PTLuminance(f.tau);
    f.wrap = clamp(p.scattering.x, 0.0, 0.9);
    f.alpha = max(p.scattering.y, 0.05);
    return f;
}
PTLeaf PTGrassLeaf(float mask)
{
    PTLeaf f;
    f.tau = mask;
    f.probability = mask;
    f.wrap = 0.5;
    f.alpha = 0.6;
    return f;
}
float3 PTEvaluateLeaf(PTLeaf f, PTMaterial m, float3 v, float3 l, out float pdf)
{
    if (l.z >= 0.0)
    {
        float3 reflected = PTEvaluateBSDF(m, v, l, pdf);
        pdf *= 1.0 - f.probability;
        return reflected * (1.0 - f.tau);
    }
    float x = saturate(-dot(v, l));
    float d = 1.0 + (f.alpha * f.alpha - 1.0) * x * x;
    float phase = x > 0.0 ? f.alpha * f.alpha / (PT_PI * d * d) : 0.0;
    pdf = f.probability * lerp(phase * x, -l.z / PT_PI, f.wrap);
    return f.tau * m.baseColor * lerp(phase, 1.0 / PT_PI, f.wrap) * (-l.z);
}
PTBSDFSample PTSampleLeaf(PTLeaf f, PTMaterial m, float3 v, inout uint random, float3 sequence = -1)
{
    PTBSDFSample sample = (PTBSDFSample)0;
    float choice = PTRandom(random);
    if (sequence.x>=0)
    {
        // Keep rare, strongly tinted reflections independent across pixels.
        // Only stratify the lobe if each reflection weight is at most three.
        float reflection = 1.0-min(f.tau.x,min(f.tau.y,f.tau.z));
        if (reflection <= 3.0 * (1.0-f.probability)) choice = sequence.x;
    }
    if (choice >= f.probability)
    {
        sample = PTSampleBSDF(m, v, random);
        sample.pdf *= 1.0 - f.probability;
        sample.weight *= (1.0 - f.tau) / (1.0 - f.probability);
        return sample;
    }
    float3 axis = choice < f.probability * f.wrap ? float3(0,0,1) : v;
    float3 t, b;
    PTBasis(axis, t, b);
    float2 uv = PTRandom2(random);
    float3 h = PTCosineHemisphere(sequence.x>=0 ? sequence.yz : uv);
    if (choice >= f.probability * f.wrap) h = normalize(float3(h.xy * f.alpha, h.z));
    sample.direction = -(t * h.x + b * h.y + axis * h.z);
    if (sample.direction.z >= 0.0) return (PTBSDFSample)0;
    float3 value = PTEvaluateLeaf(f, m, v, sample.direction, sample.pdf);
    sample.weight = sample.pdf > 0.0 ? value / sample.pdf : 0.0;
    return sample;
}
