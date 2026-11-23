#pragma once

#include "VansCrowdRenderFrame.h"
#include "../WeatherCore/VansWind.h"
#include "VegetationCore/VansTreeWind.h"
#include "../TerrainCore/VansTerrainInteraction.h"
#include "BRDFData/VansLightCookie.h"
#include "Particles/VansParticleRenderAsset.h"
#include "../ParticleCore/VansParticleFrameData.h"
#include "../RuntimeCore/VansGenerationPool.h"
#include "SkyLightingCore/VansSkyLightingTypes.h"
#include "AtmosphereCore/VansAtmosphereTypes.h"

#include "VansRenderBounds.h"
#include "TextureStreaming/VansTextureStreamDemand.h"
#include "VansRenderBootstrapSettings.h"
#include "VansRenderSerial.h"
#include "VansRenderWorld.h"
#include "VansProjectRenderPassState.h"
#include "BRDFData/VansLightFrameTypes.h"
#include "BRDFData/VansPBR.h"
#include "ShadowCore/VansPunctualShadowTypes.h"
#include "GICore/VansGISettings.h"
#include "GICore/VansGIVoxelMaterial.h"
#include "VansPostProcessProfile.h"
#include "../AnimationCore/VansAnimationTypes.h"
#include "../ParticleCore/VansParticleInstanceData.h"
#include "../PcgCore/VansPcgBatchPlan.h"
#include "../PcgCore/VansPcgSplineField.h"

#include <cstddef>
#include <memory>
#include <cstdint>
#include <string_view>
#include <glm/glm.hpp>
#include "WeatherCore/VansSurfaceWeather.h"
#include <string>
#include <utility>
#include <vector>

namespace VansEngine {struct VansClothPreparedMesh;}
namespace VansGraphics
{
	enum class VansMainCameraCullClass : std::uint8_t
	{
		Opaque,
		Hair,
		Transparent,
		ForwardOpaquePreAtmosphere,
		Decal
	};

	// Main-owned project/runtime configuration copied into every immutable frame.
	// Backend visibility state consumes this value and never reads Scene settings.
	struct VansMainCameraHiZCullSettings final
	{
		bool enabled = true;
		bool enableOpaque = true;
		bool enableHair = true;
		bool enableTransparent = false;
		bool enableDecal = true;
		bool enableForwardOpaquePreAtmosphere = true;
		float depthBiasMeters = 0.35f;
		float cameraMotionDisableDistance = 1.0f;
		float cameraMotionDisableAngleRadians = glm::radians(8.0f);
		uint32_t forceVisibleFramesAfterChange = 1;
		uint32_t refreshCulledEveryNFrames = 30;
		float maxScreenCoverageForCull = 0.65f;
	};

	// 静态项的 OBB 与诊断名称由 RT 代理持有，其余候选随帧传递完整值。
	struct VansRenderMainCameraCullInput final
	{
		static constexpr std::uint32_t Retained = UINT32_MAX;
		VansRenderProxyHandle proxy;
		std::uint32_t detailIndex = Retained;
		VansMainCameraCullClass cullClass = VansMainCameraCullClass::Opaque;
	};

	struct VansRenderMainCameraCullDetail final
	{
		std::string nodeName;
		VansRenderBounds bounds;
	};

	class VansRenderMainCameraCullList final
	{
	public:
		VansRenderMainCameraCullList() = default;
		VansRenderMainCameraCullList(const VansRenderMainCameraCullList&) = default;
		VansRenderMainCameraCullList(VansRenderMainCameraCullList&&) noexcept = default;
		VansRenderMainCameraCullList& operator=(VansRenderMainCameraCullList other) noexcept
		{
			m_Inputs.swap(other.m_Inputs);
			m_Details.swap(other.m_Details);
			return *this;
		}

		void Reserve(std::size_t inputs, std::size_t details)
		{
			m_Inputs.reserve(inputs);
			m_Details.reserve(details);
		}

		bool AppendRetained(VansRenderProxyHandle proxy, VansMainCameraCullClass cullClass)
		{
			if (!proxy.IsValid())
				return false;
			m_Inputs.push_back({proxy, VansRenderMainCameraCullInput::Retained, cullClass});
			return true;
		}

		bool AppendDetailed(VansRenderProxyHandle proxy, VansMainCameraCullClass cullClass,
			VansRenderMainCameraCullDetail detail)
		{
			if (!proxy.IsValid() || m_Details.size() >= VansRenderMainCameraCullInput::Retained)
				return false;
			detail.bounds.valid = detail.bounds.IsValid();
			const auto index = static_cast<std::uint32_t>(m_Details.size());
			m_Inputs.push_back({proxy, index, cullClass});
			try
			{
				m_Details.push_back(std::move(detail));
			}
			catch (...)
			{
				m_Inputs.pop_back();
				throw;
			}
			return true;
		}

		const std::vector<VansRenderMainCameraCullInput>& Inputs() const { return m_Inputs; }
		const std::vector<VansRenderMainCameraCullDetail>& Details() const { return m_Details; }

