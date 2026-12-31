
#ifdef VANS_PARTICLE_GI
#extension GL_EXT_nonuniform_qualifier : require
#endif
#define TILE_LIGHT
#include "../Common/CameraData.glsl"
#include "../Common/TileLightData.glsl"
#define VANS_WORLD_SHADOW_RECEIVER
#include "../Lights/LightsData.glsl"
#include "../Particle/ParticleMedia.glsl"

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragUV;
layout(location = 2) in vec3 fragWorldPos;
layout(location = 3) flat in vec3 fragBillboardRight;
layout(location = 4) flat in vec3 fragBillboardUp;
layout(location = 5) flat in vec3 fragBillboardForward;
layout(location = 16) flat in vec3 fragFramePair;
#ifdef VANS_PARTICLE_GI
layout(location = 6) in vec4 particleIndirect[6];
#define VANS_PARTICLE_GI_FRAGMENT
#include "ParticleSixWayGI.glsl"
#endif

// Unity/EmberGen style six-way packing:
// positive RGB = right, top, back; A = alpha
// negative RGB = left, bottom, front; A = emissive
layout(set = 1, binding = 0) uniform sampler2DArray positiveAxesTex;
layout(set = 1, binding = 1) uniform sampler2DArray negativeAxesTex;
layout(set = 1, binding = 2) uniform sampler2DArray cascadeShadowMap;
layout(set = 1, binding = 3) uniform sampler2DShadow punctualShadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT];



layout(push_constant) uniform ParticleSixWayPushConst
{
    vec4 spriteSheetParams; // w: RGB includes positive-map coverage
    vec4 sixWayParams0; // x: direct, y: GI/ambient, z: emissive, w: absorption
    vec4 sixWayParams1; // x: remapMin, y: remapMax, z: alphaCutoff, w: transient diagnostic
    vec4 sixWaySampling;
} pushConst;

float ParticleGeometryVisibility(float visibility)
{
    return mix(1.0, visibility, pushConst.sixWaySampling.x);
}

vec4 SampleParticleFrame(sampler2DArray maps)
{
    vec4 a = texture(maps, vec3(fragUV,fragFramePair.x));
    if (pushConst.sixWaySampling.y <= 0.5) return a;
    vec4 b = texture(maps, vec3(fragUV,fragFramePair.y));
    return mix(a,b,fragFramePair.z);
}

struct SixWaySample
{
    float right;
    float top;
    float back;
    float left;
    float bottom;
    float front;
};

float RemapLightmap(float value)
{
    float lo = pushConst.sixWayParams1.x;
    float hi = pushConst.sixWayParams1.y;
    return clamp((value - lo) / (hi - lo), 0.0, 1.0);
}

SixWaySample DecodeSixWay(vec3 positiveAxes, vec3 negativeAxes)
{
    SixWaySample s;
    s.right = RemapLightmap(positiveAxes.r);
    s.top = RemapLightmap(positiveAxes.g);
    s.back = RemapLightmap(positiveAxes.b);
    s.left = RemapLightmap(negativeAxes.r);
    s.bottom = RemapLightmap(negativeAxes.g);
    s.front = RemapLightmap(negativeAxes.b);
    return s;
}

float MeanSixWayResponse(SixWaySample s)
{
    return (s.right + s.top + s.back + s.left + s.bottom + s.front) / 6.0;
}

// The packed geometry stream always has position and UV. Derive a two-sided
// geometric normal for opaque-looking fragments of a translucent mesh.
vec3 particleFaceNormal;
bool ParticleIsMesh() { return pushConst.spriteSheetParams.z>0.5; }

