#extension GL_EXT_nonuniform_qualifier : require
#define VANS_SMOKE_RECEIVER
#include "DeferredInputs.glsl"
#ifndef VANS_NO_SSR
#include "../Common/SSRReflection.glsl"
#endif

#include "../BRDF/ReflectionProbeDebug.glsl"
// 面光源发光贴图数组：最多 32 层，每层 256×256，完整 mip（在 RectLightLTC.glsl 引入前声明）。
#define RECT_LIGHT_EMISSIVE_ENABLED
layout( set = 1, binding = 15 ) uniform sampler2DArray rectLightEmissive;
#include "../Lighting/RectLightLTC.glsl"
#if defined(THIN_SURFACE) && !defined(VANS_NO_CLOTH_LIGHTING)
#include "../BRDF/BRDFCloth.glsl"
#endif
#if defined(THIN_SURFACE) && !defined(VANS_NO_FOLIAGE_TRANSMISSION)
#include "../BRDF/TreeLeafData.glsl"
#include "../BRDF/BRDFVegetation.glsl"
#include "../BRDF/BRDFGrass.glsl"
#endif
#if !defined(THIN_SURFACE) && !defined(VANS_NO_SKIN_LIGHTING)
#include "../BRDF/BRDFSkin.glsl"
#endif
#include "../Common/SurfaceClass.glsl"

#define IES_PROFILE_SET 1
#define IES_PROFILE_BINDING 16
#include "../Lights/IESProfile.glsl"

float SampleScreenSpaceShadow(vec2 uv)
{
    return clamp(texture(screenSpaceShadow, uv).r, 0.0, 1.0);
}

#if !defined(THIN_SURFACE) && !defined(VANS_NO_SUBSURFACE)
#include "../BRDF/BRDFSubsurface.glsl"
float DielectricF0FromIOR(float ior)
{
    float ratio = (ior - 1.0) / (ior + 1.0);
    return ratio * ratio;
}

bool EvaluateSubsurfaceSourceAtUV(vec2 uv, int materialIndex, BRDFData center, float radius,
    sampler2DShadow punctualShadows[PUNCTUAL_SHADOW_ATLAS_COUNT], out vec3 source, out float separation)
{
    vec4 sampleNormalData = texture(normalInput, uv);
    vec4 sampleGBuffer0 = texture(gbufferInput0, uv);
    vec4 sampleGBuffer1 = texture(gbufferInput1, uv);
    vec4 sampleGBuffer2 = texture(gbufferInput2, uv);

    int sampleMaterialID = DecodeDecalReceiverMaterialID(sampleGBuffer1.z);
    if (sampleMaterialID != MATERIAL_ID_SUBSURFACE || int(round(sampleGBuffer1.w)) != materialIndex)
        return false;

    ivec2 aoSize = imageSize(gtao);
    ivec2 aoCoord = clamp(ivec2(uv * vec2(aoSize)), ivec2(0), aoSize - 1);
    float sampleAO = min(sampleGBuffer1.y, imageLoad(gtao, aoCoord).r);

    BRDFData sampleBRDF;
    sampleBRDF.albedo = sampleGBuffer0.rgb;
    sampleBRDF.normal = DecalSafeNormal(sampleNormalData.xyz, vec3(0.0, 1.0, 0.0));
    sampleBRDF.geometricNormal = sampleBRDF.normal;
    sampleBRDF.roughness = sampleGBuffer0.w;
    ApplySurfaceDecals(uv, sampleMaterialID, sampleBRDF.albedo, sampleBRDF.normal,
        sampleBRDF.roughness, sampleAO);
    // 先拒绝跨轮廓和折返表面，避免为丢弃的样本重复计算灯光和阴影。
    separation = length(sampleGBuffer2.xyz - center.positionWS);
    if (!(separation <= max(radius * 2.5, 0.001) && dot(sampleBRDF.normal, center.normal) > -0.25))
        return false;

    // 扩散前后各施加一次反照率平方根，同一材质沿用中心的介电 F0。
    sampleBRDF.albedo = sqrt(max(sampleBRDF.albedo, vec3(0.0)));
    sampleBRDF.roughness = clamp(sampleBRDF.roughness, 0.045, 1.0);
    sampleBRDF.metallic = 0.0;
    sampleBRDF.ao = clamp(sampleAO, 0.0, 1.0);
    sampleBRDF.fresnel0 = center.fresnel0;
    sampleBRDF.positionWS = sampleGBuffer2.xyz;
    sampleBRDF.viewDirection = normalize(cameraPosition.xyz - sampleBRDF.positionWS);
#ifdef VANS_NO_SSGI
    sampleBRDF.indirectDiffuse = GI_BlendRegionLighting(sampleBRDF.positionWS, GIReceiverNormals(sampleBRDF.geometricNormal, sampleBRDF.normal), 1.0);
#else
    sampleBRDF.indirectDiffuse = texture(ssgi, uv).rgb;
#endif
    sampleBRDF.indirectSpecular = vec4(0.0);

    LightResult sampleLighting;
    CalculateDirectLight(sampleBRDF, SampleScreenSpaceShadow(uv), punctualShadows, sampleLighting);

    float NoV = max(dot(sampleBRDF.normal, sampleBRDF.viewDirection), 0.0);
    vec3 F = fresnelSchlickRoughness(
        NoV, sampleBRDF.fresnel0, sampleBRDF.roughness);
    vec3 ambientDiffuse = sampleBRDF.indirectDiffuse * sampleBRDF.ao *
                          (vec3(1.0) - F) * sampleBRDF.albedo;

    source = sampleLighting.directDiffuse + ambientDiffuse;
    return true;
}

