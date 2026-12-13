#pragma once

#include "../../../../EngineAssets/Shaders/Lights/LightCapacity.h"
#include <vulkan/vulkan.h>
#include <array>
#include <vector>
#include "../../../../EngineAssets/Shaders/GI/GILightingWorkLayout.glsl"
#include "../../../../EngineAssets/Shaders/GI/GIProbeLayoutBindings.h"
#include "../../../../EngineAssets/Shaders/SSGI/SSGIClipmapLayout.h"

namespace VansGraphics
{
	// ====================================================================
	// Descriptor Set Index Convention
	// ====================================================================
	enum DescriptorSetIndex : uint32_t
	{
		DS_GLOBAL       = 0,  // Per-frame global data (Camera, Lights, Materials, IBL, Bindless)
		DS_PASS         = 1,  // Per-pass data (varies per render pass / compute dispatch)
		DS_OBJECT       = 2,  // Per-object data (Transform SSBO, shared by all geometry nodes)
		DS_VERTEX_DEFORMATION = 3,  // Per-node vertex deformation data
		DS_COUNT
	};

	// ====================================================================
	// Set 0 (Global) Binding Indices
	// ====================================================================
	enum GlobalBinding : uint32_t
	{
		GLOBAL_BINDING_CAMERA_UBO               = 0,
		GLOBAL_BINDING_LIGHTS_UBO               = 1,
		GLOBAL_BINDING_MATERIAL_SSBO            = 2,
		GLOBAL_BINDING_BRDF_LUT                 = 3,
		GLOBAL_BINDING_PRECONV_DIFFUSE          = 4,
		GLOBAL_BINDING_PRECONV_SPECULAR         = 5,
		GLOBAL_BINDING_SH_COEFFICIENTS          = 6,
		GLOBAL_BINDING_SKIN_BSDF_LUT            = 7,
		GLOBAL_BINDING_CLOTH_BRDF_LUT           = 8,
		GLOBAL_BINDING_TILE_LIGHT_GRID          = 9,   // TileLight Header SSBO (readonly)
		GLOBAL_BINDING_TILE_LIGHT_INDICES       = 10,  // TileLight Index SSBO  (readonly)
		GLOBAL_BINDING_LTC1_LUT                 = 11,  // Area-light LTC matrix LUT (RGBA16F 64x64)
		GLOBAL_BINDING_LTC2_LUT                 = 12,  // Area-light LTC amplitude/Fresnel LUT (RGBA16F 64x64)
		GLOBAL_BINDING_REFLECTION_PROBE_SPECULAR = 13, // Prefiltered samplerCubeArray
		GLOBAL_BINDING_REFLECTION_PROBE_BUFFER   = 14, // Reflection probe metadata SSBO
		GLOBAL_BINDING_CUSTOM_MATERIAL_SSBO      = 15, // Custom shader material vec4s + texture indices
		GLOBAL_BINDING_CLOTH_MATERIAL_SSBO       = 16, // Cloth canonical optical payload
		GLOBAL_BINDING_TREE_LEAF_MATERIAL_SSBO   = 17, // Tree leaf subsurface/transmission payloads
		GLOBAL_BINDING_SKIN_MATERIAL_SSBO        = 18, // Skin roughness/scatter/specular extension payloads
		GLOBAL_BINDING_SKIN_PROFILE_LUT_ARRAY    = 19, // Skin profile pre-integrated LUT array
		GLOBAL_BINDING_ATMOSPHERE_STATIC_UBO     = 20,
		GLOBAL_BINDING_ATMOSPHERE_FRAME_UBO      = 21,
		GLOBAL_BINDING_TRANSMITTANCE_LUT         = 22,
		GLOBAL_BINDING_MULTI_SCATTERING_LUT      = 23,
		GLOBAL_BINDING_SKY_VIEW_LUT              = 24,
		GLOBAL_BINDING_AERIAL_SCATTERING         = 25,
		GLOBAL_BINDING_AERIAL_OPTICAL_DEPTH      = 26,
		GLOBAL_BINDING_CLOUD_SHADOW              = 27,
		GLOBAL_BINDING_CLOUD_RESULT              = 28,
		GLOBAL_BINDING_LOCAL_MEDIA_SCATTERING    = 29,
		GLOBAL_BINDING_LOCAL_MEDIA_OPTICAL_DEPTH = 30,
		GLOBAL_BINDING_LOCAL_MEDIA_UBO            = 32,
		GLOBAL_BINDING_VOLUMETRIC_CLOUD_UBO       = 33,
		GLOBAL_BINDING_CLOUD_DEPTH                = 34,
		GLOBAL_BINDING_CLOUD_OPTICAL_DEPTH        = 35,
		GLOBAL_BINDING_REFLECTION_PROBE_INDEX     = 36,
        GLOBAL_BINDING_SKY_LIGHTING               = 37,
        GLOBAL_BINDING_LIGHT_COOKIE_TEXTURES = 38,
        GLOBAL_BINDING_LIGHT_COOKIE_DATA = 39,
        GLOBAL_BINDING_GRASS_ENERGY_LUT = 40,
		GLOBAL_BINDING_SURFACE_WEATHER_FRAME_UBO = 41,
		GLOBAL_BINDING_SURFACE_WEATHER_RIPPLE    = 42,
        GLOBAL_BINDING_PROJECT_RENDER_TEXTURES = 43,
		GLOBAL_BINDING_CLOTH_LIGHTING_LUT        = 44,
		GLOBAL_BINDING_TRANSPARENCY_PARAMETERS = 45,
		GLOBAL_BINDING_TRANSPARENCY_KEYS = 46,
		GLOBAL_BINDING_TRANSPARENCY_RECORDS = 47,
		GLOBAL_BINDING_TRANSPARENCY_METADATA = 48,
		GLOBAL_BINDING_RAIN_TRANSPORT_PARAMETERS = 49,
		GLOBAL_BINDING_BINDLESS_TEXTURES        = 50,
        GLOBAL_BINDING_TRANSPARENCY_MEASUREMENT = 51,
        GLOBAL_BINDING_WORLD_SHADOW_DEPTH        = LIGHT_WORLD_SHADOW_DEPTH_BINDING,
        GLOBAL_BINDING_WORLD_SHADOW_VIEW         = LIGHT_WORLD_SHADOW_VIEW_BINDING,
        GLOBAL_BINDING_PUNCTUAL_SHADOW_RAW       = LIGHT_PUNCTUAL_SHADOW_RAW_BINDING,
	};

	// ====================================================================
	// Set 2 (Per-Object) Binding Indices
	// ====================================================================
	enum ObjectBinding : uint32_t
	{
		OBJECT_BINDING_TRANSFORM_SSBO   = 0,   // Transform matrix SSBO (shared by all nodes)
		OBJECT_BINDING_DRAW_INSTANCE_SSBO = 1, // Sorted draw-instance records, indexed by gl_InstanceIndex
	};

	// ====================================================================
	// Set 3 (Vertex Deformation) Binding Indices
	// Geometry nodes with skeletal skinning bind real buffers; static nodes bind shared dummies.
	// ====================================================================
	enum VertexDeformationBinding : uint32_t
	{
		VERTEX_DEFORMATION_BINDING_BONEID_SSBO = 0,
		VERTEX_DEFORMATION_BINDING_BONE_SSBO = 1,
		VERTEX_DEFORMATION_BINDING_BONEWEIGHT_SSBO = 2,
		VERTEX_DEFORMATION_BINDING_PREVIOUS_BONE_SSBO = 3,
        VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO = 4,
	};

