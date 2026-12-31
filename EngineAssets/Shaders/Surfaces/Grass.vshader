#pragma forest surface Grass
#pragma forest texture2D BaseMap color default(white) semantic(basecolor)
#pragma forest texture2D NormalMap normalTS default(flatNormal) semantic(normal)
#pragma forest texture2D RoughnessMap linear default(white) semantic(roughness)
#pragma forest texture2D AoMap linear default(white) semantic(ao)
#pragma forest texture2D TranslucencyMap linear default(white) semantic(translucency)
#pragma forest float aoStrength 1 range(0,1)
#pragma forest float normalStrength 1 range(0,2)
#pragma forest float transmissionStrength 0.5 range(0,1)
#pragma forest float indirectDiffuseStrength 1 range(0,2)
#pragma forest float rootAoStrength 0 range(0,1)
#pragma forest float rootAoFalloff 1 range(0.1,8)

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    s.roughness = clamp(s.roughness, 0.045, 1.0);
}
