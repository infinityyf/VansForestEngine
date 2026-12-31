#pragma forest kernel Filter main
layout(local_size_x=8, local_size_y=8) in;
uniform sampler2D Source;
layout(rgba32f) uniform readonly image2D RawSource;
layout(rgba32f) uniform writeonly image2D Target;
void main()
{
    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(xy,imageSize(Target)))) return;
    vec4 sampled = texelFetch(Source, xy, 0);
    vec4 raw = imageLoad(RawSource, xy);
    imageStore(Target, xy, all(equal(sampled, raw)) ? sampled : vec4(-1.0));
}