vec3 EvaluateScreenSpaceBurleyDiffusion(
    BRDFData centerBRDF, SubsurfaceParams sss, int materialIndex,
    vec2 centerUV, vec3 localDiffuse,
	sampler2DShadow punctualShadows[PUNCTUAL_SHADOW_ATLAS_COUNT])
{
    float amount = clamp(sss.subsurfaceAmount, 0.0, 1.0);
    vec3 distance = max(sss.scatteringDistance, vec3(5e-5));
    float maxDistance = max(max(distance.r, distance.g), distance.b);
    float viewDepth = max((ViewMatrix * vec4(centerBRDF.positionWS, 1.0)).z * -1.0, 1e-3);
    vec2 uvPerMetre = 0.5 * vec2(abs(ProjectionMatrix[0][0]),
                                 abs(ProjectionMatrix[1][1])) / viewDepth;
    // 核心尖峰外仍有长尾，只有整个支撑范围不足半个像素时才跳过扩散。
    const float burleySupportRadius = 8.0;
    float projectedSupportPixels = burleySupportRadius * maxDistance *
                                   uvPerMetre.y * ScreenParams.y;
    if (amount <= 0.0 || projectedSupportPixels < 0.5)
        return localDiffuse;

    vec3 shape = 1.0 / distance;
    float referenceShape = 1.0 / maxDistance;
    vec3 postScatterAlbedo = sqrt(max(centerBRDF.albedo, vec3(0.0)));
    vec3 fallbackSource = localDiffuse /
                          max(postScatterAlbedo, vec3(1e-3));

    const int sampleCount = 13;
    const float goldenAngle = 2.39996323;
    float rotation = TWO_PI * fract(sin(dot(gl_FragCoord.xy,
        vec2(12.9898, 78.233))) * 43758.5453);
    vec3 accumulated = vec3(0.0);
    vec3 accumulatedWeight = vec3(0.0);

    for (int sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex)
    {
        float u = (float(sampleIndex) + 0.5) / float(sampleCount);
        float radius = SampleBurleyRadius(u, maxDistance);
        float angle = rotation + goldenAngle * float(sampleIndex);
        vec2 direction = vec2(cos(angle), sin(angle));
        vec2 sampleUV = centerUV + direction * radius * uvPerMetre;

        vec3 source;
        float surfaceSeparation;
        if (!all(greaterThanEqual(sampleUV, vec2(0.0))) || !all(lessThanEqual(sampleUV, vec2(1.0))) ||
            !EvaluateSubsurfaceSourceAtUV(sampleUV, materialIndex, centerBRDF, radius,
                punctualShadows, source, surfaceSeparation))
        {
            source = fallbackSource;
            surfaceSeparation = radius;
        }

        vec3 profileWeight = BurleyProfileImportanceWeight(
            radius, surfaceSeparation, shape, referenceShape);
        accumulated += source * profileWeight;
        accumulatedWeight += profileWeight;
    }

    // 分通道归一化，保持均匀辐亮度下的能量。
    vec3 diffused = postScatterAlbedo * accumulated /
                    max(accumulatedWeight, vec3(1e-5));
    return mix(localDiffuse, diffused, amount);
}

