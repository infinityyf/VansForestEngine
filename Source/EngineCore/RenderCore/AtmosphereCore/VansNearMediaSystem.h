#pragma once

#include "../VansRenderRuntimeConfig.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VulkanCore/VansVKImage.h"
#include "../../SceneCore/VansSceneLocalVolumetricFogComponentConfig.h"
#include "../../ParticleCore/VansParticleInstanceData.h"

#include <array>
#include <cstdint>
#include <memory>
#include <glm/glm.hpp>
#include <string>
#include <unordered_set>
#include <vector>

class VansScriptLocalVolumetricFogComponent;
class VansScriptObject;

namespace VansGraphics
{
	class VansComputeShader;
	class VansScene;
	class VansTexture;
	class VansVKCommandBuffer;
	class VansVKDevice;
	struct VansRenderViewSnapshot;

	inline constexpr std::uint32_t MaxLocalFogUserFieldDescriptors = 192;
	inline constexpr std::uint32_t MaxLocalFogFieldTextureDescriptors = 193;
	inline constexpr std::uint32_t MaxLocalFogFieldSampleHandles = 194;

	struct alignas(16) VansLocalFogFieldSampleMetadataGPU final
	{
		// x: descriptor，y/z: channel，w: 0 scalar / 1 vector2。
		glm::uvec4 descriptorChannelsAndKind{ 0u };
		// xy: texture resolution，z: mip count，w: signed decode dead-zone。
		glm::vec4 resolutionMipAndZeroThreshold{ 1.0f };
		// x: decode scale，y: decode bias。
		glm::vec4 decodeScaleBiasPadding{ 0.0f };
	};
	static_assert(sizeof(VansLocalFogFieldSampleMetadataGPU) == 48);

	// Local Fog 私有的 Texture2D field 资源表，不占用 PBR material texture slot。
	class VansLocalFogFieldResourceTable final
	{
	public:
		bool Initialize(VansVKDevice& device, VansScene& scene);
		void BeginBuild();
		std::uint32_t RegisterScalar(
			const Vans::VansLocalFogScalarTextureSourceConfig& source,
			const Vans::VansLocalFogTextureMapping2DConfig& mapping);
		std::uint32_t RegisterVector2(
			const Vans::VansLocalFogVector2TextureSourceConfig& source,
			const Vans::VansLocalFogTextureMapping2DConfig& mapping);
		bool EndBuild(std::uint32_t slot);
        bool CreateFrame(std::uint32_t slot);
        void TrimAtIdle(std::uint32_t count);
		void Shutdown();

		const std::vector<VkDescriptorImageInfo>& GetDescriptorInfos() const
		{
			return m_DescriptorInfos;
		}
		VkDescriptorBufferInfo GetMetadataDescriptor(std::uint32_t slot) const;

	private:
		struct DescriptorEntry final
		{
			std::string assetGuid;
			Vans::VansLocalFogTextureAddressMode addressMode =
				Vans::VansLocalFogTextureAddressMode::Repeat;
			VansTexture* texture = nullptr;
		};

		struct SampleEntry final
		{
			std::string assetGuid;
			Vans::VansLocalFogTextureAddressMode addressMode =
				Vans::VansLocalFogTextureAddressMode::Repeat;
			Vans::VansLocalFogTextureChannel channel0 =
				Vans::VansLocalFogTextureChannel::R;
			Vans::VansLocalFogTextureChannel channel1 =
				Vans::VansLocalFogTextureChannel::R;
			bool vector2 = false;
			std::uint32_t handle = 0u;
		};

		std::uint32_t RegisterSample(
			const std::string& assetGuid,
			Vans::VansLocalFogTextureAddressMode addressMode,
			Vans::VansLocalFogTextureChannel channel0,
			Vans::VansLocalFogTextureChannel channel1,
			bool vector2);
		VansTexture* ResolveTexture(const std::string& assetGuid);
		VkSampler SamplerFor(Vans::VansLocalFogTextureAddressMode addressMode) const;
		void ReportInvalidSourceOnce(const std::string& key, const std::string& message);

