// Use the existing ground response and procedural puddle field in ray-hit space.
// The weather descriptors are optional copies of the current global frame.
struct PTWeatherFrame
{
    float4 state, motion, precipitation, surface, puddleField0, puddleField1, groundResponse;
};
[[vk::binding(20,0)]] ConstantBuffer<PTWeatherFrame> surfaceWeatherFrame;
[[vk::combinedImageSampler]] [[vk::binding(21,0)]] SamplerState rippleSampler;
struct PTTangentFrame
{
    float3 t, b, n;
    float3 operator*(float3 v) { return t*v.x+b*v.y+n*v.z; }
};
typedef int2 ivec2;
typedef uint2 uvec2;
#define WEATHER_FRAME_DATA_GLSL
#define layout(s,b) [[vk::combinedImageSampler]] [[vk::binding(21,0)]]
#define sampler2D Texture2D<float4>
#define texture(t,uv) t.SampleLevel(rippleSampler,uv,0)
#define mat3 PTTangentFrame
#define mix lerp
#define fract frac
#define const static const
#include "../Weather/SurfaceWeather.glsl"
#undef const
#undef fract
#undef mix
#undef mat3
#undef texture
#undef sampler2D
#undef layout
#undef WEATHER_FRAME_DATA_GLSL
