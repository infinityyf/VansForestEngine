#include "PathTracingData.h"
#include "PathTracingBSDF.hlsli"
#include "PathTracingGlass.hlsli"
// Straight transmission through a thin sheet preserves the previous MIS vertex.
// The bound applies per straight segment, in both the BSDF and NEE estimators.
#if !defined(PT_WITH_REPLAY) && !defined(PT_WITH_NRC) && !defined(PT_SHARC_QUERY) && !defined(PT_SHARC_UPDATE)
#define PT_SHEET_TRANSPORT
static const uint PTMaxSheets = 16u;
#endif
typedef float2 vec2;
typedef float3 vec3;
#include "../Common/TangentNormal.glsl"
#define vec3(scalar) ((float3)(scalar))
#include "../BRDF/PBRSpecular.glsl"
#undef vec3
#ifdef PT_WITH_CLOTH
#include "PathTracingCloth.hlsli"
#endif

[[vk::binding(0, 0)]] RaytracingAccelerationStructure scene;
[[vk::binding(1, 0)]] ConstantBuffer<PTFrameGPU> frame;
[[vk::binding(2, 0)]] StructuredBuffer<PTInstanceGPU> instances;
// DXC omits StorageBufferArrayNonUniformIndexing for StructuredBuffer arrays.
[[vk::ext_capability(5308)]]
[[vk::binding(3, 0)]] StructuredBuffer<uint16_t> vertices[];
[[vk::binding(4, 0)]] StructuredBuffer<uint16_t> indices[];
struct PTMeshLayout { uint4 offsets; uint4 formats; };
[[vk::binding(5, 0)]] StructuredBuffer<PTMeshLayout> meshes;
// Borrow the current frame's material set. Matches VansBasePBRParam and VansCustomMaterialPayload.
struct PTPBR { float4 albedoSpecular, factors; };
struct PTCustom { float4 values[8]; int4 textureIndices; };
// Same std430 payload as VansSkinGPUParam. Available only for skin instances.
struct PTSkin { float4 scatter, surface, lobe, controls, shape, profile, debug; };
[[vk::binding(22, 0)]] StructuredBuffer<PTSkin> skinMaterials;
struct PTHairParams { float4 scattering, coverage, occlusion; };
[[vk::binding(23, 0)]] StructuredBuffer<PTHairParams> hairMaterials;
[[vk::binding(2, 1)]] StructuredBuffer<PTPBR> pbrMaterials;
[[vk::binding(15, 1)]] StructuredBuffer<PTCustom> customMaterials;
[[vk::binding(6, 0)]] Texture2D<float4> textures[];
[[vk::binding(7, 0)]] SamplerState samplers[];
uint PTTextureBase(PTInstanceGPU data) { return data.geometry.z >> PT_TEXTURE_SHIFT; }
[[vk::binding(8, 0)]] StructuredBuffer<PTLightGPU> lights;
[[vk::binding(9, 0)]] RWStructuredBuffer<float4> accumulation;
[[vk::binding(10, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> radiance;
[[vk::binding(11, 0)]] TextureCube<float4> skyRadiance;
[[vk::binding(12, 0)]] SamplerState skySampler;
[[vk::binding(13, 0)]] StructuredBuffer<uint> emitters;
[[vk::binding(14, 0)]] RWTexture2D<float4> normalDepth;
[[vk::binding(15, 0)]] RWTexture2D<float4> albedoRoughness;
[[vk::binding(16, 0)]] RWStructuredBuffer<float> lightCdf;
struct PTLeafPayload { float4 subsurface, scattering, reserved; };
[[vk::binding(17, 0)]] StructuredBuffer<PTLeafPayload> leafMaterials;
[[vk::combinedImageSampler]] [[vk::binding(27, 0)]] Texture2DArray<float4> rectEmission;
[[vk::combinedImageSampler]] [[vk::binding(27, 0)]] SamplerState rectSampler;

float3 PTRectEmission(PTLightGPU light, float2 uv, float lod)
{
    if (light.directionOuter.w <= 0.0) return 1.0;
    return rectEmission.SampleLevel(rectSampler, float3(uv, light.directionOuter.w - 1.0), lod).rgb;
}

// Equal area cells in (azimuth, cos(theta)), with a Y-up world.
float3 PTSkyDirection(uint cell, float2 jitter)
{
    float2 uv = (float2(cell % PT_SKY_WIDTH, cell / PT_SKY_WIDTH) + jitter) / float2(PT_SKY_WIDTH, PT_SKY_HEIGHT);
    return PTUniformSphere(uv.yx).xzy;
}
uint PTSkyCell(float3 direction)
{
    float angle = direction.x == 0.0 && direction.z == 0.0 ? 0.0 : atan2(direction.z, direction.x);
    uint column = uint(frac(angle / (2.0 * PT_PI)) * PT_SKY_WIDTH) % PT_SKY_WIDTH;
    uint row = min(uint(saturate(0.5 - direction.y * 0.5) * PT_SKY_HEIGHT), PT_SKY_HEIGHT - 1u);
    return column + row * PT_SKY_WIDTH;
}

uint3 PTTriangle(uint mesh, uint primitive)
{
    uint3 result;
    bool halfIndex = meshes[mesh].formats.y != 0u;
    for (uint i = 0u; i < 3u; ++i)
    {
        uint index = primitive * 3u + i;
        uint low = indices[NonUniformResourceIndex(mesh)][halfIndex ? index : index * 2u];
        result[i] = halfIndex ? low : low | (uint(indices[NonUniformResourceIndex(mesh)][index * 2u + 1u]) << 16u);
    }
    return result;
}
float4 PTAttribute(uint mesh, uint vertex, uint attribute, bool previous = false)
{
    PTMeshLayout layout = meshes[mesh];
    uint stream = previous ? layout.formats.w : mesh;
    uint offset = attribute == 3u ? layout.formats.z - 1u : layout.offsets[attribute + 1u];
    if (offset == ~0u) return 0.0;
    bool full = (layout.formats.x & (1u << attribute)) != 0u;
    float4 result = 0.0;
    for (uint i = 0u; i < (attribute == 1u ? 2u : attribute == 3u ? 4u : 3u); ++i)
    {
        uint address = vertex * layout.offsets.x + offset + i * (full ? 4u : 2u);
        uint word = vertices[NonUniformResourceIndex(stream)][address / 2u];
        if (full) word |= uint(vertices[NonUniformResourceIndex(stream)][address / 2u + 1u]) << 16u;
        result[i] = full ? asfloat(word) : f16tof32(word);
    }
    return result;
}
float4 PTInterpolate(uint mesh, uint3 tri, float2 attributes, uint attribute, bool previous = false)
{
    float3 bary = float3(1.0 - attributes.x - attributes.y, attributes);
    return PTAttribute(mesh, tri.x, attribute, previous) * bary.x + PTAttribute(mesh, tri.y, attribute, previous) * bary.y +
        PTAttribute(mesh, tri.z, attribute, previous) * bary.z;
}
float2 PTUV(uint instance, uint primitive, float2 attributes)
{
    uint mesh = instances[instance].geometry.x;
    return PTInterpolate(mesh, PTTriangle(mesh, primitive), attributes, 1).xy;
}
float4 PTTexture(uint index, float2 uv)
{ return textures[NonUniformResourceIndex(index)].SampleLevel(samplers[NonUniformResourceIndex(index)], uv, 0.0); }
float PTGlassCoverage(PTInstanceGPU material, float2 uv)
{
    return saturate(customMaterials[material.geometry.y].values[0].w *
        PTTexture(PTTextureBase(material),uv).a);
}
#if defined(PT_WITH_REGIR) && defined(PT_SHEET_TRANSPORT)
#define PT_SECONDARY_COVERAGE
// Resolve material priority before fetching coverage. All branches use
// the same barycentric UV, except when the emitter already supplied it.
bool PTAlpha(uint instance, uint primitive, float2 attributes, inout uint random, bool front = true,
    float2 suppliedUV = 0, bool reuseUV = false)
{
    PTInstanceGPU material = instances[instance];
    uint flags = material.geometry.z;
    bool hair = (flags & PT_HAIR) != 0u;
    bool grass = (flags & PT_GRASS) != 0u;
    bool leaf = (flags & PT_LEAF) != 0u;
    bool glass = (flags & PT_GLASS) != 0u;
    bool mask = hair;
#ifdef PT_WITH_CLOTH
    bool cloth = !(hair || grass || leaf) && (flags & PT_CLOTH) != 0u;
    if (cloth)
    {
        ClothMaterialPayload c = clothMaterials[material.geometry.y];
        if (!c.flags.x) return ClothSurfaceVisible(c, front, 1.0);
    }
    mask = mask || cloth;
#endif
    if (!mask && !grass && !leaf && !glass && !(flags & PT_ALPHA)) return true;
    float2 uv = suppliedUV;
    if (!reuseUV) uv = PTUV(instance, primitive, attributes);
    float4 texel = PTTexture(PTTextureBase(material) + (mask ? 2u : 0u),uv);
    if (hair)
    {
        float4 c = hairMaterials[material.geometry.y].coverage;
        return PTRandom(random) < saturate((texel.r-c.x)*c.y);
    }
    if (grass) return texel.a >= 0.5;
    if (leaf) return texel.a >= saturate(leafMaterials[material.geometry.y].scattering.w);
#ifdef PT_WITH_CLOTH
    if (cloth) return ClothSurfaceVisible(clothMaterials[material.geometry.y],front,texel.r);
#endif
    if (glass) return PTRandom(random) < saturate(customMaterials[material.geometry.y].values[0].w * texel.a);
    return texel.a >= pbrMaterials[material.geometry.y & 0xffffu].factors.w;
}
#else
bool PTAlpha(uint instance, uint primitive, float2 attributes, inout uint random, bool front = true)
{
    PTInstanceGPU material = instances[instance];
    if (material.geometry.z & PT_HAIR)
    {
        float4 c = hairMaterials[material.geometry.y].coverage;
        float a = PTTexture(PTTextureBase(material)+2u,PTUV(instance,primitive,attributes)).r;
        return PTRandom(random) < saturate((a-c.x)*c.y);
    }
    if (material.geometry.z & PT_GRASS)
        return PTTexture(PTTextureBase(material), PTUV(instance, primitive, attributes)).a >= 0.5;
    if (material.geometry.z & PT_LEAF)
        return PTTexture(PTTextureBase(material), PTUV(instance, primitive, attributes)).a >=
            saturate(leafMaterials[material.geometry.y].scattering.w);
#ifdef PT_WITH_CLOTH
    if (material.geometry.z & PT_CLOTH)
    {
        ClothMaterialPayload c = clothMaterials[material.geometry.y];
        float mask = c.flags.x ? PTTexture(PTTextureBase(material) + 2u, PTUV(instance, primitive, attributes)).r : 1.0;
        return ClothSurfaceVisible(c, front, mask);
    }
#endif
    if (material.geometry.z & PT_GLASS)
    {
        return PTRandom(random) < PTGlassCoverage(material,PTUV(instance,primitive,attributes));
    }
    if (!(material.geometry.z & PT_ALPHA)) return true;
    return PTTexture(PTTextureBase(material), PTUV(instance, primitive, attributes)).a >= pbrMaterials[material.geometry.y & 0xffffu].factors.w;
}
#endif
struct PTHit
{
    uint instance, primitive;
    float distance;
    float2 bary;
    float3 position, geometricNormal, normal;
    float3 fiber;
    float2 uv;
#ifdef PT_WITH_REGIR
    float4 uvGrad;
#endif
    float area;
    bool entering, bypassed;
};
#ifdef PT_WITH_REGIR
float4 PTSurfaceTexture(uint index, PTHit hit)
{
    if (any(hit.uvGrad))
        return textures[NonUniformResourceIndex(index)].SampleGrad(samplers[NonUniformResourceIndex(index)],
            hit.uv, hit.uvGrad.xy, hit.uvGrad.zw);
    return PTTexture(index, hit.uv);
}
// Intersect a one-pixel perspective differential with this triangle's plane.
// Compute derivatives locally, even when adjacent lanes hit different objects.
float4 PTPrimaryGrad(PTHit hit, float3 ray, float3 ab, float3 ac, float2 uvAB, float2 uvAC)
{
    float3 right = mul(frame.inverseViewProjection, float4(1,0,0,0)).xyz;
    float3 up = mul(frame.inverseViewProjection, float4(0,1,0,0)).xyz;
    float scale = 2.0*hit.distance*abs(dot(normalize(cross(right,up)),ray));
    float3 dx = right*(scale/frame.extent.x), dy = up*(scale/frame.extent.y);
    float3 n = hit.geometricNormal;
    float3 slope = ray/min(-1e-4,dot(n,ray));
    dx -= slope*dot(dx,n);
    dy -= slope*dot(dy,n);
    float3 normal = (hit.entering ? n : -n)/(2.0*hit.area);
    float3 db = cross(ac,normal), dc = cross(normal,ab);
    return float4(dot(dx,db)*uvAB + dot(dx,dc)*uvAC, dot(dy,db)*uvAB + dot(dy,dc)*uvAC);
}
#else
#define PTSurfaceTexture(index, hit) PTTexture(index, hit.uv)
#endif
// Keep the anchor and two local edges in both the mesh and the emitter cache.
uint3 PTLocalEdges(uint mesh, uint primitive, out float3 p, out float3 u, out float3 v)
{
    uint3 tri = PTTriangle(mesh, primitive);
    p = PTAttribute(mesh, tri.x, 0).xyz;
    u = PTAttribute(mesh, tri.y, 0).xyz - p;
    v = PTAttribute(mesh, tri.z, 0).xyz - p;
    return tri;
}
void PTTransformEdges(PTInstanceGPU data, float3 p, float3 u, float3 v,
    out float3 a, out float3 ab, out float3 ac, out float3 areaNormal)
{
    a = mul(data.objectToWorld, float4(p, 1)).xyz;
    float3x3 m = (float3x3)data.objectToWorld;
    ab = mul(m, u);
    ac = mul(m, v);
    // Transforming before the cross can erase nearly parallel local edges.
    // Cofactors preserve the signed area vector under nonuniform scale and reflection.
    precise float3 localArea = cross(u, v);
    float3x3 cof = float3x3(cross(m[1],m[2]), cross(m[2],m[0]), cross(m[0],m[1]));
    areaNormal = mul(cof, localArea);
}
uint3 PTWorldEdges(PTInstanceGPU data, uint primitive, out float3 a, out float3 ab, out float3 ac, out float3 areaNormal)
{
    float3 p, u, v;
    uint3 tri = PTLocalEdges(data.geometry.x, primitive, p, u, v);
    PTTransformEdges(data, p, u, v, a, ab, ac, areaNormal);
    return tri;
}
float PTTriangleArea(float3 areaNormal, out float3 normal)
{
    float twiceArea = length(areaNormal);
    bool valid = twiceArea > 0.0 && isfinite(twiceArea);
    normal = valid ? areaNormal / twiceArea : 0.0;
    return valid ? 0.5 * twiceArea : 0.0;
}
#include "PathTracingTerrain.hlsli"
#ifdef PT_SHEET_TRANSPORT
bool PTIsSheet(uint index)
{
    PTInstanceGPU data = instances[index];
    if (!(data.geometry.z & PT_GLASS)) return false;
    return customMaterials[data.geometry.y].values[3].w < 0.5;
}
#endif
// 相机雾独立编译，可按固定的可见性调用消除无关命中属性。
// 积分程序的表面、介质和多次直接光提议仍共用函数，避免重复展开。
#ifdef PT_CAMERA_VOLUME
#define PT_SHARED_CALL
#else
#define PT_SHARED_CALL [noinline]
#endif
PT_SHARED_CALL bool PTTrace(float3 origin, float3 direction, float maximum, bool shadow, inout uint random, out PTHit hit,
    bool visibility = false, uint medium = ~0u
#ifdef PT_WITH_REGIR
    , bool primary = false, bool terminal = false, bool splitPane = false
#endif
)
{
    hit = (PTHit)0;
    float skipped = maximum;
    RayDesc ray;
    ray.Origin = origin; ray.Direction = direction; ray.TMin = 0.0; ray.TMax = maximum;
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(scene, shadow ? RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH : RAY_FLAG_NONE, 0xffu, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_PROCEDURAL_PRIMITIVE)
        {
            float endT = query.CommittedStatus() == COMMITTED_NOTHING ? maximum : query.CommittedRayT();
            float t = PTTerrainIntersect(query.CandidatePrimitiveIndex(), origin, direction, endT);
            if (t >= 0.0 && t < endT) query.CommitProceduralPrimitiveHit(t);
        }
        else if (instances[query.CandidateInstanceIndex()].geometry.z & PT_SIMPLE_COLOR)
        {
            // Stochastic source-over, using the incident ray for SimpleColor's two-sided rim.
            PTInstanceGPU data = instances[query.CandidateInstanceIndex()];
            uint mesh = data.geometry.x;
            uint3 tri = PTTriangle(mesh,query.CandidatePrimitiveIndex());
            float2 bary = query.CandidateTriangleBarycentrics();
            float2 uv = PTInterpolate(mesh,tri,bary,1).xy;
            float3 n = normalize(mul(PTInterpolate(mesh,tri,bary,2).xyz,(float3x3)query.CandidateWorldToObject3x4()));
            float coverage = PTTexture(PTTextureBase(data),uv).a * (0.8 - 0.4*saturate(dot(n,-normalize(direction))));
            if (PTRandom(random) < coverage) query.CommitNonOpaqueTriangleHit();
        }
#ifdef PT_SHEET_TRANSPORT
        // A shadow connection through a thin pane is straight in both branches.
        // Integrate covered and uncovered paths instead of randomly dropping one.
        else if ((visibility
#ifdef PT_WITH_REGIR
            || splitPane
#endif
            ) && PTIsSheet(query.CandidateInstanceIndex()))
        {
            query.CommitNonOpaqueTriangleHit();
        }
#endif
        // Coverage is sampled once on entry. Keep the exit of that same solid.
        else if (query.CandidateInstanceIndex() == medium || PTAlpha(query.CandidateInstanceIndex(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(),
                random, query.CandidateTriangleFrontFace()))
        {
            PTInstanceGPU candidate = instances[query.CandidateInstanceIndex()];
            if ((shadow || visibility) && (candidate.geometry.z & PT_HAIR) && hairMaterials[candidate.geometry.y].coverage.w == 0.0)
                skipped = min(skipped,query.CandidateTriangleRayT());
            else query.CommitNonOpaqueTriangleHit();
        }
    }
    // A shadow-only bypass cannot be reproduced by BSDF sampling. Count only
    // cards in the current segment, even if the traversal found a farther one first.
    hit.bypassed = skipped < (query.CommittedStatus() == COMMITTED_NOTHING ? maximum : query.CommittedRayT());
    if (query.CommittedStatus() == COMMITTED_NOTHING) return false;
    if (shadow) return true;
    hit.instance = query.CommittedInstanceIndex();
    // Visibility only needs the accepted blocker. Glass alone can continue the segment.
    if (visibility && !(instances[hit.instance].geometry.z & PT_GLASS)) return true;
    hit.primitive = query.CommittedPrimitiveIndex();
    hit.distance = query.CommittedRayT();
    hit.position = origin + hit.distance * direction;
#ifdef PT_WITH_REGIR
    // Last segment still needs alpha, medium distance, fog and emission. No
    // material evaluation is needed on a non-emitter that cannot scatter again.
#ifdef PT_SHEET_TRANSPORT
    // Terminal thin glass still needs its shading normal for angular transmission.
    if (terminal && (instances[hit.instance].geometry.z & PT_GLASS)) terminal = false;
#endif
    if (terminal)
    {
        PTInstanceGPU last = instances[hit.instance];
        if ((last.geometry.z & PT_GRASS) ||
            (!last.geometry.w && !(last.geometry.z & (PT_GLASS|PT_SIMPLE_COLOR)))) return true;
    }
#endif
    if (query.CommittedStatus() == COMMITTED_PROCEDURAL_PRIMITIVE_HIT)
    {
        PTTerrainHit(hit, direction);
        return true;
    }
    hit.bary = query.CommittedTriangleBarycentrics();
    PTInstanceGPU data = instances[hit.instance];
    uint mesh = data.geometry.x;
    float3 a, ab, ac, areaNormal;
    uint3 tri = PTWorldEdges(data, hit.primitive, a, ab, ac, areaNormal);
#define PT_WORLD_TO_OBJECT (float3x3)query.CommittedWorldToObject3x4()
#define PT_QUERY_HIT
#include "PathTracingTriangle.hlsli"
#undef PT_QUERY_HIT
#undef PT_WORLD_TO_OBJECT
}
float3 PTOffset(float3 position, float3 normal, float3 direction)
{
    // 偏移随世界尺度增长，避免固定大偏移吞掉薄片；后续交点仍使用几何法线。
    float distance = max(1e-5, PTMax(abs(position)) * 2e-7);
    return position + (dot(normal, direction) >= 0.0 ? normal : -normal) * distance;
}
float3 PTSky(float3 direction) { return skyRadiance.SampleLevel(skySampler, direction, 0.0).rgb * frame.sky.x; }
PTMaterial PTResolveMaterial(PTHit hit)
{
    PTInstanceGPU data = instances[hit.instance];
    uint index = data.geometry.y;
    PTMaterial result = (PTMaterial)0;
    if (data.geometry.z & PT_UNLIT) { result.roughness = 1.0; return result; }
    if (data.geometry.z & PT_GRASS)
    {
        uint grass = PTTextureBase(data);
        result.baseColor = saturate(PTTexture(grass, hit.uv).rgb);
        result.roughness = clamp(PTTexture(grass + 2u, hit.uv).r, 0.045, 1.0);
        result.leafMask = saturate(PTTexture(grass + 3u, hit.uv).r * f16tof32(index >> 16u));
        result.specular = 0.5;
        return result;
    }
    if (data.geometry.z & PT_GLASS)
    {
        PTCustom c = customMaterials[index];
        result.baseColor = saturate(PTSurfaceTexture(PTTextureBase(data),hit).rgb * c.values[0].rgb);
        result.roughness = saturate(PTSurfaceTexture(PTTextureBase(data)+2u,hit).r * c.values[1].x);
        return result;
    }
    uint base = PTTextureBase(data);
    if (data.geometry.z & PT_HAIR)
    {
        result.baseColor = saturate(PTTexture(base,hit.uv).rgb);
        result.roughness = clamp(PTTexture(base+3u,hit.uv).r * hairMaterials[index].scattering.x,0.035,1.0);
        return result;
    }
    if (data.geometry.z & PT_SKIN)
    {
        PTSkin skin = skinMaterials[index & 0xffffu];
        result.baseColor = saturate(PTSurfaceTexture(base,hit).rgb);
        result.roughness = clamp(skin.surface.x * PTSurfaceTexture(base+3u,hit).r,0.045,1.0);
        float eta = max(skin.lobe.z,1.0);
        float f = (eta-1.0)/(eta+1.0);
        result.specular = saturate(f*f*skin.surface.z*PTSurfaceTexture(base+2u,hit).r) / 0.08;
        return result;
    }
    PTPBR p = pbrMaterials[index & 0xffffu];
    if (data.geometry.z & PT_SUBSURFACE)
    {
        result.baseColor = saturate(PTTexture(base,hit.uv).rgb);
        result.roughness = clamp(PTTexture(base+3u,hit.uv).r,0.045,1.0);
        float eta = clamp(p.factors.w,1.0,2.5);
        float f = (eta-1.0)/(eta+1.0);
        result.specular = f*f/0.08;
        return result;
    }
    result.baseColor = saturate(PTSurfaceTexture(base, hit).rgb * p.albedoSpecular.rgb);
    float4 roughness = PTSurfaceTexture(base + 3u, hit);
    if (data.geometry.z & PT_TREE)
    {
        float2 ao = PTTexture(base + 4u, hit.uv).rg;
        result.leafMask = ao.g > 0.001 ? ao.g : 1.0;
        // Match the packed mask convention used by Tree.frag.
        if (max(roughness.r, ao.r) < 0.02 && max(roughness.g, ao.g) > 0.02) roughness.r = 1.0 - roughness.a;
    }
    result.roughness = saturate(roughness.r * p.factors.x);
    if (data.geometry.z & PT_LEAF)
    {
        result.specular = 0.5 * saturate(leafMaterials[index].scattering.z);
        return result;
    }
    if (data.geometry.z & PT_CLOTH) { result.roughness = max(0.045, result.roughness); return result; }
    float2 metal = PTSurfaceTexture(base + 2u, hit).rg;
    result.specular = VansResolvePbrSpecular(p.albedoSpecular.w, metal.g);
    result.metallic = saturate(metal.r * p.factors.y);
    return result;
}
float3 PTEmission(uint instance, float2 uv)
{
    PTInstanceGPU data = instances[instance];
    if (data.geometry.z & PT_SIMPLE_COLOR) return PTTexture(PTTextureBase(data),uv).rgb;
    if (data.geometry.z & PT_GRASS) return 0.0;
    uint index = data.geometry.y;
    if (data.geometry.z & PT_GLASS)
    {
        PTCustom c = customMaterials[index];
        float4 e = c.values[6];
        if (e.w <= 0.0) return 0.0;
        return e.rgb * e.w * PTTexture(PTTextureBase(data) + 5u, uv).rgb;
    }
    if (!data.geometry.w) return 0.0;
    PTPBR p = pbrMaterials[index];
    bool unlit = (data.geometry.z & PT_UNLIT) != 0u;
    float3 scale = unlit ? p.albedoSpecular.rgb * max(p.factors.x, 0.0) : max(p.factors.w, 0.0);
    return PTTexture(PTTextureBase(data) + (unlit ? 0u : 4u), uv).rgb * scale;
}
PTGlass PTResolveGlass(PTHit hit, PTMaterial material, float cosine)
{
    PTCustom c = customMaterials[instances[hit.instance].geometry.y];
    PTGlass glass;
    glass.thin = c.values[3].w < 0.5;
    float ior = max(c.values[1].z, 1.0);
    glass.eta = glass.thin || hit.entering ? ior : 1.0 / ior;
    uint base = PTTextureBase(instances[hit.instance]);
    float2 mask = PTSurfaceTexture(base+4u,hit).rg;
    glass.reflection = mask.r * c.values[3].z;
    float specular = c.values[5].y;
    if (specular <= -1.0) specular = (-1.0 - specular) * mask.g;
    glass.f0Override = c.values[5].z > 0.5 ? 0.08 * specular : -1.0;
    glass.tint = glass.thin || hit.entering ? material.baseColor * saturate(c.values[1].y) : 1.0;
    float4 attenuation = c.values[2];
    glass.scattering = max(c.values[4].rgb,0.0)*max(c.values[4].w,0.0);
    glass.extinction = glass.scattering + (attenuation.w > 0.0 ? -log(clamp(attenuation.rgb, 0.0001, 1.0)) / attenuation.w : 0.0);
    glass.beer = 1.0;
    if (glass.thin)
    {
        float distance = max(c.values[1].w, 0.0) * PTSurfaceTexture(base+3u,hit).r;
        float cosT = sqrt(max(1.0 - (1.0 - cosine * cosine) / (ior * ior), 1e-8));
        glass.beer = exp(-glass.extinction * (distance / cosT));
    }
    return glass;
}
// Only straight-through interfaces admit a direct shadow segment. Solid glass
// requires refraction, and therefore follows the BSDF path instead.
PT_SHARED_CALL float3 PTVisibility(float3 origin, float3 direction, float maximum, uint remaining, inout uint random, inout bool competes, uint medium)
{
    PTHit hit;
    float3 visibility = 1.0;
    float3 endpoint = origin + direction;
#ifdef PT_SHEET_TRANSPORT
    remaining = PTMaxSheets;
#endif
    for (;;)
    {
        bool found = PTTrace(origin,direction,maximum,!frame.sequence.z,random,hit,true,medium);
        if (hit.bypassed) competes = false;
        if (!found) return visibility;
        if (!frame.sequence.z || remaining == 0u || !(instances[hit.instance].geometry.z & PT_GLASS)) return 0.0;
        float cosine = -dot(normalize(direction), hit.normal);
#if defined(PT_WITH_REGIR) && defined(PT_SHEET_TRANSPORT)
        // Shadow queries have no primary footprint. Tint and coverage use
        // the same level-zero texel. Roughness never affects straight transmission.
        PTInstanceGPU data = instances[hit.instance];
        PTCustom payload = customMaterials[data.geometry.y];
        if (!(payload.values[3].w < 0.5)) return 0.0;
        float4 sheet = saturate(PTTexture(PTTextureBase(data),hit.uv) * payload.values[0]);
        PTMaterial surface = (PTMaterial)0;
        surface.baseColor = sheet.rgb;
        hit.uvGrad = 0;
        PTGlass glass = PTResolveGlass(hit, surface, cosine);
        float3 transmitted = PTSheetTransmittance(glass,cosine);
        transmitted = lerp(1.0,transmitted,sheet.a);
#else
        PTGlass glass = PTResolveGlass(hit, PTResolveMaterial(hit), cosine);
        if (!glass.thin) return 0.0;
        float3 transmitted = PTSheetTransmittance(glass,cosine);
#ifdef PT_SHEET_TRANSPORT
        transmitted = lerp(1.0,transmitted,PTGlassCoverage(instances[hit.instance],hit.uv));
#endif
#endif
        visibility *= transmitted;
        if (PTMax(visibility) <= 0.0) return 0.0;
        origin = PTOffset(hit.position, hit.geometricNormal, direction);
        if (maximum < 1e29) direction = endpoint - origin;
        --remaining;
    }
}