	// ====================================================================
	// Set 4 (Per-Node Skin Texture) Binding Indices
	// Only used by VansCommonRenderNode when the material type is VAN_SKIN.
	// Each skin node owns its descriptor set with dedicated skin textures.
	// ====================================================================
	enum SkinTextureBinding : uint32_t
	{
		SKIN_TEXTURE_BINDING_ALBEDO     = 0,   // Skin albedo texture (COMBINED_IMAGE_SAMPLER)
		SKIN_TEXTURE_BINDING_NORMAL     = 1,   // Skin normal texture (COMBINED_IMAGE_SAMPLER)
		SKIN_TEXTURE_BINDING_ROUGHNESS  = 2,   // Skin perceptual roughness texture
		SKIN_TEXTURE_BINDING_CAVITY     = 3,   // Skin cavity/specular occlusion texture
		SKIN_TEXTURE_BINDING_SCATTER_MASK = 4, // Skin local scatter amount mask
		SKIN_TEXTURE_BINDING_THICKNESS  = 5,   // Skin thinness/transmission mask for the fast path
	};

	// ====================================================================
	// Set 4 (Per-Node Cloth Texture) Binding Indices
	// Only used by VansCommonRenderNode when the material type is VAN_CLOTH.
	// Each cloth node owns its descriptor set with dedicated albedo + normal textures.
	// ====================================================================
    enum ClothTextureBinding : uint32_t
    {
        CLOTH_TEXTURE_BINDING_ALBEDO = 0,
        CLOTH_TEXTURE_BINDING_NORMAL = 1,
        CLOTH_TEXTURE_BINDING_ROUGHNESS = 2,
        CLOTH_TEXTURE_BINDING_AO = 3,
        CLOTH_TEXTURE_BINDING_SHEEN_MASK = 4,
        CLOTH_TEXTURE_BINDING_FIBER_DIRECTION = 5,
        CLOTH_TEXTURE_BINDING_OPACITY = 6,
        CLOTH_TEXTURE_BINDING_COUNT = 7
    };

	// ====================================================================
	// Set 4 (Per-Node Hair Texture) Binding Indices
	// Only used by VansCommonRenderNode when the material type is VAN_HAIR.
	// Each hair node owns its descriptor set with dedicated hair textures.
	// ====================================================================
	enum HairTextureBinding : uint32_t
	{
		HAIR_TEXTURE_BINDING_ALBEDO    = 0,
		HAIR_TEXTURE_BINDING_ALPHA     = 1,
		HAIR_TEXTURE_BINDING_NORMAL    = 2,
		HAIR_TEXTURE_BINDING_ROUGHNESS = 3,
		HAIR_TEXTURE_BINDING_AO        = 4,
		HAIR_TEXTURE_BINDING_FLOW      = 5,
		HAIR_TEXTURE_BINDING_PARAMS    = 6,
	};

	// ====================================================================
	// Set 4 (Per-Node Subsurface Texture) Binding Indices
	// Only used by VansCommonRenderNode when the material type is VAN_SUBSURFACE.
	// Each subsurface node owns its descriptor set with dedicated textures.
	// ====================================================================
	enum SubsurfaceTextureBinding : uint32_t
	{
		SUBSURFACE_TEXTURE_BINDING_ALBEDO    = 0,  // Base color texture (COMBINED_IMAGE_SAMPLER)
		SUBSURFACE_TEXTURE_BINDING_NORMAL    = 1,  // Normal map texture (COMBINED_IMAGE_SAMPLER)
		SUBSURFACE_TEXTURE_BINDING_THICKNESS = 2,  // Thickness map texture (COMBINED_IMAGE_SAMPLER)
		SUBSURFACE_TEXTURE_BINDING_ROUGHNESS = 3,  // Roughness texture (COMBINED_IMAGE_SAMPLER)
	};

	// ====================================================================
	// Set 4 (Per-Node Grass Texture) Binding Indices
	// Only used by VansVegetationRenderNode when the material type is VAN_GRASS.
	// Each grass node owns its descriptor set with dedicated vegetation textures.
	// ====================================================================
	enum GrassTextureBinding : uint32_t
	{
		GRASS_TEXTURE_BINDING_ALBEDO        = 0,  // Grass albedo texture (COMBINED_IMAGE_SAMPLER)
		GRASS_TEXTURE_BINDING_NORMAL        = 1,  // Grass normal texture (COMBINED_IMAGE_SAMPLER)
		GRASS_TEXTURE_BINDING_ROUGHNESS     = 2,  // Grass roughness texture (COMBINED_IMAGE_SAMPLER)
		GRASS_TEXTURE_BINDING_TRANSLUCENCY  = 3,  // Grass translucency/thickness mask (COMBINED_IMAGE_SAMPLER)
		GRASS_TEXTURE_BINDING_AO            = 4,  // Grass ambient occlusion (COMBINED_IMAGE_SAMPLER)
	};

	// ====================================================================
	// Vegetation Compute — Bone Simulation Pass Binding Indices
	// ====================================================================
	enum VegetationBoneSimBinding : uint32_t
	{
		VEG_SIM_BINDING_INSTANCE_DATA    = 0,  // SSBO (read) — per-instance position/scale/cosR/sinR
		VEG_SIM_BINDING_BONE_DATA        = 1,  // SSBO (read/write) — bone positions + velocities
		VEG_SIM_BINDING_BONE_MATRICES    = 2,  // SSBO (write) — output bone mat4 matrices
		VEG_SIM_BINDING_TERRAIN_HEIGHTMAP = 3, // COMBINED_IMAGE_SAMPLER — terrain heightmap for ground placement
		VEG_SIM_BINDING_LOD_FACTORS      = 4,  // SSBO (write) — per-instance LOD factor (1=full sim, 0=skip)
		VEG_SIM_BINDING_SCATTER_OFFSETS  = 5,  // UBO (read) — shared sub-blade scatter offsets (P6a)
		VEG_SIM_BINDING_VISIBILITY_FLAGS = 6,  // SSBO（读）— cull 结果，用于跳过不可见实例模拟
		VEG_SIM_BINDING_WORKGROUPS       = 7,  // SSBO（读）— 当前帧槽的实例段工作表
	};

	// ====================================================================
	// Vegetation Draw — Per-Config SSBO Data (Set 3) Binding Indices
	// Vertex shader performs bone skinning using bone matrices + weight buffer.
	// ====================================================================
	enum VegetationDrawBinding : uint32_t
	{
		VEG_DRAW_BINDING_BONE_MATRICES    = 0,  // SSBO (read) — bone mat4 from bone sim
		VEG_DRAW_BINDING_BONE_WEIGHTS     = 1,  // SSBO (read) — per-vertex vec4(boneIdx0, boneIdx1, w0, w1)
		VEG_DRAW_BINDING_INSTANCE_REMAP   = 2,  // SSBO (read) — uint[] maps draw instance → global bone chain
		VEG_DRAW_BINDING_SCATTER_OFFSETS  = 3,  // UBO (read) — shared sub-blade scatter offsets (P6a)
		VEG_DRAW_BINDING_LOD_FACTORS      = 4,  // SSBO (read) — per-instance LOD factor
		VEG_DRAW_BINDING_INSTANCE_DATA    = 5,  // SSBO (read) — per-instance position/scale/cosR/sinR
		VEG_DRAW_BINDING_TERRAIN_HEIGHTMAP = 6, // COMBINED_IMAGE_SAMPLER — terrain heightmap for VS sub-blade Y
	};