		VansVKDevice* m_Device = nullptr;
		VansScene* m_Scene = nullptr;
		VansTexture* m_NeutralTexture = nullptr;
		std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_MetadataBuffers;
		VkSampler m_RepeatSampler = VK_NULL_HANDLE;
		VkSampler m_ClampToEdgeSampler = VK_NULL_HANDLE;
		VkSampler m_ClampToBorderZeroSampler = VK_NULL_HANDLE;
		std::vector<DescriptorEntry> m_BuildDescriptors;
		std::vector<SampleEntry> m_BuildSamples;
		std::vector<VansLocalFogFieldSampleMetadataGPU> m_BuildMetadata;
		std::vector<VkDescriptorImageInfo> m_DescriptorInfos;
		std::unordered_set<std::string> m_ReportedInvalidSources;
		std::array<std::uint64_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_Signatures{};
		std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> m_HasSignature{};
	};

	struct alignas(16) VansNearMediaParamsGPU final
	{
		glm::vec4 depthRangeAndGrid{ 0.0f };
		// Slice power, valid history, history weight, sub-froxel jitter.
		glm::vec4 sliceHistoryAndJitter{ 0.0f };
		// x: 光源方向透射采样数，y: 最大追踪距离（米）。
		glm::vec4 lightTransmittance{ 0.0f };
	};
	static_assert(sizeof(VansNearMediaParamsGPU) == 48);

	struct alignas(16) VansWorldFogVolume final
	{
		glm::mat4 worldToLocal{ 1.0f };
		// x: extinction，y: anisotropy，z: receive cloud shadow。
		glm::vec4 extinctionAnisotropyCloudPadding{ 0.0f };
		// xyz: OBB 完整世界尺寸，w: 米制边缘淡化距离。
		glm::vec4 dimensionsAndEdgeFade{ 0.0f };
		glm::vec4 scatteringAlbedo{ 0.0f };
		glm::vec4 emissivePerMeter{ 0.0f };
		glm::vec4 lightingAndDistanceFade{ 0.0f };
	};
	static_assert(sizeof(VansWorldFogVolume) == 144);

	struct VansWorldFogFrame final
	{
		std::vector<VansWorldFogVolume> volumes;
		const char* unsupported = nullptr;
	};

	struct alignas(16) VansLocalFogVolumeGPU final
	{
		VansWorldFogVolume medium;
		glm::uvec4 fieldHandlesAndFlags{ 0u };
		glm::vec4 shapeTilingOffset{ 0.0f };
		glm::vec4 shapeRemapInfluenceLod{ 0.0f };
		glm::vec4 detailTilingOffset{ 0.0f };
		glm::vec4 detailRemapInfluenceLod{ 0.0f };
		glm::vec4 flowTilingOffset{ 0.0f };
		glm::vec4 flowSpeedDistancePhaseLod{ 0.0f };
		glm::vec4 flowFallbackDirectionPadding{ 0.0f };
		glm::vec4 noiseVelocityRoll{ 0.0f };
	};
	static_assert(sizeof(VansLocalFogVolumeGPU) == 288);

	// 相机剔除前的投影体。球体直接带密度参数，雾区引用同帧材质与字段表。
	struct alignas(16) VansMediumCaster final
	{
		glm::vec4 bounds;
		glm::vec4 optics; // 消光、软边、尺度、强度。
		glm::vec4 phase;
		glm::uvec4 source{}; // x=0 球，1 局部雾，2 SVT。y 为对应材质表下标。
	};
	static_assert(sizeof(VansMediumCaster) == 64);

	struct alignas(16) VansVolumetricParticleParamsGPU final
	{
		// x: 有效粒子数，y: 每 Tile 候选上限，z/w: Froxel XY 尺寸。
		glm::uvec4 particleCountCandidateLimitAndGrid{ 0u };
	};
	static_assert(sizeof(VansVolumetricParticleParamsGPU) == 16);

