#pragma forest surface Decal
#pragma forest texture2D BaseMap color default(white) semantic(basecolor)
#pragma forest texture2D NormalMap normalCoverage default(flatNormal) semantic(normal)
#pragma forest texture2D RoughnessMap linear default(white) semantic(roughness)
#pragma forest texture2D CoverageMap mask default(white) semantic(coverage)
#pragma forest texture2D NoiseMap linear default(none) semantic(noise)
#pragma forest color3 albedo 1 1 1 semantic(albedo)
#pragma forest float opacity 1 range(0,1)
#pragma forest float roughness 0.5 range(0,1) semantic(roughness)
#pragma forest float colorWeight 1 range(0,1)
#pragma forest float normalWeight 1 range(0,1)
#pragma forest float roughnessWeight 1 range(0,1)
#pragma forest int sortPriority 0 range(-32768,32767)
#pragma forest float swapSplineUV 0 range(0,1)
#pragma forest float splineCoverageAsAO 0 range(0,1)
#pragma forest float splineCrossScale 1 range(0.01,16)
#pragma forest float splineCrossOffset 0 range(-16,16)
#pragma forest float splineSideFadeFraction 0 range(0,0.5)
#pragma forest float splineEndFadeMeters 0 range(0,1000)
#pragma forest float splineEdgeNoiseStrength 0 range(0,1)
#pragma forest float splineEdgeNoiseScale 1 range(0.01,100)

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    s.baseColor = clamp(s.baseColor, 0.0, 1.0);
}
