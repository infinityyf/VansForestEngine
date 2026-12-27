#include "../Lights/LightCapacity.h"
// Read the same published cookie descriptors and projection as surface and GI shading.
struct LightCookieData { float4x4 worldToLight; float4 scaleOffset, projection, options; };
[[vk::binding(24,0)]] Texture2D<float4> lightCookieTextures[LIGHT_COOKIE_COUNT];
[[vk::binding(25,0)]] SamplerState cookieSamplers[LIGHT_COOKIE_COUNT];
[[vk::binding(39,1)]] StructuredBuffer<LightCookieData> lightCookies;
float2 PTCookieSize(Texture2D<float4> tex)
{
    uint w,h;
    tex.GetDimensions(w,h);
    return float2(w,h);
}
float2 PTCookiePair(float x, float y) { return float2(x,y); }
float2 PTCookiePair(float2 xy) { return xy; }
#define vec2(...) PTCookiePair(__VA_ARGS__)
#define vec4 float4
#define nonuniformEXT NonUniformResourceIndex
#define textureSize(t,l) PTCookieSize(t)
#define textureLod(t,uv,l) t.SampleLevel(cookieSamplers[NonUniformResourceIndex(slot)],uv,l)
#define atan atan2
#define fract frac
#define lessThan(a,b) ((a)<(b))
#define greaterThan(a,b) ((a)>(b))
#define mix lerp
#include "../Lights/LightCookie.glsl"
#undef mix
#undef greaterThan
#undef lessThan
#undef fract
#undef atan
#undef textureLod
#undef textureSize
#undef nonuniformEXT
#undef vec4
#undef vec2

[[vk::combinedImageSampler]] [[vk::binding(26,0)]] SamplerState iesSampler;
float3 PTIESDirection(float x) { return x; }
float3 PTIESDirection(float x,float y,float z) { return float3(x,y,z); }
#define layout(s,b) [[vk::combinedImageSampler]] [[vk::binding(26,0)]]
#define sampler2DArray Texture2DArray<float>
#define vec3(...) PTIESDirection(__VA_ARGS__)
#define INV_TWO_PI (0.5/PT_PI)
#define atan atan2
#define texture(t,uv) t.SampleLevel(iesSampler,uv,0)
#include "../Lights/IESProfile.glsl"
#undef texture
#undef atan
#undef INV_TWO_PI
#undef vec3
#undef sampler2DArray
#undef layout