	// NearMedia 联合积分物理大气、近地高度雾与所有 LocalVolumetricFog 组件，
	// 只输出累计散射和 optical depth，不直接写 SceneColor。
	class VansNearMediaSystem final
	{
	public:
		bool Initialize(VansVKDevice& device, VansScene& scene,
			const VansNearMediaQualityConfig& quality,
			std::uint32_t renderWidth, std::uint32_t renderHeight);
		bool Matches(const VansNearMediaQualityConfig& quality, std::uint32_t width, std::uint32_t height) const
		{
			return m_Initialized && m_RenderWidth == width && m_RenderHeight == height && m_Quality.Key() == quality.Key();
		}
		// Unculled media for rays outside the camera frustum. Publish only at frame preparation or idle.
		std::shared_ptr<const VansWorldFogFrame> CaptureWorldFog();
		void Record(VansVKCommandBuffer& commandBuffer);
		void Prepare(
			const VansRenderViewSnapshot& view,
			bool featureRequested,
			const std::vector<VansVolumetricParticleInstanceData>& instances);
		const std::vector<VansMediumCaster>& MediumCasters() const { return m_MediumCasters; }
		VkDescriptorSetLayout FieldLayout() const { return m_PassLayout; }
		VkDescriptorSet FieldSet(std::uint32_t slot) const { return m_PassSets.at(slot)[m_FrameParity & 1u]; }
		void InvalidateHistory() { m_HistoryValid = false; }
		void DiscardRecordedFrame();
        bool GrowFramesAtIdle(std::uint32_t count);
        void TrimFramesAtIdle(std::uint32_t count);
		void BindGlobalDescriptor(VkDescriptorSet globalSet, std::uint32_t slot);
		void Shutdown();

		VkDescriptorImageInfo GetScatteringDescriptor();
		VkDescriptorImageInfo GetOpticalDepthDescriptor();
		VkDescriptorImageInfo GetCurrentInjectionDescriptor();
		const VansNearMediaQualityConfig& GetQuality() const { return m_Quality; }
		struct ResourceImages
		{
			VkImage rawInjection = VK_NULL_HANDLE;
			VkImage materialScatteringExtinction = VK_NULL_HANDLE;
			VkImage materialLightingPhaseCloud = VK_NULL_HANDLE;
			VkImage materialEmissiveWeight = VK_NULL_HANDLE;
			std::array<VkImage, 2> volumetricParticleActivity{};
			std::array<VkImage, 2> injection{};
			VkImage scattering = VK_NULL_HANDLE;
			VkImage opticalDepth = VK_NULL_HANDLE;
		};
		ResourceImages GetResourceImages()
		{
			if (!m_Initialized)
				return {};
			return {
				m_RawInjection.GetImage(),
				m_MaterialScatteringExtinction.GetImage(),
				m_MaterialLightingPhaseCloud.GetImage(),
				m_MaterialEmissiveWeight.GetImage(),
				{ m_VolumetricParticleActivity[0].GetImage(),
					m_VolumetricParticleActivity[1].GetImage() },
				{ m_Injection[0].GetImage(), m_Injection[1].GetImage() },
				m_Scattering.GetImage(), m_OpticalDepth.GetImage()
			};
		}

	private:
		static constexpr std::uint32_t MaxLocalFogVolumes = 2u * 32u;
		static constexpr std::uint32_t MaxVolumetricParticles = 4096;
		static constexpr std::uint32_t MaxVolumetricParticleCandidatesPerTile = 32;

		struct LocalFogRegistryEntry final
		{
			VansScriptObject* object = nullptr;
			VansScriptLocalVolumetricFogComponent* component = nullptr;
		};

		bool CreateResources();
		bool GrowPassSlots(bool withParticles, std::uint32_t count);
        void TrimPassSlots(bool withParticles, std::uint32_t count);
		bool CreateVolumetricParticleResources();
		bool ValidateLocalFogFieldDescriptorSupport() const;
		void UpdateLocalFogFieldDescriptors(std::uint32_t slot);
		void DestroyResources();
		void DestroyVolumetricParticleResources();
		void UploadParameters(std::uint32_t slot);
		void RefreshLocalFogRegistry();
		void CollectLocalFogVolumes(std::uint32_t slot);
		void PrepareVolumetricParticles(const VansRenderViewSnapshot& view, bool featureRequested,
			const std::vector<VansVolumetricParticleInstanceData>& instances);
		void TransitionForWrite(VansVKCommandBuffer& commandBuffer,
			VansVKImage& image, bool initialized);
		void BarrierForSampling(VansVKCommandBuffer& commandBuffer, VansVKImage& image);