float EvalSixWay(vec3 lightDirWorld, SixWaySample s)
{
    if (ParticleIsMesh()) return max(dot(particleFaceNormal,lightDirWorld),0.0);
    vec3 localDir = vec3(dot(lightDirWorld, fragBillboardRight),
        dot(lightDirWorld, fragBillboardUp), dot(lightDirWorld, fragBillboardForward));

    // For a unit light vector in the orthonormal billboard frame the three
    // squared cosines already sum to one, including at a sign transition.
    vec3 response = mix(vec3(s.left, s.bottom, s.front), vec3(s.right, s.top, s.back),
                        greaterThanEqual(localDir, vec3(0.0)));
    return dot(localDir * localDir, response);
}

// Use the authored absorption slider to crossfade from a simple tint to optical
// density. Absorb the transfer coefficient, never the incident HDR radiance.
struct SmokeOptics
{
    vec3 tint;
    vec3 density;
    float amount;
};

SmokeOptics SmokeMedium(vec3 tint, float amount)
{
    vec3 density = vec3(1.0);
    if (amount > 0.0)
        density += log2(clamp(tint, vec3(1e-5), vec3(1.0))) / log2(0.2);
    return SmokeOptics(tint, density, amount);
}

vec3 SmokeTransmission(float t, SmokeOptics medium)
{
    vec3 linear = t * medium.tint;
    if (medium.amount <= 0.0) return linear;
    vec3 absorbed = pow(vec3(t), medium.density) * max(medium.tint, vec3(1.0));
    return mix(linear, absorbed, medium.amount);
}

// Negative metallic preserves the existing diffuse-only MeshLit assets.
// Reuse the global BRDF and LUT. No material descriptors or extra light loop.
bool MeshPbr() { return ParticleIsMesh() && pushConst.sixWaySampling.z>=0.0; }
BRDFData ParticleMeshBrdf(vec3 tint)
{
    vec3 v=cameraPosition.xyz-fragWorldPos;
    v*=inversesqrt(max(dot(v,v),1e-12));
    return BRDFData(tint,particleFaceNormal,particleFaceNormal,
        max(.045,pushConst.sixWaySampling.w),pushConst.sixWaySampling.z,
        1.0,vec3(.04),v,fragWorldPos,vec3(0),vec4(0));
}

vec3 ParticleDirect(vec3 direction,float transfer,SmokeOptics medium)
{
    if (!MeshPbr()) return SmokeTransmission(transfer,medium);
    if (dot(direction,particleFaceNormal)<=0.0) return vec3(0);
    vec3 diffuse=vec3(0),specular=vec3(0);
    DirectBRDF(ParticleMeshBrdf(medium.tint),direction,diffuse,specular);
    // MeshLit already applies 1/pi in the light multiplier.
    return (diffuse+specular)*PI;
}

float DistanceAttenuation(float distanceToLight, float radius)
{
    float attenuation = 1.0 - clamp(distanceToLight / max(radius, 1e-4), 0.0, 1.0);
    return attenuation * attenuation;
}

float SpotConeAttenuation(SpotLightData light, vec3 lightDirToLight)
{
    float coneAngle = dot(normalize(light.direction.xyz), lightDirToLight);
    float outerCone = cos(light.outerConeAngle);
    if (coneAngle < outerCone)
        return 0.0;

    float innerCone = cos(light.innerConeAngle);
    return clamp((coneAngle - outerCone) / max(innerCone - outerCone, 1e-4), 0.0, 1.0);
}

vec3 ParticleShadowNormal(vec3 lightDir)
{
    if (ParticleIsMesh()) return particleFaceNormal;
    return normalize(lightDir + fragBillboardForward * 0.15);
}

vec3 SixWaySky(vec3 transfer[6])
{
    // 仅表示未覆盖区域的天空响应。天空漫反射图和球谐常数项同源，只取一次。
    vec3 result = transfer[0] * SampleSkyDiffuseCube(PreConvDiffuseEnvironment,  fragBillboardRight)
                + transfer[3] * SampleSkyDiffuseCube(PreConvDiffuseEnvironment, -fragBillboardRight)
                + transfer[1] * SampleSkyDiffuseCube(PreConvDiffuseEnvironment,  fragBillboardUp)
                + transfer[4] * SampleSkyDiffuseCube(PreConvDiffuseEnvironment, -fragBillboardUp)
                + transfer[2] * SampleSkyDiffuseCube(PreConvDiffuseEnvironment,  fragBillboardForward)
                + transfer[5] * SampleSkyDiffuseCube(PreConvDiffuseEnvironment, -fragBillboardForward);
    return max(result, vec3(0.0)) / 6.0;
}

