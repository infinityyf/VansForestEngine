#pragma forest surface SimpleColor
#pragma forest texture2D Diffuse color default(white) semantic(diffuse)
#pragma forest texture2D OpacityMap mask default(none) semantic(opacity)
#pragma forest texture2D NormalMap normalTS default(flatNormal) semantic(normal)

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    vec4 texel = SampleDiffuse(i.uv);
    s.baseColor = texel.rgb;
    s.opacity *= texel.a;
}
