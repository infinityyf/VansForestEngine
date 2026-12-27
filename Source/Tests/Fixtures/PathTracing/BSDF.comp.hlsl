#include "PathTracingBSDF.hlsli"
#include "PathTracingGlass.hlsli"
struct Parameters { uint count; uint samples; float scale; uint reserved; };
[[vk::push_constant]] Parameters parameters;
[[vk::binding(0, 0)]] RWStructuredBuffer<float4> results;
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= parameters.count) return;
    uint random = id.x * 9781u + 23u;
    PTMaterial material;
    material.baseColor = (id.x / 8u) % 2u == 0u ? float3(1, 1, 1) : float3(0.9, 0.4, 0.1);
    material.metallic = (id.x / 16u) % 2u;
    material.specular = id.x >= 48u ? 0.0 : 0.5;
    material.roughness = float(id.x % 8u) / 7.0;
    float noV = id.x >= 32u ? 0.08 : 1.0;
    float3 view = float3(sqrt(1.0 - noV * noV), 0, noV);
    float3 energy = 0.0;
    float errors = 0.0;
    // The critical angle for glass -> air is below 60 degrees. A ray at
    // cos(theta)=0.5 must reflect, with no energy lost to transmission.
    PTGlass glass = (PTGlass)0;
    glass.eta = 1.0 / 1.5;
    glass.tint = 1.0;
    glass.reflection = 1.0;
    glass.f0Override = -1.0;
    uint glassRandom = random + 9527u;
    PTBSDFSample tir = PTSampleGlass(glass, 0.0, float3(sqrt(.75), 0, .5), glassRandom);
    if (!tir.delta || tir.direction.z <= 0.0 || tir.pdf != 1.0 || tir.weight.x != 1.0) errors += 1.0;
    glass.eta = 1.5;
    if (abs(PTDielectricFresnel(1.0, 1.5) - .04) > 1e-6) errors += 1.0;
    uint refracted = 0;
    float3 mirrorView = float3(0, 0, 1);
    PTMaterial mirror = material;
    mirror.baseColor = 1.0;
    mirror.metallic = 1.0;
    mirror.roughness = 0.001;
    float pdf;
    float3 peak = PTEvaluateBSDF(mirror, mirrorView, mirrorView, pdf);
    if (!isfinite(pdf) || pdf <= 0.0 || any(!isfinite(peak)) || any(abs(peak / pdf - 1.0) > 1e-4)) errors += 1.0;
    // With alpha=1 and normal incidence, VNDF maps to a uniform sphere.
    // Integrate over z in [0,1] independently and verify the two MIS partitions.
    mirror.roughness = 1.0;
    float integral = 0.0;
    uint accepted = 0;
    uint independent = random + 73829u;
    for (uint sample = 0; sample < parameters.samples; ++sample)
    {
        float z = (float(sample) + 0.5) / float(parameters.samples);
        float3 l = float3(sqrt(1.0 - z*z), 0, z);
        float3 f = PTEvaluateBSDF(mirror, mirrorView, l, pdf);
        float lightPdf = z / PT_PI;
        integral += 2.0 * PT_PI * f.x * (PTMIS(lightPdf, pdf) + PTMIS(pdf, lightPdf));
        if (abs(4.0 * PT_PI * pdf - 1.0) > 1e-5) errors += 1.0;
        accepted += PTSampleBSDF(mirror, mirrorView, independent).direction.z > 0.0 ? 1u : 0u;
        PTBSDFSample rough = PTSampleGlass(glass, .5, mirrorView, glassRandom);
        if (rough.direction.z < 0.0)
        {
            ++refracted;
            // Reconstruct a sampled GGX half-vector, then check Snell and
            // the radiance factor independently of the density Jacobian.
            float3 h = normalize(-mirrorView - 1.5 * rough.direction);
            float incident = length(cross(mirrorView, h));
            float transmitted = length(cross(rough.direction, h));
            float expected = PTGGXG1(-rough.direction.z, .25) / 2.25;
            if (abs(incident - 1.5 * transmitted) > 2e-5 || !(rough.pdf > 0.0) ||
                !isfinite(rough.pdf) || abs(rough.weight.x - expected) > 2e-5) errors += 1.0;
        }
        PTBSDFSample bsdf = PTSampleBSDF(material, view, random);
        energy += bsdf.weight;
        if (any(!isfinite(bsdf.weight)) || bsdf.pdf < 0.0 || any(bsdf.weight < 0.0)) errors += 1.0;
        if (!bsdf.delta && bsdf.pdf > 0.0)
        {
            float evaluatedPdf;
            float3 evaluated = PTEvaluateBSDF(material, view, bsdf.direction, evaluatedPdf);
            if (abs(evaluatedPdf - bsdf.pdf) > 1e-5 || any(abs(evaluated / evaluatedPdf - bsdf.weight) > 1e-4)) errors += 1.0;
        }
    }
    if (float(refracted) < .9 * parameters.samples ||
        abs(integral / float(parameters.samples) - (1.0 - log(2.0))) > 1e-4 ||
        abs(float(accepted) / float(parameters.samples) - 0.5) > 0.03) errors += 1.0;
    results[id.x] = float4(energy / float(parameters.samples), errors);
}
