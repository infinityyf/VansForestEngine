#ifndef BRDF_GRASS_GLSL
#define BRDF_GRASS_GLSL
// 入射方向偏移不依赖 N·L，背光与侧光不会丢失草间的接触阴影。
float GrassContactShadow(vec3 position,vec3 L,float maxDistance,vec4 rayParams,float strength,float focus,bool sun)
{
    float distance=min(maxDistance,rayParams.x);
    if(distance<=0.02) return 1.0;
    vec3 originSS;
    vec4 startVS=ViewMatrix*vec4(position,1.0);
    if(!HiZ_ProjectViewToScreenChecked(ProjectionMatrix,startVS,originSS)) return 1.0;
    vec3 rayVS=mat3(ViewMatrix)*L;
    float bias=max(rayParams.z*0.25,0.005);
    float thickness=max(min(rayParams.y,0.08),0.01);
    int steps=clamp(int(rayParams.w),8,32);
    float visibility=1.0;
    float jitter=RandomInterLeaved(originSS.xy*uSSS.screenSize.xy);
    ivec2 size=textureSize(screenSpaceShadowHZB,0);
    // 只收窄太阳光下草根的随机偏移，保留均值和草尖的原分布。
    jitter=mix(jitter,0.5,0.8*focus);
    float nearDensity=12.0*focus;
    for(int i=0;i<steps;++i)
    {
        // 草根把更多采样放到相邻叶片之间。草尖和局部灯仍沿用均匀分布。
        float u=(float(i)+0.5+jitter*0.5)/float(steps);
        float t=u/(1.0+nearDensity*(1.0-u));
        float travel=mix(max(bias*2.0,0.02),distance,t);
        vec3 sampleSS;
        if(!HiZ_ProjectViewToScreenChecked(ProjectionMatrix,vec4(startVS.xyz+rayVS*travel,1.0),sampleSS)) break;
        if(any(lessThan(sampleSS.xy,vec2(0))) || any(greaterThanEqual(sampleSS.xy,vec2(1)))) break;
        float separation;
        if(sun)
        {
            // 一次 gather 覆盖光线上落点周围的 2x2 深度。先逐个排除接收面及光线后面的点。
            vec4 depth=textureGather(screenSpaceShadowHZB,sampleSS.xy);
            vec4 delta=sampleSS.z-depth;
            delta=mix(delta,vec4(thickness),lessThan(abs(depth-originSS.z),vec4(max(bias,0.01))));
            delta=mix(delta,vec4(thickness),lessThanEqual(delta,vec4(0.003)));
            delta=min(delta,vec4(thickness));
            float best=min(min(delta.x,delta.y),min(delta.z,delta.w));
            // 草尖严格选择原本的最近像素，向草根平滑扩大到相邻深度。
            vec2 sub=fract(sampleSS.xy*vec2(size)-0.5);
            float center=sub.y<0.5?(sub.x<0.5?delta.w:delta.z):(sub.x<0.5?delta.x:delta.y);
            separation=mix(center,best,focus);
        }
        else
        {
            float depth=texelFetch(screenSpaceShadowHZB,clamp(ivec2(sampleSS.xy*vec2(size)),ivec2(0),size-1),0).r;
            if(depth<=0.0 || abs(depth-originSS.z)<max(bias,0.01)) continue;
            separation=sampleSS.z-depth;
        }
        if(separation>0.003 && separation<thickness)
        {
            float weight=(1.0-smoothstep(0.003,thickness,separation))*(1.0-smoothstep(0.65,1.0,t));
            visibility=min(visibility,1.0-weight);
        }
    }
    return mix(1.0,visibility,ScreenSpaceContactEdgeFade(originSS.xy)*clamp(strength,0.0,1.0));
}
// 草叶的反射与透射共享能量预算。N 始终是可见侧法线，L 指向光源。
// 透射角分布参考 UE TwoSidedFoliage；屏幕空间可见度在调用处独立处理。
#include "GrassBSDF.glsl"
void AddGrassLight(BRDFData b,vec3 L,vec3 irradiance,float visibility,float transmission,vec4 energy,inout LightResult result)
{
    vec3 diffuse,specular;
    GrassBSDF(b,L,transmission,energy,diffuse,specular);
    result.directDiffuse+=diffuse*irradiance*visibility;
    result.directSpecular+=specular*irradiance*visibility;
}
void CalculateDirectLight_Grass(BRDFData b,float transmission,vec4 energy,vec3 sunDirection,float sunVisibility,
    sampler2DShadow shadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT],inout LightResult result)
{
    AddGrassLight(b,sunDirection,
        uDirectionLight.color.rgb*uDirectionLight.intensity*SampleSurfaceLightCookie(0,b.positionWS),sunVisibility,transmission,energy,result);
    TileLightHeader tile=GetFragTileLightHeader();
    for (TileLightIterator k = GetTilePointLights(tile); AdvanceTileLight(k);)
    {
        uint i = k.lightIndex;
        PointLightData light=GetPointLight(int(i));
        vec3 delta=light.position.xyz-b.positionWS;
        float distance=length(delta);
        if(distance>=light.radius || distance<1e-5) continue;
        vec3 L=delta/distance;
        // 偏移到入射光一侧，让背光叶片也得到一致的阴影接收点。
        vec3 shadowN=dot(b.normal,L)<0.0?-b.normal:b.normal;
        float shadow=SamplePointShadowMapBRDF(b.positionWS,shadowN,L,shadowMap,int(i));
        if(IsPointShadowFallbackSelected(tile,i)) shadow=BlendPunctualShadowFallback(shadow,
            GrassContactShadow(b.positionWS,L,distance,uSSS.punctualRayParams,uSSS.fadeParams.w,0.0,false),0u,int(i));
        float falloff=pow(1.0-distance/light.radius,2.0);
        if(light.iesProfileIndex>=0.0) falloff*=SampleIESProfile(int(light.iesProfileIndex),L,vec3(0,-1,0));
        AddGrassLight(b,L,light.color.rgb*light.intensity*falloff*SampleSurfaceLightCookie(1+int(i),b.positionWS),shadow,transmission,energy,result);
    }
    for (TileLightIterator k = GetTileSpotLights(tile); AdvanceTileLight(k);)
    {
        uint i = k.lightIndex;
        SpotLightData light=GetSpotLight(int(i));
        vec3 delta=light.position.xyz-b.positionWS;
        float distance=length(delta);
        if(distance>=light.radius || distance<1e-5) continue;
        vec3 L=delta/distance;
        float cone=clamp((dot(normalize(light.direction.xyz),L)-cos(light.outerConeAngle))/max(cos(light.innerConeAngle)-cos(light.outerConeAngle),1e-5),0.0,1.0);
        if(cone<=0.0) continue;
        vec3 shadowN=dot(b.normal,L)<0.0?-b.normal:b.normal;
        float shadow=SampleSpotShadowMapBRDF(b.positionWS,shadowN,L,shadowMap,int(i));
        if(IsSpotShadowFallbackSelected(tile,i)) shadow=BlendPunctualShadowFallback(shadow,
            GrassContactShadow(b.positionWS,L,distance,uSSS.punctualRayParams,uSSS.fadeParams.w,0.0,false),1u,int(i));
        float falloff=pow(1.0-distance/light.radius,2.0)*cone;
        if(light.iesProfileIndex>=0.0) falloff*=SampleIESProfile(int(light.iesProfileIndex),L,light.direction.xyz)*light.iesIntensityScale;
        AddGrassLight(b,L,light.color.rgb*light.intensity*falloff*SampleSurfaceLightCookie(LIGHT_COOKIE_SPOT_OFFSET +int(i),b.positionWS),shadow,transmission,energy,result);
    }
#ifndef VANS_NO_RECT_LIGHT
    for (TileLightIterator k = GetTileRectLights(tile); AdvanceTileLight(k);)
    {
        uint i = k.lightIndex;
        RectLightData light=GetRectLight(int(i));
        if (!RectLightAffectsPosition(light, b.positionWS)) continue;
        light.color_twoSided.rgb*=SampleSurfaceLightCookie(LIGHT_COOKIE_RECT_OFFSET +int(i),b.positionWS);
        vec3 d,s,back,unused;
        EvaluateRectLightLTC(light,b.normal,b.viewDirection,b.positionWS,b.roughness,
            b.albedo*(1.0-transmission),vec3(0.04),d,s);
        EvaluateRectLightLTC(light,-b.normal,-b.viewDirection,b.positionWS,1.0,
            b.albedo*transmission*0.96,vec3(0),back,unused);
        vec3 delta=light.position_halfW.xyz-b.positionWS;
        float distance=max(length(delta),1e-5);
        vec3 L=delta/distance,shadowN=dot(b.geometricNormal,L)<0.0?-b.geometricNormal:b.geometricNormal;
        float shadow=SampleRectShadowMapBRDF(b.positionWS,shadowN,L,shadowMap,int(i));
        if(IsRectShadowFallbackSelected(tile,i)) shadow=BlendPunctualShadowFallback(shadow,
            GrassContactShadow(b.positionWS,L,distance,min(uSSS.punctualRayParams,vec4(.5,.025,.005,12)),uSSS.fadeParams.w,0.0,false),2u,int(i));
        result.directDiffuse+=(d+back)*shadow*GrassDiffuseEnergyScale(energy,transmission);
        result.directSpecular+=s*shadow;
    }
#endif
}
void AmbientBRDF_Grass(BRDFData b,vec3 backIrradiance,float transmission,float backAO,
    vec4 energy,float indirectDiffuseStrength,inout LightResult result)
{
    // 两路输入都是 E/pi；不能再乘一次 pi，也不能把背面光混进正面缓存。
    // wrap 透射瓣会覆盖少量正入射半球；分别积分，不能全放入背面。
    vec2 weights=GrassDiffuseHemisphereWeights(energy,transmission);
    result.ambientDiffuse=b.albedo*(b.indirectDiffuse*b.ao*weights.x+
        backIrradiance*backAO*weights.y)*indirectDiffuseStrength;
    vec3 reflection=reflect(-b.viewDirection,b.normal);
    ReflectionProbeSample probe=SampleReflectionProbes(b.positionWS,b.normal,reflection,b.roughness);
    vec3 environment=probe.specular;
    if(probe.coverage<1.0)
    {
        vec3 skySpecular = SampleSkySpecularCube(PreConvSpecularEnvironment,reflection,
            GetMipLevelFromRoughness(b.roughness));
        #ifdef AMBIENT_SKY_CACHE_ENABLED
            AmbientSkyTransmittanceSample skyVisibility = SampleAmbientSkyTransmittance(b.positionWS, reflection, b.roughness);
            skySpecular *= skyVisibility.visibility;
        #endif
        environment=mix(skySpecular,probe.specular,probe.coverage);
    }
    float ssrWeight=clamp(b.indirectSpecular.a*(1.0-smoothstep(reflectionProbeLightingParams.x,reflectionProbeLightingParams.y,b.roughness)),0.0,1.0);
    environment=mix(environment,b.indirectSpecular.rgb,ssrWeight);
    float NoV=max(dot(b.normal,b.viewDirection),0.0);
    float specularOcclusion=clamp(pow(NoV+b.ao,exp2(-16.0*b.roughness-1.0))-1.0+b.ao,0.0,1.0);
    result.ambientSpecular=environment*energy.x*specularOcclusion;
}
#endif