	// ====================================================================
	// Vegetation Compute — GPU Cull Pass Binding Indices (P0)
	// ====================================================================
	enum VegetationCullBinding : uint32_t
	{
		VEG_CULL_BINDING_INSTANCE_DATA    = 0,  // SSBO (read) — per-instance position/scale
		VEG_CULL_BINDING_VISIBILITY       = 1,  // SSBO (write) — uint per instance: 1=visible, 0=culled
		VEG_CULL_BINDING_VISIBLE_COUNT    = 2,  // SSBO (read/write) — atomic counter
		VEG_CULL_BINDING_VISIBLE_INDICES  = 3,  // SSBO (write) — compact list of visible instance indices
		VEG_CULL_BINDING_TERRAIN_HEIGHTMAP = 4, // COMBINED_IMAGE_SAMPLER — terrain heightmap for correct Y
		VEG_CULL_BINDING_HIZ              = 5,  // COMBINED_IMAGE_SAMPLER — Hi-Z depth pyramid for occlusion culling
		VEG_CULL_BINDING_WORKGROUPS       = 6,  // SSBO（读）— 当前帧槽的实例段工作表
	};

	// ====================================================================
	// Vegetation Tree Draw — Per-Part SSBO Data (Set 3)
	// ====================================================================
	enum VegetationTreeDrawBinding : uint32_t
	{
		VEG_TREE_DRAW_BINDING_INSTANCES       = 0, // SSBO TreeInstanceGPU[]
		VEG_TREE_DRAW_BINDING_WIND_VERTICES = 2,
        VEG_TREE_DRAW_BINDING_WIND_POSES = 3,
        VEG_TREE_DRAW_BINDING_WIND_SLOTS = 4,
        VEG_TREE_DRAW_BINDING_WIND_OWNERS = 5,
        VEG_TREE_DRAW_BINDING_TEMPORAL_HINT = 6,
        VEG_TREE_DRAW_BINDING_LOD_STATE = 7,
        VEG_TREE_DRAW_BINDING_VISIBILITY_POSITIVE = 8,
        VEG_TREE_DRAW_BINDING_VISIBILITY_NEGATIVE = 9,
        VEG_TREE_DRAW_BINDING_VISIBLE_INDICES = 1, // SSBO uint[] compact visible tree indices
	};

	// ====================================================================
	// Vegetation Tree Cull — GPU Cull Pass Binding Indices
	// ====================================================================
	enum VegetationTreeCullBinding : uint32_t
	{
		VEG_TREE_CULL_BINDING_INSTANCES       = 0, // SSBO (read) TreeInstanceGPU[]
		VEG_TREE_CULL_BINDING_VISIBLE_COUNTS  = 1, // SSBO (read/write) uint per species
		VEG_TREE_CULL_BINDING_VISIBLE_INDICES = 2, // SSBO (write) compact indices per species
		VEG_TREE_CULL_BINDING_SPECIES_INFOS   = 3, // SSBO (read) TreeSpeciesCullInfo[]
		VEG_TREE_CULL_BINDING_HIZ             = 4, // COMBINED_IMAGE_SAMPLER Hi-Z depth pyramid
		VEG_TREE_CULL_BINDING_LOD_STATE       = 5, // SSBO (read/write) uint[] persistent LOD history
	};

	// ====================================================================
	// Constants
	// ====================================================================
	// 内置 PBR 仍使用 materialIndex * 5 的固定槽位约定。大型场景还会在同一
	// heap 中追加自定义材质贴图，因此容量必须覆盖静态材质和运行时预留。
	// Complete imported towns retain independent ordered material channels.
	// Device layout validation still checks both sampled-image and sampler limits.
	static constexpr uint32_t MAX_BINDLESS_TEXTURES = 65536;
	constexpr bool IsBindlessTextureCountSupported(std::uint64_t count) noexcept
	{
		return count <= MAX_BINDLESS_TEXTURES;
	}

	// ====================================================================
	// Set 1 Per-Pass Binding Indices
	// Each enum mirrors the bindings in CreateAndAllocate_* factory methods.
	// ====================================================================

	// --- Deferred Lighting Pass ---
	enum DeferredLightingPassBinding : uint32_t
	{
		DEFERRED_BINDING_GBUFFER_0        = 0,
		DEFERRED_BINDING_GBUFFER_1        = 1,
		DEFERRED_BINDING_GBUFFER_2        = 2,
		DEFERRED_BINDING_GBUFFER_3        = 3,
		DEFERRED_BINDING_DEPTH            = 4,
		DEFERRED_BINDING_GTAO             = 5,
		DEFERRED_BINDING_SSGI             = 6,
		DEFERRED_BINDING_SSR              = 7,
		DEFERRED_BINDING_SHADOW_MAP       = 8,
		DEFERRED_BINDING_PUNCTUAL_SHADOW  = 9,
		DEFERRED_BINDING_SH_R             = 10,
		DEFERRED_BINDING_SH_G             = 11,
		DEFERRED_BINDING_SH_B             = 12,
		DEFERRED_BINDING_SCREEN_SPACE_SHADOW = 14,
		DEFERRED_BINDING_RECT_LIGHT_EMISSIVE = 15, // 面光源发光贴图数组 (sampler2DArray)
		DEFERRED_BINDING_IES_PROFILES        = 16, // IES profile 纹理数组 (sampler2DArray, R16F)
		DEFERRED_BINDING_SCREEN_SPACE_SHADOW_HIZ = 17, // HZB depth for per-light screen-space contact shadows
		DEFERRED_BINDING_SCREEN_SPACE_SHADOW_PARAMS = 18,
		DEFERRED_BINDING_GI_INFO = 19,
		DEFERRED_BINDING_GI_VISIBILITY = 20,
		DEFERRED_BINDING_GI_IRRADIANCE = 21,
		DEFERRED_BINDING_GI_PROBE_STATE = 22,
        DEFERRED_BINDING_DECAL_COLOR = 30,
        DEFERRED_BINDING_DECAL_NORMAL = 31,
        DEFERRED_BINDING_DECAL_ROUGHNESS = 32,
		DEFERRED_BINDING_GI_PROBE_LAYOUT = 33,
		DEFERRED_BINDING_GI_RECEIVER_VISIBILITY = 34,
		DEFERRED_BINDING_AMBIENT_SKY_CACHE_X = 35,
		DEFERRED_BINDING_AMBIENT_SKY_CACHE_Y = 36,
		DEFERRED_BINDING_AMBIENT_SKY_CACHE_Z = 37,
		DEFERRED_BINDING_AMBIENT_SKY_CACHE_PARAMS = 38,
        DEFERRED_BINDING_TREE_LOCAL_VISIBILITY = 39,
	};

	// --- Atmosphere Compute Pass ---
	// 该布局仅由大气 LUT 生产者共用；编号必须与 Set 1 的 SPIR-V
	// 反射一致，禁止由 feature 在运行时重新拼一份匿名 binding 表。
	enum AtmospherePassBinding : uint32_t
	{
		ATMOSPHERE_BINDING_TRANSMITTANCE_LUT = 0,
		ATMOSPHERE_BINDING_MULTI_SCATTERING_LUT = 1,
		ATMOSPHERE_BINDING_SKY_VIEW_LUT = 2,
		ATMOSPHERE_BINDING_AERIAL_SCATTERING = 3,
		ATMOSPHERE_BINDING_AERIAL_OPTICAL_DEPTH = 4,
		ATMOSPHERE_BINDING_AERIAL_CLEAR_SCATTERING_OUTPUT = 10,
	};

    // 统一 SceneMedia Resolve 的两个阶段共用同一布局、各自独立帧槽 set。
    enum SceneMediaResolveBinding : uint32_t
    {
        SCENE_MEDIA_BINDING_SURFACE_COLOR = 0,
        SCENE_MEDIA_BINDING_HAIR_STATISTICS = 1,
        SCENE_MEDIA_BINDING_CLOUD_PARAMETERS = 2,
        SCENE_MEDIA_BINDING_CLOUD_MAIN_NOISE = 3,
        SCENE_MEDIA_BINDING_CLOUD_DETAIL_NOISE = 4,
        SCENE_MEDIA_BINDING_RAW_BACKGROUND = 5,
        SCENE_MEDIA_BINDING_DEPTH = 6,
        SCENE_MEDIA_BINDING_BACKGROUND_COLOR = 7,
        SCENE_MEDIA_BINDING_WATER_NORMAL = 8,
        SCENE_MEDIA_BINDING_WATER_POSITION_DEPTH = 9,
        SCENE_MEDIA_BINDING_MEDIA_INJECTION = 10,
        SCENE_MEDIA_BINDING_CLEAR_AERIAL = 11,
        SCENE_MEDIA_BINDING_HAIR_DEPTHS = 12,
        SCENE_MEDIA_BINDING_GBUFFER_POSITION = 13,
        SCENE_MEDIA_BINDING_VIEW_BACKGROUND = 14,
    };