	private:
		std::vector<VansRenderMainCameraCullInput> m_Inputs;
		std::vector<VansRenderMainCameraCullDetail> m_Details;
	};

	struct VansRenderFeatureFrameFlags final
	{
		bool hasPunctualShadowJobs = false;
		bool hasWater = false;
        bool hasHair = false;
		bool hasDecal = false;
		bool hasForwardOpaquePreAtmosphere = false;
		bool hasRainPrecipitation = false;
		bool usesUnifiedTransparency = false;
        bool usesResolvedTemporalSurfaces=false;
        bool usesFixedWorldGI=false;

		bool Any() const
		{
			return hasPunctualShadowJobs || hasWater || hasHair || hasDecal ||
				hasForwardOpaquePreAtmosphere || hasRainPrecipitation || usesUnifiedTransparency;
		}
	};

	struct VansRenderShadowCasterInput final
	{
		static_assert(kVansRenderBootstrapSettings.cascadeCount <= 8u);
		static constexpr std::uint8_t AllDirectionalCascades =
			static_cast<std::uint8_t>((1u << kVansRenderBootstrapSettings.cascadeCount) - 1u);
		VansRenderProxyHandle proxy;
		VansRenderBounds bounds;
		uint32_t shadowCasterMask = 0xffffffffu;
		bool dynamic = false;
		bool hasBounds = false;
	};

	// Main 只发布灯光与相机的值输入。Atlas 分配、驻留、dirty 状态、
	// job 生成和提交确认全部由 backend-owned shadow state 处理。
	struct VansRenderPunctualShadowFrameInput final
	{
		VansPunctualShadowCameraData camera;
		std::vector<VansPunctualShadowLightInput> lights;
		bool prepared = false;

		bool IsComplete() const
		{
			return prepared && camera.viewportWidth > 0 && camera.viewportHeight > 0;
		}
	};

	// Main-owned, structured light values. Backend resolves punctual-shadow meta
	// indices and packs the exact shader ABI only after its shadow state is ready.
	namespace WorldLightIndex { struct Index; }

	struct VansRenderLightFrameData final
	{
        VansSkyLightingFrame skyLighting;
        VansLightCookieFrame cookies;
		std::vector<VansDirectionalLightGPU> directionalLights;
		std::vector<VansPointLight> pointLights;
		std::vector<VansSpotLight> spotLights;
		std::vector<VansRectLightGPU> rectLights;
		std::shared_ptr<const WorldLightIndex::Index> worldLightIndex;
		uint32_t punctualShadowMapWidth = 0;
		float frameSequence = 0.0f;
		bool prepared = false;

		bool IsComplete() const { return prepared && punctualShadowMapWidth > 0; }
	};

	// Main-owned value data for one render-frame transform upload. This is a
	// transport contract, not the Vulkan ModelDataStruct ABI.
	struct VansRenderTransformFrameData final
	{
		VansRenderProxyHandle proxy;
		glm::mat4 modelMatrix{ 1.0f };
		glm::mat4 normalMatrix{ 1.0f };
		glm::vec4 position{ 0.0f };
		glm::vec4 scale{ 1.0f };
		glm::mat4 previousModelMatrix{ 1.0f };
	};

	// Dynamic producer results are copied on Main and addressed by their stable
	// scene-list slot for the lifetime of sceneEpoch.  Scene structural changes
	// are ordered behind a RenderSystem idle barrier, so RT never dereferences
	// gameplay/controller state while Main prepares the next frame.
	struct VansRenderAnimationFrameData final
	{
		std::uint32_t animationNodeIndex = 0;
		BoneMatricesSSBO boneMatrices{};
        bool resetHistory = false;
	};

    struct VansRenderClothGeometry final
    {
        VansRenderBounds bounds;
        glm::mat4 model{1};
        std::shared_ptr<const VansEngine::VansClothPreparedMesh> mesh;
        // GPU skin-cache frames publish only immutable simulation particles.
        std::vector<glm::vec4> simulationParticles;
        std::vector<glm::vec4> currentWorldPositions;
        std::vector<std::uint16_t> simulatedVertices;
    };
	struct VansRenderClothFrameData final
	{
        std::string entityGuid;
        Vans::VansGenerationHandle instance;
        glm::mat4 model{1};
        VansRenderFrameId historyResetFrame;
        VansRenderBounds bounds;
        std::shared_ptr<const VansRenderClothGeometry> geometry;
	};

    struct VansRenderParticleFrameData final
    {
        Vans::VansGenerationHandle instance;
        std::shared_ptr<const VansParticleRenderAsset> asset;
        VansParticleFrameData data;
        bool volumetricInjectionEnabled = false;
    };

	struct VansRenderRectLightVideoFrameData final
	{
		std::uint32_t videoRuntimeIndex = 0;
		std::int32_t rectLightLayer = -1;
	};

