#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansDescriptorSetLayouts.h"
#include "../../../../EngineAssets/Shaders/Terrain/PcgRvtDecalLayout.h"
#include "../TransparencyCore/VansTransparencyCaptureLayout.h"
#include "../../../../EngineAssets/Shaders/Terrain/TerrainRvtLayout.h"
#include "../../../../EngineAssets/Shaders/SSGI/SSGIReconstructSplitPolicy.h"

static_assert(VansGraphics::GLOBAL_BINDING_TRANSPARENCY_PARAMETERS == VANS_TRANSPARENCY_BINDING_PARAMETERS);
static_assert(VansGraphics::GLOBAL_BINDING_TRANSPARENCY_KEYS == VANS_TRANSPARENCY_BINDING_FRONT_KEYS);
static_assert(VansGraphics::GLOBAL_BINDING_TRANSPARENCY_RECORDS == VANS_TRANSPARENCY_BINDING_RECORDS);
static_assert(VansGraphics::GLOBAL_BINDING_TRANSPARENCY_METADATA == VANS_TRANSPARENCY_BINDING_METADATA);
static_assert(VansGraphics::GLOBAL_BINDING_TRANSPARENCY_MEASUREMENT == VANS_TRANSPARENCY_BINDING_MEASUREMENT);
#include "../../AssetCore/VansRenderPassAsset.h"
#include "VansVKDescriptorManager.h"
#include "../ShadowCore/VansPunctualShadowTypes.h"
#include "../BRDFData/VansLightCookie.h"
#include "../GICore/VansGISettings.h"
#include "../ReflectionProbeCore/VansReflectionProbePageLayout.h"
#include <cassert>

namespace VansGraphics
{

// ============================================================
// Helper: create layout + allocate N descriptor sets
// ============================================================
static bool CreateLayoutAndAllocateSets(
	const std::vector<VkDescriptorSetLayoutBinding>& bindings,
	VkDescriptorSetLayout& outLayout,
	std::vector<VkDescriptorSet>& outSets,
	uint32_t setCount,
	VansDescriptorLifetimeRole lifetimeRole = VansDescriptorLifetimeRole::PassPersistent)
{
	if (!VansVKDescriptorManager::GetInstance()->CreateDesciptorSetLayout(bindings, outLayout))
	{
		outSets.clear();
		return false;
	}

	std::vector<VkDescriptorSetLayout> layouts(setCount, outLayout);
	if (!VansVKDescriptorManager::GetInstance()->AllocateDescriptorSet(layouts, outSets, lifetimeRole))
	{
		outSets.clear();
		return false;
	}
	return true;
}

bool VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
	const std::vector<VkDescriptorSetLayoutBinding>& bindings,
	VkDescriptorSetLayout& outLayout,
	std::vector<VkDescriptorSet>& outSets,
	uint32_t setCount)
{
	if (!VansVKDescriptorManager::GetInstance()->CreateDesciptorSetLayout(bindings, outLayout))
		return false;

	std::vector<VkDescriptorSetLayout> layouts(setCount, outLayout);
	if (!VansVKDescriptorManager::GetInstance()->AllocateDescriptorSet(
		layouts, outSets, VansDescriptorLifetimeRole::ScenePersistent))
		return false;

	return true;
}

