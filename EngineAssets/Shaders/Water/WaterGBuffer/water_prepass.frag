#version 450
#extension GL_GOOGLE_include_directive : require

#include "../../Common/CameraData.glsl"
#ifndef VANS_NO_PCG
#include "../../Common/PcgSplineFields.glsl"
#endif
#include "../../Weather/SurfaceWeather.glsl"

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in float inLinearDepth;


layout(location = 4) in vec2 inWorldXZ;


layout(location = 7) in vec2 inRiverGeometryFilter;
layout(location=8) in vec3 inTransitionDelta;
layout(location=9) in vec2 inRiverBaseGradient;

#include "water_surface_params.glsl"
#include "water_surface.glsl"
layout(set = 1, binding = 6) uniform sampler2D detailNormalMap;
#ifndef VANS_NO_PCG
#include "river_wave_particles.glsl"
#endif

layout(location = 0) out vec4 outWaterNormal;
layout(location = 1) out vec4 outWaterScatterThickness;
layout(location = 2) out vec4 outWaterAbsorptionFoam;
layout(location = 3) out vec4 outWaterPosDepth;

vec2 DetailSlope(vec2 uv,vec2 dx,vec2 dy)
{
    vec2 xy=textureGrad(detailNormalMap,uv,dx,dy).rg*2.0-1.0;
    if(params.detailNormalFlags.w!=0)xy.y=-xy.y;
    xy*=min(1.0,.998/max(length(xy),.001));
    return xy/sqrt(max(1.0-dot(xy,xy),1e-5));
}

vec2 WaterDetailSlope(vec2 worldDx,vec2 worldDy,vec2 velocity,float riverWeight,vec4 properties)
{
    if(params.detailNormalFlags.x==0 || params.detailNormalFlags.y==0)return vec2(0);
    float speed=length(velocity);
    vec2 along=speed>.015 ? velocity/speed : vec2(1,0);
    mat2 riverBasis=mat2(along,vec2(-along.y,along.x));
    vec2 result=vec2(0);
    float distanceToCamera=distance(inWorldPos,params.waterCameraPosition.xyz);
    float gradientScale=exp2(params.detailNormalGlobal.w);
    // 每层两个相位，最多 8 次纹理采样；不再跨八个锚点平均法线。
    for(int layer=0;layer<4;++layer)
    {
        if(params.detailLayerEnabled[layer]==0)continue;
        vec4 motion=params.detailLayerUvMotion[layer],strength=params.detailLayerStrengthFade[layer];
        vec2 u=motion.yz,v=vec2(-u.y,u.x);
        mat2 basis=mat2(u,v);
        if(riverWeight>0)basis=riverBasis*basis;
        mat2 mapping=transpose(basis)*motion.x;
        vec2 dx=mapping*worldDx*gradientScale,dy=mapping*worldDy*gradientScale;
        vec2 uv=mapping*inWorldXZ+vec2(strength.y,0);
        vec2 slope;
        if(riverWeight>0)
        {
            float cycle=max(params.riverRendering.x,.5);
            float phase=fract(params.detailNormalGlobal.x/cycle+strength.y);
            float w=.5-.5*cos(6.28318530718*phase);
            vec2 travel=mapping*velocity*cycle*properties.y;
            slope=mix(DetailSlope(uv-travel*(fract(phase+.5)-.5),dx,dy),
                DetailSlope(uv-travel*(phase-.5),dx,dy),w);
            // 保持两个非相关相位混合后的方差。
            slope*=inversesqrt(w*w+(1-w)*(1-w));
            slope*=smoothstep(.015,.08,speed)*clamp(.6+.25*speed,.6,1.6);
        }
        else slope=DetailSlope(uv+vec2(motion.w,0),dx,dy);
        float fade=1-smoothstep(strength.z,strength.w,distanceToCamera);
        result+=(basis*slope)*strength.x*fade;
    }
    result*=params.detailNormalGlobal.y;
    return result*min(1.0,params.detailNormalGlobal.z/max(length(result),.001));
}

float ComputeEffectiveRoughness(vec3 normal)
{
    float baseRoughness = clamp(params.surfaceOptics.x, 0.002, 1.0);
    vec3 dx=dFdx(normal),dy=dFdy(normal);
    float variance=min(.02,.25*(dot(dx,dx)+dot(dy,dy)));
    if (int(params.effectiveRoughnessParams.x + 0.5) == 0)
        return clamp(sqrt(baseRoughness*baseRoughness+variance),.002,1.0);

    float distanceWeight = smoothstep(
        params.effectiveRoughnessParams.y,
        max(params.effectiveRoughnessParams.z, params.effectiveRoughnessParams.y + 0.01),
        inLinearDepth);
    float distanceRoughness = distanceWeight * params.effectiveRoughnessParams.w;
    return clamp(sqrt(
        baseRoughness * baseRoughness + distanceRoughness * distanceRoughness + variance),
        0.002,
        1.0);
}