		VansVKDevice* m_Device = nullptr;
		VansScene* m_Scene = nullptr;
		VansNearMediaQualityConfig m_Quality{};
		std::uint32_t m_RenderWidth = 0;
		std::uint32_t m_RenderHeight = 0;
		std::uint32_t m_GridWidth = 0;
		std::uint32_t m_GridHeight = 0;
		float m_PreviousEffectiveFarDistanceMeters = 0.0f;
		struct FrameBuffers final
		{
			VansVKBuffer params;
			VansVKBuffer localFogVolumes;
			VansVKBuffer localFogTileMasks;
			VansVKBuffer volumetricParticles;
			VansVKBuffer volumetricParticleTileHeaders;
			VansVKBuffer volumetricParticleTileIndices;
			VansVKBuffer volumetricParticleParams;
		};
		std::array<FrameBuffers, VansCommandRecordingConfig::MaximumFramesInFlight> m_FrameBuffers;
		VansLocalFogFieldResourceTable m_LocalFogFieldResources;
		std::array<bool, VansCommandRecordingConfig::MaximumFramesInFlight> m_LocalFogFieldDescriptorsDirty{};
		std::uint64_t m_LocalFogRegistryGeneration = UINT64_MAX;
		std::vector<LocalFogRegistryEntry> m_LocalFogRegistry;
		VansWorldFogFrame m_WorldFogScratch;
		std::shared_ptr<const VansWorldFogFrame> m_WorldFog;
		// 每帧重写内容但复用容量，避免候选表造成瞬时分配。
		std::vector<VansLocalFogVolumeGPU> m_LocalFogVolumeScratch;
		std::vector<VansMediumCaster> m_MediumCasters;
		std::vector<glm::uvec2> m_LocalFogTileMasks;
		std::vector<VansLocalFogVolumeGPU> m_PreviousVolumes;
		std::vector<VansVolumetricParticleInstanceData> m_VolumetricParticleScratch;
		std::vector<glm::uvec2> m_VolumetricParticleTileHeaderScratch;
		std::vector<std::uint32_t> m_VolumetricParticleTileIndexScratch;
		VansVKImage m_RawInjection;
		VansVKImage m_MaterialScatteringExtinction;
		VansVKImage m_MaterialLightingPhaseCloud;
		VansVKImage m_MaterialEmissiveWeight;
		VansVKImage m_VolumetricParticleActivity[2];
		VansVKImage m_Injection[2];
		VansVKImage m_Scattering;
		VansVKImage m_OpticalDepth;
		VkDescriptorSetLayout m_PassLayout = VK_NULL_HANDLE;
		std::array<std::array<VkDescriptorSet, 2>, VansCommandRecordingConfig::MaximumFramesInFlight> m_PassSets{};
		VkDescriptorSetLayout m_VolumetricParticlePassLayout = VK_NULL_HANDLE;
		std::array<std::array<VkDescriptorSet, 2>, VansCommandRecordingConfig::MaximumFramesInFlight> m_VolumetricParticlePassSets{};
		VansComputeShader* m_InjectionShader = nullptr;
		VansComputeShader* m_LightingShader = nullptr;
		VansComputeShader* m_TemporalResolveShader = nullptr;
		VansComputeShader* m_IntegrationShader = nullptr;
		VansComputeShader* m_NearMediaUnifiedInjectionShader = nullptr;
		VansComputeShader* m_VolumetricParticleTemporalResolveShader = nullptr;
		std::uint32_t m_FrameParity = 0;
		bool m_RawInjectionInitialized = false;
		bool m_MaterialVolumesInitialized = false;
		bool m_VolumetricParticleActivityInitialized[2]{ false, false };
		bool m_InjectionInitialized[2]{ false, false };
		bool m_HasResolvedInjection = false;
		bool m_HistoryValid = false;
		bool m_OutputInitialized = false;
		bool m_VolumetricParticleResourcesCreated = false;
		bool m_VolumetricParticleFeatureRequested = false;
		bool m_PreviousVolumetricParticleFeatureRequested = false;
		bool m_VolumetricParticlePreparationFailed = false;
		bool m_VolumetricParticleFirstNonEmptyInputLogged = false;
		bool m_VolumetricParticleFirstDispatchLogged = false;
		bool m_VolumetricParticleOverflowFallbackLogged = false;
		bool m_Initialized = false;
	};
}
