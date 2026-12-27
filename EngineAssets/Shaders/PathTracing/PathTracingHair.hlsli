// The card BRDF already includes the projected fibre area. Its domain is the
// sphere, including both sides of the card. Sample it in world space.
#define VANS_HAIR_SCATTERING_ONLY
#define vec4 float4
#define vec3(x) ((float3)(x))
#define const static const
#define fma mad
#define atan atan2
#define mod(x,y) ((x)-(y)*floor((x)/(y)))
#include "../BRDF/BRDFHair.glsl"
#undef mod
#undef atan
#undef fma
#undef const
#undef vec4
#undef VANS_HAIR_SCATTERING_ONLY

struct PTFiber
{
    HairData optical;
    float4 center, sides;
    float energy, visibility;
    float2 angle;
};
float PTSum4(float4 x) { return dot(x,float4(1,1,1,1)); }
PTFiber PTPrepareFiber(PTHit hit, PTMaterial m, float3 view)
{
    PTInstanceGPU data = instances[hit.instance];
    PTHairParams p = hairMaterials[data.geometry.y];
    PTFiber fiber = (PTFiber)0;
    HairData hair = (HairData)0;
    hair.albedo = m.baseColor;
    hair.viewDirWS = view;
    hair.tangentWS = hit.fiber;
    hair.cardNormalWS = hit.normal;
    hair.longitudinalRoughness = m.roughness;
    hair.azimuthalRoughness = p.scattering.y;
    hair.cuticleTilt = p.scattering.z;
    // Visibility attenuates the integrand, never the sampling density.
    hair.cardVisibility = 1.0;
    fiber.visibility = lerp(1.0,PTTexture(PTTextureBase(data)+4u,hit.uv).r,p.occlusion.x);
    PrepareHairScattering(hair);
    fiber.optical = hair;
    float so = hair.sinView, co = hair.cosView;
    float cosT = sqrt(max(1e-6,1.0-so*so/(1.55*1.55)));
    [unroll] for (uint i=0;i<2;++i)
    {
        float h = i ? 0.7745966692 : 0.0;
#include "../BRDF/HairFiberTerms.glsl"
        float4 mass = float4(f,PTLuminance(a1),PTLuminance(a2),PTLuminance(residual));
        if (!i) fiber.center = mass*(4.0/9.0);
        else { fiber.sides = mass*(5.0/9.0); fiber.angle = float2(go,gt); }
    }
    fiber.energy = PTSum4(fiber.center+fiber.sides);
    return fiber;
}
#undef vec3
float3 PTEvaluateFiber(PTFiber fiber,float3 l,out float pdf)
{
    HairData hair = fiber.optical;
    float3 value = EvaluateHairScattering(hair,l);
    pdf = PTLuminance(value)/max(fiber.energy,1e-12);
    if (fiber.visibility < 1.0)
    {
        float si = dot(hair.tangentWS,l);
        float path = HairCardPath(sqrt(saturate(1.0-si*si)),dot(hair.cardNormalWS,l));
        value *= pow(fiber.visibility,0.5*(hair.viewPath+path));
    }
    return value;
}
PTBSDFSample PTSampleFiber(PTFiber fiber,inout uint random)
{
    // Pick a Gauss-Legendre cross-section point and a scattering order.
    float u = PTRandom(random)*fiber.energy;
    float4 mass = fiber.center;
    float2 angle = 0.0;
    if (u >= PTSum4(mass))
    {
        u -= PTSum4(mass);
        mass = fiber.sides;
        angle = PTRandom(random)<0.5 ? fiber.angle : -fiber.angle;
    }
    uint p = u<mass.x ? 0u : u<mass.x+mass.y ? 1u : u<mass.x+mass.y+mass.z ? 2u : 3u;
    HairData h = fiber.optical;
    float v = h.variance[p];
    float c = clamp(1.0+v*log(max(lerp(exp(-2.0/v),1.0,PTRandom(random)),1e-12)),-1.0,1.0);
    float s = -c*h.sinOutgoing[p]+sqrt(saturate(1.0-c*c))*cos(2.0*PT_PI*PTRandom(random))*h.cosOutgoing[p];
    float phi = PTRandom(random);
    if (p<3u)
    {
        float edge = exp(-PT_PI/h.azimuthalScale);
        float t = clamp(lerp(edge,1.0,phi)/(1.0+edge),1e-10,0.99999994);
        phi = 2.0*(p*angle.y-angle.x)+p*PT_PI+h.azimuthalScale*log(t/(1.0-t));
    }
    else phi *= 2.0*PT_PI;
    float3 radial = h.viewDirWS-h.sinView*h.tangentWS;
    radial = dot(radial,radial)>1e-10 ? normalize(radial) : h.cardNormalWS;
    PTBSDFSample sample = (PTBSDFSample)0;
    sample.direction = h.tangentWS*s+sqrt(saturate(1.0-s*s))*(cos(phi)*radial+sin(phi)*cross(h.tangentWS,radial));
    float3 value = PTEvaluateFiber(fiber,sample.direction,sample.pdf);
    sample.weight = value/max(sample.pdf,1e-12);
    return sample;
}