	// --- Post-Process Pass（Final Composite，Subpass 1）---
	enum PostProcessPassBinding : uint32_t
	{
		POSTPROCESS_BINDING_COLOR_INPUT  = 0,   // COMBINED_IMAGE_SAMPLER: display-resolution HDR upscaler output
		POSTPROCESS_BINDING_BLOOM_RESULT = 1,   // COMBINED_IMAGE_SAMPLER：Bloom 合成结果
		POSTPROCESS_BINDING_EXPOSURE_VAL = 2,   // COMBINED_IMAGE_SAMPLER：1x1 当前曝光值
		POSTPROCESS_BINDING_MOTION_INPUT = 4,
        POSTPROCESS_BINDING_DEPTH_INPUT = 5,
        POSTPROCESS_BINDING_LUMINANCE_INPUT = 6,
        POSTPROCESS_BINDING_PP_PARAMS    = 3,   // UNIFORM_BUFFER：VansPostProcessParamsGPU UBO
	};

	enum ExposureLuminancePassBinding : uint32_t
	{
		EXPOSURE_LUM_BINDING_SRC_COLOR = 0,
		EXPOSURE_LUM_BINDING_LUM_OUT = 1,
	};

	enum ExposureAdaptPassBinding : uint32_t
	{
		EXPOSURE_ADAPT_BINDING_LUM_IN = 0,
		EXPOSURE_ADAPT_BINDING_EXP_OUT = 1,
		EXPOSURE_ADAPT_BINDING_PARAMS = 2,
		EXPOSURE_ADAPT_BINDING_FSR_EXP_OUT = 3,
	};

	// --- Bloom Prefilter Compute Pass ---
	enum BloomPrefilterPassBinding : uint32_t
	{
		BLOOM_PREFILTER_BINDING_SRC     = 0,   // COMBINED_IMAGE_SAMPLER：SceneColorHDR 输入
		BLOOM_PREFILTER_BINDING_DST     = 1,   // STORAGE_IMAGE：半分辨率预滤输出（RGBA16F）
		BLOOM_PREFILTER_BINDING_PARAMS  = 2,   // UNIFORM_BUFFER：Bloom 参数（threshold/knee）UBO
	};

	// --- Bloom Downsample Compute Pass（每级共用同一 Layout）---
	enum BloomDownsamplePassBinding : uint32_t
	{
		BLOOM_DOWNSAMPLE_BINDING_SRC    = 0,   // COMBINED_IMAGE_SAMPLER：上一级输入
		BLOOM_DOWNSAMPLE_BINDING_DST    = 1,   // STORAGE_IMAGE：下一级输出（RGBA16F）
	};

	// --- Bloom Upsample Compute Pass（每级共用同一 Layout）---
	enum BloomUpsamplePassBinding : uint32_t
	{
		BLOOM_UPSAMPLE_BINDING_SRC_LO   = 0,   // COMBINED_IMAGE_SAMPLER：较低分辨率输入
		BLOOM_UPSAMPLE_BINDING_SRC_HI   = 1,   // COMBINED_IMAGE_SAMPLER：较高分辨率输入（加法混合）
		BLOOM_UPSAMPLE_BINDING_DST      = 2,   // STORAGE_IMAGE：输出（RGBA16F）
		BLOOM_UPSAMPLE_BINDING_PARAMS   = 3,   // UNIFORM_BUFFER：Bloom scatter 权重 UBO
	};

	enum BloomShapePassBinding : uint32_t
	{
		BLOOM_SHAPE_BINDING_SRC = 0,
		BLOOM_SHAPE_BINDING_DST = 1,
		BLOOM_SHAPE_BINDING_PARAMS = 2,
		BLOOM_SHAPE_BINDING_STREAK = 3,
	};

	enum DepthOfFieldPassBinding : uint32_t
	{
		DOF_BINDING_SRC_COLOR = 0,
		DOF_BINDING_GBUFFER2 = 1,
		DOF_BINDING_DST_COLOR = 2,
		DOF_BINDING_PARAMS = 3,
	};

	// --- Terrain Pass ---
	enum TerrainPassBinding : uint32_t
	{
		TERRAIN_BINDING_HEIGHT_MAP          = 0,
		TERRAIN_BINDING_SPLATMAP_0          = 1,
		TERRAIN_BINDING_SPLATMAP_1          = 2,
		TERRAIN_BINDING_ALBEDO_ARRAY        = 3,  // descriptorCount = 8
		TERRAIN_BINDING_NORMAL_ARRAY        = 4,  // descriptorCount = 8
		TERRAIN_BINDING_ROUGHNESS_ARRAY     = 5,  // descriptorCount = 8
		TERRAIN_BINDING_PARAMS_UBO          = 6,
		TERRAIN_BINDING_TESSELLATION_PARAMS = 7,
		TERRAIN_BINDING_MATERIAL_PARAMS = 8,
		TERRAIN_BINDING_INTERACTION_PARAMS = 9,
		TERRAIN_BINDING_INTERACTION_ALBEDO = 10,
		TERRAIN_BINDING_INTERACTION_NORMAL = 11,
		TERRAIN_BINDING_INTERACTION_HEIGHT = 12,
	};

	static constexpr uint32_t TERRAIN_MAX_LAYERS = 8;

	// --- SSGI Compute Pass ---
	    enum GTAODepthBinding : uint32_t
    {
        GTAO_DEPTH_POSITION = 0, GTAO_DEPTH_SOURCE = 1, GTAO_DEPTH_RESULT = 2
    };
    enum GTAOMainBinding : uint32_t
    {
        GTAO_MAIN_NORMAL = 0, GTAO_MAIN_MATERIAL = 1, GTAO_MAIN_POSITION = 2,
        GTAO_MAIN_DEPTH = 3, GTAO_MAIN_RAW = 4, GTAO_MAIN_EDGES = 5
    };
    enum GTAODenoiseBinding : uint32_t
    {
        GTAO_DENOISE_RAW = 0, GTAO_DENOISE_EDGES = 1, GTAO_DENOISE_NORMAL = 2,
        GTAO_DENOISE_MATERIAL = 3, GTAO_DENOISE_POSITION = 4, GTAO_DENOISE_RESULT = 5
    };

	enum SSGIPassBinding : uint32_t
	{
		SSGI_BINDING_NORMAL       = 0,
		SSGI_BINDING_DEPTH        = 1,
		SSGI_BINDING_COLOR        = 2,
		SSGI_BINDING_POSITION     = 3,
		SSGI_BINDING_SKY_DIFFUSE  = 4,
		SSGI_BINDING_RESULT       = 5,
		SSGI_BINDING_INFO_UBO     = 6,
		SSGI_BINDING_HIZ_DEPTH    = 10,
		SSGI_BINDING_MATERIAL     = 11,
		SSGI_BINDING_GI_IRRADIANCE = 20,
		SSGI_BINDING_GI_VISIBILITY = 21,
		SSGI_BINDING_GI_PROBE_STATE = 22,
		SSGI_BINDING_PROBE_CACHE_RADIANCE = 23,
		SSGI_BINDING_PROBE_CACHE_SURFACE = 24,
	};

