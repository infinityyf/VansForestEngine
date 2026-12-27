#include "../Common/CameraData.glsl"
#include "RainWaterLighting.glsl"

layout(set = 1, binding = 3) uniform sampler2D rainSplashAtlasSampler;

layout(location = 0) in vec2 inUV;
layout(location = 1) in float inAge;
layout(location = 2) in float inAlpha;
layout(location = 3) in float inCrownWeight;
layout(location = 4) in vec3 inPositionWS;
layout(location = 5) flat in vec3 inTangentWS;
layout(location = 6) flat in vec3 inBillboardUpWS;
#ifdef VANS_RAIN_SOURCE
#include "RainSourceStore.glsl"
layout(location = 15) flat in uint inFirstPrimitiveToken;
layout(early_fragment_tests) in;
#else
layout(location = 0) out vec4 outColor;
#endif

void main()
{
#ifdef VANS_RAIN_SOURCE
    if(rainCapture.sourceMode!=VANS_TRANSPARENCY_RAIN_SOURCE_CACHE)
    {
        if(!RainSourceOverflow()) return;
        // 不按反向链是否为空提前跳过原纹理/BSDF。逐像素分支会改变
        // 同一 quad 的隐式导数，使边缘 coverage/采样与缓存阶段不一致。
        // 空链在原着色之后由 RainStoreSplashSource 自然消除存储工作。
    }
#endif
    int frame = min(int(floor(clamp(inAge, 0.0, 0.9999) * 16.0)), 15);
    vec2 frameUV = vec2(inUV.x, 1.0 - inUV.y);
    vec2 frameExtent = vec2(textureSize(rainSplashAtlasSampler, 0)) * 0.25;
    vec2 frameHalfTexel = 0.5 / frameExtent;
    vec2 safeFrameUV = clamp(frameUV, frameHalfTexel, vec2(1.0) - frameHalfTexel);
    vec2 atlasUV = (safeFrameUV + vec2(float(frame % 4), float(frame / 4))) * 0.25;
    vec4 splashData = texture(rainSplashAtlasSampler, atlasUV);

    // Atlas RGB 是结构切线空间法线，A 是 coverage；不包含摄影高光、环境色或曝光。
    float waterResponse = mix(0.28, 1.0, clamp(inCrownWeight, 0.0, 1.0));
    float coverage = splashData.a * inAlpha * waterResponse;
    if (coverage < 0.004)
        discard;

#ifdef VANS_RAIN_SOURCE
    uvec2 sourceKey;
    if (!TransparencyMakeDepthKey(gl_FragCoord.z,inFirstPrimitiveToken+uint(gl_PrimitiveID),sourceKey))
    { atomicOr(transparencyMetadata[rainTransport.header.stateOffset+2u],16u);return; }
#endif
    vec3 viewWS = normalize(cameraPosition.xyz - inPositionWS);
    vec3 tangentWS = normalize(inTangentWS);
    vec3 billboardUpWS = normalize(inBillboardUpWS);
    vec3 carrierNormalWS = normalize(cross(tangentWS, billboardUpWS));
    if (dot(carrierNormalWS, viewWS) < 0.0)
        carrierNormalWS = -carrierNormalWS;
    vec3 normalTS = normalize(splashData.rgb * 2.0 - 1.0);
    vec3 normalWS = normalize(mat3(
        tangentWS, billboardUpWS, carrierNormalWS) * normalTS);
    if (dot(normalWS, viewWS) < 0.0)
        normalWS = -normalWS;

    // 水花没有可用的逐像素 SceneColor 折射输入，因此只能把运行时求得的水面
    // 反射和直接镜面光作为 additive radiance 合入。coverage 只调制该辐射，绝不
    // 衰减目标颜色；暗处水花应不可见，而不是把 Atlas 轮廓画成黑色剪影。
    vec3 radiance = RainSampleReflection(inPositionWS, normalWS, viewWS) +
        RainEvaluateDirectLighting(inPositionWS, normalWS, viewWS);
#ifdef VANS_PT_PARTICLE
    // Additive splashes transmit only their own light. The scene already includes foreground fog.
    vec3 scatter, tau;
    ExtractViewMediaInterval(vec2(0),-viewWS,length(inPositionWS-cameraPosition.xyz),scatter,tau);
    radiance *= exp(-tau);
#endif
#ifdef VANS_RAIN_SOURCE
    RainStoreSplashSource(sourceKey,max(radiance,vec3(0.0))*coverage,coverage);
#else
    outColor = vec4(max(radiance, vec3(0.0)) * coverage, 0.0);
#endif
}
