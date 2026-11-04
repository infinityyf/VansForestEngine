#ifndef VANS_CLOUD_PARAMETERS_GLSL
#define VANS_CLOUD_PARAMETERS_GLSL

// 云视图、阴影与水面天空捕获共用同一 256 B 参数布局。
layout(set = 1, binding = 2) uniform CloudParamsUBO
{
    float planetBottomRadius; // 唯一来源为 Environment.Planet.bottomRadiusMeters
    float cloudMinHeight; // 云底高度，相对海平面（米）
    float cloudMaxHeight; // 云顶高度，相对海平面（米）
    float density;        // 云基础密度系数
    float coverage;       // 云覆盖度 [0, 1]
    float sunBrightness;  // 太阳光强度倍率
    float atmosphereShadowStrength;
    float mainTileMeters;
    float detailTileMeters;
    float mainHeightScale;
    float detailHeightScale;
    float thresholdLowCoverage;
    float thresholdHighCoverage;
    float densityRemapLow;
    float densityRemapHigh;
    float mainErosionStrength;
    float detailErosionStrength;
    float edgeErosionStrength;
    float verticalShapePower;
    float detailErosionLow;
    float detailErosionHigh;
    float detailEdgeStrength;
    float _opticalPadding;
    float sigmaTRef;
    float viewAbsorption;
    float lightAbsorption;
    float singleScatteringAlbedo;
    float forwardEccentricity;
    float backwardEccentricity;
    float msAttenuation;
    float msContribution;
    float msEccentricity;
    float scatteringTintR;
    float scatteringTintG;
    float scatteringTintB;
    float scatterSourceODScale;
    float scatterSourceCurvePow;
    float aoUpwardScale;
    float ambientBottomStrength;
    float ambientTopStrength;
    float ambientDuskWarmth;
    float boundaryConfidence;
    float boundaryWrap;
    float phiFwdIntensity;
    float phiFwdDepthPow;
    float phiFwdDepthBias;
    float phiFwdMSBuildScale;
    float phiFwdCompress;
    float phiFwdMaxDistance;
    float phiFwdConeRatio;
    float phiFwdMinStep;
    float lightStepCount;
    float boundaryGradientStep;
    float boundaryGradientStrength;
    float shadingDebugMode;
    float _cloudPadding;
    vec4 shadowClipmapParameters;
	vec4 shadowRayMarchParameters;
} uCloud;

#endif