vec3 SixWayIndirect(SixWaySample s, int mode, SmokeOptics medium)
{
    if (ParticleIsMesh())
    {
        vec3 n=particleFaceNormal;
        vec3 diffuse=vec3(0);
        float uncovered=1.0;
#ifdef VANS_PARTICLE_GI
        // Vertex coefficients integrate incident radiance against the six
        // hemispherical lobes in world space. Restore unit gain for a constant sky.
        for (int i=0;i<3;++i)
            diffuse+=6.0*n[i]*n[i]*particleIndirect[i+(n[i]<0.0 ? 3 : 0)].rgb;
        uncovered=particleIndirect[0].w;
#endif
        if (uncovered>0.0) diffuse+=uncovered*SampleSkyDiffuseCube(PreConvDiffuseEnvironment,n);
        if (!MeshPbr()) return medium.tint*max(diffuse,vec3(0));
        BRDFData material=ParticleMeshBrdf(medium.tint);
        float nv=clamp(dot(n,material.viewDirection),0.0,1.0);
        vec3 f0=mix(material.fresnel0,material.albedo,material.metallic);
        vec3 kd=(1.0-fresnelSchlickRoughness(nv,f0,material.roughness))*(1.0-material.metallic);
        vec2 lut=textureLod(BRDFLUT,vec2(nv,1.0-material.roughness),0.0).rg;
        vec3 reflected=reflect(-material.viewDirection,n);
        vec3 env=SampleSkySpecularCube(PreConvSpecularEnvironment,reflected,GetMipLevelFromRoughness(material.roughness));
        return kd*medium.tint*max(diffuse,vec3(0))+env*(f0*lut.x+lut.y);
    }
    vec3 transfer[6] = vec3[6](
        SmokeTransmission(s.right, medium), SmokeTransmission(s.top, medium), SmokeTransmission(s.back, medium),
        SmokeTransmission(s.left, medium), SmokeTransmission(s.bottom, medium), SmokeTransmission(s.front, medium));
#ifdef VANS_PARTICLE_GI
    vec4 coefficients[6];
    if (particleIndirect[0].w < 0.0)
        ParticleSampleIndirect(fragWorldPos, mat3(fragBillboardRight, fragBillboardUp, fragBillboardForward), coefficients);
    else
        coefficients = particleIndirect;
    vec3 light = transfer[0] * coefficients[0].rgb + transfer[1] * coefficients[1].rgb
        + transfer[2] * coefficients[2].rgb + transfer[3] * coefficients[3].rgb
        + transfer[4] * coefficients[4].rgb + transfer[5] * coefficients[5].rgb;
    if (mode==8) return light;
    if (mode==10) return vec3(coefficients[1].w);
    if (mode==11) return vec3(clamp(coefficients[2].w/max(coefficients[1].w,1e-6),0.0,1.0));
    float sky = coefficients[0].w;
    return sky > 0.0 ? light + sky * SixWaySky(transfer) : light;
#else
    return mode==0 ? SixWaySky(transfer) : vec3(0.0);
#endif
}