	struct VansRenderMaterialBufferSnapshot final
	{
		std::uint32_t elementStride = 0;
		std::vector<std::uint8_t> bytes;
	};

	// Material/editor/timeline parameters remain Main-owned.  The published frame
	// carries complete value buffers; only RT writes the mapped Vulkan buffers.
	struct VansRenderMaterialFrameData final
	{
		VansRenderMaterialBufferSnapshot pbr;
		VansRenderMaterialBufferSnapshot cloth;
        VansRenderMaterialBufferSnapshot hair;
		VansRenderMaterialBufferSnapshot treeLeaf;
		VansRenderMaterialBufferSnapshot skin;
		VansRenderMaterialBufferSnapshot custom;
		bool materialTextureBindingsChanged = false;
		std::uint64_t clothLightingRevision = 0;
        std::shared_ptr<const VansGIVoxelMaterialInputs> voxelMaterials;
		bool prepared = false;
	};

	struct VansRenderGIFrameData final
	{
		VansGISettings settings;
		bool rebuildProbeResources = false;
		bool updateParameters = false;
		bool prepared = false;
	};

	struct VansRenderPostProcessFrameData final
	{
		VansPostProcessParamsGPU params{};
		VansExposureAdaptParamsGPU exposure{};
		VansBloomParamsGPU bloom{};
		VansBloomShapeParamsGPU bloomShape{};
		VansDepthOfFieldParamsGPU depthOfField{};
		bool enableAutoExposure = false;
		bool enableDepthOfField = false;
		bool enableBloom = false;
		bool blurTransmissionBackground = true;
		bool staticParametersDirty = false;
		bool prepared = false;
	};

	enum class VansRenderTerrainTexture : std::uint8_t
	{
		Height,
		Splat0,
		Splat1
	};

	struct VansRenderTerrainRegionUpload final
	{
		std::string assetGuid;
		VansRenderTerrainTexture texture = VansRenderTerrainTexture::Height;
		std::uint32_t x = 0;
		std::uint32_t y = 0;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		std::vector<std::uint8_t> bytes;
		bool retainFixedProbeLayout = false;
	};

	// Owned by VansRenderFramePacket after publication. No Scene/RenderNode/Vk
	// pointers or borrowed spans are permitted here.
	struct VansRenderSceneFrameSnapshot final
	{
		std::uint64_t sceneEpoch = 0;
		bool sceneReady = false;
		bool reflectionProbeIsolatedDebugOutput = false;
		VansRenderLightFrameData light;
		VansAtmosphereLightingFrame atmosphereLighting{};
		std::vector<VansRenderTransformFrameData> transforms;
		std::vector<VansRenderAnimationFrameData> animations;
		struct DrawLod
		{
			VansProjectSceneBucket bucket;
			std::uint32_t nodeIndex;
			std::uint32_t transformId;
			std::uint32_t level;
		};
		std::vector<DrawLod> drawLods;
		std::vector<std::vector<VansCrowdRenderInstance>> crowd;
		std::vector<VansRenderClothFrameData> cloth;
		std::vector<VansRenderParticleFrameData> particles;
		std::vector<VansRenderRectLightVideoFrameData> rectLightVideos;
		VansRenderMaterialFrameData materials;
		VansProjectRenderPassFrameInput projectPasses;
		VansRenderGIFrameData gi;
		VansRenderPostProcessFrameData postProcess;
		VansSurfaceWeatherFrameData surfaceWeather;
		Vans::VansWindSample wind;
        VansTreeWindFrame treeWind;
		std::vector<VansRenderTerrainRegionUpload> terrainUploads;
		Vans::VansTerrainInteraction terrainInteraction;
		std::shared_ptr<const Vans::VansPcgSplineFieldSnapshot> splineFieldUpdate;
		std::vector<std::shared_ptr<const Vans::VansPcgBatchUpdate>> vegetationUpdates;
		VansMainCameraHiZCullSettings mainCameraHiZCullSettings;
		VansRenderMainCameraCullList mainCameraCull;
		std::vector<VansTextureStreamDemand> textureDemand;
		std::vector<VansRenderShadowCasterInput> shadowCasters;
		VansRenderPunctualShadowFrameInput punctualShadow;
		// RenderThread 接管快照所有权后可在录制前填充 jobs；Main 发布时必须为空。
		std::vector<VansPunctualShadowRenderJob> punctualShadowJobs;
		VansRenderFeatureFrameFlags features;

		VansRenderMainCameraCullDataView ResolveMainCameraCullData(
			const VansRenderMainCameraCullInput& input, const VansRenderWorld& world) const
		{
			if (input.detailIndex == VansRenderMainCameraCullInput::Retained)
				return world.ResolveMainCameraCullData(input.proxy);
			const auto& details = mainCameraCull.Details();
			if (input.detailIndex >= details.size())
				return {};
			const auto& detail = details[input.detailIndex];
			return {detail.nodeName, detail.bounds.valid ? &detail.bounds : nullptr};
		}
	};
}