	// --- Quarter-resolution SSGI DDGI query cache ---
	enum SSGIProbeCachePassBinding : uint32_t
	{
		SSGI_PROBE_CACHE_BINDING_NORMAL = 0,
		SSGI_PROBE_CACHE_BINDING_DEPTH = 1,
		SSGI_PROBE_CACHE_BINDING_POSITION = 2,
		SSGI_PROBE_CACHE_BINDING_MATERIAL = 3,
		SSGI_PROBE_CACHE_BINDING_SKY_DIFFUSE = 4,
		SSGI_PROBE_CACHE_BINDING_OUTPUT_RADIANCE = 5,
		SSGI_PROBE_CACHE_BINDING_OUTPUT_SURFACE = 6,
		SSGI_PROBE_CACHE_BINDING_INFO_UBO = 7,
		SSGI_PROBE_CACHE_BINDING_SCREEN_IRRADIANCE = 8,
		SSGI_PROBE_CACHE_BINDING_GI_VISIBILITY = 9,
		SSGI_PROBE_CACHE_BINDING_GI_PROBE_STATE = 10,
		SSGI_PROBE_CACHE_BINDING_COLOR = 18,
		SSGI_PROBE_CACHE_BINDING_HIZ_DEPTH = 19,
		SSGI_PROBE_CACHE_BINDING_HISTORY_SURFACE = 21,
		SSGI_PROBE_CACHE_BINDING_MOTION_VECTOR = 22,
		SSGI_PROBE_CACHE_BINDING_HISTORY_INFO = 23,
        SSGI_PROBE_CACHE_BINDING_DIRECTIONS_OUTPUT = SSGI_CLIPMAP_STATE_OUTPUT_BINDING,
        SSGI_PROBE_CACHE_BINDING_DIRECTIONS_HISTORY = SSGI_CLIPMAP_STATE_HISTORY_BINDING,
	};

	// --- Screen Space Shadow Compute Pass ---
	enum ScreenSpaceShadowPassBinding : uint32_t
	{
		SSS_BINDING_NORMAL = 0,
		SSS_BINDING_GBUFFER2 = 1,
		SSS_BINDING_HIZ = 2,
		SSS_BINDING_RESULT = 3,
		SSS_BINDING_PARAMS = 4,
		SSS_BINDING_CASCADE_DEPTH = 5,
		SSS_BINDING_CASCADE_COMPARE = 6,
		SSS_BINDING_CASCADE_MIN_MAX = 7,
        SSS_BINDING_WORLD_SHADOW = 8,
        SSS_BINDING_WORLD_SHADOW_PARAMS = 9,
        SSS_BINDING_RECEIVER_MATERIAL = 10,
        SSS_BINDING_TERRAIN_HEIGHT_OFFSET = 11,
	};

	enum CascadeShadowMinMaxPassBinding : uint32_t
	{
		CASCADE_MIN_MAX_BINDING_INPUT = 0,
		CASCADE_MIN_MAX_BINDING_OUTPUT = 1,
	};

	// --- SSGI Temporal Accumulation Pass ---
	enum SSGITemporalPassBinding : uint32_t
	{
		SSGI_TEMPORAL_BINDING_POSITION          = 0,
		SSGI_TEMPORAL_BINDING_MOTION_VECTOR  = 1,
		SSGI_TEMPORAL_BINDING_HISTORY_GI     = 2,
		SSGI_TEMPORAL_BINDING_CURRENT_GI     = 3,
		SSGI_TEMPORAL_BINDING_ACCUMULATED_GI = 4,
		SSGI_TEMPORAL_BINDING_INFO_UBO       = 5,
		SSGI_TEMPORAL_BINDING_HISTORY_SURFACE = 6,
		SSGI_TEMPORAL_BINDING_CURRENT_NORMAL  = 7,
		SSGI_TEMPORAL_BINDING_CURRENT_MATERIAL = 8,
		SSGI_TEMPORAL_BINDING_OUTPUT_SURFACE  = 9,
	};

	// --- SSR Trace Compute Pass ---
	enum SSRTracePassBinding : uint32_t
	{
		SSR_TRACE_BINDING_NORMAL     = 0,
		SSR_TRACE_BINDING_ROUGHNESS  = 1,
		SSR_TRACE_BINDING_POSITION   = 2,
		SSR_TRACE_BINDING_HIZ        = 3,
		SSR_TRACE_BINDING_RESULT     = 4,
		SSR_TRACE_BINDING_HIT_DISTANCE = 5,
		SSR_TRACE_BINDING_COLOR      = 6,
		SSR_TRACE_BINDING_MOTION     = 7,
	};

	// --- SSR Temporal-AA Compute Pass ---
	enum SSRTemporalAAPassBinding : uint32_t
	{
		SSR_TAA_BINDING_COLOR          = 0,
		SSR_TAA_BINDING_POSITION       = 1,
		SSR_TAA_BINDING_RESULT_A       = 2,
		SSR_TAA_BINDING_RESULT_B       = 3,
		SSR_TAA_BINDING_RESULT         = 4,
		SSR_TAA_BINDING_MOTION_VECTOR  = 5,
		SSR_TAA_BINDING_NORMAL         = 6,
        SSR_TAA_BINDING_ROUGHNESS      = 7,
        SSR_TAA_BINDING_SURFACE_A      = 8,
        SSR_TAA_BINDING_SURFACE_B      = 9,
        SSR_TAA_BINDING_HIT_DISTANCE   = 10,
	};

	// --- TileLight Build Compute Pass (Set 1, write access) ---
	enum TileLightBuildPassBinding : uint32_t
	{
		TILE_BUILD_BINDING_GRID    = 0,  // TileLightHeader SSBO (write)
		TILE_BUILD_BINDING_INDICES = 1,  // TileLight Index SSBO  (write)
		TILE_BUILD_BINDING_PARAMS  = 2,  // TileLightBuildParams UBO (read)
		TILE_BUILD_BINDING_PROJECTED_LIGHTS = 3,
	};

	// --- HIZ Compute Pass ---
	enum HIZPassBinding : uint32_t
	{
		HIZ_BINDING_SOURCE = 0,
		HIZ_BINDING_RESULT = 1,
	};

	// --- HIZ Seed Compute Pass (GBuffer linear depth → HIZ mip 0) ---
	enum HIZSeedPassBinding : uint32_t
	{
		HIZ_SEED_BINDING_POSITION = 0,   // GBuffer position (COMBINED_IMAGE_SAMPLER)
		HIZ_SEED_BINDING_HIZ_MIP0 = 1,   // HIZ mip 0 输出 (STORAGE_IMAGE, r32f)
	};

	enum SSGIAtrousPassBinding : uint32_t
	{
		SSGI_ATROUS_BINDING_INPUT_GI = 0,
		SSGI_ATROUS_BINDING_NORMAL = 1,
		SSGI_ATROUS_BINDING_POSITION = 2,
		SSGI_ATROUS_BINDING_MATERIAL = 3,
		SSGI_ATROUS_BINDING_OUTPUT_GI = 4,
		SSGI_ATROUS_BINDING_FILTERED_COVERAGE = 5,
	};

	enum AmbientSkyCachePassBinding : uint32_t
	{
		AMBIENT_SKY_CACHE_OUTPUT_X = 0,
		AMBIENT_SKY_CACHE_OUTPUT_Y = 1,
		AMBIENT_SKY_CACHE_OUTPUT_Z = 2,
		AMBIENT_SKY_CACHE_PARAMS = 3,
	};

	enum MainCameraHiZCullPassBinding : uint32_t
	{
		MAIN_CAMERA_HIZ_CULL_BINDING_OBJECTS = 0,
		MAIN_CAMERA_HIZ_CULL_BINDING_VISIBILITY = 1,
		MAIN_CAMERA_HIZ_CULL_BINDING_HIZ = 2,
	};

