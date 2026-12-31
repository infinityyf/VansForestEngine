#ifndef VANS_HAIR_SURFACE_GLSL
#define VANS_HAIR_SURFACE_GLSL
#include "../Common/TangentNormal.glsl"

#define VANS_SURFACE_COOKIES
#include "../Common/CameraData.glsl"
#define LightCBBind 0
#define VANS_WORLD_SHADOW_RECEIVER
#define VANS_SMOKE_RECEIVER
#include "../Lights/LightsData.glsl"
#include "../Lighting/RectLightGeometry.glsl"
#include "HairIndirectLighting.glsl"
#include "../BRDF/BRDFHair.glsl"
#define TILE_LIGHT
#include "../Common/TileLightData.glsl"
#include "HairMaterial.glsl"
#define IES_PROFILE_SET 1
#define IES_PROFILE_BINDING 4
#include "../Lights/IESProfile.glsl"
layout(set=1,binding=2) uniform sampler2DShadow punctualShadowMap[PUNCTUAL_SHADOW_ATLAS_COUNT];
layout(set=1,binding=3) uniform sampler2DArray cascadeShadowMap;

// 只返回表面原始辐射；相机路径介质由输出阶段处理。
// GI、天空、反射探针、阴影与材质计算保持在同一个光照入口。
// @ForestSurface
vec3 EvaluateHairSurfaceRadiance(vec2 fragUV, vec3 normalWS, vec3 tangentWS,
    vec3 bitangentWS, vec3 positionWS)
{
    vec3 N=HairSafeNormalize(normalWS,vec3(0,1,0));
    vec3 fallback=HairSafeNormalize(cross(abs(N.y)<0.9?vec3(0,1,0):vec3(1,0,0),N),vec3(1,0,0));
    vec3 T=HairSafeNormalize(tangentWS-N*dot(N,tangentWS),fallback);
    float handedness=dot(cross(N,T),bitangentWS)<0.0?-1.0:1.0;
    vec3 B=cross(N,T)*handedness;
    if(hairParams.scattering.w>0.0)
    {
        vec3 nTS=VansDecodeTangentNormal(texture(hairNormal,fragUV).xyz);
        nTS.xy*=hairParams.scattering.w;
        N=HairSafeNormalize(mat3(T,B,N)*nTS,N);
    }
    if (hairParams.coverage.z > 0.0)
    {
        vec2 flow=texture(hairFlow,fragUV).rg*2.0-1.0;
        vec3 flowT=HairSafeNormalize(T*flow.x+B*flow.y,T);
        T=HairSafeNormalize(mix(T,flowT,hairParams.coverage.z),T);
    }
    T=HairSafeNormalize(T-N*dot(N,T),fallback);
    HairData hair;
    hair.tangentWS=T;
    hair.viewDirWS=HairSafeNormalize(cameraPosition.xyz-positionWS,N);
    SurfaceData data = ForestSurface(VansGetDrawData().materialIndex, fragUV, positionWS,
        texture(hairAlbedo,fragUV).rgb, texture(hairRoughness,fragUV).r, 1.0, 1.0);
    hair.albedo = data.baseColor;
    hair.longitudinalRoughness = data.roughness;
    hair.azimuthalRoughness=hairParams.scattering.y;
    hair.cuticleTilt=hairParams.scattering.z;
    hair.cardNormalWS=N;
    hair.cardVisibility=hairParams.occlusion.x>0.0?mix(1.0,texture(hairAO,fragUV).r,hairParams.occlusion.x):1.0;
    PrepareHairScattering(hair);
    vec3 L=HairSafeNormalize(uDirectionLight.direction.xyz,N);
    float viewDepth=abs((ViewMatrix*vec4(positionWS,1.0)).z);
    vec3 direct=vec3(0.0);
    if(uDirectionLight.intensity>0.0)
    {
        float visibility=SampleSurfaceLightCookie(0,positionWS)*SampleCascadeShadow(positionWS,N,cascadeShadowMap,viewDepth);
        visibility*=SmokeSunVisibility(positionWS);
        if(visibility>0.0)
            direct=EvaluateHairScattering(hair,L)*uDirectionLight.color.rgb*uDirectionLight.intensity*visibility;
    }
    // 共享列表只做保守屏幕投影裁剪，不依赖不透明深度；三类位集都覆盖完整灯光容量。
    TileLightHeader tile=GetFragTileLightHeader();
    // 保留点光、聚光、矩形灯的顺序，共用同一阴影/散射调用点。
    for (int lightType=0;lightType<int(LOCAL_LIGHT_TYPE_COUNT);++lightType)
    {
        TileLightIterator item=lightType==0?GetTilePointLights(tile):
            (lightType==1?GetTileSpotLights(tile):GetTileRectLights(tile));
        while(AdvanceTileLight(item))
        {
            int i=int(item.lightIndex);
            vec3 center,color,iesDirection=vec3(0,-1,0);
            float intensity,range,iesIndex=-1.0,iesScale=1.0;
            vec2 coneAngles=vec2(0.0);
            uint shadowMetaIndex;
            RectLightData rect;
            if(lightType==0)
            {
                PointLightData light=GetPointLight(i);
                center=light.position.xyz; color=light.color.rgb;
                intensity=light.intensity; range=light.radius;
                iesIndex=light.iesProfileIndex; shadowMetaIndex=light.shadowMetaIndex;
            }
            else if(lightType==1)
            {
                SpotLightData light=GetSpotLight(i);
                center=light.position.xyz; color=light.color.rgb;
                intensity=light.intensity; range=light.radius;
                iesIndex=light.iesProfileIndex; iesScale=light.iesIntensityScale;
                iesDirection=light.direction.xyz; coneAngles=vec2(light.innerConeAngle,light.outerConeAngle);
                shadowMetaIndex=light.shadowMetaIndex;
            }
            else
            {
                rect=GetRectLight(i);
                center=rect.position_halfW.xyz; color=rect.color_twoSided.rgb;
                intensity=rect.up_intensity.w; range=rect.right_range.w;
                shadowMetaIndex=rect.shadowMetaIndex;
            }
            if(intensity<=0.0) continue;
            vec3 centerDelta=center-positionWS;
            float centerDistance=length(centerDelta);
            if(centerDistance>=range||centerDistance<1e-5) continue;
            L=centerDelta/centerDistance;
            float cone=1.0;
            if(lightType==1)
            {
                // 与皮肤、布料使用同一余弦域线性衰减，避免发际线两侧的光锥不一致。
                float outerCos=cos(coneAngles.y);
                cone=clamp((dot(normalize(iesDirection),L)-outerCos)/max(cos(coneAngles.x)-outerCos,1e-4),0.0,1.0);
                if(cone<=0.0) continue;
            }
            // Rect PCSS already filters the full emitter. Keep four scattering directions.
            float shadow=SamplePunctualShadowAtlas(positionWS,N,L,punctualShadowMap,uint(lightType),i,GetPunctualShadowQuality(shadowMetaIndex));
            shadow*=SmokeLocalVisibility(positionWS,uint(lightType),int(i));
            if(shadow<=0.0) continue;
            int cookieSlot=(lightType==0?1:(lightType==1?LIGHT_COOKIE_SPOT_OFFSET:LIGHT_COOKIE_RECT_OFFSET))+i;
            shadow*=SampleSurfaceLightCookie(cookieSlot,positionWS);
            for(int q=0;q<(lightType==2?4:1);++q)
            {
                float attenuation;
                if(lightType==2)
                {
                    vec2 offset=vec2((q&1)==0?-0.577350269:0.577350269,(q&2)==0?-0.577350269:0.577350269);
                    vec3 P=rect.position_halfW.xyz+rect.right_range.xyz*offset.x*rect.position_halfW.w+rect.up_intensity.xyz*offset.y*rect.normal_halfH.w;
                    vec3 delta=P-positionWS; float d=max(length(delta),1e-4); L=delta/d;
                    float emitterCos=dot(rect.normal_halfH.xyz,-L);
                    emitterCos=rect.color_twoSided.w>0.5?abs(emitterCos):max(emitterCos,0.0);
                    attenuation=rect.position_halfW.w*rect.normal_halfH.w*emitterCos/(d*d)*RectLightRangeWindow(centerDistance*centerDistance,range);
                }
                else
                {
                    attenuation=pow(1.0-centerDistance/max(range,1e-5),2.0);
                    if(lightType==1) attenuation*=cone;
                    if(iesIndex>=0.0)
                    {
                        float ies=SampleIESProfile(int(iesIndex),L,iesDirection);
                        if(lightType==1) ies*=max(iesScale,0.0);
                        attenuation*=ies;
                    }
                }
                if(attenuation<=0.0) continue;
                direct+=EvaluateHairScattering(hair,L)*color*intensity*attenuation*shadow;
            }
        }
    }
    return max(direct+EvaluateHairEnvironment(hair,positionWS,N)*hair.cardVisibility,vec3(0.0));
}

#endif
