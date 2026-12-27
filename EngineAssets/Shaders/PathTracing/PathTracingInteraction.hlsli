// Mirrors TerrainInteractionParamsGPU and borrows the terrain's per-frame descriptors.
struct PTInteractionParameters
{
    float4 worldRect;
    uint4 channels;
    float4 response, heightWeights, heightFade;
};
[[vk::binding(28,0)]] ConstantBuffer<PTInteractionParameters> terrainInteraction;
#define PT_INTERACTION_IMAGE(name,slot) \
    [[vk::combinedImageSampler]] [[vk::binding(slot,0)]] Texture2D<float4> name; \
    [[vk::combinedImageSampler]] [[vk::binding(slot,0)]] SamplerState name##Sampler;
PT_INTERACTION_IMAGE(terrainInteractionAlbedo,29)
PT_INTERACTION_IMAGE(terrainInteractionNormal,30)
PT_INTERACTION_IMAGE(terrainInteractionHeight,31)
#undef PT_INTERACTION_IMAGE

#define vec4 float4
#define lessThan(a,b) ((a)<(b))
#define greaterThanEqual(a,b) ((a)>=(b))
#define cameraPosition frame.camera
#define textureLod(t,uv,m) t.SampleLevel(t##Sampler,uv,m)
#define mix lerp
#include "../Terrain/TerrainInteraction.glsl"
#include "../Terrain/TerrainInteractionSurface.glsl"
#undef mix
#undef textureLod
#undef cameraPosition
#undef greaterThanEqual
#undef lessThan
#undef vec4

float2 PTInteractionSize()
{
    uint width,height;
    terrainInteractionHeight.GetDimensions(width,height);
    return float2(width,height);
}

// The local height grid is usually much finer than the terrain. Keep the two
// grids independent so a narrow track can occlude a shadow or a reflection.
float4 PTInteractionCell(int2 cell, float2 size, out float2 low, out float2 span)
{
    low = max(float2(cell),0.5);
    float2 high = min(float2(cell)+1.0,size+0.5);
    span = high-low;
    float2 scale = terrainInteraction.worldRect.zw / size;
    float2 a = terrainInteraction.worldRect.xy + (low-0.5)*scale;
    float2 b = terrainInteraction.worldRect.xy + (high-0.5)*scale;
    // With no edge fade the terminal half-cells extend the last texel to the window edge.
    if (terrainInteraction.response.w == 0.0)
    {
        a = terrainInteraction.worldRect.xy + (max(low,1.0)-0.5)*scale;
        b = terrainInteraction.worldRect.xy + (min(high,size)-0.5)*scale;
    }
    float h = TerrainInteractionHeightOffset(a);
    float x = TerrainInteractionHeightOffset(float2(b.x,a.y));
    float z = TerrainInteractionHeightOffset(float2(a.x,b.y));
    float xz = TerrainInteractionHeightOffset(b);
    return float4(h,x-h,z-h,(xz-z)-(x-h));
}