	// --- Decal Pass (Set 1) ---
	// 贴花节点 Pass-level 描述符集：GBuffer2（世界坐标重建）
	enum DecalPassBinding : uint32_t
	{
		DECAL_PASS_BINDING_GBUFFER2 = 0,  // 接收表面的世界坐标
        DECAL_PASS_BINDING_GBUFFER1 = 1,  // 接收材质 ID
        DECAL_PASS_BINDING_NORMAL = 2,   // 法线方向过滤
	};

	// --- GI ray-tracing intermediate preview (Set 0) ---
	enum GIRTPreviewPassBinding : uint32_t
	{
		GI_RT_PREVIEW_BINDING_HIT_POSITION = 0,
		GI_RT_PREVIEW_BINDING_HIT_NORMAL = 1,
		GI_RT_PREVIEW_BINDING_HIT_PBR = 2,
		GI_RT_PREVIEW_BINDING_DIRECT_LIGHT = 3,
		GI_RT_PREVIEW_BINDING_RAY_SUMMARY = 4,
		GI_RT_PREVIEW_BINDING_SH_R = 5,
		GI_RT_PREVIEW_BINDING_SH_G = 6,
		GI_RT_PREVIEW_BINDING_SH_B = 7,
		GI_RT_PREVIEW_BINDING_OUTPUT = 8,
	};

	// --- Punctual Shadow Atlas diagnostic resolve (Set 0) ---
	enum PunctualShadowDebugPassBinding : uint32_t
	{
		PUNCTUAL_SHADOW_DEBUG_BINDING_ATLAS = 0,
		PUNCTUAL_SHADOW_DEBUG_BINDING_RESULT = 1,
	};

	// --- GI Point Light Compute Pass ---
	enum GIPointLightPassBinding : uint32_t
	{
		GIPL_BINDING_HIT_POSITION     = 0,
		GIPL_BINDING_HIT_NORMAL       = 1,
		GIPL_BINDING_RADIANCE         = 2,
		GIPL_BINDING_EMISSION         = 3,
		GIPL_BINDING_ENVIRONMENT_MAP  = 4,
		GIPL_BINDING_SHADOW_MAP       = 8,
		GIPL_BINDING_PUNCTUAL_SHADOW  = 9,
		GIPL_BINDING_PBR_DATA         = 10,
		GIPL_BINDING_GI_VISIBILITY    = 11,
		GIPL_BINDING_IRRADIANCE_ATLAS = 12,
		GIPL_BINDING_PROBE_STATE      = 13,
        GIPL_BINDING_RADIANCE_ATLAS   = 24,
        GIPL_BINDING_RECT_EMISSIVE    = 16,
        GIPL_BINDING_LIGHTING_META    = GI_LIGHTING_META_BINDING,
        GIPL_BINDING_LIGHTING_ORDER   = GI_LIGHTING_ORDER_BINDING,
	};

	// --- GI Visibility Atlas Update Compute Pass ---
	enum GIVisibilityUpdatePassBinding : uint32_t
	{
		GI_VISIBILITY_BINDING_HIT_POSITION = 0,
		GI_VISIBILITY_BINDING_RESULT       = 1,
		GI_VISIBILITY_BINDING_RADIANCE     = 2,
		GI_VISIBILITY_BINDING_IRRADIANCE   = 3,
		GI_VISIBILITY_BINDING_PROBE_STATE  = 4,
		GI_VISIBILITY_BINDING_WORK = 5,
		GI_VISIBILITY_BINDING_LAYOUT = 6,
        GI_VISIBILITY_BINDING_RADIANCE_ATLAS = 7,
        GI_VISIBILITY_BINDING_SCATTER = 8,
	};

	// --- Water GBuffer Pass（Set 1）---
	// 对应 water_prepass.vert/.frag 的 set=1 绑定
	enum WaterGBufferPassBinding : uint32_t
	{
		WATER_GBUF_BINDING_PARAMS        = 0,   // Geometry clipmap + spectral cascade UBO
		WATER_GBUF_BINDING_DISPLACEMENT  = 1,   // Compute 输出的水面位移贴图 Texture2DArray（Vertex 采样）
		WATER_GBUF_BINDING_DERIVATIVE    = 4,   // dPdx/dPdz Texture2DArray
		WATER_GBUF_BINDING_FLOW_MAP      = 5,   // Generated flow map sampler
		WATER_GBUF_BINDING_RIVER_PARTICLES = 7,
        WATER_GBUF_BINDING_DETAIL_NORMAL = 6,   // Built-in RG detail normal texture
	};

	// --- Water Wave Compute Pass（Set 0）---
	// 对应 water_wave_spectrum.comp 的 set=0 绑定
	enum WaterWaveComputeBinding : uint32_t
	{
		WATER_WAVE_BINDING_PARAMS        = 0,   // WaterGBufferParams UBO（时间 / 波参数）
		WATER_WAVE_BINDING_DISPLACEMENT  = 1,   // RGBA16F Storage ImageArray，输出 xyz 位移 + w 坡度（W-01）
		WATER_WAVE_BINDING_WAVE_SSBO     = 2,   // GerstnerWaveGPU SSBO 输入（W-04）
		WATER_WAVE_BINDING_DERIVATIVE    = 3,   // dPdx/dPdz Texture2DArray output
        WATER_WAVE_BINDING_WP_SPLAT = 4,
        WATER_WAVE_BINDING_WP_TEMP_X = 5,
	};

	enum WaterFlowMapComputeBinding : uint32_t
	{
		WATER_FLOW_BINDING_PARAMS = 0,
		WATER_FLOW_BINDING_OUTPUT = 1,
	};

	// --- Water Composite Pass（Set 1）---
	// 对应 water_composite.frag 的 set=1 绑定
	enum WaterCompositePassBinding : uint32_t
	{
		WATER_COMP_BINDING_GBUF_NORMAL   = 0,   // WaterGBuf_Normal  (sampler2D)
		WATER_COMP_BINDING_GBUF_DEPTH    = 1,   // WaterGBuf_LinearDepth (sampler2D)
		WATER_COMP_BINDING_PARAMS        = 2,   // PBRWaterParams UBO
		WATER_COMP_BINDING_SCENE_GBUF2   = 3,   // 主场景 GBuffer2（worldPos.xyz + linearDepth.w）
		WATER_COMP_BINDING_REFLECTION    = 4,   // WaterSSR/反射结果
		WATER_COMP_BINDING_REFRACTION_DATA = 5, // xy=uvOffset, z=refracted depth, w=isWater
		WATER_COMP_BINDING_GBUF_SCATTER  = 6,
		WATER_COMP_BINDING_GBUF_ABSORPTION = 7,
		WATER_COMP_BINDING_VOLUME_COLOR  = 8,
		WATER_COMP_BINDING_VOLUME_TRANSMITTANCE = 9,
		WATER_COMP_BINDING_VOLUME_DEPTH  = 10,
		WATER_COMP_BINDING_SCENE_COLOR   = 11,
		WATER_COMP_BINDING_CASCADE_SHADOW = 12,
		WATER_COMP_BINDING_SSR_PARAMS = 14, // 借用当前帧既有 SSR 参数，无第二份快照。
	};

	// --- Hair Composite Pass（Set 1）---
	enum HairCompositePassBinding : uint32_t
	{
		HAIR_COMP_BINDING_COLOR = 0,
        HAIR_COMP_BINDING_OPTICAL_DEPTH = 1,
	};

