#ifndef VANS_PATH_TRACING_DATA
#define VANS_PATH_TRACING_DATA
#define PT_TEXTURE_SHIFT 12u
#define PT_GLASS 1u
#define PT_ALPHA 2u
#define PT_NORMAL 4u
#define PT_UNLIT 8u
#define PT_CLOTH 16u
#define PT_TREE 32u
#define PT_LEAF 64u
#define PT_GRASS 128u
#define PT_SIMPLE_COLOR 256u
#define PT_SKIN 512u
#define PT_SUBSURFACE 1024u
#define PT_HAIR 2048u
#define PT_DECAL_BINS 16
#define PT_SKY_WIDTH 64u
#define PT_SKY_HEIGHT 32u
#define PT_SKY_CELLS (PT_SKY_WIDTH * PT_SKY_HEIGHT)
#ifdef __cplusplus
#define PT_VEC4 glm::vec4
#define PT_UVEC4 glm::uvec4
#define PT_MAT4 glm::mat4
namespace VansGraphics {
#define PT_ALIGN alignas(16)
#else
#define PT_VEC4 float4
#define PT_UVEC4 uint4
#define PT_MAT4 float4x4
#define PT_ALIGN
#endif
struct PT_ALIGN PTInstanceGPU
{
    PT_MAT4 objectToWorld;
    PT_UVEC4 geometry; // mesh, material | PBR receiver << 16, texture base << PT_TEXTURE_SHIFT | flags, emitter + 1. Grass packs normal/transmission in y and AO/indirect in w.
    PT_MAT4 toPrevious; // Affine xyz. Last element: 1 world-to-previous, -1 previous local-to-world, 0 invalid.
};
struct PT_ALIGN PTDecalGPU
{
    PT_VEC4 rows[3]; // world to projector
    PT_VEC4 normal, tangent; // w = minimum dot, required receiver
    PT_UVEC4 binding; // custom material, texture base
};
struct PT_ALIGN PTDecalPage
{
    PT_VEC4 origin, scale;
    PT_UVEC4 mask[PT_DECAL_BINS]; // Per-axis intervals, one bit per layer in draw order.
    PTDecalGPU layers[32];
};
struct PT_ALIGN PTLightGPU
{
    PT_VEC4 positionType; // 0 directional，1 point，2 spot，3 rect。
    PT_VEC4 radianceRange;
    PT_VEC4 directionOuter; // w = spot outer cosine or rect emission layer + 1.
    PT_VEC4 rightWidth;
    PT_VEC4 upHeight;
    PT_VEC4 parameters; // spot inner cosine or rect LOD bias, rect two sided, cookie slot + 1, IES layer + 1.
};
#define PT_MAX_MEDIA 65
#ifndef __cplusplus
struct PTFogVolume // VansWorldFogVolume, 144 bytes
{
    float4x4 worldToLocal;
    float4 medium; // extinction, g, cloud shadow requested, height layer
    float4 shape;  // box size and edge fade, or ground, falloff, start, near fade
    float4 albedo, emission;
    float4 lighting; // direct, sky, distance fade start/end or maximum distance/far fade
};
#endif
struct PT_ALIGN PTFrameGPU
{
    PT_MAT4 inverseViewProjection;
    PT_VEC4 camera;
    PT_UVEC4 extent; // width、height、instanceCount、analyticLightCount。
    PT_UVEC4 sampling; // spp、已接收样本数、seed、实时局部灯起始索引。
    PT_UVEC4 sequence; // sample ordinal low/high, glass present, projected decal page count
    PT_UVEC4 path; // maxBounces、RR start、分布大小（含天空）、天空起始。
    PT_VEC4 sky; // radiance scale, fog volume count, fog history limit, moving geometry
    PT_UVEC4 terrain; // heightmap dimensions, tiles per row, active layers
    PT_VEC4 ground; // size in metres, material AO floor
    PT_VEC4 tiling[2];
#ifndef __cplusplus
    PTFogVolume fog[PT_MAX_MEDIA]; // Only the active prefix is uploaded.
#endif
};
#ifdef __cplusplus
static_assert(sizeof(PTDecalGPU) == 96 && sizeof(PTDecalPage) == 32 + PT_DECAL_BINS * 16 + 32 * 96);
static_assert(sizeof(PTInstanceGPU) == 144 && sizeof(PTLightGPU) == 96 && sizeof(PTFrameGPU) == 224);
}
#endif
#undef PT_ALIGN
#undef PT_VEC4
#undef PT_UVEC4
#undef PT_MAT4
#endif