bool VansDescriptorSetLayoutFactory::CreateAndAllocate_Atmosphere(
	VkDescriptorSetLayout& outLayout,
	std::vector<VkDescriptorSet>& outSets,
	uint32_t setCount)
{
	constexpr VkShaderStageFlags compute = VK_SHADER_STAGE_COMPUTE_BIT;
	const std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{ ATMOSPHERE_BINDING_TRANSMITTANCE_LUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute, nullptr },
		{ ATMOSPHERE_BINDING_MULTI_SCATTERING_LUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute, nullptr },
		{ ATMOSPHERE_BINDING_SKY_VIEW_LUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute, nullptr },
		{ ATMOSPHERE_BINDING_AERIAL_SCATTERING, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute, nullptr },
		{ ATMOSPHERE_BINDING_AERIAL_OPTICAL_DEPTH, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute, nullptr },
		{ ATMOSPHERE_BINDING_AERIAL_CLEAR_SCATTERING_OUTPUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute, nullptr },
	};

	return CreateAndAllocate_Custom(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Set 0: Global Layout (universal across all pipelines)
// ============================================================
bool VansDescriptorSetLayoutFactory::CreateAndAllocate_SceneMediaResolve(
    VkDescriptorSetLayout& outLayout,std::vector<VkDescriptorSet>& outSets,uint32_t setCount)
{
    constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
    return CreateAndAllocate_Custom({
        {SCENE_MEDIA_BINDING_SURFACE_COLOR,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_HAIR_STATISTICS,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_CLOUD_PARAMETERS,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_CLOUD_MAIN_NOISE,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_CLOUD_DETAIL_NOISE,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_RAW_BACKGROUND,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_DEPTH,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_BACKGROUND_COLOR,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_WATER_NORMAL,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_WATER_POSITION_DEPTH,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_MEDIA_INJECTION,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_CLEAR_AERIAL,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_HAIR_DEPTHS,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_GBUFFER_POSITION,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
        {SCENE_MEDIA_BINDING_VIEW_BACKGROUND,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr}
    },outLayout,outSets,setCount);
}

std::vector<VkDescriptorSetLayoutBinding> VansDescriptorSetLayoutFactory::GlobalBindings(uint32_t maxBindlessTextures)
{
	return {
        { GLOBAL_BINDING_SKY_LIGHTING, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, GLOBAL_STAGES, nullptr },
		// binding 0: Camera UBO
		{GLOBAL_BINDING_CAMERA_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 CAMERA_STAGES, nullptr},
		// binding 1: Lights SSBO (changed from UBO to SSBO to support MAX_POINT_LIGHTS=64)
		{GLOBAL_BINDING_LIGHTS_UBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 LIGHTS_STAGES, nullptr},
		// binding 2: Material SSBO
		{GLOBAL_BINDING_MATERIAL_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 MATERIAL_STAGES, nullptr},
		// binding 3: BRDF LUT
		{GLOBAL_BINDING_BRDF_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 IBL_STAGES, nullptr},
		// binding 4: Pre-convolved diffuse environment
		{GLOBAL_BINDING_PRECONV_DIFFUSE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 IBL_STAGES, nullptr},
		// binding 5: Pre-convolved specular environment
		{GLOBAL_BINDING_PRECONV_SPECULAR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 IBL_STAGES, nullptr},
		// binding 6: SH coefficients buffer
		{GLOBAL_BINDING_SH_COEFFICIENTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 IBL_STAGES, nullptr},
		// binding 7: Skin pre-integrated BSDF LUT
		{GLOBAL_BINDING_SKIN_BSDF_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 IBL_STAGES, nullptr},
		// binding 8: Cloth pre-integrated BRDF LUT
		{GLOBAL_BINDING_CLOTH_BRDF_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 IBL_STAGES, nullptr},
		// binding 9: TileLight Header SSBO (readonly in shaders)
		{GLOBAL_BINDING_TILE_LIGHT_GRID,    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 GLOBAL_STAGES, nullptr},
		// binding 10: TileLight Index SSBO (readonly in shaders)
		{GLOBAL_BINDING_TILE_LIGHT_INDICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 GLOBAL_STAGES, nullptr},
		// binding 11: Area-light LTC matrix LUT (RGBA16F 64x64)
		{GLOBAL_BINDING_LTC1_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 IBL_STAGES, nullptr},
		// binding 12: Area-light LTC amplitude/Fresnel LUT (RGBA16F 64x64)
		{GLOBAL_BINDING_LTC2_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 IBL_STAGES, nullptr},
		// bindings 13/14: local reflection probes
		{GLOBAL_BINDING_REFLECTION_PROBE_SPECULAR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ReflectionProbeMaxTexturePages,
		 IBL_STAGES | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GLOBAL_BINDING_REFLECTION_PROBE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 IBL_STAGES | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		// binding 15: custom material payload SSBO
		{GLOBAL_BINDING_CUSTOM_MATERIAL_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 MATERIAL_STAGES, nullptr},
		// binding 16: cloth extension payload SSBO (same materialIndex as binding 2)
		{GLOBAL_BINDING_CLOTH_MATERIAL_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 MATERIAL_STAGES, nullptr},
		// binding 17: tree leaf extension payload SSBO (same materialIndex as binding 2)
		{GLOBAL_BINDING_TREE_LEAF_MATERIAL_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 MATERIAL_STAGES, nullptr},
		// binding 18: skin extension payload SSBO (same materialIndex as binding 2)
		{GLOBAL_BINDING_SKIN_MATERIAL_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 MATERIAL_STAGES, nullptr},
		// binding 19: skin profile pre-integrated LUT array
		{GLOBAL_BINDING_SKIN_PROFILE_LUT_ARRAY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 IBL_STAGES, nullptr},
		{GLOBAL_BINDING_ATMOSPHERE_STATIC_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_ATMOSPHERE_FRAME_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_TRANSMITTANCE_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_MULTI_SCATTERING_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_SKY_VIEW_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_AERIAL_SCATTERING, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_AERIAL_OPTICAL_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_CLOUD_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_CLOUD_RESULT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_LOCAL_MEDIA_SCATTERING, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_LOCAL_MEDIA_OPTICAL_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_LOCAL_MEDIA_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_VOLUMETRIC_CLOUD_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_CLOUD_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_CLOUD_OPTICAL_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_REFLECTION_PROBE_INDEX, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 IBL_STAGES | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GLOBAL_BINDING_LIGHT_COOKIE_TEXTURES, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VANS_LIGHT_COOKIE_COUNT, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GLOBAL_BINDING_LIGHT_COOKIE_DATA, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GLOBAL_BINDING_GRASS_ENERGY_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, IBL_STAGES, nullptr},
		{GLOBAL_BINDING_SURFACE_WEATHER_FRAME_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 GLOBAL_STAGES, nullptr},
		{GLOBAL_BINDING_SURFACE_WEATHER_RIPPLE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
			 GLOBAL_STAGES, nullptr},
        {GLOBAL_BINDING_PROJECT_RENDER_TEXTURES, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            Vans::VansProjectRenderTextureSlotCount, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr},
		{GLOBAL_BINDING_CLOTH_LIGHTING_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, IBL_STAGES, nullptr},
		{GLOBAL_BINDING_TRANSPARENCY_PARAMETERS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GLOBAL_BINDING_TRANSPARENCY_KEYS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GLOBAL_BINDING_TRANSPARENCY_RECORDS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GLOBAL_BINDING_TRANSPARENCY_METADATA, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GLOBAL_BINDING_RAIN_TRANSPORT_PARAMETERS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GLOBAL_BINDING_TRANSPARENCY_MEASUREMENT, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
            VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GLOBAL_BINDING_WORLD_SHADOW_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
            VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GLOBAL_BINDING_WORLD_SHADOW_VIEW, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
            VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GLOBAL_BINDING_PUNCTUAL_SHADOW_RAW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            VANS_PUNCTUAL_SHADOW_ATLAS_COUNT, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		// binding 50: Bindless PBR textures (fixed max count, no variable descriptor)
		{GLOBAL_BINDING_BINDLESS_TEXTURES, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		 maxBindlessTextures, BINDLESS_TEX_STAGES, nullptr},
	};

	}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_Global(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets,
	uint32_t maxBindlessTextures, uint32_t setCount)
{
	const auto bindings = GlobalBindings(maxBindlessTextures);
	// 为每个 binding 设置标志位：bindless 纹理数组（最后一项）支持 UPDATE_AFTER_BIND，
	// 且允许只写入实际使用的前 N 个 descriptor，避免未填满 MAX_BINDLESS_TEXTURES 时的动态索引风险。
	std::vector<VkDescriptorBindingFlags> bindingFlags(bindings.size(), 0);
    // 透明记录仅在启用域读取；关闭时不要求占位资源。
    for(std::size_t i=0;i<bindings.size();++i)
        if ((bindings[i].binding >= GLOBAL_BINDING_TRANSPARENCY_PARAMETERS &&
            bindings[i].binding <= GLOBAL_BINDING_TRANSPARENCY_METADATA) ||
            bindings[i].binding == GLOBAL_BINDING_TRANSPARENCY_MEASUREMENT)
            bindingFlags[i]|=VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
	bindingFlags.back() =
		VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
		VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;

	if (!VansVKDescriptorManager::GetInstance()->CreateDesciptorSetLayoutWithFlags(
		bindings, bindingFlags,
		VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT,
		outLayout))
	{
		outSets.clear();
		return;
	}

	std::vector<VkDescriptorSetLayout> layouts(setCount, outLayout);
	VansVKDescriptorManager::GetInstance()->AllocateDescriptorSet(
		layouts, outSets, VansDescriptorLifetimeRole::GlobalPersistent);
}

// ============================================================
// Set 2: Per-Object Layout (scene transforms + sorted draw-instance records)
// Shared by all geometry nodes (opaque, transparent, shadow, terrain).
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_Object(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// binding 0: Instance Transform SSBO (all nodes index into this)
		// Fragment stage 也需要访问（贴花 pass 在 fragment shader 中读取 ModelMatrix 做 OBB 测试）
		{OBJECT_BINDING_TRANSFORM_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 1: Draw submission records. Fragment data is forwarded through a flat varying.
		{OBJECT_BINDING_DRAW_INSTANCE_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::ScenePersistent);
}

// ============================================================
// Set 3: Vertex Deformation Layout (3 bindings: Bone IDs + Bone Matrices + Bone Weights)
// Geometry nodes with skeletal skinning bind real buffers; static nodes bind shared dummy buffers.
// Each submesh gets its own bone ID and weight buffers, so no offset is needed.
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_VertexDeformation(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// binding 0: Per-vertex Bone IDs SSBO (ivec4 per vertex, per-submesh)
		{VERTEX_DEFORMATION_BINDING_BONEID_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		// binding 1: Bone Matrices SSBO (mat4[MAX_BONES])
		{VERTEX_DEFORMATION_BINDING_BONE_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		// binding 2: Per-vertex Bone Weights SSBO (vec4 per vertex, per-submesh)
		{VERTEX_DEFORMATION_BINDING_BONEWEIGHT_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		// binding 3: Previous-frame Bone Matrices SSBO (mat4[MAX_BONES])
		{VERTEX_DEFORMATION_BINDING_PREVIOUS_BONE_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
         VK_SHADER_STAGE_VERTEX_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::ScenePersistent);
}


void VansDescriptorSetLayoutFactory::DestroyLayout(VkDevice device, VkDescriptorSetLayout& layout)
{
	(void)device;
	VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(layout);
}

// ============================================================
// Combined Layout + Set Allocation Methods
// ============================================================

void VansDescriptorSetLayoutFactory::CreateAndAllocate_PostProcess(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// binding 0: Display-resolution HDR unified-upscaler output.
		{POSTPROCESS_BINDING_COLOR_INPUT,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 1：Bloom 合成结果（Compute 前序输出）
		{POSTPROCESS_BINDING_BLOOM_RESULT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{POSTPROCESS_BINDING_EXPOSURE_VAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 3：后处理参数 UBO（Exposure / Bloom / ToneMapping / ColorGrading）
		{POSTPROCESS_BINDING_PP_PARAMS,    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {POSTPROCESS_BINDING_MOTION_INPUT,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {POSTPROCESS_BINDING_DEPTH_INPUT,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {POSTPROCESS_BINDING_LUMINANCE_INPUT,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Bloom Prefilter Compute：SceneColorHDR → 半分辨率预滤
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomPrefilter(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{BLOOM_PREFILTER_BINDING_SRC,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{BLOOM_PREFILTER_BINDING_DST,    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{BLOOM_PREFILTER_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Bloom Downsample Compute（每级共用同一 Layout）：SRC → DST 下采样
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomDownsample(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{BLOOM_DOWNSAMPLE_BINDING_SRC, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{BLOOM_DOWNSAMPLE_BINDING_DST, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Bloom Upsample Compute（每级共用同一 Layout）：SRC_LO + SRC_HI → DST
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomUpsample(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{BLOOM_UPSAMPLE_BINDING_SRC_LO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{BLOOM_UPSAMPLE_BINDING_SRC_HI, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{BLOOM_UPSAMPLE_BINDING_DST,    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{BLOOM_UPSAMPLE_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Bloom Shape Compute：标准 Bloom → 形状化 Bloom 输出
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomShape(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{BLOOM_SHAPE_BINDING_SRC,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{BLOOM_SHAPE_BINDING_DST,    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{BLOOM_SHAPE_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{BLOOM_SHAPE_BINDING_STREAK, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}


void VansDescriptorSetLayoutFactory::CreateAndAllocate_DeferredLighting(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// GBuffer 在独立 pass 中生成，Deferred 通过采样器读取。
		{DEFERRED_BINDING_GBUFFER_0,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_GBUFFER_1,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_GBUFFER_2,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_GBUFFER_3,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_DEPTH,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// Screen-space lighting inputs. Binding 13 is intentionally unused:
		// media composition is owned by Scene Media Background Resolve.
		{DEFERRED_BINDING_GTAO,  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_SSGI,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_SSR,  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_SHADOW_MAP,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_PUNCTUAL_SHADOW,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VANS_PUNCTUAL_SHADOW_ATLAS_COUNT, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_SH_R, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_SH_G, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_SH_B, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_SCREEN_SPACE_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// 面光源发光贴图数组 (binding 15, sampler2DArray)
		{DEFERRED_BINDING_RECT_LIGHT_EMISSIVE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// IES profile 纹理数组 (binding 16, sampler2DArray, R16F)
		{DEFERRED_BINDING_IES_PROFILES, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// HZB mip 0 is sampled by per-light screen-space contact shadows in Deferred.frag.
		{DEFERRED_BINDING_SCREEN_SPACE_SHADOW_HIZ, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// Shared screen-space shadow parameters used by deferred punctual contact shadows.
		{DEFERRED_BINDING_SCREEN_SPACE_SHADOW_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// Shared DDGI region parameters and direct atlas sampling resources used by Deferred probe-only diagnostics.
		{DEFERRED_BINDING_GI_INFO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_GI_VISIBILITY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_GI_IRRADIANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_GI_PROBE_STATE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kGIMaximumRegionCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_DECAL_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_DECAL_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_DECAL_ROUGHNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_GI_PROBE_LAYOUT, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_GI_RECEIVER_VISIBILITY, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_AMBIENT_SKY_CACHE_X, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_AMBIENT_SKY_CACHE_Y, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_AMBIENT_SKY_CACHE_Z, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{DEFERRED_BINDING_AMBIENT_SKY_CACHE_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_TREE_LOCAL_VISIBILITY,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_DepthOfField(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{DOF_BINDING_SRC_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{DOF_BINDING_GBUFFER2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{DOF_BINDING_DST_COLOR, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{DOF_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}



void VansDescriptorSetLayoutFactory::CreateAndAllocate_GTAODepth(
    VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
    std::vector<VkDescriptorSetLayoutBinding> bindings = {
        { GTAO_DEPTH_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_DEPTH_SOURCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_DEPTH_RESULT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
    };
    CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_GTAOMain(
    VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
    std::vector<VkDescriptorSetLayoutBinding> bindings = {
        { GTAO_MAIN_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_MAIN_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_MAIN_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_MAIN_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_MAIN_RAW, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_MAIN_EDGES, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
    };
    CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_GTAODenoise(
    VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
    std::vector<VkDescriptorSetLayoutBinding> bindings = {
        { GTAO_DENOISE_RAW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_DENOISE_EDGES, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_DENOISE_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_DENOISE_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_DENOISE_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { GTAO_DENOISE_RESULT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
    };
    CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_SSGI(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount, bool directional, bool partitioned, bool splitReconstruction)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{SSGI_BINDING_NORMAL,      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_COLOR,       VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_POSITION,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_SKY_DIFFUSE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_RESULT,      VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_INFO_UBO,    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_MATERIAL,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_GI_IRRADIANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_GI_VISIBILITY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_GI_PROBE_STATE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_PROBE_CACHE_RADIANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_BINDING_PROBE_CACHE_SURFACE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {27u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {26u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {25u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {28u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
    if(directional)
    {
        bindings.push_back({SSGI_BINDING_DEPTH,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({SSGI_BINDING_HIZ_DEPTH,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({31u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,kGIMaximumRegionCount,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({35u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({36u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,kGIMaximumRegionCount,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    }
    if(partitioned)for(uint32_t binding:{37u,38u})bindings.push_back({binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    if(partitioned)bindings.push_back({40u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,2u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    if(splitReconstruction)bindings.push_back({SSGI_SPLIT_RECONSTRUCT_MASK_BINDING,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_SSGIProbeCache(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount, bool directional, bool partitioned)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{SSGI_PROBE_CACHE_BINDING_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_SKY_DIFFUSE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_OUTPUT_RADIANCE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_OUTPUT_SURFACE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_INFO_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_SCREEN_IRRADIANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_GI_VISIBILITY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_GI_PROBE_STATE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_PROBE_CACHE_BINDING_HIZ_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {SSGI_PROBE_CACHE_BINDING_HISTORY_SURFACE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {SSGI_PROBE_CACHE_BINDING_MOTION_VECTOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {SSGI_PROBE_CACHE_BINDING_HISTORY_INFO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {20u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {24u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {30u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
    if(directional)
    {
        bindings.push_back({31u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,kGIMaximumRegionCount,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({32u,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({33u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({34u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({35u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({36u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,kGIMaximumRegionCount,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    }
    if(!directional)
    {
        bindings.push_back({SSGI_PROBE_CACHE_BINDING_DIRECTIONS_OUTPUT,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({SSGI_PROBE_CACHE_BINDING_DIRECTIONS_HISTORY,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({SSGI_CLIPMAP_STATISTICS_BINDING,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    }
    if(partitioned)for(uint32_t binding:{37u,38u})bindings.push_back({binding,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_SSGIClipmapFilter(
    VkDescriptorSetLayout& outLayout,std::vector<VkDescriptorSet>& outSets,uint32_t setCount)
{
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for(uint32_t binding=0;binding<6u;++binding)
        bindings.push_back({binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    bindings.push_back({6u,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    bindings.push_back({7u,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    CreateLayoutAndAllocateSets(bindings,outLayout,outSets,setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_ScreenSpaceShadow(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{SSS_BINDING_NORMAL,   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSS_BINDING_GBUFFER2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSS_BINDING_HIZ,      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSS_BINDING_RESULT,   VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSS_BINDING_PARAMS,   VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSS_BINDING_CASCADE_DEPTH,   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSS_BINDING_CASCADE_COMPARE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSS_BINDING_CASCADE_MIN_MAX, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {SSS_BINDING_WORLD_SHADOW,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {SSS_BINDING_WORLD_SHADOW_PARAMS,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {SSS_BINDING_RECEIVER_MATERIAL,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {SSS_BINDING_TERRAIN_HEIGHT_OFFSET,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_CascadeShadowMinMax(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{CASCADE_MIN_MAX_BINDING_INPUT,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{CASCADE_MIN_MAX_BINDING_OUTPUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_SSGITemporal(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{SSGI_TEMPORAL_BINDING_POSITION,          VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_TEMPORAL_BINDING_MOTION_VECTOR,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_TEMPORAL_BINDING_HISTORY_GI,     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_TEMPORAL_BINDING_CURRENT_GI,     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_TEMPORAL_BINDING_ACCUMULATED_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_TEMPORAL_BINDING_INFO_UBO,       VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_TEMPORAL_BINDING_HISTORY_SURFACE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_TEMPORAL_BINDING_CURRENT_NORMAL,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_TEMPORAL_BINDING_CURRENT_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_TEMPORAL_BINDING_OUTPUT_SURFACE,  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_SSR_Trace(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{SSR_TRACE_BINDING_NORMAL,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TRACE_BINDING_ROUGHNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TRACE_BINDING_POSITION,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TRACE_BINDING_HIZ,       VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TRACE_BINDING_RESULT,       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TRACE_BINDING_HIT_DISTANCE,       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TRACE_BINDING_COLOR,     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TRACE_BINDING_MOTION,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_SSR_TemporalAA(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{SSR_TAA_BINDING_COLOR,         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TAA_BINDING_POSITION,      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TAA_BINDING_RESULT_A,      VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TAA_BINDING_RESULT_B,      VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TAA_BINDING_RESULT,        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSR_TAA_BINDING_MOTION_VECTOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {SSR_TAA_BINDING_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {SSR_TAA_BINDING_ROUGHNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {SSR_TAA_BINDING_SURFACE_A, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {SSR_TAA_BINDING_SURFACE_B, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {SSR_TAA_BINDING_HIT_DISTANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}



void VansDescriptorSetLayoutFactory::CreateAndAllocate_HIZ(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t mipCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{HIZ_BINDING_SOURCE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{HIZ_BINDING_RESULT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, mipCount, VansDescriptorLifetimeRole::PassPersistent);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_HIZSeed(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	// binding 0: GBuffer position 输入（采样器）
	// binding 1: HIZ mip 0 存储图输出（r32f 线性深度）
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{HIZ_SEED_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{HIZ_SEED_BINDING_HIZ_MIP0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::PassPersistent);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_Empty(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings;
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::ScenePersistent);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_Terrain(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// binding 0: height map used by every terrain geometry stage.
		{TERRAIN_BINDING_HEIGHT_MAP, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
		 VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{TERRAIN_BINDING_SPLATMAP_0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{TERRAIN_BINDING_SPLATMAP_1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{TERRAIN_BINDING_ALBEDO_ARRAY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, TERRAIN_MAX_LAYERS,
		 VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{TERRAIN_BINDING_NORMAL_ARRAY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, TERRAIN_MAX_LAYERS,
		 VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{TERRAIN_BINDING_ROUGHNESS_ARRAY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, TERRAIN_MAX_LAYERS,
		 VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		// binding 6: shared terrain geometry and material parameters.
		{TERRAIN_BINDING_PARAMS_UBO, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
		 VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT |
		 VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		// binding 7: tessellation density and the near-detail fade distance.
		{TERRAIN_BINDING_TESSELLATION_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
		 VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, nullptr},
		// binding 8: 逐帧材质参数：细分高度/渐隐及片元 AO 下限，复用同一 16B UBO。
		{TERRAIN_BINDING_MATERIAL_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{TERRAIN_BINDING_INTERACTION_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr},
		{TERRAIN_BINDING_INTERACTION_ALBEDO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{TERRAIN_BINDING_INTERACTION_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{TERRAIN_BINDING_INTERACTION_HEIGHT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr},
		{TERRAIN_RVT_ALBEDO_BINDING, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{TERRAIN_RVT_SURFACE_BINDING, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{TERRAIN_RVT_PAGE_TABLE_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::ScenePersistent);
}

bool VansDescriptorSetLayoutFactory::CreateAndAllocate_GIPointLight(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{GIPL_BINDING_HIT_POSITION,    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_HIT_NORMAL,      VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_RADIANCE,        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_EMISSION,        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_ENVIRONMENT_MAP, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_SHADOW_MAP,      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_PUNCTUAL_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VANS_PUNCTUAL_SHADOW_ATLAS_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_PBR_DATA,        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_GI_VISIBILITY,   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_IRRADIANCE_ATLAS,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GIPL_BINDING_RADIANCE_ATLAS,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GIPL_BINDING_PROBE_STATE,     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         kGIMaximumRegionCount, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{14u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {15u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GIPL_BINDING_RECT_EMISSIVE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GIPL_BINDING_LIGHTING_META, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GIPL_BINDING_LIGHTING_ORDER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {19u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {20u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {21u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {22u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {23u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	return CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::ScenePersistent);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_SSGIAtrous(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount, bool captureCoverage)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{SSGI_ATROUS_BINDING_INPUT_GI, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_ATROUS_BINDING_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_ATROUS_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_ATROUS_BINDING_MATERIAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{SSGI_ATROUS_BINDING_OUTPUT_GI, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	if (captureCoverage)
		bindings.push_back({SSGI_ATROUS_BINDING_FILTERED_COVERAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_AmbientSkyCache(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	const std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{AMBIENT_SKY_CACHE_OUTPUT_X, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{AMBIENT_SKY_CACHE_OUTPUT_Y, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{AMBIENT_SKY_CACHE_OUTPUT_Z, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{AMBIENT_SKY_CACHE_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::ScenePersistent);
}

bool VansDescriptorSetLayoutFactory::CreateAndAllocate_GIRTPreview(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{GI_RT_PREVIEW_BINDING_HIT_POSITION, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_RT_PREVIEW_BINDING_HIT_NORMAL, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_RT_PREVIEW_BINDING_HIT_PBR, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_RT_PREVIEW_BINDING_DIRECT_LIGHT, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_RT_PREVIEW_BINDING_RAY_SUMMARY, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_RT_PREVIEW_BINDING_SH_R, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_RT_PREVIEW_BINDING_SH_G, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_RT_PREVIEW_BINDING_SH_B, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_RT_PREVIEW_BINDING_OUTPUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{9u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {10u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	return CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::ScenePersistent);
}

bool VansDescriptorSetLayoutFactory::CreateAndAllocate_GIVisibilityUpdate(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{GI_VISIBILITY_BINDING_HIT_POSITION, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_VISIBILITY_BINDING_RESULT,       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_VISIBILITY_BINDING_RADIANCE,     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_VISIBILITY_BINDING_IRRADIANCE,   VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_VISIBILITY_BINDING_PROBE_STATE,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{GI_VISIBILITY_BINDING_WORK, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GI_VISIBILITY_BINDING_LAYOUT, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GI_VISIBILITY_BINDING_RADIANCE_ATLAS, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {GI_VISIBILITY_BINDING_SCATTER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	return CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::ScenePersistent);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_RayTracing(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{RT_BINDING_TLAS,                  VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr},
		{RT_BINDING_RESULT_IMAGE,          VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr},
		{RT_BINDING_HIT_POSITION,          VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1, VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr},
		{RT_BINDING_VERTEX_BUFFERS,        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,        500,    VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr},
		{RT_BINDING_INDEX_BUFFERS,         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,        500,    VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr},
		{RT_BINDING_INSTANCE_DATA,         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr},
		{RT_BINDING_HIT_NORMAL,            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1, VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr},
		{RT_BINDING_INSTANCE_TEX_INDEX,    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr},
		{RT_BINDING_HIT_ALBEDO_ROUGHNESS,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             1, VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount, VansDescriptorLifetimeRole::RayTracingPersistent);
}

// ============================================================
// Set 4: Per-Node Skin Texture Layout
// Each skin render node owns its own descriptor set with dedicated textures.
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_SkinTexture(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// binding 0: Skin albedo texture
		{SKIN_TEXTURE_BINDING_ALBEDO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 1: Skin normal texture
		{SKIN_TEXTURE_BINDING_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 2: Skin roughness texture
		{SKIN_TEXTURE_BINDING_ROUGHNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 3: Skin cavity/specular occlusion texture
		{SKIN_TEXTURE_BINDING_CAVITY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 4: Skin local scatter mask texture
		{SKIN_TEXTURE_BINDING_SCATTER_MASK, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 5: Skin thinness/transmission mask texture
		{SKIN_TEXTURE_BINDING_THICKNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Set 4: Per-Node Cloth Texture Layout (4 bindings: albedo + normal + roughness + ao)
// Each cloth render node owns its own descriptor set with dedicated textures.
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_ClothTexture(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (uint32_t binding = 0; binding < CLOTH_TEXTURE_BINDING_COUNT; ++binding)
        bindings.push_back({binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
            VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Set 4: Per-Node Hair Texture Layout.
// Each hair render node owns its own descriptor set with dedicated textures.
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_HairTexture(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{HAIR_TEXTURE_BINDING_ALBEDO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{HAIR_TEXTURE_BINDING_ALPHA, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{HAIR_TEXTURE_BINDING_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{HAIR_TEXTURE_BINDING_ROUGHNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{HAIR_TEXTURE_BINDING_AO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{HAIR_TEXTURE_BINDING_FLOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{HAIR_TEXTURE_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Set 4: Per-Node Subsurface Texture Layout (3 bindings: albedo + normal + thickness)
// Each subsurface render node owns its own descriptor set with dedicated textures.
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_SubsurfaceTexture(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// binding 0: Subsurface albedo texture
		{SUBSURFACE_TEXTURE_BINDING_ALBEDO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 1: Subsurface normal texture
		{SUBSURFACE_TEXTURE_BINDING_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 2: Subsurface thickness texture
		{SUBSURFACE_TEXTURE_BINDING_THICKNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 3: Subsurface roughness texture
		{SUBSURFACE_TEXTURE_BINDING_ROUGHNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Set 4: Per-Node Grass Texture Layout (5 bindings: albedo + normal + roughness + translucency + ao)
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_GrassTexture(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{GRASS_TEXTURE_BINDING_ALBEDO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{GRASS_TEXTURE_BINDING_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{GRASS_TEXTURE_BINDING_ROUGHNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{GRASS_TEXTURE_BINDING_TRANSLUCENCY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{GRASS_TEXTURE_BINDING_AO, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Vegetation Compute — Bone Simulation Descriptor Layout
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationBoneSim(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{VEG_SIM_BINDING_INSTANCE_DATA, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_SIM_BINDING_BONE_DATA, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_SIM_BINDING_BONE_MATRICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_SIM_BINDING_TERRAIN_HEIGHTMAP, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_SIM_BINDING_LOD_FACTORS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		// P6a: 共享散布偏移改为 UBO
		{VEG_SIM_BINDING_SCATTER_OFFSETS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_SIM_BINDING_VISIBILITY_FLAGS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_SIM_BINDING_WORKGROUPS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Vegetation Draw — Per-Config VS-Skinning SSBO Data (Set 3) Descriptor Layout
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationDraw(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{VEG_DRAW_BINDING_BONE_MATRICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		{VEG_DRAW_BINDING_BONE_WEIGHTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		{VEG_DRAW_BINDING_INSTANCE_REMAP, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		// P6a: 共享散布偏移改为 UBO
		{VEG_DRAW_BINDING_SCATTER_OFFSETS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		{VEG_DRAW_BINDING_LOD_FACTORS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		{VEG_DRAW_BINDING_INSTANCE_DATA, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		// P6a: terrain heightmap for VS sub-blade Y sampling
		{VEG_DRAW_BINDING_TERRAIN_HEIGHTMAP, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Vegetation Compute — GPU Cull Pass Descriptor Layout (P0)
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationCull(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{VEG_CULL_BINDING_INSTANCE_DATA, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_CULL_BINDING_VISIBILITY, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_CULL_BINDING_VISIBLE_COUNT, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_CULL_BINDING_VISIBLE_INDICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_CULL_BINDING_TERRAIN_HEIGHTMAP, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_CULL_BINDING_HIZ, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_CULL_BINDING_WORKGROUPS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Vegetation Tree Draw — Per-Part SSBO Data (Set 3)
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationTreeWind(
    VkDescriptorSetLayout& outLayout,std::vector<VkDescriptorSet>& outSets,uint32_t setCount)
{
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for(uint32_t i=0;i<7;++i)bindings.push_back({i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    CreateLayoutAndAllocateSets(bindings,outLayout,outSets,setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationTreeDraw(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{VEG_TREE_DRAW_BINDING_INSTANCES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		{VEG_TREE_DRAW_BINDING_VISIBLE_INDICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {VEG_TREE_DRAW_BINDING_WIND_VERTICES,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},
        {VEG_TREE_DRAW_BINDING_WIND_POSES,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},
        {VEG_TREE_DRAW_BINDING_WIND_SLOTS,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},
        {VEG_TREE_DRAW_BINDING_WIND_OWNERS,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},
        {VEG_TREE_DRAW_BINDING_TEMPORAL_HINT,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {VEG_TREE_DRAW_BINDING_LOD_STATE,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},
        {VEG_TREE_DRAW_BINDING_VISIBILITY_POSITIVE,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {VEG_TREE_DRAW_BINDING_VISIBILITY_NEGATIVE,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Vegetation Tree Cull — GPU cull descriptor layout
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationTreeCull(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{VEG_TREE_CULL_BINDING_INSTANCES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_TREE_CULL_BINDING_VISIBLE_COUNTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_TREE_CULL_BINDING_VISIBLE_INDICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_TREE_CULL_BINDING_SPECIES_INFOS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_TREE_CULL_BINDING_HIZ, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{VEG_TREE_CULL_BINDING_LOD_STATE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_TileLightBuild(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// binding 0: TileLightHeader SSBO (write)
		{TILE_BUILD_BINDING_GRID,    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		// binding 1: TileLight Index SSBO (write)
		{TILE_BUILD_BINDING_INDICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		// binding 2: TileLightBuildParams UBO (per-dispatch tile grid dimensions)
		{TILE_BUILD_BINDING_PARAMS,  VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{TILE_BUILD_BINDING_PROJECTED_LIGHTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_MainCameraHiZCull(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{MAIN_CAMERA_HIZ_CULL_BINDING_OBJECTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{MAIN_CAMERA_HIZ_CULL_BINDING_VISIBILITY, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{MAIN_CAMERA_HIZ_CULL_BINDING_HIZ, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_PunctualShadowDebug(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{PUNCTUAL_SHADOW_DEBUG_BINDING_ATLAS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VANS_PUNCTUAL_SHADOW_ATLAS_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{PUNCTUAL_SHADOW_DEBUG_BINDING_RESULT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(
		bindings,
		outLayout,
		outSets,
		setCount,
		VansDescriptorLifetimeRole::PassPersistent);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_DecalPass(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	// 贴花 Pass Set 1：GBuffer2（COMBINED_IMAGE_SAMPLER），供 fragment shader 重建世界坐标
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{DECAL_PASS_BINDING_GBUFFER2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DECAL_PASS_BINDING_GBUFFER1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DECAL_PASS_BINDING_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {PCG_RVT_DECAL_ROUTE_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {PCG_RVT_DECAL_ATLAS_BINDING, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Water GBuffer Pass Set 1
// water_prepass.vert/.frag: geometry clipmap and spectral cascade inputs.
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterGBuffer(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// binding 0: WaterGBufferParams UBO（vert + frag 均可读）
		{WATER_GBUF_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 1: Wave displacement Texture2DArray（W-01）
		{WATER_GBUF_BINDING_DISPLACEMENT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 4: macro surface derivatives
		{WATER_GBUF_BINDING_DERIVATIVE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 5: generated flow map sampled by the water vertex shader.
		{WATER_GBUF_BINDING_FLOW_MAP, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// 河流使用独立的局部波包。
        {WATER_GBUF_BINDING_RIVER_PARTICLES,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        // binding 6：片元阶段采样的引擎内置水面细节法线。
		{WATER_GBUF_BINDING_DETAIL_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Water Wave Compute Set 0
// water_wave_spectrum.comp：读取 SSBO 波分量 + 参数 UBO，输出 displacement storage image array
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterWaveCompute(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{WATER_WAVE_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_WAVE_BINDING_DISPLACEMENT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		// binding 2: GerstnerWaveGPU SSBO 输入（W-04）
		{WATER_WAVE_BINDING_WAVE_SSBO, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_WAVE_BINDING_DERIVATIVE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {WATER_WAVE_BINDING_WP_SPLAT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {WATER_WAVE_BINDING_WP_TEMP_X, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_ExposureLuminance(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{EXPOSURE_LUM_BINDING_SRC_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{EXPOSURE_LUM_BINDING_LUM_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_ExposureAdapt(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{EXPOSURE_ADAPT_BINDING_LUM_IN, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{EXPOSURE_ADAPT_BINDING_EXP_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{EXPOSURE_ADAPT_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{EXPOSURE_ADAPT_BINDING_FSR_EXP_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Water FlowMap Compute Set 0
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterFlowMapCompute(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{WATER_FLOW_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_FLOW_BINDING_OUTPUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
		 VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Water Composite Pass Set 1
// water_composite.frag：WaterGBuf_Normal + WaterGBuf_LinearDepth + Params UBO
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterComposite(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		// binding 0: WaterGBuf_Normal（COMBINED_IMAGE_SAMPLER，RG16F oct 法线）
		{WATER_COMP_BINDING_GBUF_NORMAL,   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 1: WaterGBuf_LinearDepth（COMBINED_IMAGE_SAMPLER，R32F 线性深度）
		{WATER_COMP_BINDING_GBUF_DEPTH,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 2: PBRWaterParams UBO
		{WATER_COMP_BINDING_PARAMS,        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		// binding 3: 主场景 GBuffer2（worldPos.xyz + linearDepth.w）用于场景遮挡测试
		{WATER_COMP_BINDING_SCENE_GBUF2,   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_REFLECTION,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_REFRACTION_DATA, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_GBUF_SCATTER,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_GBUF_ABSORPTION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_VOLUME_COLOR,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_VOLUME_TRANSMITTANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_VOLUME_DEPTH,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_SCENE_COLOR,   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_CASCADE_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{WATER_COMP_BINDING_SSR_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Hair Debug Pass Set 1: optical depth, nearest depths, weighted color, display array
// ============================================================
bool VansDescriptorSetLayoutFactory::CreateAndAllocate_HairDebug(
    VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
    const std::vector<VkDescriptorSetLayoutBinding> bindings = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}
    };
    return CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// Hair Composite Set 1: RGB = weighted radiance, A = weight; optical depth supplies coverage.
void VansDescriptorSetLayoutFactory::CreateAndAllocate_HairComposite(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{HAIR_COMP_BINDING_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {HAIR_COMP_BINDING_OPTICAL_DEPTH, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Hair Lighting Pass Set 1
// HairVisibility 收集近层深度，HairLighting 重绘发片并读取自身材质。
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_HairLighting(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{HAIR_LIGHTING_BINDING_LAYER_DEPTHS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{HAIR_LIGHTING_BINDING_PUNCTUAL_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VANS_PUNCTUAL_SHADOW_ATLAS_COUNT,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{HAIR_LIGHTING_BINDING_IES, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {HAIR_LIGHTING_BINDING_GI_IRRADIANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {HAIR_LIGHTING_BINDING_GI_VISIBILITY, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {HAIR_LIGHTING_BINDING_GI_STATE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kGIMaximumRegionCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {HAIR_LIGHTING_BINDING_GI_LAYOUT, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {HAIR_LIGHTING_BINDING_SKY_DIFFUSE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {HAIR_LIGHTING_BINDING_OPAQUE_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_AMBIENT_SKY_CACHE_X, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_AMBIENT_SKY_CACHE_Y, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_AMBIENT_SKY_CACHE_Z, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {DEFERRED_BINDING_AMBIENT_SKY_CACHE_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {HAIR_LIGHTING_BINDING_CASCADE_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Transmission Glass Pass Set 1
// TransmissionGlass.frag: opaque snapshot/depth plus direct-light shadow maps.
// ============================================================
void VansDescriptorSetLayoutFactory::CreateAndAllocate_TransmissionGlass(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{SCENE_MEDIA_BINDING_VIEW_BACKGROUND,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
		{TRANSMISSION_GLASS_BINDING_OPAQUE_SCENE_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{TRANSMISSION_GLASS_BINDING_SSR_REFLECTION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{TRANSMISSION_GLASS_BINDING_OPAQUE_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{TRANSMISSION_GLASS_BINDING_CASCADE_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{TRANSMISSION_GLASS_BINDING_PUNCTUAL_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VANS_PUNCTUAL_SHADOW_ATLAS_COUNT,
		 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// ============================================================
// Phase 2 独立 CS Layouts
// ============================================================

// W-12: Water SSR Compute (HZB Ray March)
void VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterSSRCompute(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{WATER_SSR_BINDING_GBUF_NORMAL,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_SSR_BINDING_GBUF_DEPTH,   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_SSR_BINDING_SCENE_HZB,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_SSR_BINDING_SCENE_GBUF2,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_SSR_BINDING_SCENE_COLOR,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_SSR_BINDING_PARAMS,       VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_SSR_BINDING_REFLECTION_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,        1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

// W-13: Water Refraction Compute (Snell + depth validation)
void VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterRefractionCompute(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{WATER_REFRACTION_BINDING_GBUF_NORMAL,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_REFRACTION_BINDING_GBUF_DEPTH,   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_REFRACTION_BINDING_SCENE_GBUF2,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_REFRACTION_BINDING_THICKNESS,    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_REFRACTION_BINDING_PARAMS,       VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_REFRACTION_BINDING_REFRACTION_DATA_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,   1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}


// W-16: Water Thickness Compute
void VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterThicknessCompute(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{WATER_THICKNESS_BINDING_GBUF_DEPTH,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_THICKNESS_BINDING_SCENE_GBUF2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_THICKNESS_BINDING_PARAMS,      VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_THICKNESS_BINDING_THICKNESS_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,        1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterVolumeCompute(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{WATER_VOLUME_BINDING_GBUF_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_GBUF_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_GBUF_SCATTER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_GBUF_ABSORPTION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_THICKNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_SCENE_GBUF2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_REFRACTION_DATA, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_COLOR_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_TRANSMITTANCE_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_DEPTH_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_BACKGROUND_PYRAMID, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_BINDING_CASCADE_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterVolumeFilterCompute(
	VkDescriptorSetLayout& outLayout, std::vector<VkDescriptorSet>& outSets, uint32_t setCount)
{
	std::vector<VkDescriptorSetLayoutBinding> bindings = {
		{WATER_VOLUME_FILTER_BINDING_GBUF_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_FILTER_BINDING_RAW_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_FILTER_BINDING_RAW_TRANSMITTANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_FILTER_BINDING_RAW_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_FILTER_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_FILTER_BINDING_COLOR_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_FILTER_BINDING_TRANSMITTANCE_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{WATER_VOLUME_FILTER_BINDING_DEPTH_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
	};
	CreateLayoutAndAllocateSets(bindings, outLayout, outSets, setCount);
}

void VansDescriptorSetLayoutFactory::CreateAndAllocate_PcgSplineField(
    VkDescriptorSetLayout& outLayout,std::vector<VkDescriptorSet>& outSets,uint32_t setCount)
{
    const VkShaderStageFlags stages=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT|
        VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT|VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
    std::vector<VkDescriptorSetLayoutBinding> bindings{{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,stages,nullptr}};
    for(uint32_t binding=1;binding<=6;++binding)
        bindings.push_back({binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,stages,nullptr});
    CreateLayoutAndAllocateSets(bindings,outLayout,outSets,setCount);
}

} // namespace VansGraphics