	// --- Hair Lighting Pass（Set 1）---
	enum HairLightingPassBinding : uint32_t
	{
		HAIR_LIGHTING_BINDING_LAYER_DEPTHS = 1,
		HAIR_LIGHTING_BINDING_PUNCTUAL_SHADOW = 2,
		HAIR_LIGHTING_BINDING_CASCADE_SHADOW = 3,
        HAIR_LIGHTING_BINDING_IES = 4,
        HAIR_LIGHTING_BINDING_GI_IRRADIANCE = 5,
        HAIR_LIGHTING_BINDING_GI_VISIBILITY = 6,
        HAIR_LIGHTING_BINDING_GI_STATE = 7,
        HAIR_LIGHTING_BINDING_GI_LAYOUT = 8,
        HAIR_LIGHTING_BINDING_SKY_DIFFUSE = 9,
        HAIR_LIGHTING_BINDING_OPAQUE_DEPTH = 10,
	};

	// --- Transmission Glass Pass（Set 1）---
	enum TransmissionGlassPassBinding : uint32_t
	{
		TRANSMISSION_GLASS_BINDING_OPAQUE_SCENE_COLOR = 0,
		TRANSMISSION_GLASS_BINDING_SSR_REFLECTION = 1,
		TRANSMISSION_GLASS_BINDING_OPAQUE_DEPTH = 2,
		TRANSMISSION_GLASS_BINDING_CASCADE_SHADOW = 3,
		TRANSMISSION_GLASS_BINDING_PUNCTUAL_SHADOW = 4,
	};

	// --- Water SSR Compute（Set 0）- W-12 ---
	enum WaterSSRComputeBinding : uint32_t
	{
		WATER_SSR_BINDING_GBUF_NORMAL  = 0,   // WaterGBuf Normal (sampler2D)
		WATER_SSR_BINDING_GBUF_DEPTH   = 1,   // WaterGBuf LinearDepth (sampler2D)
		WATER_SSR_BINDING_SCENE_HZB    = 2,   // 场景 HZB mip chain (sampler2D)
		WATER_SSR_BINDING_SCENE_GBUF2  = 3,   // 场景 GBuffer2 (sampler2D)
		WATER_SSR_BINDING_SCENE_COLOR  = 4,   // 场景 SceneColor (sampler2D)
		WATER_SSR_BINDING_PARAMS       = 5,   // WaterSSRParams UBO
		WATER_SSR_BINDING_REFLECTION_OUT = 6, // Reflection RGBA16F (storage image)
	};

	// --- Water Refraction Compute（Set 0）- W-13 ---
	enum WaterRefractionComputeBinding : uint32_t
	{
		WATER_REFRACTION_BINDING_GBUF_NORMAL  = 0,
		WATER_REFRACTION_BINDING_GBUF_DEPTH   = 1,
		WATER_REFRACTION_BINDING_SCENE_GBUF2  = 2,
		WATER_REFRACTION_BINDING_THICKNESS    = 3,
		WATER_REFRACTION_BINDING_PARAMS       = 4,
		WATER_REFRACTION_BINDING_REFRACTION_DATA_OUT = 5,
	};


	// --- Water Thickness Compute（Set 0）- W-16 ---
	enum WaterThicknessComputeBinding : uint32_t
	{
		WATER_THICKNESS_BINDING_GBUF_DEPTH  = 0,
		WATER_THICKNESS_BINDING_SCENE_GBUF2 = 1,
		WATER_THICKNESS_BINDING_PARAMS      = 2,
		WATER_THICKNESS_BINDING_THICKNESS_OUT = 3,
	};

	enum WaterVolumeComputeBinding : uint32_t
	{
		WATER_VOLUME_BINDING_GBUF_NORMAL = 0,
		WATER_VOLUME_BINDING_GBUF_DEPTH = 1,
		WATER_VOLUME_BINDING_GBUF_SCATTER = 2,
		WATER_VOLUME_BINDING_GBUF_ABSORPTION = 3,
		WATER_VOLUME_BINDING_THICKNESS = 4,
		WATER_VOLUME_BINDING_SCENE_GBUF2 = 5,
		WATER_VOLUME_BINDING_REFRACTION_DATA = 6,
		WATER_VOLUME_BINDING_PARAMS = 7,
		WATER_VOLUME_BINDING_COLOR_OUT = 8,
		WATER_VOLUME_BINDING_TRANSMITTANCE_OUT = 9,
		WATER_VOLUME_BINDING_DEPTH_OUT = 10,
		WATER_VOLUME_BINDING_BACKGROUND_PYRAMID = 11,
		WATER_VOLUME_BINDING_CASCADE_SHADOW = 12,
	};

	enum WaterVolumeFilterComputeBinding : uint32_t
	{
		WATER_VOLUME_FILTER_BINDING_GBUF_DEPTH = 0,
		WATER_VOLUME_FILTER_BINDING_RAW_COLOR = 1,
		WATER_VOLUME_FILTER_BINDING_RAW_TRANSMITTANCE = 2,
		WATER_VOLUME_FILTER_BINDING_RAW_DEPTH = 3,
		WATER_VOLUME_FILTER_BINDING_PARAMS = 4,
		WATER_VOLUME_FILTER_BINDING_COLOR_OUT = 5,
		WATER_VOLUME_FILTER_BINDING_TRANSMITTANCE_OUT = 6,
		WATER_VOLUME_FILTER_BINDING_DEPTH_OUT = 7,
	};

	// --- Ray Tracing Pass ---
	enum RayTracingPassBinding : uint32_t
	{
		RT_BINDING_TLAS                  = 0,
		RT_BINDING_RESULT_IMAGE          = 1,
		RT_BINDING_HIT_POSITION          = 2,
		RT_BINDING_VERTEX_BUFFERS        = 3,
		RT_BINDING_INDEX_BUFFERS         = 4,
		RT_BINDING_INSTANCE_DATA         = 5,
		RT_BINDING_HIT_NORMAL            = 6,
		RT_BINDING_INSTANCE_TEX_INDEX    = 7,
		RT_BINDING_HIT_ALBEDO_ROUGHNESS  = 8,
	};

	// ====================================================================
	// Generic Pass Binding Slots (transitional)
	// For legacy code that creates one-off descriptor set layouts outside
	// the factory. Prefer per-pass binding enums for new / migrated code.
	// ====================================================================
	namespace PassBinding
	{
		// Sampled textures (COMBINED_IMAGE_SAMPLER)
		static constexpr uint32_t TEXTURE_0  = 0;
		static constexpr uint32_t TEXTURE_1  = 1;
		static constexpr uint32_t TEXTURE_2  = 2;
		static constexpr uint32_t TEXTURE_3  = 3;
		static constexpr uint32_t TEXTURE_4  = 4;
		static constexpr uint32_t TEXTURE_5  = 5;
		static constexpr uint32_t TEXTURE_6  = 6;
		static constexpr uint32_t TEXTURE_7  = 7;
		static constexpr uint32_t TEXTURE_8  = 8;
		static constexpr uint32_t TEXTURE_9  = 9;
		static constexpr uint32_t TEXTURE_10 = 10;
		static constexpr uint32_t TEXTURE_11 = 11;

		// Storage images (UAV)
		static constexpr uint32_t UAV_IMAGE   = 0;
		static constexpr uint32_t UAV_IMAGE_0 = 1;
		static constexpr uint32_t UAV_IMAGE_1 = 2;
		static constexpr uint32_t UAV_IMAGE_2 = 3;
		static constexpr uint32_t UAV_IMAGE_3 = 4;
		static constexpr uint32_t UAV_IMAGE_4 = 5;
		static constexpr uint32_t UAV_IMAGE_5 = 6;

		// Uniform buffers (constant buffers)
		static constexpr uint32_t CBUFFER_0 = 0;
		static constexpr uint32_t CBUFFER_1 = 1;
		static constexpr uint32_t CBUFFER_2 = 2;
		static constexpr uint32_t CBUFFER_3 = 3;
		static constexpr uint32_t CBUFFER_4 = 4;
		static constexpr uint32_t CBUFFER_5 = 5;
		static constexpr uint32_t CBUFFER_6 = 6;

