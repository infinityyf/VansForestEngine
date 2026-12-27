#ifndef VANS_PT_DI_DATA
#define VANS_PT_DI_DATA
#include "../Lights/LightCapacity.h"
#ifdef __cplusplus
namespace VansGraphics {
#define DI_MATRIX glm::mat4
#define DI_VEC4 glm::vec4
#define DI_VEC3 glm::vec3
#define DI_U4 glm::uvec4
#define DI_I2 glm::ivec2
#define DI_UINT std::uint32_t
#else
#define DI_MATRIX float4x4
#define DI_VEC4 float4
#define DI_VEC3 float3
#define DI_U4 uint4
#define DI_I2 int2
#define DI_UINT uint
#endif

// Shared dispatch contract for the realtime 8x8 compute program.
#define PT_VOLUME_LIGHT_PASS 5u
#define PT_VOLUME_SCAN_PASS 6u
#define PT_RESUME_PASS 7u
#define PT_BRANCH_PASS 8u
#define PT_BRANCH_WIDTH 4u
#define PT_VOLUME_CLEAR_PASS 9u
#define PT_VOLUME_FRONT_PASS 10u
#define PT_VOLUME_BOUNDS_PASS 11u
// 每个首命中记录使用 13 个 uint2，另有每列一个 uint2 的深度上限。
#define PT_FRONT_WORDS 13u
#ifdef __cplusplus
// 两个入口共用该布局。禁止回退到按旧步长读写的着色器缓存。
inline constexpr char PTFrontProgramSuffix[] = "_Front13";
#endif

// XYZ starts at byte 4. Each bin has a counter, including the overflow bin.
#define PT_QUEUE_BINS 16u
#define PT_QUEUE_HEADER_BYTES 96u
#define PT_QUEUE_PACKET_BYTES 80u
#define PT_QUEUE_GROUP_WIDTH 64u
#define PT_QUEUE_QUOTA(pixels) (((pixels) + PT_QUEUE_BINS - 1u) / PT_QUEUE_BINS)
#define PT_QUEUE_INDEX_COUNT(pixels) ((pixels) + PT_QUEUE_BINS * PT_QUEUE_QUOTA(pixels))
#define PT_QUEUE_GROUPS(pixels) (((pixels) + PT_QUEUE_GROUP_WIDTH - 1u) / PT_QUEUE_GROUP_WIDTH + PT_QUEUE_BINS)

struct PTDIFrame
{
    DI_MATRIX previousVP;
    DI_VEC4 previousCamera; // xyz: eye, w: lighting and geometry unchanged for PT replay
    DI_U4 counts; // fresh local draws, spatial neighbors, history limit (0 resets), previous analytic count
    DI_VEC4 thresholds; // relative depth, normal cosine, spatial radius in pixels, sky draws
    DI_MATRIX currentVP;
    DI_VEC4 forward; // camera forward, w: RELAX enabled
    DI_VEC4 cameraSample; // xy: primary subpixel location, z: temporal reconstruction enabled, w: RR guides
    DI_U4 diagnostics; // x: lighting views bound, y: previous lights follow current table, z: camera visibility or continuation mode, w: camera volume history limit
    DI_VEC4 changedMin, changedMax; // previous and current analytic light influence bounds
    DI_UINT volumeTile; // 非零时按视锥列构建实时相机散射。
    float volumeReach;
    DI_I2 remap[LIGHT_COOKIE_COUNT]; // current -> previous, previous -> current
};

struct PTDIPixel
{
    DI_VEC3 position;
    DI_UINT tag; // low 24 bits: instance. High 8: temporal M, zero for a non-DI pixel.
    DI_U4 surface; // shading and face normals, RGB10 + thin flag, roughness/metallic (leaf mask if thin)/specular
    DI_U4 reservoir; // light, sample seed, W, target
};

#ifdef __cplusplus
static_assert(sizeof(PTDIPixel)==48 && offsetof(PTDIFrame,remap)==264 && sizeof(PTDIFrame)%16==0);
}
#endif
#undef DI_MATRIX
#undef DI_VEC4
#undef DI_VEC3
#undef DI_U4
#undef DI_I2
#undef DI_UINT
#endif