#endif
void main()
{
    // Interpolating UVs per quad changes the rounding of screen-space history samples.
    vec2 fragTexCoord = gl_FragCoord.xy / ScreenParams.xy;
    ivec2 pixelCoord = ivec2(gl_FragCoord.xy);
    vec4 normalData = texelFetch(normalInput, pixelCoord, 0);
    vec4 gbufferData0 = texture(gbufferInput0, fragTexCoord);
    vec4 gbufferData1 = texelFetch(gbufferInput1, pixelCoord, 0);
    vec4 gbufferData2 = texture(gbufferInput2, fragTexCoord);

    vec3 normal = DecalSafeNormal(normalData.xyz, vec3(0.0, 1.0, 0.0));
    vec3 color = gbufferData0.xyz;
    float roughness = gbufferData0.w;
    float metallic = SurfaceMetallic(gbufferData1);
    float ao = gbufferData1.y;
    float materialID = gbufferData1.z;
    int matID = DecodeDecalReceiverMaterialID(materialID);
    int staticLeafIndex = matID == MATERIAL_ID_STATIC_LEAF ? VansDecodeStaticLeafIndex(materialID, gbufferData1.w) : -1;
    vec4 staticLeafSubsurface = vec4(0.0);
    if (staticLeafIndex >= 0)
    {
        staticLeafSubsurface = texture(globalPBRTextures[nonuniformEXT(staticLeafIndex * 5 + 4)], gbufferData1.xy);
        metallic = 0.0;
        ao = staticLeafSubsurface.a;
    }
    ApplySurfaceDecals(fragTexCoord, matID, color, normal, roughness, ao);
    vec3 position_world = gbufferData2.xyz;
    float linearDepth = gbufferData2.w;

    // GTAO 与 GBuffer 使用相同内部渲染分辨率，读取同一接收表面的降噪可见度。
    ivec2 gtaoSize = imageSize(gtao);
    ivec2 gtaoCoord = clamp(ivec2(fragTexCoord * vec2(gtaoSize)), ivec2(0), gtaoSize - 1);
    float gtaoValue = imageLoad(gtao, gtaoCoord).r;

    vec3 viewDirection = normalize(cameraPosition.xyz - position_world);

    //材质属性
    BRDFData brdfData;
    brdfData.normal = normal;
    // 宽阴影核使用几何平面，不跟随法线贴图起伏；同一法线也供 GI 复用。
    brdfData.geometricNormal = ComputeDeferredGINormal(position_world, normal);
    brdfData.albedo = color.rgb;
    brdfData.roughness = roughness;
    brdfData.metallic = metallic;
    // 直接使用合并后的 AO 可见度，避免平方额外压暗间接光。
    brdfData.ao = min(ao, gtaoValue);
    brdfData.fresnel0 = vec3(0.04);
	if (matID == MATERIAL_ID_PBR)
		brdfData.fresnel0 = VansPbrDielectricF0(VansDecodePbrSpecular(materialID));
    if (staticLeafIndex >= 0)
    {
        MaterialPayload leafMaterial = materialDataBuffer.materials[staticLeafIndex];
        float green = texture(globalPBRTextures[nonuniformEXT(staticLeafIndex * 5 + 2)], gbufferData1.xy).g;
        brdfData.fresnel0 = VansPbrDielectricF0(VansResolvePbrSpecular(leafMaterial.albedo.w, green));
    }
	if (matID == MATERIAL_ID_PBR && normalData.w >= 0.0)
		brdfData.fresnel0 = mix(brdfData.fresnel0, vec3(0.02), clamp(normalData.w, 0.0, 1.0));
    brdfData.viewDirection = viewDirection;
    brdfData.positionWS = position_world;
    
#ifdef VANS_NO_SSGI
    brdfData.indirectDiffuse = GI_BlendRegionLighting(brdfData.positionWS, GIReceiverNormals(brdfData.geometricNormal, brdfData.normal), 1.0);
#else
    brdfData.indirectDiffuse = texture(ssgi, fragTexCoord).rgb;
#endif
#ifdef VANS_NO_SSR
    brdfData.indirectSpecular = vec4(0.0);
#else
    brdfData.indirectSpecular = SSRReflection(imageLoad(ssr,ivec2(fragTexCoord * ScreenParams.xy)));
#endif
    
    bool thin = IsThinSurface(matID, normalData.w);
#ifdef THIN_SURFACE
    if (!thin) discard;
#else
    if (thin) discard;
#endif
    //计算光照
    LightResult lightResult;
    lightResult.directDiffuse = vec3(0);
    lightResult.directSpecular = vec3(0);
    lightResult.ambientDiffuse = vec3(0);
    lightResult.ambientSpecular = vec3(0);

    float sssShadow = SampleScreenSpaceShadow(fragTexCoord);
    bool tree = matID == MATERIAL_ID_TREE || matID == MATERIAL_ID_STATIC_LEAF;
    // 树干与叶片都取场景阴影和本树离线可见度的较小值。
#ifndef VANS_NO_VEGETATION
    if (tree)
        sssShadow = min(sssShadow, texelFetch(treeLocalVisibilityInput, ivec2(gl_FragCoord.xy), 0).r);
#endif
    float smokeSun = SmokeSunVisibility(position_world);
    float geometryShadow = sssShadow;
    sssShadow *= smokeSun;
    float leafTranslucency = clamp(normalData.w, 0.0, 1.0);

#ifdef THIN_SURFACE
#ifndef VANS_NO_CLOTH_LIGHTING
    if (matID == MATERIAL_ID_CLOTH)
    {
        ClothMaterialPayload cloth = GetClothMaterialPayload(int(round(gbufferData1.w)));
        cloth.sheenColorWeight.a = clamp(gbufferData1.x, 0.0, 1.0);
        vec3 backIrradiance = vec3(0.0);
        if (Max3Cloth(cloth.transmittanceRoughness.rgb) > 0.0)
            backIrradiance = GI_BlendRegionLighting(position_world, GIReceiverNormals(-normal, -normal), 0.0);
        brdfData.ao = clamp(brdfData.ao, 0.0, 1.0);
        vec3 clothTangent;
        vec3 clothBitangent;
        DecodeClothTangentFrame(DecalSafeNormal(normalData.xyz, vec3(0.0, 1.0, 0.0)),
            normalData.w, normal, clothTangent, clothBitangent);
        CalculateDirectLight_Cloth(brdfData, cloth, clothTangent,
                                   punctualShadowMap, sssShadow, lightResult);
        AmbientBRDF_Cloth(brdfData, cloth, clothTangent, viewDirection, backIrradiance,
                          lightResult.ambientDiffuse, lightResult.ambientSpecular);
    }
    else
#endif
#ifndef VANS_NO_FOLIAGE_TRANSMISSION
#ifndef VANS_NO_VEGETATION
    if (matID == MATERIAL_ID_GRASS)
    {
        vec3 backIrradiance = GI_BlendRegionLighting(position_world, GIReceiverNormals(-normal, -normal), 0.0);
        float transmission = clamp(normalData.w, 0.0, 1.0);
        brdfData.metallic = 0.0;
        brdfData.fresnel0 = vec3(0.04);
        float backAO = clamp(min(ao, imageLoad(gtao, gtaoCoord).g), 0.0, 1.0);
        vec3 L = normalize(uDirectionLight.direction.xyz);
        // 高度控制采样间距与覆盖范围。没有深度命中时保留全部阳光。
        float heightVisibility = texelFetch(treeLocalVisibilityInput, pixelCoord, 0).r;
        float nearFocus = 1.0 - smoothstep(0.74, 0.94, heightVisibility);
        float sunShadow = smokeSun * min(geometryShadow, GrassContactShadow(brdfData.positionWS, L,
            uSSS.directionalRayParams.x, uSSS.directionalRayParams, uSSS.fadeParams.z, nearFocus, true));
        vec4 grassEnergy = GrassIntegratedEnergy(
            max(dot(brdfData.normal, brdfData.viewDirection), 0.0), brdfData.roughness);
        CalculateDirectLight_Grass(brdfData, transmission, grassEnergy, L, sunShadow,
            punctualShadowMap, lightResult);
        AmbientBRDF_Grass(brdfData, backIrradiance, transmission, backAO, grassEnergy,
            clamp(gbufferData1.w, 0.0, 2.0), lightResult);
    }
    else
#endif
    {
        int treeMaterialIndex = staticLeafIndex >= 0 ? staticLeafIndex : int(round(gbufferData1.w));
        // 薄叶双面透射仅影响当前像素，不写入探针 SH。
        brdfData.ao = clamp(min(ao, gtaoValue), 0.0, 1.0);
        TreeLeafMaterialPayload leafPayload = GetTreeLeafMaterialPayload(treeMaterialIndex);
        vec3 leafTint = max(leafPayload.subsurfaceColorAndStrength.rgb, vec3(0.0));
        vec4 leafScattering = leafPayload.scattering;

        // 反射、透射共用朝向观察者的法线。GBuffer 已包含叶片透射遮罩和材质强度。
        brdfData.normal = dot(normal, viewDirection) < 0.0 ? -normal : normal;
        brdfData.metallic = 0.0;
        brdfData.fresnel0 = vec3(0.04);
        VegetationParams veg;
        vec3 transmission = leafTint * leafTranslucency;
        // 将原来的 1:T 相对权重按通道归一化，保留薄叶透射色和独立的介电高光。
        veg.reflectionWeight = 1.0 / (1.0 + transmission);
        veg.transmissionColor = brdfData.albedo * (1.0 - veg.reflectionWeight) * (1.0 - brdfData.fresnel0);
        if (staticLeafIndex >= 0)
        {
            // 静态薄叶的独立透光纹理保留原有材质权重。
            veg.reflectionWeight = vec3(1.0);
            veg.transmissionColor = staticLeafSubsurface.rgb * transmission;
        }
        veg.wrap = clamp(leafScattering.x, 0.0, 0.9);
        float scatterRoughness = max(leafScattering.y, 0.05);
        veg.scatterAlpha2 = scatterRoughness * scatterRoughness;
        veg.specularScale = max(leafScattering.z, 0.0);

        CalculateDirectLight_Vegetation(brdfData, veg, punctualShadowMap, sssShadow, lightResult);
        AmbientBRDF(brdfData, viewDirection, lightResult.ambientDiffuse, lightResult.ambientSpecular);
        lightResult.ambientSpecular *= 0.35 * veg.specularScale;
    }
#else
    {
        brdfData.metallic = 0.0;
        CalculateDirectLight(brdfData, sssShadow, punctualShadowMap, lightResult);
        AmbientBRDF(brdfData, viewDirection, lightResult.ambientDiffuse, lightResult.ambientSpecular);
    }
#endif
#else
#ifndef VANS_NO_SKIN_LIGHTING
    if (matID == MATERIAL_ID_SKIN)
    {
        float curvature = normalData.w;
        SkinMaterialParams skin = DecodeSkinMaterialParams(int(round(gbufferData1.w)));
        skin.scatterMask = clamp(gbufferData1.x, 0.0, 1.0);
        skin.cavity = clamp(gbufferData1.y, 0.0, 1.0);
        skin.authoredThinness = UnpackSkinThinnessFromMaterialID(
            materialID,
            float(MATERIAL_ID_SKIN));
        brdfData.fresnel0 = ComputeSkinF0(brdfData.albedo, skin.ior);
        brdfData.metallic = 0.0;
        brdfData.roughness = clamp(brdfData.roughness, 0.045, 1.0);
		CalculateDirectLight_Skin(brdfData, curvature, skin,
			punctualShadowMap, sssShadow, lightResult);
        AmbientBRDF_Skin(brdfData, skin, viewDirection, lightResult.ambientDiffuse, lightResult.ambientSpecular);

#ifndef VANS_SHIPPING
        vec3 skinDebugColor = vec3(0.0);
        if (!ReflectionProbeIsIsolatedDebugView() && deferredProbeDebug.x <= 0.5 && TrySkinDebugView(brdfData, skin, curvature, lightResult, skinDebugColor))
        {
#ifndef VANS_NO_SSGI
            outDiffuseExitantRadiance = vec4(
                max(lightResult.directDiffuse + lightResult.ambientDiffuse, vec3(0.0)), 1.0);
#endif
            outColor = vec4(skinDebugColor, 1.0);
            return;
        }
#endif
    }
    else
#endif
    if (matID == MATERIAL_ID_EMISSIVE)
    {
        float emissiveIntensity = roughness; // 发光材质用 GBuffer0.w 保存强度。
        lightResult.directDiffuse = color.rgb * emissiveIntensity;
    }
    else
    {
        // 树干、普通 PBR 和不透明次表面材质共用一次光照求值，避免内联三份灯光遍历。
#ifndef VANS_NO_SUBSURFACE
        bool subsurface = matID == MATERIAL_ID_SUBSURFACE;
        int materialIndex = 0;
        SubsurfaceParams sss;
        if (subsurface)
        {
            materialIndex = int(round(gbufferData1.w));
            MaterialPayload mat = materialDataBuffer.materials[materialIndex];
            // 材质以毫米计，光照以米计。
            sss.scatteringDistance = max(mat.albedo.rgb, vec3(0.005)) *
                                     max(mat.roughness, 0.01) * 0.001;
            sss.thickness = max(normalData.w, 0.0) * 0.001;
            sss.subsurfaceAmount = clamp(gbufferData1.x, 0.0, 1.0);

            // 次表面材质是电介质，GBuffer1.x 存放散射遮罩。
            brdfData.metallic = 0.0;
            float ior = clamp(mat.padding, 1.0, 2.5);
            brdfData.fresnel0 = vec3(DielectricF0FromIOR(ior));
        }
#endif
        CalculateDirectLight(brdfData, sssShadow, punctualShadowMap, lightResult);
        AmbientBRDF(brdfData, viewDirection, lightResult.ambientDiffuse, lightResult.ambientSpecular);
#ifndef VANS_NO_SUBSURFACE

        if (subsurface)
        {
            vec3 localDiffuse = lightResult.directDiffuse + lightResult.ambientDiffuse;
            vec3 diffused = EvaluateScreenSpaceBurleyDiffusion(
                brdfData, sss, materialIndex, fragTexCoord, localDiffuse, punctualShadowMap);

            vec3 transmission = vec3(0.0);
            CalculateDirectTransmission_Subsurface(
                brdfData, sss, punctualShadowMap, sssShadow, transmission);

            lightResult.directDiffuse = diffused + transmission;
            lightResult.ambientDiffuse = vec3(0.0);
        }
#endif
    }

#endif
#ifndef VANS_NO_SSGI
    // SSGI 历史只保留直接与间接漫反射，显示诊断不得覆盖此附件。
    outDiffuseExitantRadiance = vec4(
        max(lightResult.directDiffuse + lightResult.ambientDiffuse, vec3(0.0)), 1.0);
#endif

    outColor.rgb = lightResult.directDiffuse + lightResult.directSpecular;
    outColor.rgb += lightResult.ambientDiffuse + lightResult.ambientSpecular;
#ifndef VANS_SHIPPING
#ifndef VANS_NO_LOCAL_REFLECTION_PROBE
    bool isolated = ReflectionProbeIsIsolatedDebugView();
    if (isolated && (linearDepth <= 0.0 || reflectionProbeDebugView >= 12u))
    {
        if (linearDepth <= 0.0)
            outColor = vec4(0.0, 0.0, 0.0, 1.0);
        else
        {
            vec3 contribution = reflectionProbeDebugView == 12u ? lightResult.ambientSpecular
                : (reflectionProbeDebugView == 13u ? lightResult.ambientDiffuse
                    : lightResult.directDiffuse + lightResult.directSpecular);
            outColor = vec4(max(contribution, vec3(0.0)) * reflectionProbeLightingParams.w, 1.0);
        }
        return;
    }
#else
    const bool isolated = false;
#endif

    if (!isolated && AmbientSkyCacheDebugMode() != 0u)
	{
		vec3 debugReflection = reflect(-viewDirection, normal);
		AmbientSkyTransmittanceSample skyVisibility = SampleAmbientSkyTransmittance(position_world, debugReflection, roughness);
		if (AmbientSkyCacheDebugMode() == 1u)
			outColor = vec4(vec3(skyVisibility.visibility), 1.0);
		else if (AmbientSkyCacheDebugMode() == 2u)
			outColor = vec4(vec3(skyVisibility.confidence), 1.0);
		else
			outColor = vec4(vec3(1.0 - skyVisibility.visibility), 1.0);
		return;
	}
#ifndef VANS_NO_LOCAL_REFLECTION_PROBE
    if (reflectionProbeDebugView != 0u)
    {
        vec3 probeNormal = normal;
        float probeRoughness = roughness;
        if (isolated)
        {
            ivec2 pixel = ivec2(fragTexCoord * vec2(textureSize(gbufferInput2, 0)));
            probeNormal = ReflectionProbeDebugSurfaceNormal(gbufferInput2, pixel, viewDirection);
            probeRoughness = clamp(reflectionProbeLightingParams.z, 0.0, 1.0);
        }
        vec3 reflectionDir = reflect(-viewDirection, probeNormal);
        ReflectionProbeSample debugProbe = SampleReflectionProbes(position_world, probeNormal, reflectionDir, probeRoughness);
        if (isolated)
        {
            vec3 sky = vec3(0.0);
            if (reflectionProbeDebugView == 9u || reflectionProbeDebugView == 10u)
                sky = SampleSkySpecularCube(PreConvSpecularEnvironment, reflectionDir, GetMipLevelFromRoughness(probeRoughness));
            outColor = vec4(ReflectionProbeDebugRadiance(debugProbe, sky, reflectionProbeDebugView, reflectionProbeLightingParams.w), 1.0);
        }
        else if (reflectionProbeDebugView == 1u)
        {
            float id = float(max(debugProbe.topIndex, 0));
            vec3 idColor = 0.5 + 0.5 * cos(vec3(0.0, 2.0, 4.0) + id * 2.3999632);
            outColor = vec4(idColor * clamp(debugProbe.topWeight, 0.0, 1.0), 1.0);
        }
        else if (reflectionProbeDebugView == 2u) outColor = vec4(debugProbe.specular, 1.0);
        else if (reflectionProbeDebugView == 3u) outColor = vec4(vec3(brdfData.indirectSpecular.a), 1.0);
        else if (reflectionProbeDebugView == 4u)
        {
            uint region = debugProbe.topIndex >= 0 ? reflectionProbes[debugProbe.topIndex].regionAndFlags.x : 0xffffffffu;
            vec3 regionColor = fract(vec3(0.1031, 0.11369, 0.13787) * float(region + 1u));
            outColor = vec4(regionColor, 1.0);
        }
        else if (reflectionProbeDebugView == 5u) outColor = vec4(abs(debugProbe.parallaxDelta), 1.0);
        else if (reflectionProbeDebugView == 6u)
        {
            vec3 sky = SampleSkySpecularCube(PreConvSpecularEnvironment, reflectionDir, GetMipLevelFromRoughness(roughness));
            outColor = vec4(mix(sky, debugProbe.specular, debugProbe.coverage), 1.0);
        }
        else if (reflectionProbeDebugView == 7u) outColor = vec4(brdfData.indirectSpecular.rgb, 1.0);
        return;
    }
#endif
#endif
	// 此阶段必须保持无介质的表面辐亮度；大气、指数高度雾和局部体积雾
	// 只在 Atmosphere Composite 中按区间传输方程合成一次。
    outColor.a = 1;
}