		// Storage buffers
		static constexpr uint32_t BUFFER_0  = 0;
		static constexpr uint32_t BUFFER_1  = 1;
		static constexpr uint32_t BUFFER_2  = 2;
		static constexpr uint32_t BUFFER_3  = 3;
		static constexpr uint32_t BUFFER_4  = 4;
		static constexpr uint32_t BUFFER_5  = 5;
		static constexpr uint32_t BUFFER_6  = 6;
		static constexpr uint32_t BUFFER_7  = 7;
		static constexpr uint32_t BUFFER_8  = 8;
		static constexpr uint32_t BUFFER_9  = 9;
		static constexpr uint32_t BUFFER_10 = 10;
		static constexpr uint32_t BUFFER_11 = 11;

		// Input attachments
		static constexpr uint32_t INPUT_ATTACHMENT_0 = 0;
		static constexpr uint32_t INPUT_ATTACHMENT_1 = 1;
		static constexpr uint32_t INPUT_ATTACHMENT_2 = 2;
		static constexpr uint32_t INPUT_ATTACHMENT_3 = 3;
		static constexpr uint32_t INPUT_ATTACHMENT_4 = 4;

		// Acceleration structures (ray tracing)
		static constexpr uint32_t TLAS_0 = 0;
	}

	// ====================================================================
	// Universal stage flags for Set 0 bindings
	// We use broad stage flags for global descriptors to prevent "shader cannot read data"
	// issues when a new shader stage decides to access a global UBO/SSBO.
	static constexpr VkShaderStageFlags GLOBAL_STAGES =
		VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT |
		VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_RAYGEN_BIT_KHR |
		VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
		VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
		VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;

	static constexpr VkShaderStageFlags CAMERA_STAGES = GLOBAL_STAGES;
	static constexpr VkShaderStageFlags LIGHTS_STAGES = GLOBAL_STAGES;
	static constexpr VkShaderStageFlags MATERIAL_STAGES = GLOBAL_STAGES;
	static constexpr VkShaderStageFlags IBL_STAGES = GLOBAL_STAGES;
	static constexpr VkShaderStageFlags BINDLESS_TEX_STAGES = GLOBAL_STAGES;

	// ====================================================================
	// Layout Factory
	// ====================================================================
	class VansDescriptorSetLayoutFactory
	{
	public:
		// ==============================================
		// Set 0: Global (universal - same for all pipelines)
		// ==============================================

		// ==============================================
		// Set 1: Per-Pass (one creator per pass type)
		// All pass layouts are now created via CreateAndAllocate_* methods below.
		// ==============================================

		// ==============================================
		// Set 2: Per-Object (geometry passes only)
		// ==============================================

		// Cleanup
		static void DestroyLayout(VkDevice device, VkDescriptorSetLayout& layout);

		static bool CreateAndAllocate_Custom(
			const std::vector<VkDescriptorSetLayoutBinding>& bindings,
			VkDescriptorSetLayout& outLayout,
			std::vector<VkDescriptorSet>& outSets,
			uint32_t setCount = 1);

		// ==============================================
		// Combined Layout Creation + Set Allocation
		// Uses VansVKDescriptorManager internally.
		// ==============================================
		static std::vector<VkDescriptorSetLayoutBinding> GlobalBindings(uint32_t maxBindlessTextures = MAX_BINDLESS_TEXTURES);
		static void CreateAndAllocate_Global(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t maxBindlessTextures = MAX_BINDLESS_TEXTURES, uint32_t setCount = 1);
		static void CreateAndAllocate_Object(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_VertexDeformation(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_PostProcess(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_DeferredLighting(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_Empty(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_Terrain(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
        static void CreateAndAllocate_GTAODepth(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount);
        static void CreateAndAllocate_GTAOMain(VkDescriptorSetLayout& outLayout,
            std::vector<VkDescriptorSet>& outSets, uint32_t setCount);
        static void CreateAndAllocate_GTAODenoise(VkDescriptorSetLayout& outLayout,
            std::vector<VkDescriptorSet>& outSets, uint32_t setCount);
		static void CreateAndAllocate_SSGI(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1, bool directional = false, bool partitioned = false, bool splitReconstruction = false);
		static void CreateAndAllocate_SSGIProbeCache(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 2, bool directional = false, bool partitioned = false);
        static void CreateAndAllocate_SSGIClipmapFilter(VkDescriptorSetLayout& outLayout,
            std::vector<VkDescriptorSet>& outSets,uint32_t setCount);
		static void CreateAndAllocate_ScreenSpaceShadow(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_CascadeShadowMinMax(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount);
		static void CreateAndAllocate_SSGITemporal(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 2);
		static void CreateAndAllocate_SSGIAtrous(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets,
			uint32_t setCount, bool captureCoverage);
		static void CreateAndAllocate_AmbientSkyCache(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static bool CreateAndAllocate_Atmosphere(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
        static bool CreateAndAllocate_SceneMediaResolve(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount);
		static void CreateAndAllocate_SSR_Trace(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_SSR_TemporalAA(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_HIZ(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t mipCount);
		static void CreateAndAllocate_HIZSeed(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_MainCameraHiZCull(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static bool CreateAndAllocate_GIRTPreview(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static bool CreateAndAllocate_GIPointLight(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static bool CreateAndAllocate_GIVisibilityUpdate(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_RayTracing(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_SkinTexture(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_ClothTexture(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_HairTexture(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_SubsurfaceTexture(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_GrassTexture(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_VegetationBoneSim(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_VegetationDraw(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_VegetationCull(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_VegetationTreeWind(VkDescriptorSetLayout& outLayout,std::vector<VkDescriptorSet>& outSets,uint32_t setCount);
		static void CreateAndAllocate_VegetationTreeDraw(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_VegetationTreeCull(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_TileLightBuild(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_PunctualShadowDebug(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		// 贴花 Pass Set 1：仅绑定 GBuffer2 用于世界坐标重建
		static void CreateAndAllocate_DecalPass(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);

		// --- 水面 Pass Layouts ---
		// Water GBuffer Pass Set 1：WaterGBufferParams UBO（CDLOD LOD 参数）
		static void CreateAndAllocate_WaterGBuffer(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_PcgSplineField(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		// Water Wave Compute Set 0：WaterGBufferParams UBO + 位移 Storage Image
		static void CreateAndAllocate_WaterWaveCompute(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_WaterFlowMapCompute(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		// Water Composite Pass Set 1：WaterGBuf_Normal + WaterGBuf_LinearDepth + Params UBO
		static void CreateAndAllocate_WaterComposite(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		// Hair Composite Pass Set 1：HairVis0(albedo + coverage)
        static bool CreateAndAllocate_HairDebug(VkDescriptorSetLayout& outLayout,
            std::vector<VkDescriptorSet>& outSets, uint32_t setCount);
		static void CreateAndAllocate_HairComposite(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		// Hair Lighting Pass Set 1：HairVis0-3 visibility buffers
		static void CreateAndAllocate_HairLighting(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		// Transmission Glass Pass Set 1：opaque scene color snapshot for screen-space refraction
		static void CreateAndAllocate_TransmissionGlass(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		// Phase 2 独立 CS Layouts
		static void CreateAndAllocate_WaterSSRCompute(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_WaterRefractionCompute(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_WaterThicknessCompute(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_WaterVolumeCompute(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_WaterVolumeFilterCompute(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);

		// --- 后处理 Compute Pass Layouts ---
		static void CreateAndAllocate_ExposureLuminance(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_ExposureAdapt(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_BloomPrefilter(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_BloomDownsample(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_BloomUpsample(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_BloomShape(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
		static void CreateAndAllocate_DepthOfField(VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount = 1);
	};
}
