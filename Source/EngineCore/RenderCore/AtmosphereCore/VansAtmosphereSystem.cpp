#include "VansAtmosphereSystem.h"

#include "../VansCamera.h"

#include "../BRDFData/VansLight.h"
#include "../CloudCore/VansVolumetricCloudTypes.h"
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansShader.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../../ScriptCore/VansScriptContext.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace VansGraphics
{
namespace
{
	constexpr VkImageUsageFlags AtmosphereImageUsage =
		VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
		VK_IMAGE_USAGE_TRANSFER_DST_BIT;

	VkDescriptorImageInfo Sampled(VansVKImage& image)
	{
		return {image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_GENERAL};
	}

	bool CreateLut(VkDevice device, VansVKImage& image, const char* name, VkExtent3D extent,
		VkImageType type = VK_IMAGE_TYPE_2D)
	{
		if (!image.CreateVulkanImage(device, extent, VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, type,
			AtmosphereImageUsage, VK_SAMPLE_COUNT_1_BIT, false, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
			return false;
		image.SetAllocationDiagnosticName(name);
		return true;
	}

	glm::vec3 ToVec3(const std::array<float, 3>& value)
	{
		return { value[0], value[1], value[2] };
	}

	glm::dvec3 ToDouble3(const std::array<double, 3>& value)
	{
		return { value[0], value[1], value[2] };
	}

	std::uint32_t DivideRoundUp(std::uint32_t value, std::uint32_t divisor)
	{
		return (value + divisor - 1u) / divisor;
	}

	bool EqualVec4(const glm::vec4& left, const glm::vec4& right)
	{
		return left.x == right.x && left.y == right.y &&
			left.z == right.z && left.w == right.w;
	}

	bool EqualVec3(const glm::vec4& left, const glm::vec4& right)
	{
		return left.x == right.x && left.y == right.y && left.z == right.z;
	}

	bool StaticLutInputsEqual(
		const VansAtmosphereStaticParamsGPU& left,
		const VansAtmosphereStaticParamsGPU& right)
	{
		return left.planetRadiiMeters.x == right.planetRadiiMeters.x &&
			left.planetRadiiMeters.y == right.planetRadiiMeters.y &&
			left.planetRadiiMeters.z == right.planetRadiiMeters.z &&
			EqualVec4(left.rayleighScatteringAndScaleHeight,
				right.rayleighScatteringAndScaleHeight) &&
			EqualVec4(left.mieScatteringAndScaleHeight,
				right.mieScatteringAndScaleHeight) &&
			EqualVec4(left.mieAbsorptionAndAnisotropy,
				right.mieAbsorptionAndAnisotropy) &&
			EqualVec4(left.ozoneAbsorptionAndCenterAltitude,
				right.ozoneAbsorptionAndCenterAltitude) &&
			EqualVec4(left.ozoneHalfWidthAndGroundAlbedo,
				right.ozoneHalfWidthAndGroundAlbedo) &&
			left.featureFlags.x == right.featureFlags.x &&
			left.lutSampleCounts.x == right.lutSampleCounts.x &&
			left.lutSampleCounts.y == right.lutSampleCounts.y &&
			left.lutDimensions.x == right.lutDimensions.x &&
			left.lutDimensions.y == right.lutDimensions.y &&
			left.lutDimensions.z == right.lutDimensions.z &&
			left.lutDimensions.w == right.lutDimensions.w;
	}

	bool CreateUniformBuffer(
		VansVKBuffer& buffer,
		bool& created,
		VkDevice device,
		VkDeviceSize size)
	{
		created = buffer.CreatVulkanBuffer(
			device,
			size,
			VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
		return created;
	}
}

bool VansAtmosphereSystem::Initialize(
	VansVKDevice& device,
	VansScene& scene,
	const VansAtmosphereQualityConfig& quality,
	std::uint32_t renderWidth,
	std::uint32_t renderHeight)
{
	if (m_Initialized)
		Shutdown();
	m_Device = &device;
	m_Scene = &scene;
	m_Quality = quality;
	m_PhysicalSky = scene.IsPhysicalSkyEnabled();
	m_RenderWidth = renderWidth;
	m_RenderHeight = renderHeight;

	if (!CreateStaticResources() || !CreateViewResources() ||
		!CreateDescriptorResources())
	{
		VANS_LOG_ERROR("[Atmosphere] GPU resource initialization failed");
		Shutdown();
		return false;
	}

	if (m_PhysicalSky)
	{
		m_TransmittanceShader = VansShaderManager::Get().FindComputeShader("AtmosphereTransmittance");
		m_MultiScatteringShader = VansShaderManager::Get().FindComputeShader("AtmosphereMultiScattering");
		m_SkyViewShader = VansShaderManager::Get().FindComputeShader("AtmosphereSkyView");
		m_AerialPerspectiveShader = VansShaderManager::Get().FindComputeShader("AtmosphereAerialPerspective");
		if (!m_TransmittanceShader || !m_MultiScatteringShader || !m_SkyViewShader ||
			!m_AerialPerspectiveShader)
		{
			VANS_LOG_ERROR("[Atmosphere] Required compute shaders are not registered");
			Shutdown();
			return false;
		}
	}

	// 所有可选介质都使用有物理含义的中性资源，禁止空 descriptor。
	VansVKCommandBuffer& commandBuffer = device.GetImmediateGraphicsCommandBuffer();
	if (!commandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
	{
		Shutdown();
		return false;
	}
	VkImageMemoryBarrier toClear{};
	toClear.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	toClear.srcAccessMask = 0;
	toClear.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	toClear.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	toClear.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	toClear.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toClear.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	auto clearNeutral = [&](VansVKImage& image, std::uint32_t layers,
		const VkClearColorValue& value)
	{
		toClear.image = image.GetImage();
		toClear.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers };
		commandBuffer.PipelineBarrier(
			VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			{}, {}, { toClear });
		image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
		commandBuffer.ClearColorImage(image, VK_IMAGE_LAYOUT_GENERAL, value);
		VkImageMemoryBarrier toSample = toClear;
		toSample.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		toSample.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		toSample.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
		toSample.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		commandBuffer.PipelineBarrier(
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			{}, {}, { toSample });
	};
	VkClearColorValue black{};
	VkClearColorValue transparentCloud{};
	transparentCloud.float32[3] = 1.0f;
	VkClearColorValue white{};
	white.float32[0] = white.float32[1] = white.float32[2] = white.float32[3] = 1.0f;
	clearNeutral(m_White2D, 1u, white);
	clearNeutral(m_Black2D, 1u, transparentCloud);
	clearNeutral(m_Zero3D, 1u, black);
	if (!commandBuffer.EndCommandBufferRecord() ||
		!VansVKCommandBuffer::SubmitCommands(
			device.GetGraphicsQueue(),
			device.GetLogicDevice(),
			{ commandBuffer.GetVKCommandBuffer() },
			{}, {}, commandBuffer.m_CommandBufferFinishSubmitFence) ||
		!commandBuffer.ResetCommandBuffer(false))
	{
		VANS_LOG_ERROR("[Atmosphere] Neutral media initialization submit failed");
		Shutdown();
		return false;
	}
	device.WaitForDevice();
	m_AppliedEnvironmentGeneration = std::numeric_limits<std::uint64_t>::max();
	m_HasUploadedStaticParams = false;
	m_StaticParamsSlotUploaded.fill(false);
	m_StaticLutsDirty = true;
	m_Initialized = true;
	return true;
}

bool VansAtmosphereSystem::CreateStaticResources()
{
	if (!m_Device)
		return false;
	VkDevice device = m_Device->GetLogicDevice();
	for (std::size_t slot = 0; slot < m_FrameParamsBuffers.size(); ++slot)
	{
		if (!CreateUniformBuffer(m_StaticParamsBuffers[slot], m_StaticParamsBufferCreated[slot],
			device, sizeof(VansAtmosphereStaticParamsGPU)))
			return false;
		if (!CreateUniformBuffer(m_FrameParamsBuffers[slot], m_FrameParamsBufferCreated[slot],
			device, sizeof(VansAtmosphereFrameParamsGPU)))
			return false;
	}

	const auto neutral = [&](VansVKImage& image, VkImageType type) {
		return image.CreateVulkanImage(device, {1, 1, 1}, VK_FORMAT_R16G16B16A16_SFLOAT,
			1, 1, type, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
			VK_SAMPLE_COUNT_1_BIT, false, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
	};
	if (!neutral(m_White2D, VK_IMAGE_TYPE_2D) || !neutral(m_Black2D, VK_IMAGE_TYPE_2D) ||
		!neutral(m_Zero3D, VK_IMAGE_TYPE_3D)) return false;
	if (!m_Scene->GetVolumetricCloudSystem())
	{
		// Full editor shaders still read CLOUD_PARAM when the scene has no clouds.
		// Match VANS_NO_CLOUDS exactly. The default medium has nonzero density.
		constexpr std::array<std::byte, sizeof(VansVolumetricCloudRuntimeParamsGPU)> noClouds{};
		m_NeutralCloudShadow = m_White2D.CreateMipArrayView(device, 0);
		if (!m_NeutralCloudShadow ||
			!CreateUniformBuffer(m_NeutralCloudParams, m_NeutralCloudParamsCreated, device, noClouds.size()) ||
			!m_NeutralCloudParams.SetBufferData(noClouds.data(), 0, noClouds.size()))
			return false;
	}
	if (!m_PhysicalSky) return true;
	const auto& q = m_Quality;
	return CreateLut(device, m_TransmittanceLut, "Atmosphere/PhysicalSky/Transmittance",
		{q.transmittanceWidth, q.transmittanceHeight, 1}) &&
		CreateLut(device, m_MultiScatteringLut, "Atmosphere/PhysicalSky/MultiScattering",
			{q.multiScatteringWidth, q.multiScatteringHeight, 1});
}

VkDescriptorImageInfo VansAtmosphereSystem::GetNeutralCloudShadowDescriptor()
{
	return { m_White2D.GetSampler(), m_NeutralCloudShadow, VK_IMAGE_LAYOUT_GENERAL };
}

VkDescriptorImageInfo VansAtmosphereSystem::GetNeutralCloudResultDescriptor()
{
	return Sampled(m_Black2D);
}

VkDescriptorImageInfo VansAtmosphereSystem::GetNeutralLocalMediaDescriptor()
{
	return Sampled(m_Zero3D);
}

bool VansAtmosphereSystem::CreateViewResources()
{
	if (!m_Device || m_RenderWidth == 0 || m_RenderHeight == 0)
		return false;
	m_AerialWidth = DivideRoundUp(m_RenderWidth, m_Quality.farAerialTileSize);
	m_AerialHeight = DivideRoundUp(m_RenderHeight, m_Quality.farAerialTileSize);
	if (!m_PhysicalSky) return true;
	const auto device = m_Device->GetLogicDevice();
	const VkExtent3D volume{m_AerialWidth, m_AerialHeight, m_Quality.farAerialSlices};
	return CreateLut(device, m_SkyViewLut, "Atmosphere/PhysicalSky/SkyView",
		{m_Quality.skyViewWidth, m_Quality.skyViewHeight, 1}) &&
		CreateLut(device, m_AerialScattering, "Atmosphere/PhysicalSky/AerialScattering", volume, VK_IMAGE_TYPE_3D) &&
		CreateLut(device, m_AerialClearScattering, "Atmosphere/PhysicalSky/AerialClearScattering", volume, VK_IMAGE_TYPE_3D) &&
		CreateLut(device, m_AerialOpticalDepth, "Atmosphere/PhysicalSky/AerialOpticalDepth", volume, VK_IMAGE_TYPE_3D);
}

bool VansAtmosphereSystem::CreateDescriptorResources()
{
	if (!m_Scene)
		return false;
		if (!m_PhysicalSky) return true;
	auto* descriptors = VansVKDescriptorManager::GetInstance();
	std::vector<VkDescriptorSet> sets;
	if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Atmosphere(
		m_PassLayout, sets, static_cast<std::uint32_t>(m_PassSets.size()))
		|| sets.size() != m_PassSets.size())
		return false;
	std::copy(sets.begin(), sets.end(), m_PassSets.begin());

	descriptors->BeginDescriptorUpdate();
	for (VkDescriptorSet passSet : m_PassSets)
	{
	descriptors->WriteImageDescriptor(passSet, ATMOSPHERE_BINDING_TRANSMITTANCE_LUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{{ m_TransmittanceLut.GetSampler(), m_TransmittanceLut.GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	descriptors->WriteImageDescriptor(passSet, ATMOSPHERE_BINDING_MULTI_SCATTERING_LUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{{ m_MultiScatteringLut.GetSampler(), m_MultiScatteringLut.GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	descriptors->WriteImageDescriptor(passSet, ATMOSPHERE_BINDING_SKY_VIEW_LUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{{ m_SkyViewLut.GetSampler(), m_SkyViewLut.GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	descriptors->WriteImageDescriptor(passSet, ATMOSPHERE_BINDING_AERIAL_SCATTERING, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{{ m_AerialScattering.GetSampler(), m_AerialScattering.GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	descriptors->WriteImageDescriptor(passSet, ATMOSPHERE_BINDING_AERIAL_OPTICAL_DEPTH, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{{ m_AerialOpticalDepth.GetSampler(), m_AerialOpticalDepth.GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	descriptors->WriteImageDescriptor(passSet, ATMOSPHERE_BINDING_AERIAL_CLEAR_SCATTERING_OUTPUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		{{ m_AerialClearScattering.GetSampler(), m_AerialClearScattering.GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
	}
	descriptors->CommitDescriptorUpdates();
	return true;
}

bool VansAtmosphereSystem::SelectFrameGlobalDescriptorSet(
    VkDescriptorSet globalSet, std::uint32_t frameSlot)
{
    if (!m_Initialized || globalSet == VK_NULL_HANDLE || frameSlot >= m_PassSets.size()) return false;
    m_GlobalSet = globalSet;
    m_FrameResourceSlot = frameSlot;
    return true;
}

VkDescriptorImageInfo VansAtmosphereSystem::GetClearAerialScatteringDescriptor()
{
    return Sampled(m_PhysicalSky ? m_AerialClearScattering : m_Zero3D);
}

void VansAtmosphereSystem::BindGlobalDescriptors(
	VkDescriptorSet globalSet,
	std::uint32_t slot,
	const VkDescriptorImageInfo& cloudShadow,
	const VkDescriptorImageInfo& cloudResult,
	const VkDescriptorImageInfo& localScattering,
	const VkDescriptorImageInfo& localOpticalDepth)
{
	if (!m_Initialized)
		return;
	m_GlobalSet = globalSet;
	auto* descriptors = VansVKDescriptorManager::GetInstance();
	descriptors->BeginDescriptorUpdate();
	descriptors->WriteBufferDescriptor(globalSet, GLOBAL_BINDING_ATMOSPHERE_STATIC_UBO,
		VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{{ m_StaticParamsBuffers.at(slot).GetNativeBuffer(), 0, sizeof(VansAtmosphereStaticParamsGPU) }});
	descriptors->WriteBufferDescriptor(globalSet, GLOBAL_BINDING_ATMOSPHERE_FRAME_UBO,
		VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{{ m_FrameParamsBuffers.at(slot).GetNativeBuffer(), 0, sizeof(VansAtmosphereFrameParamsGPU) }});
	const auto bind = [&](uint32_t binding, VkDescriptorImageInfo input) {
		descriptors->WriteImageDescriptor(globalSet, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {input});
	};
	// Disabled sky contributes zero radiance and optical depth, hence unit transmittance.
	bind(GLOBAL_BINDING_TRANSMITTANCE_LUT, Sampled(m_PhysicalSky ? m_TransmittanceLut : m_White2D));
	bind(GLOBAL_BINDING_MULTI_SCATTERING_LUT, Sampled(m_PhysicalSky ? m_MultiScatteringLut : m_Black2D));
	bind(GLOBAL_BINDING_SKY_VIEW_LUT, Sampled(m_PhysicalSky ? m_SkyViewLut : m_Black2D));
	bind(GLOBAL_BINDING_AERIAL_SCATTERING, Sampled(m_PhysicalSky ? m_AerialScattering : m_Zero3D));
	bind(GLOBAL_BINDING_AERIAL_OPTICAL_DEPTH, Sampled(m_PhysicalSky ? m_AerialOpticalDepth : m_Zero3D));
	bind(GLOBAL_BINDING_CLOUD_SHADOW, cloudShadow);
	bind(GLOBAL_BINDING_CLOUD_RESULT, cloudResult);
	if (m_NeutralCloudParamsCreated)
	{
		descriptors->WriteBufferDescriptor(globalSet, GLOBAL_BINDING_VOLUMETRIC_CLOUD_UBO,
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			{{ m_NeutralCloudParams.GetNativeBuffer(), 0, sizeof(VansVolumetricCloudRuntimeParamsGPU) }});
		bind(GLOBAL_BINDING_CLOUD_DEPTH, Sampled(m_Black2D));
		bind(GLOBAL_BINDING_CLOUD_OPTICAL_DEPTH, Sampled(m_Black2D));
	}
	bind(GLOBAL_BINDING_LOCAL_MEDIA_SCATTERING, localScattering);
	bind(GLOBAL_BINDING_LOCAL_MEDIA_OPTICAL_DEPTH, localOpticalDepth);
	descriptors->CommitDescriptorUpdates();
}

void VansAtmosphereSystem::UploadEnvironmentParameters(std::uint64_t frameIndex,
    const VansAtmosphereLightingFrame& lighting)
{
	if (!m_Scene)
		return;
	const auto& environment = m_Scene->GetEnvironmentSettings();
	const std::uint64_t generation = m_Scene->GetEnvironmentSettingsGeneration();
	if (!m_HasUploadedStaticParams || m_AppliedEnvironmentGeneration != generation)
	{
		VansAtmosphereStaticParamsGPU params{};
		const float bottomRadius =
			static_cast<float>(environment.planet.bottomRadiusMeters);
		const float atmosphereHeight =
			static_cast<float>(environment.planet.atmosphereHeightMeters);
		const auto& physical = environment.physicalAtmosphere;
		const auto& fog = environment.heightFog;
		params.planetRadiiMeters = glm::vec4(
			bottomRadius, bottomRadius + atmosphereHeight, atmosphereHeight, 0.0f);
		params.rayleighScatteringAndScaleHeight = glm::vec4(
			ToVec3(physical.rayleigh.scatteringPerMeterAtGround),
			physical.rayleigh.densityScaleHeightMeters);
		params.mieScatteringAndScaleHeight = glm::vec4(
			ToVec3(physical.mie.scatteringPerMeterAtGround),
			physical.mie.densityScaleHeightMeters);
		params.mieAbsorptionAndAnisotropy = glm::vec4(
			ToVec3(physical.mie.absorptionPerMeterAtGround),
			physical.mie.anisotropy);
		params.ozoneAbsorptionAndCenterAltitude = glm::vec4(
			ToVec3(physical.ozone.absorptionPerMeter),
			physical.ozone.centerAltitudeMeters);
		params.ozoneHalfWidthAndGroundAlbedo = glm::vec4(
			physical.ozone.halfWidthMeters,
			physical.groundAlbedo[0],
			physical.groundAlbedo[1],
			physical.groundAlbedo[2]);
		params.aerialPerspectiveAndVolumetricLighting = glm::vec4(
			physical.aerialPerspective.distanceScale,
			physical.mainLightVolumetricScatteringScale, 0.0f, 0.0f);
		params.heightFogDensityParameters = glm::vec4(
			fog.groundHeightWorldMeters,
			1.0f / (std::max)(fog.visibilityAtGroundMeters, 1.0e-3f),
			fog.densityFalloffHeightMeters,
			fog.enabled ? 1.0f : 0.0f);
		params.heightFogDistanceParameters = glm::vec4(
			fog.startDistanceMeters,
			fog.nearFadeDistanceMeters,
			fog.maximumDistanceMeters,
			fog.farFadeDistanceMeters);
		params.heightFogAlbedoAndAnisotropy = glm::vec4(
			ToVec3(fog.singleScatteringAlbedo), fog.anisotropy);
		params.heightFogEmissiveAndSkyScale = glm::vec4(
			ToVec3(fog.emissivePerMeter), fog.skyLightingScale);
		params.heightFogLightingParameters = glm::vec4(
			fog.mainLightVolumetricScale,
			fog.receiveCloudShadows ? 1.0f : 0.0f, 0.0f, 0.0f);
		params.featureFlags = glm::uvec4(
			m_PhysicalSky && physical.enabled ? 1u : 0u,
			fog.enabled ? 1u : 0u,
			static_cast<std::uint32_t>((std::min)(
				physical.celestialBodies.size(),
				static_cast<std::size_t>(VansMaxCelestialBodies))),
			0u);
		params.lutSampleCounts = glm::uvec4(
			m_Quality.transmittanceSamples,
			m_Quality.multiScatteringSamples,
			m_Quality.skyViewSamples,
			m_Quality.farAerialSamplesPerSlice);
		params.lutDimensions = glm::uvec4(
			m_Quality.transmittanceWidth,
			m_Quality.transmittanceHeight,
			m_Quality.multiScatteringWidth,
			m_Quality.multiScatteringHeight);
		const bool staticLutInputsChanged = !m_HasUploadedStaticParams ||
			!StaticLutInputsEqual(m_LastUploadedStaticParams, params);

		m_AppliedEnvironmentGeneration = generation;
		m_StaticLutsDirty = m_StaticLutsDirty || staticLutInputsChanged;
		m_LastUploadedStaticParams = params;
		m_HasUploadedStaticParams = true;
	}
	const std::uint32_t slot = m_FrameResourceSlot;
	if (!m_StaticParamsSlotUploaded.at(slot) ||
		m_StaticParamsSlotGeneration.at(slot) != generation)
	{
		m_StaticParamsBuffers.at(slot).SetBufferData(
			&m_LastUploadedStaticParams, 0, sizeof(m_LastUploadedStaticParams));
		m_StaticParamsSlotGeneration[slot] = generation;
		m_StaticParamsSlotUploaded[slot] = true;
	}

	VansCamera* camera = m_Scene->GetCamera();
	const glm::dvec3 cameraWorld = camera
		? glm::dvec3(camera->GetPosition()) : glm::dvec3(0.0);
	const auto frame = BuildFrameParameters(cameraWorld, frameIndex, lighting);
	m_FrameParamsBuffers.at(slot).SetBufferData(&frame, 0, sizeof(frame));
}

VansAtmosphereFrameParamsGPU VansAtmosphereSystem::BuildFrameParameters(
	const glm::dvec3& cameraWorld, std::uint64_t frameIndex,
    const VansAtmosphereLightingFrame& lighting) const
{
	const auto& environment = m_Scene->GetEnvironmentSettings();
	VansAtmosphereFrameParamsGPU frame{};
	const glm::dvec3 planetCenter = ToDouble3(environment.planet.centerWorldMeters);
	const double altitude = glm::length(cameraWorld - planetCenter) -
		environment.planet.bottomRadiusMeters;
	const glm::dvec3 centerRelative = planetCenter - cameraWorld;
	frame.planetCenterRelativeToCameraMeters = glm::vec4(
		glm::vec3(centerRelative), static_cast<float>(altitude));
	frame.cameraWorldMetersAndMaxDistance = glm::vec4(
		glm::vec3(cameraWorld), m_Quality.farAerialMaxDistanceMeters *
			environment.physicalAtmosphere.aerialPerspective.distanceScale);
	frame.aerialPerspectiveParameters = glm::vec4(
		static_cast<float>(m_AerialWidth),
		static_cast<float>(m_AerialHeight),
		static_cast<float>(m_Quality.farAerialSlices),
		static_cast<float>(m_Quality.farAerialSamplesPerSlice));
	frame.viewParameters = glm::uvec4(
		m_RenderWidth, m_RenderHeight,
		m_Quality.farAerialTileSize,
		static_cast<std::uint32_t>(frameIndex));
	frame.surfaceCompositionFlags = glm::uvec4(
		m_Scene->HasWaterNodes() ? 1u : 0u, 0u, 0u, 0u);

	frame.lighting = lighting;
	return frame;
}

bool VansAtmosphereSystem::GetSkyCaptureInputs(const glm::dvec3& referencePosition,
    const VansAtmosphereLightingFrame& lighting, SkyCaptureInputs& inputs)
{
	if (!m_HasUploadedStaticParams || (m_PhysicalSky && (!m_TransmittanceReady || !m_MultiScatteringReady))) return false;
	inputs.atmosphere = m_LastUploadedStaticParams;
	inputs.frame = BuildFrameParameters(referencePosition, 0, lighting);
	inputs.transmittance = Sampled(m_PhysicalSky ? m_TransmittanceLut : m_White2D);
	inputs.multiScattering = Sampled(m_PhysicalSky ? m_MultiScatteringLut : m_Black2D);
	return true;
}

void VansAtmosphereSystem::TransitionForWrite(
	VansVKCommandBuffer& commandBuffer,
	VansVKImage& image,
	bool wasWritten,
	std::uint32_t mipCount,
	std::uint32_t layerCount)
{
	VkImageMemoryBarrier barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.srcAccessMask = wasWritten
		? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT : 0;
	barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	barrier.oldLayout = wasWritten ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
	barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image.GetImage();
	barrier.subresourceRange = {
		VK_IMAGE_ASPECT_COLOR_BIT, 0, mipCount, 0, layerCount };
	commandBuffer.PipelineBarrier(
		wasWritten
			? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
			: VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		{}, {}, { barrier });
	image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
}

void VansAtmosphereSystem::BarrierForSampling(
	VansVKCommandBuffer& commandBuffer,
	VansVKImage& image,
	std::uint32_t mipCount,
	std::uint32_t layerCount)
{
	VkImageMemoryBarrier barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image.GetImage();
	barrier.subresourceRange = {
		VK_IMAGE_ASPECT_COLOR_BIT, 0, mipCount, 0, layerCount };
	commandBuffer.PipelineBarrier(
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
		{}, {}, { barrier });
}

bool VansAtmosphereSystem::RecordStaticLutUpdates(VansVKCommandBuffer& commandBuffer)
{
    if (!m_PhysicalSky || !m_Initialized || m_GlobalSet == VK_NULL_HANDLE) return false;
	const std::vector<VkDescriptorSetLayout> layouts = {
		m_Scene->GetGlobalDescriptorSetLayout(), m_PassLayout
	};
	const std::vector<VkDescriptorSet> sets = { m_GlobalSet, m_PassSets.at(m_FrameResourceSlot) };

	if (m_StaticLutsDirty)
	{
		VANS_GPU_SCOPE_LANE(commandBuffer.GetVKCommandBuffer(), "Atmosphere.StaticLuts",
			m_Device->IsAsyncComputeEnabled() ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
		TransitionForWrite(commandBuffer, m_TransmittanceLut, m_TransmittanceReady);
		commandBuffer.EnsureComputeShader(*m_TransmittanceShader, layouts);
		commandBuffer.DispatchCompute(
			*m_TransmittanceShader,
			DivideRoundUp(m_Quality.transmittanceWidth, 8u),
			DivideRoundUp(m_Quality.transmittanceHeight, 8u), 1u, sets);
		BarrierForSampling(commandBuffer, m_TransmittanceLut);
		m_TransmittanceReady = true;

		TransitionForWrite(commandBuffer, m_MultiScatteringLut, m_MultiScatteringReady);
		commandBuffer.EnsureComputeShader(*m_MultiScatteringShader, layouts);
		commandBuffer.DispatchCompute(
			*m_MultiScatteringShader,
			DivideRoundUp(m_Quality.multiScatteringWidth, 8u),
			DivideRoundUp(m_Quality.multiScatteringHeight, 8u), 1u, sets);
		BarrierForSampling(commandBuffer, m_MultiScatteringLut);
		m_MultiScatteringReady = true;
		return true;
	}
	return false;
}

void VansAtmosphereSystem::DiscardRecordedFrame()
{
	// A failed frame graph may have submitted only some LUT writes. Rebuild
	// all dependent outputs from scratch on the next successful frame.
	m_StaticLutsDirty = true;
	m_TransmittanceReady = false;
	m_MultiScatteringReady = false;
	m_SkyViewReady = false;
	m_AerialReady = false;
}

void VansAtmosphereSystem::RecordViewLutUpdates(
	VansVKCommandBuffer& commandBuffer)
{
	if (!m_Initialized || m_GlobalSet == VK_NULL_HANDLE ||
		!m_TransmittanceReady ||
		!m_MultiScatteringReady)
		return;
	const std::vector<VkDescriptorSetLayout> layouts = {
		m_Scene->GetGlobalDescriptorSetLayout(), m_PassLayout
	};
	const std::vector<VkDescriptorSet> sets = { m_GlobalSet, m_PassSets.at(m_FrameResourceSlot) };

	{
		VANS_GPU_SCOPE_LANE(commandBuffer.GetVKCommandBuffer(), "Atmosphere.SkyView",
			m_Device->IsAsyncComputeEnabled() ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
		TransitionForWrite(commandBuffer, m_SkyViewLut, m_SkyViewReady);
		commandBuffer.EnsureComputeShader(*m_SkyViewShader, layouts);
		commandBuffer.DispatchCompute(
			*m_SkyViewShader,
			DivideRoundUp(m_Quality.skyViewWidth, 8u),
			DivideRoundUp(m_Quality.skyViewHeight, 8u), 1u, sets);
		BarrierForSampling(commandBuffer, m_SkyViewLut);
	}
	m_SkyViewReady = true;

	{
		VANS_GPU_SCOPE_LANE(commandBuffer.GetVKCommandBuffer(), "Atmosphere.AerialView",
			m_Device->IsAsyncComputeEnabled() ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
		TransitionForWrite(commandBuffer, m_AerialScattering, m_AerialReady);
		TransitionForWrite(commandBuffer, m_AerialClearScattering, m_AerialReady);
		TransitionForWrite(commandBuffer, m_AerialOpticalDepth, m_AerialReady);
		commandBuffer.EnsureComputeShader(*m_AerialPerspectiveShader, layouts);
		commandBuffer.DispatchCompute(
			*m_AerialPerspectiveShader,
			DivideRoundUp(m_AerialWidth, 8u),
			DivideRoundUp(m_AerialHeight, 8u),
			1u, sets);
		BarrierForSampling(commandBuffer, m_AerialScattering);
		BarrierForSampling(commandBuffer, m_AerialClearScattering);
		BarrierForSampling(commandBuffer, m_AerialOpticalDepth);
	}
	m_AerialReady = true;
}

bool VansAtmosphereSystem::ReinitializeViewResources(
	const VansAtmosphereQualityConfig& quality,
	std::uint32_t renderWidth,
	std::uint32_t renderHeight)
{
	if (!m_Initialized || !m_Device)
		return false;
	if (m_Quality.Key() != quality.Key())
		return Initialize(*m_Device, *m_Scene, quality, renderWidth, renderHeight);
	DestroyDescriptorResources();
	DestroyViewResources();
	m_RenderWidth = renderWidth;
	m_RenderHeight = renderHeight;
	if (!CreateViewResources() || !CreateDescriptorResources())
	{
		Shutdown();
		return false;
	}
	m_StaticLutsDirty = true;
	m_SkyViewReady = false;
	m_AerialReady = false;
	return true;
}

void VansAtmosphereSystem::DestroyViewResources()
{
	if (!m_Device)
		return;
	VkDevice device = m_Device->GetLogicDevice();
	m_SkyViewLut.DestroyVulkanImage(device);
	m_AerialScattering.DestroyVulkanImage(device);
	m_AerialClearScattering.DestroyVulkanImage(device);
	m_AerialOpticalDepth.DestroyVulkanImage(device);
	m_SkyViewReady = false;
	m_AerialReady = false;
}

void VansAtmosphereSystem::DestroyDescriptorResources()
{
	auto* descriptors = VansVKDescriptorManager::GetInstance();
	if (m_PassSets[0] != VK_NULL_HANDLE)
	{
		std::vector<VkDescriptorSet> sets(m_PassSets.begin(), m_PassSets.end());
		descriptors->DestroyDescriptorSet(sets);
		m_PassSets.fill(VK_NULL_HANDLE);
	}
	if (m_PassLayout != VK_NULL_HANDLE)
	{
		descriptors->ReleaseDescriptorSetLayout(m_PassLayout);
		m_PassLayout = VK_NULL_HANDLE;
	}
}

void VansAtmosphereSystem::Shutdown()
{
	if (!m_Device)
		return;
	VkDevice device = m_Device->GetLogicDevice();
	DestroyDescriptorResources();
	DestroyViewResources();
	m_TransmittanceLut.DestroyVulkanImage(device);
	m_MultiScatteringLut.DestroyVulkanImage(device);
	VansVKImage::DestroyImageView(device, m_NeutralCloudShadow);
	if (m_NeutralCloudParamsCreated)
		m_NeutralCloudParams.DestroyVulkanBuffer(device);
	m_NeutralCloudParamsCreated = false;
	m_White2D.DestroyVulkanImage(device);
	m_Black2D.DestroyVulkanImage(device);
	m_Zero3D.DestroyVulkanImage(device);
	for (std::size_t slot = 0; slot < m_FrameParamsBuffers.size(); ++slot)
	{
		if (m_StaticParamsBufferCreated[slot])
			m_StaticParamsBuffers[slot].DestroyVulkanBuffer(device);
		m_StaticParamsBufferCreated[slot] = false;
		if (m_FrameParamsBufferCreated[slot])
			m_FrameParamsBuffers[slot].DestroyVulkanBuffer(device);
		m_FrameParamsBufferCreated[slot] = false;
	}
	m_StaticParamsSlotUploaded.fill(false);
	m_FrameResourceSlot = 0;
	m_TransmittanceReady = false;
	m_MultiScatteringReady = false;
	m_HasUploadedStaticParams = false;
	m_GlobalSet = VK_NULL_HANDLE;
	m_Device = nullptr;
	m_Scene = nullptr;
	m_Initialized = false;
}
}