void main()
{
    // 在区域分支前求屏幕导数，网格采样循环只使用显式梯度。
    vec2 worldDx=dFdx(inWorldXZ),worldDy=dFdy(inWorldXZ);
    vec3 viewDirection=normalize(params.waterCameraPosition.xyz-inWorldPos);
    vec3 geometryNormal=cross(dFdx(inWorldPos),dFdy(inWorldPos));
    geometryNormal*=inversesqrt(max(dot(geometryNormal,geometryNormal),1e-20));
    if(dot(geometryNormal,viewDirection)<0.0)geometryNormal=-geometryNormal;
#ifdef VANS_NO_PCG
    const vec3 blend=vec3(0);
#else
    vec3 blend=PcgWaterBlend(inWorldXZ);
#endif
    float riverWeight=blend.x;
    vec3 dx=vec3(1,0,0),dz=vec3(0,0,1);
    if(riverWeight<1)
    {
        WaterFlowField flowField=SampleFlowField(inWorldXZ);
        for(int c=0;c<params.geometryParams.z;++c)
        {
            float coverage=params.spectrumScale.x*pow(params.spectrumScale.y,float(c));
            float radius=clamp(floor(params.waveParticleParams1.z*(12.0-float(c))/1.5+0.5),6.0,24.0);
            float footprint=max(length(worldDx),length(worldDy));
            float normalWeight=params.geometryParams.w==2 ?
                smoothstep(2.0*footprint,4.0*footprint,coverage*2.0*radius/256.0) : 1.0;
            if(normalWeight==0.0)continue;
            CascadeSample s=SampleCascadePoint(inWorldXZ,coverage,c,flowField);
            dx+=(s.dPdx-vec3(1,0,0))*normalWeight;dz+=(s.dPdz-vec3(0,0,1))*normalWeight;
        }
    }
    float riverHeight;vec2 velocity=vec2(0);vec4 properties=vec4(0);
#ifndef VANS_NO_PCG
    if(riverWeight>0 && PcgRiverSurface(inWorldXZ,riverHeight,velocity))
    {
        properties=PcgRiverProperties(inWorldXZ);
        SurfaceData river=SampleRiverSurface(inWorldXZ,velocity,properties);
        vec2 gradient=inRiverBaseGradient;
        if(params.riverRendering.z>0)
        {
            float footprint=max(max(length(worldDx),length(worldDy)),1e-4);
            vec3 fine=RiverWaveHeightGradient(inWorldXZ,footprint,inRiverGeometryFilter);
            gradient+=fine.yz*params.riverRendering.z;
        }
        river.dPdx.y+=gradient.x;river.dPdz.y+=gradient.y;
        dx=mix(dx,river.dPdx,riverWeight)+inTransitionDelta*blend.y;
        dz=mix(dz,river.dPdz,riverWeight)+inTransitionDelta*blend.z;
    }
#endif
    vec3 base=normalize(cross(dz,dx));
    vec2 detail=WaterDetailSlope(worldDx,worldDy,velocity,riverWeight,properties);
    if(riverWeight>0 && riverWeight<1)
        detail=mix(WaterDetailSlope(worldDx,worldDy,vec2(0),0,vec4(0)),detail,riverWeight);
    vec3 perturbation=vec3(detail.x,0,detail.y);
    perturbation-=base*dot(base,perturbation);
    vec3 finalNormal=normalize(base+perturbation);
    // Preserve the complete FFT/river/detail normal chain. Weather adds only
    // rain ripple perturbation; ground puddle masks and flattening never enter
    // the water material path.
    finalNormal=SurfaceWeatherAddWaterRipple(finalNormal,inWorldXZ);
    // 波场解析法线在斜视角可能背向实际可见三角形，令 Fresnel 突变为 1。
    // 在该窄区间平滑回到真实变形几何法线，保留波高和其余解析曲率。
    float geometryViewCos=max(dot(geometryNormal,viewDirection),1e-4);
    float shadingViewCos=dot(finalNormal,viewDirection);
    if(shadingViewCos<0.0)
    {
        float minimumCorrection=clamp((1e-5-shadingViewCos)/(geometryViewCos-shadingViewCos),0.0,1.0);
        float correction=max(minimumCorrection,smoothstep(0.0,geometryViewCos*.25,-shadingViewCos));
        finalNormal=normalize(mix(finalNormal,geometryNormal,correction));
    }
    float roughness = ComputeEffectiveRoughness(finalNormal);
    float foam = 0.0;
    outWaterNormal = vec4(finalNormal, roughness);
    outWaterScatterThickness = vec4(max(params.scatteringCoeff.rgb, vec3(0.0)), 0.0);
    outWaterAbsorptionFoam = vec4(max(params.absorptionCoeff.rgb, vec3(0.0)), foam);
    outWaterPosDepth = vec4(inWorldPos, inLinearDepth);
}
