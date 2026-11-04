#ifndef WATER_VOLUME_KERNEL_GLSL
#define WATER_VOLUME_KERNEL_GLSL
// 原 Water cell、jitter、Shadow 与 forward-scatter 求值；采样/输出 owner 由具体程序提供。
// Each concrete Water program consumes this same grid. The ordinary producer
// needs no frozen copy; the query producer retains the exact visited cells.

struct WaterVolumeResult { vec3 radiance; vec3 transmittance; float depth; bool valid; };
WaterVolumeResult WaterEvaluateVolume(ivec2 pixel,ivec2 outSize)
{
    vec2 uv = WaterPixelUV(pixel, outSize);
    ivec2 fullPixel = WaterUVToPixel(uv, textureSize(waterGBufPosDepth, 0));
    vec4 normalRoughness = texelFetch(waterGBufNormal, fullPixel, 0);
    vec4 surface = texelFetch(waterGBufPosDepth, fullPixel, 0);
    if (!WaterSurfaceValid(normalRoughness, surface))
    {
        return WaterVolumeResult(vec3(0.0),vec3(1.0),WATER_INVALID_DEPTH,false);
    }

    vec3 N = normalize(normalRoughness.xyz);
    vec3 V = normalize(params.cameraPosition.xyz - surface.xyz);
    vec3 L = normalize(params.mainLightDir.xyz);
    vec3 Li = max(params.mainLightColor.rgb, vec3(0.0));
    vec3 sigmaS = max(texelFetch(waterGBufScatter, fullPixel, 0).rgb, vec3(0.0));
    vec3 sigmaA = max(texelFetch(waterGBufAbsorption, fullPixel, 0).rgb, vec3(0.0));
    vec3 sigmaT = sigmaA + sigmaS;
    float thickness01 = clamp(texelFetch(thicknessMap, fullPixel, 0).r, 0.0, 1.0);
    vec4 refr = texelFetch(refractionData, fullPixel, 0);
    float pathLength = clamp(max(refr.z - surface.w, 0.0), 0.0, params.volumeParams.x);
    pathLength = max(pathLength, thickness01 * params.volumeParams.x);

    vec2 refractedUV = clamp(uv + refr.xy, vec2(0.001), vec2(0.999));
    ivec2 refractedPixel = WaterUVToPixel(refractedUV, textureSize(sceneGBuf2, 0));
    vec4 backgroundSurface = texelFetch(sceneGBuf2, refractedPixel, 0);
    vec3 fallbackRay = normalize(surface.xyz - params.cameraPosition.xyz);
    vec3 rayVector = backgroundSurface.xyz - surface.xyz;
    bool backgroundEndpointValid = SceneDepthValid(backgroundSurface.w) &&
        backgroundSurface.w > surface.w + WaterDepthEpsilon(surface.w) &&
        dot(rayVector, rayVector) > 1e-6;
    vec3 rayDirection = backgroundEndpointValid ? normalize(rayVector) : fallbackRay;

    int sampleCount = clamp(int(params.volumeParams.y + 0.5), 1, 64);
    float ds = pathLength / float(sampleCount);
    float jitter = PBRW_IGN(pixel, 0u);
    float phaseSun = PBRW_HenyeyGreenstein(
        dot(L, V), clamp(params.thinSSSParams.w, -0.95, 0.98));
    float phaseBackground = PBRW_HenyeyGreenstein(
        clamp(dot(-rayDirection, V), -1.0, 1.0),
        clamp(params.thinSSSParams.w, -0.95, 0.98));
    vec3 scatteringAlbedo = sigmaS / max(sigmaT, vec3(1e-4));
    PBRW_WaterVolumeCell cell = PBRW_IntegrateWaterVolumeCell(scatteringAlbedo, sigmaT, 0.0, ds);
    PBRW_WaterVolumeAccumulation volume = PBRW_BeginWaterVolume();

    bool shadowEnabled = params.shadowParams.x > 0.5;
    int shadowQuality = clamp(int(params.shadowParams.y + 0.5), 0, 1);
    int shadowStride = clamp(int(params.shadowVolumeParams.x + 0.5), 1, 8);
    float shadowAtStart = 1.0;
    float shadowAtEnd = 1.0;
    float surfaceShadowVisibility = 1.0;
    if (shadowEnabled)
    {
        shadowAtStart = SampleCascadeShadowFast(
            cascadeShadowMap, surface.xyz, N, surface.w,
            params.shadowParams.z, params.shadowParams.w, shadowQuality);
        surfaceShadowVisibility = shadowAtStart;
        vec3 nextShadowPosition = surface.xyz + rayDirection * min(
            pathLength, ds * float(shadowStride));
        float nextShadowDepth = abs((params.viewMatrix * vec4(nextShadowPosition, 1.0)).z);
        shadowAtEnd = SampleCascadeShadowFast(
            cascadeShadowMap, nextShadowPosition, N, nextShadowDepth,
            params.shadowParams.z, params.shadowParams.w, shadowQuality);
    }

    ivec2 backgroundSize = textureSize(waterBackgroundPyramid, 0);
    float maxBackgroundMip = min(
        params.colorMipParams1.y,
        float(textureQueryLevels(waterBackgroundPyramid) - 1));
    for (int i = 0; i < sampleCount; ++i)
    {
        if (shadowEnabled && i > 0 && (i % shadowStride) == 0)
        {
            shadowAtStart = shadowAtEnd;
            float nextDistance = min(pathLength, ds * float(i + shadowStride));
            vec3 nextShadowPosition = surface.xyz + rayDirection * nextDistance;
            float nextShadowDepth = abs((params.viewMatrix * vec4(nextShadowPosition, 1.0)).z);
            shadowAtEnd = SampleCascadeShadowFast(
                cascadeShadowMap, nextShadowPosition, N, nextShadowDepth,
                params.shadowParams.z, params.shadowParams.w, shadowQuality);
        }

        float distanceAlongRay = min(
            (float(i) + jitter) * ds, pathLength);
        vec3 samplePosition = surface.xyz + rayDirection * distanceAlongRay;
        float shadowBlend = fract(float(i) / float(shadowStride));
        float sunVisibility = shadowEnabled
            ? mix(shadowAtStart, shadowAtEnd, shadowBlend)
            : 1.0;

        vec3 directIncoming = Li * phaseSun * sunVisibility *
            params.shadowVolumeParams.y;
        vec3 backgroundIncoming = vec3(0.0);
        vec4 clip = params.projMatrix * params.viewMatrix * vec4(samplePosition, 1.0);
        if (clip.w > 1e-5)
        {
            vec2 sampleUV = WaterNDCToAttachmentUV(clip.xy / clip.w);
            bool uvValid = all(greaterThan(sampleUV, vec2(0.0))) &&
                all(lessThan(sampleUV, vec2(1.0)));
            if (uvValid)
            {
                ivec2 scenePixel = WaterUVToPixel(sampleUV, textureSize(sceneGBuf2, 0));
                float sceneDepthAtSample = texelFetch(sceneGBuf2, scenePixel, 0).w;
                float sampleViewDepth = abs((params.viewMatrix * vec4(samplePosition, 1.0)).z);
                bool depthValid = SceneDepthValid(sceneDepthAtSample) &&
                    sceneDepthAtSample + WaterDepthEpsilon(sceneDepthAtSample) >= sampleViewDepth;
                if (depthValid)
                {
                    float backgroundPath = max(pathLength - distanceAlongRay, ds);
                    float colorLod = PBRW_ComputeColorMipLod(
                        backgroundPath, sigmaS, normalRoughness.a,
                        sampleViewDepth, float(backgroundSize.y), params.projMatrix[1][1],
                        params.colorMipParams0.z, 0.0,
                        params.colorMipParams0.w, maxBackgroundMip);
                    float footprintPixels = exp2(colorLod);
                    vec2 edgePixels = min(sampleUV, vec2(1.0) - sampleUV) * vec2(backgroundSize);
                    float edgeValidity = smoothstep(
                        footprintPixels, footprintPixels * 2.0,
                        min(edgePixels.x, edgePixels.y));
                    backgroundIncoming = textureLod(
                        waterBackgroundPyramid, sampleUV, colorLod).rgb *
                        phaseBackground * params.colorMipParams1.x * edgeValidity;
                }
            }
        }

        PBRW_AccumulateWaterVolumeCell(volume, cell, directIncoming, backgroundIncoming);
    }

    vec3 F0 = vec3(params.surfaceParams.z);
    float Tentry = 1.0 - PBRW_FresnelSchlick(F0, max(dot(N, L), 0.0)).r;
    float Gentry = max(dot(N, L), 0.0);
    float Gsss = 1.0 - Gentry;
    vec3 thinSSS = vec3(0.0);
    if (params.effectFlags.z != 0)
    {
        thinSSS = PBRW_EvaluateThinSSS(
            Li, sigmaA, sigmaS, thickness01,
            params.thinSSSParams.x, params.thinSSSParams.y,
            params.thinSSSParams.z, PBRW_HenyeyGreenstein(dot(L, V), params.thinSSSParams.w)) *
            Gsss * surfaceShadowVisibility * params.shadowVolumeParams.z;
    }
    vec3 backlit = PBRW_EvaluateBacklit(
        Li, sigmaT, thickness01,
        params.backlitParams.x, dot(V, -L), params.backlitParams.y) *
        max(-dot(N, L), 0.0) * surfaceShadowVisibility * params.shadowVolumeParams.z;

    // 出射界面的菲涅耳权重由 Composite 统一处理，确保每项透射贡献只计算一次。
    vec3 diffuse = PBRW_WaterVolumeRadiance(volume, Gentry*Tentry,
        params.volumeParams.w, thinSSS, backlit);
    vec3 transmittance = volume.transmittance;

    return WaterVolumeResult(max(diffuse,vec3(0.0)),PBRW_Saturate(transmittance),surface.w,true);
}

#endif