void AccumulatePointLight(uint lightIndex, SixWaySample sixWay, SmokeOptics medium, inout vec3 result)
{
    PointLightData light = GetPointLight(int(lightIndex));
    vec3 toLight = light.position.xyz - fragWorldPos;
    float distanceToLight = length(toLight);
    if (distanceToLight > light.radius || light.radius <= 0.001)
        return;

    vec3 lightDir = distanceToLight > 0.0 ? toLight / distanceToLight : fragBillboardForward;
    float attenuation = DistanceAttenuation(distanceToLight, light.radius);
#ifndef VANS_PT_PARTICLE
    uint shadowIndex = light.shadowMetaIndex;
    if (shadowIndex != INVALID_SHADOW_INDEX && distanceToLight > 1e-4)
        attenuation *= ParticleGeometryVisibility(SamplePointShadowMapBRDF(
            fragWorldPos, ParticleShadowNormal(lightDir), lightDir, punctualShadowMap, int(lightIndex)));
#endif

    float sixWayValue = mix(MeanSixWayResponse(sixWay), EvalSixWay(lightDir, sixWay),
        smoothstep(0.0, 1e-4, distanceToLight));
    result += ParticleDirect(lightDir,sixWayValue, medium) * light.color.rgb * light.intensity * attenuation * pushConst.sixWayParams0.x;
}

void AccumulateSpotLight(uint lightIndex, SixWaySample sixWay, SmokeOptics medium, inout vec3 result)
{
    SpotLightData light = GetSpotLight(int(lightIndex));
    vec3 toLight = light.position.xyz - fragWorldPos;
    float distanceToLight = length(toLight);
    if (distanceToLight > light.radius || light.radius <= 0.001)
        return;

    if (distanceToLight <= 0.0 || dot(light.direction.xyz, light.direction.xyz) < 1e-12) return;
    vec3 lightDir = toLight / distanceToLight;
    float attenuation = DistanceAttenuation(distanceToLight, light.radius) *
        SpotConeAttenuation(light, lightDir) * smoothstep(0.0, 1e-4, distanceToLight);
    if (attenuation <= 0.0)
        return;

#ifndef VANS_PT_PARTICLE
    uint shadowIndex = light.shadowMetaIndex;
    if (shadowIndex != INVALID_SHADOW_INDEX)
        attenuation *= ParticleGeometryVisibility(SampleSpotShadowMapBRDF(
            fragWorldPos, ParticleShadowNormal(lightDir), lightDir, punctualShadowMap, int(lightIndex)));
#endif

    float sixWayValue = EvalSixWay(lightDir, sixWay);
    result += ParticleDirect(lightDir,sixWayValue, medium) * light.color.rgb * light.intensity * attenuation * pushConst.sixWayParams0.x;
}

vec3 EvalSixWayLighting(SixWaySample sixWay, int mode, SmokeOptics medium)
{
    vec3 result = mode==0 && pushConst.sixWayParams0.y > 0.0 ?
        SixWayIndirect(sixWay,0,medium) * pushConst.sixWayParams0.y : vec3(0.0);
    if (pushConst.sixWayParams0.x == 0.0) return result;
    float viewDepth = -(ViewMatrix * vec4(fragWorldPos, 1.0)).z;

    if (uDirectionLight.intensity > 0.0 && dot(uDirectionLight.direction.xyz,uDirectionLight.direction.xyz) > 1e-12)
    {
        vec3 mainLightDir = normalize(uDirectionLight.direction.xyz);
#ifdef VANS_PT_PARTICLE
        float mainShadow = 1.0;
#else
        float mainShadow = ParticleGeometryVisibility(SampleCascadeShadow(
            fragWorldPos, ParticleShadowNormal(mainLightDir), cascadeShadowMap, viewDepth));
#endif
        result += ParticleDirect(mainLightDir,EvalSixWay(mainLightDir, sixWay), medium) * uDirectionLight.color.rgb *
            uDirectionLight.intensity * mainShadow * pushConst.sixWayParams0.x;
    }

#ifdef VANS_PT_PARTICLE
    // PT publishes the current analytic lights but does not produce raster tiles or shadow maps.
    for (uint i = 0u; i < min(uPointLightCount, uint(MAX_POINT_LIGHTS)); ++i)
        AccumulatePointLight(i, sixWay, medium, result);
    for (uint i = 0u; i < min(uSpotLightCount, uint(MAX_SPOT_LIGHTS)); ++i)
        AccumulateSpotLight(i, sixWay, medium, result);
#else
    TileLightHeader tile = GetFragTileLightHeader();
    for (TileLightIterator slot = GetTilePointLights(tile); AdvanceTileLight(slot);)
        AccumulatePointLight(slot.lightIndex, sixWay, medium, result);
    for (TileLightIterator slot = GetTileSpotLights(tile); AdvanceTileLight(slot);)
        AccumulateSpotLight(slot.lightIndex, sixWay, medium, result);
#endif

    return result;
}

