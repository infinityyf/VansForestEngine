#pragma forest surface Hair
#pragma forest texture2D BaseMap color default(white) semantic(basecolor)
#pragma forest texture2D NormalMap normalTS default(flatNormal) semantic(normal)
#pragma forest texture2D RoughnessMap linear default(white) semantic(roughness)
#pragma forest texture2D AoMap linear default(white) semantic(ao)
#pragma forest texture2D AlphaMap mask default(required) semantic(alpha)
#pragma forest texture2D FlowMap flow default(none) semantic(flow)
#pragma forest float longitudinalRoughness 0.3
#pragma forest float azimuthalRoughness 0.3
#pragma forest float cuticleTiltDegrees 2
#pragma forest float normalScale 1 semantic(normalScale)
#pragma forest float aoStrength 1 range(0,1)
#pragma forest float coverageCutoff 0
#pragma forest float coverageScale 1
#pragma forest float flowStrength 0
#pragma forest bool castShadows true

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    s.roughness = clamp(s.roughness * longitudinalRoughness, 0.035, 1.0);
}
