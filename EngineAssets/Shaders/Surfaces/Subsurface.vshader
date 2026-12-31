#pragma forest surface Subsurface
#pragma forest texture2D BaseMap color default(white) semantic(basecolor)
#pragma forest texture2D NormalMap normalTS default(flatNormal) semantic(normal)
#pragma forest texture2D RoughnessMap linear default(white) semantic(roughness)
#pragma forest texture2D ThicknessMap linear default(white) semantic(thickness)
#pragma forest float scatteringDistance 12
#pragma forest float thickness 5
#pragma forest float subsurfaceAmount 1 range(0,1)
#pragma forest float ior 1.4
#pragma forest color3 subsurfaceColor 1 0.35 0.2

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    s.roughness = max(s.roughness, 0.045);
}
