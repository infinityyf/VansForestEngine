#pragma forest kernel Wave main
layout(local_size_x=8, local_size_y=8) in;
layout(std140) uniform Params { float Strength; float Time; } p;
layout(rgba32f) uniform writeonly image2D OutNormal;
layout(std430) writeonly buffer Result { float values[]; } outputBuffer;
void main()
{
    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(xy,imageSize(OutNormal)))) return;
    imageStore(OutNormal, xy, vec4(p.Strength, p.Time, xy));
    if (xy.y == 0) outputBuffer.values[xy.x] = p.Strength + float(xy.x);
}