vec4 EvaluateParticleSixWaySurface(bool shade)
{
    vec4 lmA = SampleParticleFrame(positiveAxesTex);
    if (ParticleIsMesh())
    {
        vec3 face=cross(dFdx(fragWorldPos),dFdy(fragWorldPos));
        float alpha=lmA.a*fragColor.a;
        if (alpha<pushConst.sixWayParams1.z || dot(face,face)<1e-24) discard;
        if (!shade) return vec4(0,0,0,alpha);
        particleFaceNormal=normalize(face);
        if (dot(particleFaceNormal,cameraPosition.xyz-fragWorldPos)<0.0) particleFaceNormal=-particleFaceNormal;
        vec3 albedo=max(lmA.rgb*fragColor.rgb,vec3(0));
        SixWaySample isotropic=DecodeSixWay(vec3(0.5),vec3(0.5));
        return vec4(EvalSixWayLighting(isotropic,0,SmokeMedium(albedo,0.0)),alpha);
    }
    vec4 lmB = SampleParticleFrame(negativeAxesTex);

    float alpha = lmA.a * fragColor.a;
    if (alpha < pushConst.sixWayParams1.z)
        discard;

    int mode=int(pushConst.sixWayParams1.w);
    if (mode==13) return vec4(1.0,1.0,1.0,0.18);
    if (!shade) return vec4(0.0, 0.0, 0.0, alpha);
    // Decode after hardware sRGB filtering. Straight-alpha compositing applies
    // coverage once. The negative alpha is a distinct emission mask.
    float unpack = pushConst.spriteSheetParams.w > 0.5 ? 1.0 / max(lmA.a, 1e-5) : 1.0;
    SixWaySample sixWay = DecodeSixWay(lmA.rgb * unpack, lmB.rgb * unpack);
    if (mode>=1 && mode<=6)
    {
        float axes[6]=float[6](sixWay.right,sixWay.top,sixWay.back,sixWay.left,sixWay.bottom,sixWay.front);
        return vec4(vec3(axes[mode-1]),alpha);
    }
    if (mode==8 || mode==10 || mode==11) return vec4(SixWayIndirect(sixWay,mode,SmokeMedium(vec3(1.0),0.0)),alpha);
    if (mode==12)
    {
#ifdef VANS_PARTICLE_GI
        return vec4(particleIndirect[0].w<0.0 ? vec3(1,.35,.07) : vec3(.08,.78,.9),alpha);
#else
        return vec4(0,0,0,alpha);
#endif
    }
    if (mode>=1000)
    {
        float angle=radians(float(mode-1000));
        vec3 test=normalize(vec3(ViewMatrix[0][0],ViewMatrix[1][0],ViewMatrix[2][0]))*cos(angle)
                 +normalize(vec3(ViewMatrix[0][1],ViewMatrix[1][1],ViewMatrix[2][1]))*sin(angle);
        return vec4(vec3(EvalSixWay(test,sixWay)),alpha);
    }
    vec3 tint = max(fragColor.rgb, vec3(0.0));
    vec3 emissive = lmB.a * tint * pushConst.sixWayParams0.z;
    if (mode==9) return vec4(emissive, alpha);
    SmokeOptics medium = SmokeMedium(tint, clamp(pushConst.sixWayParams0.w, 0.0, 1.0));
    vec3 litColor = EvalSixWayLighting(sixWay, mode, medium);
    return vec4(mode==7 ? litColor : litColor + emissive, alpha);
}
