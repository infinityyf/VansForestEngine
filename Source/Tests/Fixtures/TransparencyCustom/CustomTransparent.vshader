#pragma forest surface SimpleColor
#pragma forest color3 tint 0.3 0.7 0.9
#pragma forest float opacity 0.45 range(0,1)

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    s.baseColor = tint;
    s.opacity = opacity;
}
