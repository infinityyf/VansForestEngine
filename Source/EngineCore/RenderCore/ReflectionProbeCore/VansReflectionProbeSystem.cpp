#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#endif

#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../VansRenderDiagnostics.h"
#include "VansReflectionProbeSystem.h"
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansShader.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../VulkanCore/VansVKMemoryManager.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include <cstddef>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <unordered_set>
#include <queue>
#include <limits>
#include <system_error>
#include <fstream>
#include <sstream>
#include <../../GLM/gtc/matrix_transform.hpp>
#include "VansReflectionProbeCache.h"
#include "VansReflectionProbePartitionStorage.h"
#include "VansReflectionProbeLightCapture.h"
#include "../GICore/VansGIOffscreenBake.h"
#include "VansReflectionProbeTerrainDecals.h"
#include "VansReflectionProbeGrassCapture.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "../TerrainCore/VansTerrain.h"
#include "../VegetationCore/VansVegetationCollection.h"
#include "../VegetationCore/VansVegetationSystem.h"
#include "../../AssetCore/VansDerivedArtifactLayout.h"
#include "../../SceneCore/VansSceneReflectionProbeConfigReader.h"

namespace fs = std::filesystem;

namespace VansGraphics
{
	namespace
	{
		void NameProbeResource(VkDevice device, VkObjectType type, uint64_t handle, const std::string& name)
		{
#ifdef _DEBUG
			if (!handle || !vkSetDebugUtilsObjectNameEXT) return;
			VkDebugUtilsObjectNameInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
			info.objectType = type; info.objectHandle = handle; info.pObjectName = name.c_str();
			vkSetDebugUtilsObjectNameEXT(device, &info);
#endif
		}

		struct CaptureCameraData
		{
			glm::mat4 viewProjection;
			glm::mat4 inverseViewProjection;
			glm::vec4 position;
		};

		struct CaptureDrawData
		{
			glm::mat4 model;
			glm::vec4 albedo;
			glm::vec4 emissive;
			glm::vec4 params;
		};

		glm::vec3 ToVec3(const std::array<float, 3>& value)
		{
			return glm::vec3(value[0], value[1], value[2]);
		}

        std::array<float, 3> ToArray(const glm::vec3& value)
        {
            return {value.x, value.y, value.z};
        }

        ReflectionProbePlacementSettings PlacementFor(const Vans::VansSceneReflectionProbePartitionSettings& partition)
        {
            const auto& p = partition.placement;
            ReflectionProbePlacementSettings settings;
            settings.volumeMin = ToVec3(partition.boundsMin);
            settings.volumeMax = ToVec3(partition.boundsMax);
            settings.cellSize = p.cellSize;
            settings.minCaptureClearance = p.minCaptureClearance;
            settings.indoorSpacing = p.indoorSpacing;
            settings.corridorSpacing = p.corridorSpacing;
            settings.outdoorSpacing = p.outdoorSpacing;
            settings.solidThreshold = p.solidThreshold;
            settings.refinementThreshold = p.refinementThreshold;
            settings.maxProbeCount = p.maxProbeCount;
            settings.uniformSpacing = p.uniformSpacing;
            settings.uniformProbeResolution = p.defaultResolution;
            return settings;
        }

        void SavePlacement(const ReflectionProbePlacementSettings& p, Vans::VansSceneReflectionProbePartitionSettings& partition)
        {
            partition.boundsMin = ToArray(p.volumeMin);
            partition.boundsMax = ToArray(p.volumeMax);
            partition.placement = {p.cellSize, p.minCaptureClearance, p.indoorSpacing, p.corridorSpacing,
                p.outdoorSpacing, p.solidThreshold, p.refinementThreshold, p.maxProbeCount,
                p.uniformProbeResolution, Vans::ReflectionProbeMipCount(p.uniformProbeResolution), p.uniformSpacing};
        }

        VansReflectionProbeDesc ProjectProbe(const Vans::VansSceneReflectionProbeDescConfig& config,
            const Vans::VansSceneReflectionProbePartitionSettings& partition)
        {
            VansReflectionProbeDesc p;
            p.id = config.id;
            p.partitionId = partition.id;
            p.partitionEnabled = partition.enabled;
            p.name = config.name;
            p.enabled = config.enabled;
            p.pinned = config.pinned;
            p.residencyClass = config.residencyClass;
            p.shape = config.shape;
            p.position = ToVec3(config.position);
            p.capturePosition = ToVec3(config.capturePosition);
            p.boxMin = ToVec3(config.boxMin);
            p.boxMax = ToVec3(config.boxMax);
            p.radius = config.radius;
            p.blendDistance = config.blendDistance;
            p.priority = config.priority;
            p.intensity = config.intensity;
            p.specularIntensity = config.specularIntensity;
            p.nearPlane = config.nearPlane;
            p.farPlane = config.farPlane;
            p.resolution = config.resolution;
            p.mipCount = config.mipCount;
            p.cullingMask = config.cullingMask;
            p.boxProjection = config.boxProjection;
            return p;
        }

        Vans::VansSceneReflectionProbeDescConfig AuthorProbe(const VansReflectionProbeDesc& p)
        {
            return {p.id, p.name, p.enabled, p.pinned, p.residencyClass, p.shape,
                ToArray(p.position), ToArray(p.capturePosition), ToArray(p.boxMin), ToArray(p.boxMax),
                p.radius, p.blendDistance, p.priority, p.intensity, p.specularIntensity,
                p.nearPlane, p.farPlane, p.resolution, p.mipCount, p.cullingMask, p.boxProjection};
        }
    }

	VansReflectionProbeSystem::VansReflectionProbeSystem() : m_State(std::make_unique<RuntimeState>()) {}

	VansReflectionProbeSystem::~VansReflectionProbeSystem()
	{
		if (m_State->m_Device != VK_NULL_HANDLE) Clear(m_State->m_Device);
	}

    void VansReflectionProbeSystem::LoadFromSceneConfig(const Vans::VansSceneReflectionProbeConfig& config,
        const std::string& scenePath, const fs::path& projectRoot)
    {
        auto& out = m_State->config;
        out = {};
        out.m_SceneGuid = config.sceneGuid;
        out.m_ScenePath = scenePath;
        out.m_ProjectRoot = projectRoot;
        if (m_PackagedContentMount) out.m_ContentMount = m_PackagedContentMount;
        else if (!projectRoot.empty()) Vans::VansMountDirectory(projectRoot, out.m_ContentMount);
        out.m_Streaming = config.streaming;
        out.m_LightingSettings = {config.lighting.maxBlendCount,
            config.lighting.ssrRoughnessFadeStart, config.lighting.ssrRoughnessFadeEnd};
        for (const auto& partition : config.partitions)
        {
            out.m_Partitions.push_back(partition);
            for (const auto& probe : partition.probes) out.m_Probes.push_back(ProjectProbe(probe, partition));
        }
        if (!out.m_Partitions.empty())
            out.m_PlacementSettings = PlacementFor(out.m_Partitions.front());
        m_State->m_BakeResults.assign(out.m_Probes.size(), {});
        m_State->m_PlacementError.clear();
    }

    Vans::VansSceneReflectionProbeConfig VansReflectionProbeSystem::BuildAuthoringConfig() const
    {
        const auto& in = m_State->config;
        Vans::VansSceneReflectionProbeConfig result;
        result.sceneGuid = in.m_SceneGuid;
        result.streaming = in.m_Streaming;
        result.lighting = {in.m_LightingSettings.maxBlendCount,
            in.m_LightingSettings.ssrRoughnessFadeStart, in.m_LightingSettings.ssrRoughnessFadeEnd};
        for (const auto& settings : in.m_Partitions)
        {
            auto& partition = result.partitions.emplace_back();
            static_cast<Vans::VansSceneReflectionProbePartitionSettings&>(partition) = settings;
            for (const auto& probe : in.m_Probes)
                if (probe.partitionId == partition.id) partition.probes.push_back(AuthorProbe(probe));
        }
        return result;
    }

    std::string VansReflectionProbeSystem::GetPartitionName(Vans::VansAssetGuid id) const
    {
        for (const auto& p : m_State->config.m_Partitions)
            if (p.id == id) return p.name;
        return {};
    }


	void VansReflectionProbeSystem::Clear(VkDevice device)
	{
		DestroyCaptureWorkspace();
		m_State->m_Streaming.reset();
		for (auto& slot : m_State->m_Slots)
		{
			slot.pages = {};
			slot.indexWords.clear();
			slot.metadata.DestroyVulkanBuffer(device);
			slot.index.DestroyVulkanBuffer(device);
		}
		m_State->m_Neutral.reset();
		m_State->m_SpatialIndex.Clear();
		m_State->m_GlobalDescriptorSets.clear();
		m_State->m_Device = VK_NULL_HANDLE;
		m_State->m_GPUProbes.clear();
		std::atomic_store(&m_EditorSnapshot, std::shared_ptr<const EditorSnapshot>{});
	}

	std::shared_ptr<const VansReflectionProbeSystem::EditorSnapshot> VansReflectionProbeSystem::GetEditorSnapshot() const
	{
		return std::atomic_load(&m_EditorSnapshot);
	}

	void VansReflectionProbeSystem::PublishEditorSnapshot()
	{
		auto snapshot = std::make_shared<EditorSnapshot>();
		snapshot->results = m_State->m_BakeResults;
		if (m_State->m_Streaming)
		{
			snapshot->bytes = m_State->m_Streaming->PhysicalBytes();
			const auto& pages = m_State->m_Streaming->Published();
			for (size_t i = 0; i < pages.size(); ++i)
			{
				snapshot->pages[i] = pages[i];
				snapshot->pageCount += pages[i] != nullptr;
			}
		}
		std::atomic_store(&m_EditorSnapshot, std::shared_ptr<const EditorSnapshot>(std::move(snapshot)));
	}

    bool VansReflectionProbeSystem::ClearAutoProbes(const VansScene&, VansVKDevice&)
    {
        m_State->config.m_PlacementResult = {};
        m_State->config.m_PreviewPartition = {};
        m_State->m_PlacementError.clear();
        return true;
    }

    void VansReflectionProbeSystem::ConvertToManual(size_t index)
    {
        if (index < m_State->config.m_Probes.size())
            m_State->config.m_Probes[index].pinned = true;
    }

	void VansReflectionProbeSystem::CopyConfigurationTo(VansReflectionProbeSystem& pending) const
	{
		pending.m_State->config = m_State->config;
		pending.m_State->m_BakeResults = m_State->m_BakeResults;
		pending.m_ContentIO = m_ContentIO;
	}

	void VansReflectionProbeSystem::CommitResources(VansVKDevice& device,
		const std::shared_ptr<VansReflectionProbeSystem>& pending)
	{
		// 先准备退役记录；若分配记录失败，当前描述符和布局仍未被修改。
		// 当前 GUI 帧可能已引用旧 face view，沿用现有帧完成后的释放机制。
		device.EnqueueDeferredDelete([pending]() {});
		pending->UpdateGlobalDescriptors(m_State->m_GlobalDescriptorSets);
		m_State.swap(pending->m_State);
		pending->m_State->m_Streaming.reset();
		PublishEditorSnapshot();
	}

	bool VansReflectionProbeSystem::ApplySettings(const VansScene& scene, VansVKDevice& device,
		const ReflectionProbePlacementSettings& placement, const ReflectionProbeLightingSettings& lighting,
		const ReflectionProbeEditorState& editor, const std::vector<VansReflectionProbeDesc>& edits,
		bool forceRegenerate)
	{
		auto pending = std::make_shared<VansReflectionProbeSystem>();
		try
		{
			CopyConfigurationTo(*pending);
			bool rebuild = false;
			if (!pending->PrepareSettings(scene, device, placement, lighting, editor, edits, forceRegenerate, rebuild))
			{ m_State->m_PlacementError = pending->m_State->m_PlacementError; return false; }
			if (m_State->m_Device == VK_NULL_HANDLE)
			{
				m_State.swap(pending->m_State);
				return true;
			}
			if (rebuild)
			{
				if (!pending->InitializeGPUResources(device, device.GetImmediateGraphicsCommandBuffer()))
				{
					m_State->m_PlacementError = pending->m_State->m_PlacementError;
					return false;
				}
				CommitResources(device, pending);
			}
			else
			{
				// 仅编辑影响域、权重或 UI 时保留已加载的采样纹理。
				// 新元数据与查询索引先完整生成，再一起发布，不原地缩容或扩容。
				pending->m_State->m_Neutral = m_State->m_Neutral;
				if (!pending->InitializeMetadataResources(device))
				{ m_State->m_PlacementError = pending->m_State->m_PlacementError; return false; }
				pending->m_State->m_GlobalDescriptorSets = m_State->m_GlobalDescriptorSets;
				if (m_State->m_Streaming)
					for (uint32_t slot = 0; slot < pending->m_State->m_GlobalDescriptorSets.size(); ++slot)
						if (!pending->PublishSlot(slot, m_State->m_Streaming->Published())) return false;
				using std::swap;
				swap(m_State->config, pending->m_State->config);
				swap(m_State->m_BakeResults, pending->m_State->m_BakeResults);
				swap(m_State->m_Header, pending->m_State->m_Header);
				swap(m_State->m_GPUProbes, pending->m_State->m_GPUProbes);
				swap(m_State->m_Slots, pending->m_State->m_Slots);
				swap(m_State->m_SpatialIndex, pending->m_State->m_SpatialIndex);
				m_State->m_MetadataRevision = pending->m_State->m_MetadataRevision;
				if (m_State->m_Streaming) m_State->m_Streaming->InvalidateDemand();
				PublishEditorSnapshot();
				m_State->m_PlacementError.clear();
			}
			return true;
		}
		catch (const std::exception& error)
		{
			m_State->m_PlacementError = error.what();
			VANS_LOG_ERROR("[ReflectionProbe] Settings preparation failed: " << m_State->m_PlacementError);
			return false;
		}
	}

    bool VansReflectionProbeSystem::PrepareSettings(const VansScene&, VansVKDevice& device,
        const ReflectionProbePlacementSettings& placement, const ReflectionProbeLightingSettings& lighting,
        const ReflectionProbeEditorState& editor, const std::vector<VansReflectionProbeDesc>& edits,
        bool adoptPreview, bool& rebuildResources)
    {
        auto& config = m_State->config;
        std::vector<VansReflectionProbeDesc> next = edits;
        if (adoptPreview)
        {
            const auto& target = config.m_PreviewPartition;
            if (!target.id.IsValid()) return false;
            if (std::none_of(config.m_Partitions.begin(), config.m_Partitions.end(),
                [&](const auto& partition) { return partition.id == target.id; }))
                config.m_Partitions.push_back(target);
            next.erase(std::remove_if(next.begin(), next.end(), [&](const auto& p) {
                return p.partitionId == target.id && !p.pinned;
            }), next.end());
            for (auto probe : config.m_PlacementResult.probes)
            {
                probe.id = Vans::VansAssetGuid::New();
                probe.partitionId = target.id;
                probe.partitionEnabled = target.enabled;
                next.push_back(std::move(probe));
            }
        }

        rebuildResources = next.size() != config.m_Probes.size();
        if (!rebuildResources)
        {
            for (size_t i = 0; i < next.size(); ++i)
            {
                const auto& old = config.m_Probes[i];
                const auto& probe = next[i];
                if (old.id != probe.id || old.partitionId != probe.partitionId ||
                    old.resolution != probe.resolution || old.CanSample() != probe.CanSample() ||
                    old.capturePosition != probe.capturePosition || old.nearPlane != probe.nearPlane ||
                    old.farPlane != probe.farPlane || old.cullingMask != probe.cullingMask)
                {
                    rebuildResources = true;
                    break;
                }
            }
        }

        if (device.GetDeviceProperties().limits.maxImageArrayLayers < 6)
        {
            m_State->m_PlacementError = "Device cannot store a reflection cubemap";
            return false;
        }
        if (adoptPreview)
        {
            for (auto& partition : config.m_Partitions)
                if (partition.id == config.m_PreviewPartition.id) partition = config.m_PreviewPartition;
            config.m_PreviewPartition = {};
        }
        config.m_Probes = std::move(next);
        config.m_PlacementSettings = placement;
        config.m_LightingSettings = lighting;
        config.m_EditorState = kRenderDiagnostics ? editor : ReflectionProbeEditorState{};
        if (!Vans::VansSceneReflectionProbeConfigReader::Validate(BuildAuthoringConfig(), m_State->m_PlacementError))
            return false;

        if (rebuildResources)
        {
            m_State->m_BakeResults.assign(config.m_Probes.size(), {});
            config.m_EditorState.selectedProbeIndex = -1;
        }
        return true;
    }

    bool VansReflectionProbeSystem::GenerateAutoProbes(const VansScene& scene, VansVKDevice& device)
    {
        auto& config = m_State->config;
        auto target = config.m_Partitions.empty() ? Vans::VansSceneReflectionProbePartitionSettings{} : config.m_Partitions.front();
        const auto selected = config.m_EditorState.selectedProbeIndex;
        if (selected >= 0 && size_t(selected) < config.m_Probes.size())
            for (const auto& partition : config.m_Partitions)
                if (partition.id == config.m_Probes[selected].partitionId) target = partition;
        if (!target.id.IsValid()) target.id = Vans::VansAssetGuid::New();
        auto placement = config.m_PlacementSettings;
        if (!config.m_Partitions.empty() && target.id != config.m_Partitions.front().id)
            placement = PlacementFor(target);
        SavePlacement(placement, target);
        std::vector<VansReflectionProbeDesc> pinned;
        for (const auto& p : config.m_Probes)
            if (p.partitionId == target.id && p.pinned) pinned.push_back(p);
        VansSceneGeometrySnapshot geometry;
        VansReflectionProbePlacementResult result;
        if (!VansSceneGeometrySnapshot::Capture(scene, device, geometry, m_State->m_PlacementError) ||
            !VansReflectionProbePlacement::Generate(geometry, placement, pinned, result, m_State->m_PlacementError))
            return false;
        config.m_PreviewPartition = std::move(target);
        config.m_PlacementResult = std::move(result);
        return true;
    }

    bool VansReflectionProbeSystem::AdoptAutoProbes(const VansScene& scene, VansVKDevice& device)
    {
        return ApplySettings(scene, device, m_State->config.m_PlacementSettings, m_State->config.m_LightingSettings,
            m_State->config.m_EditorState, m_State->config.m_Probes, true);
    }

	std::vector<std::string> VansReflectionProbeSystem::ValidatePlacement() const
	{
		std::vector<std::string> errors;
		if (!m_State->m_PlacementError.empty()) errors.push_back(m_State->m_PlacementError);
		if (m_State->config.m_PlacementSettings.enabled && m_State->config.m_PlacementResult.coveredReceiverCount < m_State->config.m_PlacementResult.receiverCount)
			errors.push_back("Automatic layout leaves " + std::to_string(m_State->config.m_PlacementResult.receiverCount - m_State->config.m_PlacementResult.coveredReceiverCount)
				+ " receiver samples uncovered" + (m_State->config.m_PlacementResult.budgetExhausted ? " (probe budget exhausted)" : " (coverage tolerance reached or no valid capture found)"));
		for (size_t i = 0; i < m_State->config.m_Probes.size(); ++i)
		{
			const auto& p = m_State->config.m_Probes[i];
			if (p.shape == ReflectionProbeShape::Box && glm::any(glm::lessThanEqual(p.boxMax, p.boxMin))) errors.push_back(p.name + ": invalid box bounds");
			if (p.shape == ReflectionProbeShape::Sphere && p.radius <= 0.0f) errors.push_back(p.name + ": radius must be positive");
			if (p.blendDistance <= 0.0f) errors.push_back(p.name + ": blend distance must be positive");
			if (p.capturePosition.x < p.boxMin.x || p.capturePosition.y < p.boxMin.y || p.capturePosition.z < p.boxMin.z ||
				p.capturePosition.x > p.boxMax.x || p.capturePosition.y > p.boxMax.y || p.capturePosition.z > p.boxMax.z)
				if (p.shape == ReflectionProbeShape::Box) errors.push_back(p.name + ": capture position is outside influence box");
			if (!m_State->config.m_PlacementGrid.cells.empty())
			{
				glm::ivec3 cell = glm::ivec3(glm::floor((p.capturePosition - m_State->config.m_PlacementGrid.origin) / m_State->config.m_PlacementGrid.cellSize));
				if (glm::all(glm::greaterThanEqual(cell, glm::ivec3(0))) && glm::all(glm::lessThan(cell, glm::ivec3(m_State->config.m_PlacementGrid.dimensions))))
				{
					uint32_t index = cell.x + m_State->config.m_PlacementGrid.dimensions.x * (cell.y + m_State->config.m_PlacementGrid.dimensions.y * cell.z);
					if (m_State->config.m_PlacementGrid.cells[index].cellClass == ProbeCellClass::Solid) errors.push_back(p.name + ": capture position intersects static geometry");
					uint32_t cellRegion = m_State->config.m_PlacementGrid.cells[index].regionId;
					if (!p.portal && p.regionId != 0xffffffffu && cellRegion != 0xffffffffu && p.regionId != cellRegion) errors.push_back(p.name + ": capture position is assigned to a different region");
				}
			}
		}
		for (size_t i = 0; i < m_State->config.m_GeometryErrors.size(); ++i)
			if (m_State->config.m_GeometryErrors[i].uncoveredCellRatio > m_State->config.m_PlacementSettings.refinementThreshold)
				errors.push_back("Region " + std::to_string(i < m_State->config.m_Regions.size() ? m_State->config.m_Regions[i].id : (uint32_t)i) + ": uncovered cell ratio " + std::to_string(m_State->config.m_GeometryErrors[i].uncoveredCellRatio));
		return errors;
	}


	uint32_t VansReflectionProbeSystem::GetProbeResolution(size_t index) const
	{
		return index < m_State->config.m_Probes.size() ? m_State->config.m_Probes[index].resolution : 0;
	}

	uint32_t VansReflectionProbeSystem::GetProbeMipCount(size_t index) const
	{
		return index < m_State->config.m_Probes.size() ? m_State->config.m_Probes[index].mipCount : 0;
	}

	bool VansReflectionProbeSystem::CreateGPUResources(VansVKDevice& device, VansVKCommandBuffer& commandBuffer)
	{
		auto pending = std::make_shared<VansReflectionProbeSystem>();
		try
		{
			CopyConfigurationTo(*pending);
			if (!pending->InitializeGPUResources(device, commandBuffer))
			{
				m_State->m_PlacementError = pending->m_State->m_PlacementError;
				return false;
			}
			CommitResources(device, pending);
			return true;
		}
		catch (const std::exception& error)
		{
			m_State->m_PlacementError = error.what();
			VANS_LOG_ERROR("[ReflectionProbe] Resource preparation failed: " << m_State->m_PlacementError);
			return false;
		}
	}


	bool VansReflectionProbeSystem::InitializeGPUResources(VansVKDevice& device, VansVKCommandBuffer& commandBuffer)
	{
		m_State->m_Device = device.GetLogicDevice();
		if (!m_State->m_Neutral)
		{
			m_State->m_Neutral = std::make_shared<VansTexture>();
			if (!m_State->m_Neutral->InitCubeTextureArray(commandBuffer, 1, 1, 1, 4, false, HDR_PRES_16))
			{ m_State->m_PlacementError = "Reflection neutral cube-array allocation failed"; return false; }
		}
		const auto& config = m_State->config;
		m_State->m_BakeResults.assign(config.m_Probes.size(), {});
		m_State->m_CaptureResolution = m_State->m_CaptureMipCount = 1;
		for (size_t i = 0; i < config.m_Probes.size(); ++i)
		{
			const auto& p = config.m_Probes[i];
			auto& r = m_State->m_BakeResults[i];
			r.texturePage = UINT32_MAX;
			r.mipCount = p.mipCount;
			r.status = p.CanSample() ? "Cold" : "Disabled";
			if (!p.CanSample()) continue;
			m_State->m_CaptureResolution = std::max(m_State->m_CaptureResolution, p.resolution);
			m_State->m_CaptureMipCount = std::max(m_State->m_CaptureMipCount, p.mipCount);
		}
		m_State->m_Streaming = std::make_unique<VansReflectionProbeStreaming>(m_ContentIO, config.m_ContentMount, BuildAuthoringConfig());
		if (!InitializeMetadataResources(device)) return false;
		VANS_LOG("[ReflectionProbe] Streaming directory ready: logicalProbes=" << config.m_Probes.size()
			<< " residentPages=0 budgetMiB=" << config.m_Streaming.gpuBudgetMiB << " captureWorkspaceCubes=0");
		return true;
	}

	bool VansReflectionProbeSystem::InitializeMetadataResources(VansVKDevice& device)
	{
		m_State->m_Device = device.GetLogicDevice();
		RefreshMetadata();
		const auto metadataBytes = sizeof(m_State->m_Header) +
			std::max<size_t>(1, m_State->m_GPUProbes.size()) * sizeof(VansReflectionProbeGPU);
		const auto indexBytes = sizeof(ReflectionProbeIndexHeader) +
			m_State->m_SpatialIndex.GetResidentWords().size() * sizeof(uint32_t);
		for (auto& slot : m_State->m_Slots)
		{
			const auto allocate = [&](VansVKBuffer& buffer, size_t bytes)
			{
				return buffer.CreatVulkanBuffer(m_State->m_Device, bytes, VK_FORMAT_R32_UINT,
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && buffer.PersistentMap();
			};
			if (!allocate(slot.metadata, metadataBytes) || !allocate(slot.index, indexBytes))
			{ m_State->m_PlacementError = "Reflection frame-slot metadata allocation failed"; return false; }
		}
		return true;
	}

	bool VansReflectionProbeSystem::CreatePrefilterResources(VansVKDevice& device)
	{
		if (!m_State->m_CaptureTexture) return false;
		if (m_State->m_CaptureMipCount <= 1) return true;
		m_State->m_PrefilterShader = VansShaderManager::Get().FindComputeShader("ReflectionProbePrefilter");
		if (!m_State->m_PrefilterShader) return false;
		VkDescriptorSetLayoutBinding source{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		VkDescriptorSetLayoutBinding output{1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		auto* manager = VansVKDescriptorManager::GetInstance();
		// 每种实际分辨率对应一个源 mip；描述符数量不随逻辑 probe 数量增加。
		m_State->m_PrefilterOffsets.assign(m_State->m_CaptureMipCount, UINT32_MAX);
		uint32_t setCount = 0;
		for (const auto& probe : m_State->config.m_Probes)
		{
			if (!probe.CanSample()) continue;
			const uint32_t baseMip = m_State->m_CaptureMipCount - probe.mipCount;
			if (m_State->m_PrefilterOffsets[baseMip] != UINT32_MAX) continue;
			m_State->m_PrefilterOffsets[baseMip] = setCount;
			setCount += probe.mipCount - 1u;
		}
		if (!setCount) return true;
		if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({source, output}, m_State->m_PrefilterLayout, m_State->m_PrefilterSets, setCount)) return false;
		m_State->m_PrefilterMipViews.resize(m_State->m_CaptureMipCount, VK_NULL_HANDLE);
		m_State->m_PrefilterSourceViews.resize(m_State->m_CaptureMipCount, VK_NULL_HANDLE);
		auto& image = m_State->m_CaptureTexture->GetImage();
		for (uint32_t baseMip = 0; baseMip + 1u < m_State->m_CaptureMipCount; ++baseMip)
		{
			if (m_State->m_PrefilterOffsets[baseMip] == UINT32_MAX) continue;
			// 源视图只包含捕获六面，不能把同批写入的粗糙 mip 纳入采样范围。
			m_State->m_PrefilterSourceViews[baseMip] = image.CreateCubeMipView(device.GetLogicDevice(), baseMip);
			if (m_State->m_PrefilterSourceViews[baseMip] == VK_NULL_HANDLE) return false;
			for (uint32_t mip = baseMip + 1u; mip < m_State->m_CaptureMipCount; ++mip)
			{
				if (m_State->m_PrefilterMipViews[mip] == VK_NULL_HANDLE)
					m_State->m_PrefilterMipViews[mip] = image.CreateMipArrayView(device.GetLogicDevice(), mip);
				if (m_State->m_PrefilterMipViews[mip] == VK_NULL_HANDLE) return false;
			}
		}
		manager->BeginDescriptorUpdate();
		for (uint32_t baseMip = 0; baseMip + 1u < m_State->m_CaptureMipCount; ++baseMip)
		{
			if (m_State->m_PrefilterOffsets[baseMip] == UINT32_MAX) continue;
			for (uint32_t mip = baseMip + 1u; mip < m_State->m_CaptureMipCount; ++mip)
			{
				const uint32_t index = m_State->m_PrefilterOffsets[baseMip] + mip - baseMip - 1u;
				NameProbeResource(device.GetLogicDevice(), VK_OBJECT_TYPE_DESCRIPTOR_SET,
					reinterpret_cast<uint64_t>(m_State->m_PrefilterSets[index]), "ReflectionProbe.Prefilter.Capture."
					+ std::to_string(baseMip) + ".Mip." + std::to_string(mip));
				manager->WriteImageDescriptor(m_State->m_PrefilterSets[index], 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
					{{image.GetSampler(), m_State->m_PrefilterSourceViews[baseMip], VK_IMAGE_LAYOUT_GENERAL}});
				manager->WriteImageDescriptor(m_State->m_PrefilterSets[index], 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
					{{VK_NULL_HANDLE, m_State->m_PrefilterMipViews[mip], VK_IMAGE_LAYOUT_GENERAL}});
			}
		}
		manager->CommitDescriptorUpdates();
		return true;
	}

	bool VansReflectionProbeSystem::RecordPrefilterCapture(VansVKCommandBuffer& commandBuffer, uint32_t baseMip)
	{
		if (!m_State->m_CaptureTexture || baseMip >= m_State->m_CaptureMipCount) return false;
		auto& image = m_State->m_CaptureTexture->GetImage();
		const uint32_t mipCount = m_State->m_CaptureMipCount - baseMip;
		if (mipCount <= 1) return true;
		if (baseMip >= m_State->m_PrefilterOffsets.size()) return false;
		const uint32_t descriptorOffset = m_State->m_PrefilterOffsets[baseMip];
		if (!m_State->m_PrefilterShader || descriptorOffset > m_State->m_PrefilterSets.size() ||
			mipCount - 1u > m_State->m_PrefilterSets.size() - descriptorOffset) return false;
		VkImageMemoryBarrier toGeneral{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		toGeneral.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		toGeneral.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		toGeneral.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; toGeneral.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		toGeneral.srcQueueFamilyIndex = toGeneral.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toGeneral.image = image.GetImage();
		toGeneral.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, baseMip, mipCount, 0, 6};
		commandBuffer.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {}, {}, {toGeneral});
		PrefilterPushConstants params{};
		params.cubeCount = 1; params.sampleCount = 128; params.baseCube = 0;
		commandBuffer.EnsureComputeShader(*m_State->m_PrefilterShader, {m_State->m_PrefilterLayout});
		for (uint32_t mip = 1; mip < mipCount; ++mip)
		{
			params.roughness = float(mip) / float(mipCount - 1); params.outputSize = m_State->m_CaptureResolution >> (baseMip + mip);
			commandBuffer.DispatchCompute(*m_State->m_PrefilterShader, (params.outputSize + 7u) / 8u, (params.outputSize + 7u) / 8u, 6u,
				{m_State->m_PrefilterSets[descriptorOffset + mip - 1]}, &params, sizeof(params));
		}
		VkImageMemoryBarrier toRead = toGeneral;
		toRead.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; toRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		toRead.oldLayout = VK_IMAGE_LAYOUT_GENERAL; toRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		commandBuffer.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, {}, {}, {toRead});
		return true;
	}

	void VansReflectionProbeSystem::BuildGPUData()
	{
		m_State->m_GPUProbes.clear();
		for (size_t i = 0; i < m_State->config.m_Probes.size(); ++i)
		{
			const auto& p = m_State->config.m_Probes[i];
			VansReflectionProbeGPU gpu{};
			gpu.positionAndRadius = glm::vec4(p.position, p.radius);
			gpu.boxMinAndType = glm::vec4(p.boxMin, p.shape == ReflectionProbeShape::Box ? 1.0f : 0.0f);
			gpu.boxMaxAndPriority = glm::vec4(p.boxMax, p.priority);
			gpu.fadeAndIntensity = glm::vec4(p.blendDistance, p.intensity, 0.0f, 0.0f);
			const auto& result = m_State->m_BakeResults[i];
			gpu.capturePositionAndLayer = glm::vec4(p.capturePosition, float(result.arrayLayer));
			uint32_t flags = (p.CanSample() && i < m_State->m_BakeResults.size() && m_State->m_BakeResults[i].valid ? 1u : 0u) |
				(p.boxProjection ? 2u : 0u) | (p.portal ? 4u : 0u);
			gpu.regionAndFlags = glm::uvec4(p.regionId, flags, p.cullingMask, result.valid ? result.texturePage : 0u);
			gpu.specularAndMip = glm::vec4(0.0f, p.specularIntensity, float(std::max(1u, i < m_State->m_BakeResults.size() ? m_State->m_BakeResults[i].mipCount : 0u) - 1u), 0.0f);
			m_State->m_GPUProbes.push_back(gpu);
		}
		m_State->m_Header.probeCount = (uint32_t)m_State->m_GPUProbes.size();
		m_State->m_Header.activeProbeCount = (uint32_t)std::count_if(m_State->m_GPUProbes.begin(), m_State->m_GPUProbes.end(), [](const auto& p) { return (p.regionAndFlags.y & 1u) != 0u; });
		m_State->m_Header.maxBlendCount = m_State->config.m_LightingSettings.maxBlendCount;
		m_State->m_Header.debugView = (uint32_t)m_State->config.m_EditorState.debugView;
		RefreshLightingParams();
		m_State->m_Header.uniformGridOrigin = glm::vec4(0.0f);
		m_State->m_Header.uniformGridInvCellSize = glm::vec4(0.0f);
		m_State->m_Header.uniformGridDimensionsAndFlags = glm::uvec4(0u);
		const glm::vec3 volumeSize = glm::max(
			m_State->config.m_PlacementSettings.volumeMax - m_State->config.m_PlacementSettings.volumeMin, glm::vec3(0.5f));
		const glm::uvec3 gridDimensions = glm::uvec3(glm::clamp(
			glm::ivec3(glm::ceil(volumeSize / std::max(m_State->config.m_PlacementSettings.uniformSpacing, 0.5f))),
			glm::ivec3(1), glm::ivec3(32)));
		const size_t expectedUniformProbeCount = size_t(gridDimensions.x) * gridDimensions.y * gridDimensions.z;
		const glm::vec3 cellSize = volumeSize / glm::vec3(gridDimensions);
		const float maxExactFade = 0.5f * std::min(cellSize.x, std::min(cellSize.y, cellSize.z));
		bool pureUniformGrid = m_State->config.m_Partitions.size() == 1 && m_State->m_GPUProbes.size() == expectedUniformProbeCount;
		// The eight-candidate shader path is exact only when probes preserve the
		// generated row-major grid and no fade can cross two cell boundaries.
		size_t gridProbeIndex = 0;
		for (const VansReflectionProbeDesc& probe : m_State->config.m_Probes)
		{
			if (!pureUniformGrid)
				continue;
			const uint32_t x = uint32_t(gridProbeIndex) % gridDimensions.x;
			const uint32_t yz = uint32_t(gridProbeIndex) / gridDimensions.x;
			const uint32_t y = yz % gridDimensions.y;
			const uint32_t z = yz / gridDimensions.y;
			const glm::vec3 cellMin = m_State->config.m_PlacementSettings.volumeMin + glm::vec3(x, y, z) * cellSize;
			const glm::vec3 cellMax = cellMin + cellSize;
			const glm::vec3 expectedCenter = (cellMin + cellMax) * 0.5f;
			constexpr float kGridEpsilon = 1e-3f;
			pureUniformGrid =
				probe.shape == ReflectionProbeShape::Box &&
				glm::all(glm::lessThanEqual(glm::abs(probe.position - expectedCenter), glm::vec3(kGridEpsilon))) &&
				glm::all(glm::greaterThanEqual(probe.boxMin, cellMin - glm::vec3(kGridEpsilon))) &&
				glm::all(glm::lessThanEqual(probe.boxMax, cellMax + glm::vec3(kGridEpsilon))) &&
				probe.blendDistance <= maxExactFade + kGridEpsilon;
			++gridProbeIndex;
		}
		pureUniformGrid = pureUniformGrid && gridProbeIndex == expectedUniformProbeCount;
		if (pureUniformGrid)
		{
			m_State->m_Header.uniformGridOrigin = glm::vec4(m_State->config.m_PlacementSettings.volumeMin, 0.0f);
			m_State->m_Header.uniformGridInvCellSize = glm::vec4(1.0f / cellSize, 0.0f);
			m_State->m_Header.uniformGridDimensionsAndFlags = glm::uvec4(gridDimensions, 1u);
		}

	}


	void VansReflectionProbeSystem::RefreshMetadata()
	{
		BuildGPUData();
		m_State->m_SpatialIndex.Update(m_State->m_GPUProbes);
		m_State->m_SpatialIndex.UpdateResidency(m_State->m_GPUProbes);
		++m_State->m_MetadataRevision;
	}

	bool VansReflectionProbeSystem::PrepareStreamingFrame(VansReflectionProbePageUpload& upload,
		const VansRenderViewSnapshot& view, double now, uint32_t slot, uint32_t activeSlots)
	{
		if (!m_State->m_Streaming) return true;
		auto& stream = *m_State->m_Streaming;
		const bool changed = stream.Tick(upload, view, now, m_State->config.m_Probes, m_State->m_BakeResults);
		if (m_State->m_StreamPublication != stream.Publication())
		{
			m_State->m_StreamPublication = stream.Publication();
			RefreshMetadata();
		}
		for (uint32_t i = activeSlots; i < m_State->m_Slots.size(); ++i)
		{
			// 槽数切换由设备在 idle 边界完成。停用槽不再保留旧页。
			m_State->m_Slots[i].pages = {};
			m_State->m_Slots[i].revision = 0;
		}
		if (!PublishSlot(slot, stream.Published())) return false;
		if (changed) PublishEditorSnapshot();
		return true;
	}

	void VansReflectionProbeSystem::SubmitStreamingTail(VansReflectionProbePageUpload& upload)
	{
		if (m_State->m_Streaming) m_State->m_Streaming->SubmitTail(upload);
	}

	void VansReflectionProbeSystem::RefreshLightingParams()
	{
		m_State->m_Header.lightingParams = glm::vec4(m_State->config.m_LightingSettings.ssrRoughnessFadeStart,
			std::max(m_State->config.m_LightingSettings.ssrRoughnessFadeEnd, m_State->config.m_LightingSettings.ssrRoughnessFadeStart + 0.001f),
			std::clamp(m_State->config.m_EditorState.debugRoughness, 0.0f, 1.0f),
			std::exp2(std::clamp(m_State->config.m_EditorState.debugExposureEV, -10.0f, 10.0f)));
	}



	void VansReflectionProbeSystem::UpdateGlobalDescriptors(const std::vector<VkDescriptorSet>& globalSets)
	{
		m_State->m_GlobalDescriptorSets = globalSets;
		if (!m_State->m_Streaming) return;
		for (uint32_t slot = 0; slot < globalSets.size(); ++slot)
		{
			m_State->m_Slots.at(slot).revision = 0;
			if (!PublishSlot(slot, m_State->m_Streaming->Published()))
				throw std::runtime_error("Initial reflection slot publication failed");
		}
	}

	bool VansReflectionProbeSystem::PublishSlot(uint32_t index, const VansReflectionProbeStreaming::Pages& pages)
	{
		if (index >= m_State->m_Slots.size()) return false;
		auto& slot = m_State->m_Slots[index];
		if (slot.revision == m_State->m_MetadataRevision) return true;
		if (index >= m_State->m_GlobalDescriptorSets.size()) return true;
		const auto set = m_State->m_GlobalDescriptorSets[index];
		if (!set || !m_State->m_Neutral || !slot.metadata.IsMapped() || !slot.index.IsMapped()) return false;
		const auto& probes = m_State->m_GPUProbes;
		const auto& header = m_State->m_Header;
		const auto& spatialHeader = m_State->m_SpatialIndex.GetHeader();
		const auto& words = m_State->m_SpatialIndex.GetResidentWords();
		const auto metaBytes = probes.size() * sizeof(VansReflectionProbeGPU);
		const auto indexBytes = words.size() * sizeof(uint32_t);
		if (sizeof(header) + metaBytes > slot.metadata.GetBufferSize() ||
			sizeof(spatialHeader) + indexBytes > slot.index.GetBufferSize()) return false;
		slot.metadata.UpdateMapped(&header, 0, sizeof(header));
		if (metaBytes) slot.metadata.UpdateMapped(probes.data(), sizeof(header), metaBytes);
		slot.metadata.FlushMappedRange(0, sizeof(header) + metaBytes);
		const bool initialize = slot.revision == 0;
		if (initialize || slot.indexWords.size() != words.size())
		{
			slot.index.UpdateMapped(&spatialHeader, 0, sizeof(spatialHeader));
			if (indexBytes) slot.index.UpdateMapped(words.data(), sizeof(spatialHeader), indexBytes);
			slot.index.FlushMappedRange(0, sizeof(spatialHeader) + indexBytes);
			slot.indexWords = words;
		}
		else
		{
			constexpr size_t BlockWords = 64;
			for (size_t first = 0; first < words.size(); first += BlockWords)
			{
				const auto count = std::min(BlockWords, words.size() - first);
				if (std::equal(words.data() + first, words.data() + first + count, slot.indexWords.data() + first))
					continue;
				const auto offset = sizeof(spatialHeader) + first * sizeof(uint32_t);
				const auto bytes = count * sizeof(uint32_t);
				slot.index.UpdateMapped(words.data() + first, offset, bytes);
				slot.index.FlushMappedRange(offset, bytes);
				std::copy_n(words.data() + first, count, slot.indexWords.data() + first);
			}
		}

		auto& neutral = m_State->m_Neutral->GetImage();
		const VkDescriptorImageInfo fallback{neutral.GetSampler(), neutral.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		auto* desc = VansVKDescriptorManager::GetInstance();
		if (initialize || slot.pages != pages)
		{
			desc->BeginDescriptorUpdate();
			if (initialize)
			{
				std::vector<VkDescriptorImageInfo> images;
				images.reserve(ReflectionProbeMaxTexturePages);
				for (const auto& page : pages) images.push_back(page ? page->Descriptor() : fallback);
				desc->WriteImageDescriptor(set, GLOBAL_BINDING_REFLECTION_PROBE_SPECULAR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, images);
				desc->WriteBufferDescriptor(set, GLOBAL_BINDING_REFLECTION_PROBE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
					{{slot.metadata.GetNativeBuffer(), 0, slot.metadata.GetBufferSize()}});
				desc->WriteBufferDescriptor(set, GLOBAL_BINDING_REFLECTION_PROBE_INDEX, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
					{{slot.index.GetNativeBuffer(), 0, slot.index.GetBufferSize()}});
			}
			else
				for (uint32_t i = 0; i < pages.size(); ++i)
					if (slot.pages[i] != pages[i])
						desc->WriteImageDescriptor(set, GLOBAL_BINDING_REFLECTION_PROBE_SPECULAR,
							VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {pages[i] ? pages[i]->Descriptor() : fallback}, i);
			desc->CommitDescriptorUpdates();
		}
		slot.pages = pages;
		slot.revision = m_State->m_MetadataRevision;
		return true;
	}

	bool VansReflectionProbeSystem::EnsureCaptureResources(VansScene& scene, VansVKDevice& device, VansReflectionProbeLightCapture& lights)
	{
		if (!m_State->m_CaptureTexture || scene.GetGlobalDescriptorSet() == VK_NULL_HANDLE) return false;
		auto* materialManager = scene.GetMaterialManager();
		auto* skyDiffuse = scene.GetSkyLighting().DiffuseIrradiance();
		if (!materialManager || !skyDiffuse) return false;
		VansVKImage& skyDiffuseEnvironment = skyDiffuse->GetImage();
		if (m_State->m_CaptureRenderPassCreated) return true;

		VkDevice logicalDevice = device.GetLogicDevice();
		auto fail = [this]()
		{
			DestroyCaptureResources();
			return false;
		};
		if (!m_State->m_CaptureCameraBuffer.CreatVulkanBuffer(logicalDevice, sizeof(CaptureCameraData), VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) return false;
		m_State->m_CaptureCameraBufferCreated = true;

		auto* descriptors = VansVKDescriptorManager::GetInstance();
		auto* ies = scene.GetIESProfileManager();
        const auto& rectLights = scene.GetRectLightRenderResources();
        auto* rectEmission = rectLights.EmissiveArray();
        auto* ltcMatrix = rectLights.LtcMatrix();
        auto* ltcAmplitude = rectLights.LtcAmplitude();
        if (!ies->IsGPUResourcesCreated() || (device.GetShaderTarget().lightingFeatures.rectLight &&
            (!rectEmission || !ltcMatrix || !ltcAmplitude))) return fail();

		const std::vector<VkDescriptorSetLayoutBinding> bindings = {
			{ 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
			{ 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
			{ 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
			{ 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
			{ 4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
			{ 5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kGIMaximumRegionCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
			{ 6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kGIMaximumRegionCount, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GI_PROBE_LAYOUT_BUFFER_COUNT, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 9, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 10, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 11, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 12, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 13, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr }
		};
		std::vector<VkDescriptorSet> captureSets;
		if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
			bindings,
			m_State->m_CaptureDescriptorLayout,
			captureSets) || captureSets.empty()) return fail();
		m_State->m_CaptureDescriptorSet = captureSets[0];
		NameProbeResource(logicalDevice, VK_OBJECT_TYPE_DESCRIPTOR_SET, reinterpret_cast<uint64_t>(m_State->m_CaptureDescriptorSet), "ReflectionProbe.CaptureDescriptors");
		descriptors->BeginDescriptorUpdate();
		descriptors->WriteBufferDescriptor(m_State->m_CaptureDescriptorSet, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			{{ m_State->m_CaptureCameraBuffer.GetNativeBuffer(), 0, sizeof(CaptureCameraData) }});
		descriptors->WriteImageDescriptor(m_State->m_CaptureDescriptorSet, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{lights.DepthDescriptor()});
		descriptors->WriteBufferDescriptor(m_State->m_CaptureDescriptorSet, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			{lights.LightDescriptor()});
		descriptors->WriteImageDescriptor(m_State->m_CaptureDescriptorSet, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{ skyDiffuseEnvironment.GetSampler(), skyDiffuseEnvironment.GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
        descriptors->WriteImageDescriptor(m_State->m_CaptureDescriptorSet, 8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {lights.PunctualDepthDescriptor()});
        descriptors->WriteBufferDescriptor(m_State->m_CaptureDescriptorSet, 9, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {lights.PunctualLightDescriptor()});
        descriptors->WriteImageDescriptor(m_State->m_CaptureDescriptorSet, 10, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ies->GetIESProfileTexture().GetSampler(), ies->GetIESProfileArrayView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        for (const auto& binding : {std::pair<uint32_t, VansTexture*>{11, rectEmission},
            {12, ltcMatrix}, {13, ltcAmplitude}})
        {
            if (!binding.second) continue;
            auto& image = binding.second->GetImage();
            descriptors->WriteImageDescriptor(m_State->m_CaptureDescriptorSet, binding.first, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        }
		descriptors->CommitDescriptorUpdates();

		const VkExtent3D extent{ m_State->m_CaptureResolution, m_State->m_CaptureResolution, 1u };
		if (!m_State->m_CaptureDepthImage.CreateVulkanImage(logicalDevice, extent, VK_FORMAT_D32_SFLOAT, 1, 1,
			VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_SAMPLE_COUNT_1_BIT)) return fail();
		m_State->m_CaptureDepthCreated = true;
		NameProbeResource(logicalDevice, VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(m_State->m_CaptureDepthImage.GetImage()), "ReflectionProbe.CaptureDepth");

		std::vector<VkAttachmentDescription> attachments(2);
		attachments[0] = { 0, VK_FORMAT_R16G16B16A16_SFLOAT, VK_SAMPLE_COUNT_1_BIT,
			VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
			VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		attachments[1] = { 0, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT,
			VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
			VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
		VkAttachmentReference colorRef{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
		VkAttachmentReference depthRef{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
		SubpassParameters subpass{};
		subpass.PipelineType = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.ColorAttachments = { colorRef };
		subpass.DepthStencilAttachment = &depthRef;
		std::vector<SubpassParameters> subpasses{ subpass };
		std::vector<VkSubpassDependency> dependencies(2);
		// 工作 cubemap 与深度附件在所有捕获间复用，同时覆盖过滤/传输和前一面的深度写入。
		dependencies[0] = { VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
			VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_DEPENDENCY_BY_REGION_BIT };
		dependencies[1] = { 0, VK_SUBPASS_EXTERNAL,
			VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			VK_ACCESS_MEMORY_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT };
		const VkExtent2D captureExtent{ m_State->m_CaptureResolution, m_State->m_CaptureResolution };
		m_State->m_CaptureRenderPass.CreateRenderPass(logicalDevice, attachments, subpasses, dependencies, captureExtent);
		m_State->m_CaptureRenderPassCreated = m_State->m_CaptureRenderPass.GetRenderPass() != VK_NULL_HANDLE;
		if (!m_State->m_CaptureRenderPassCreated) return fail();



		m_State->m_CaptureGeometryShader = VansShaderManager::Get().FindGraphicsShader("ReflectionProbeCapture");
		m_State->m_CaptureSkyShader = VansShaderManager::Get().FindGraphicsShader("ReflectionProbeCaptureSky");
		if (device.GetShaderTarget().lightingFeatures.cloth)
			m_State->m_CaptureClothShader = VansShaderManager::Get().FindGraphicsShader("ClothProbeCapture");
		const auto& features = device.GetShaderTarget().features;
		if (features.terrain)
		{
			m_State->m_CaptureTerrainShader = VansShaderManager::Get().FindGraphicsShader("TerrainProbeCapture");
			if (!m_State->m_CaptureTerrainShader) return fail();
		}
		if (features.vegetation)
		{
			m_State->m_CaptureTreeShader = VansShaderManager::Get().FindGraphicsShader("TreeProbeCapture");
			m_State->m_CaptureTreeBillboardShader = VansShaderManager::Get().FindGraphicsShader("TreeBillboardProbeCapture");
			m_State->m_CaptureGrassShader = VansShaderManager::Get().FindGraphicsShader("GrassProbeCapture");
			if (!m_State->m_CaptureTreeShader || !m_State->m_CaptureTreeBillboardShader || !m_State->m_CaptureGrassShader)
				return fail();
		}
		if (!m_State->m_CaptureGeometryShader || !m_State->m_CaptureSkyShader ||
			(device.GetShaderTarget().lightingFeatures.cloth && !m_State->m_CaptureClothShader))
			return fail();
		return true;
	}


	bool VansReflectionProbeSystem::PrepareCaptureTarget(uint32_t baseMip)
	{
		auto* texture = m_State->m_CaptureTexture.get();
		if (!texture || !m_State->m_CaptureRenderPassCreated || baseMip >= m_State->m_CaptureMipCount) return false;
		// 视图/附件数量由尺寸档位限定；在原 idle 捕获事务内按需创建后复用。
		m_State->m_CaptureFaceViews.resize(m_State->m_CaptureMipCount * 6u, VK_NULL_HANDLE);
		m_State->m_CaptureFramebuffers.resize(m_State->m_CaptureMipCount * 6u);
		const uint32_t resolution = m_State->m_CaptureResolution >> baseMip;
		for (uint32_t face = 0; face < 6; ++face)
		{
			const uint32_t index = baseMip * 6u + face;
			if (m_State->m_CaptureFramebuffers[index].GetFrameBuffer() != VK_NULL_HANDLE) continue;
			if (m_State->m_CaptureFaceViews[index] == VK_NULL_HANDLE)
				m_State->m_CaptureFaceViews[index] = texture->GetImage().CreateLayerMipView(m_State->m_Device, face, baseMip);
			if (m_State->m_CaptureFaceViews[index] == VK_NULL_HANDLE) return false;
			VkRenderPass renderPass = m_State->m_CaptureRenderPass.GetRenderPass();
			m_State->m_CaptureFramebuffers[index].CreateFrameBuffer(m_State->m_Device, renderPass,
				{m_State->m_CaptureFaceViews[index], m_State->m_CaptureDepthImage.GetImageView()}, {resolution, resolution, 1});
			if (m_State->m_CaptureFramebuffers[index].GetFrameBuffer() == VK_NULL_HANDLE) return false;
		}
		return true;
	}

	void VansReflectionProbeSystem::DestroyCaptureResources()
	{
		if (m_State->m_Device == VK_NULL_HANDLE) return;

		// Capture pipelines depend on the capture render pass and descriptor layout.
		for (auto** shader : {&m_State->m_CaptureGeometryShader, &m_State->m_CaptureClothShader,
			&m_State->m_CaptureTerrainShader, &m_State->m_CaptureTreeShader, &m_State->m_CaptureTreeBillboardShader,
			&m_State->m_CaptureGrassShader,
			&m_State->m_CaptureSkyShader})
		{
			if (*shader) (*shader)->TriggerReCreateGraphicsPipeline();
			*shader = nullptr;
		}
		auto* descriptors = VansVKDescriptorManager::GetInstance();
		if (m_State->m_CaptureDescriptorSet != VK_NULL_HANDLE)
		{
			std::vector<VkDescriptorSet> sets{ m_State->m_CaptureDescriptorSet };
			descriptors->DestroyDescriptorSet(sets);
			m_State->m_CaptureDescriptorSet = VK_NULL_HANDLE;
		}
		descriptors->ReleaseDescriptorSetLayout(m_State->m_CaptureDescriptorLayout);

		for (VansFrameBuffer& framebuffer : m_State->m_CaptureFramebuffers)
			framebuffer.DestroyFrameBuffer(m_State->m_Device);
		for (VkImageView view : m_State->m_CaptureFaceViews)
			VansVKImage::DestroyImageView(m_State->m_Device, view);
		m_State->m_CaptureFramebuffers.clear(); m_State->m_CaptureFaceViews.clear();
		if (m_State->m_CaptureRenderPassCreated) m_State->m_CaptureRenderPass.DestroyRenderPass(m_State->m_Device);
		m_State->m_CaptureRenderPassCreated = false;
		if (m_State->m_CaptureDepthCreated) m_State->m_CaptureDepthImage.DestroyVulkanImage(m_State->m_Device);
		if (m_State->m_CaptureCameraBufferCreated) m_State->m_CaptureCameraBuffer.DestroyVulkanBuffer(m_State->m_Device);
		m_State->m_CaptureDepthCreated = false; m_State->m_CaptureCameraBufferCreated = false;
	}

	void VansReflectionProbeSystem::DestroyCaptureWorkspace()
	{
		if (!m_State->m_CaptureTexture) return;
		DestroyCaptureResources();
		// 管线依赖描述符 layout，先释放管线，再释放视图和图像。
		if (m_State->m_PrefilterShader) m_State->m_PrefilterShader->TriggerReCreateComputePipeline();
		m_State->m_PrefilterShader = nullptr;
		auto* descriptors = VansVKDescriptorManager::GetInstance();
		if (!m_State->m_PrefilterSets.empty()) descriptors->DestroyDescriptorSet(m_State->m_PrefilterSets);
		if (m_State->m_PrefilterLayout != VK_NULL_HANDLE) descriptors->ReleaseDescriptorSetLayout(m_State->m_PrefilterLayout);
		for (VkImageView& view : m_State->m_PrefilterMipViews) VansVKImage::DestroyImageView(m_State->m_Device, view);
		for (VkImageView& view : m_State->m_PrefilterSourceViews) VansVKImage::DestroyImageView(m_State->m_Device, view);
		m_State->m_PrefilterMipViews.clear();
		m_State->m_PrefilterSourceViews.clear();
		m_State->m_PrefilterOffsets.clear();
		m_State->m_PrefilterSets.clear();
		m_State->m_CaptureTexture.reset();
	}

	bool VansReflectionProbeSystem::CaptureFaceGPU(VansScene& scene, VansVKDevice& device,
		VansVKCommandBuffer& commandBuffer, const VansReflectionProbeDesc& probe, size_t probeIndex, uint32_t face,
		const std::vector<VansRenderNode*>& nodes, const VansRenderBoundsIndex& meshBounds,
		const std::vector<VansReflectionTreeBatch>& treeBatches, const VansReflectionProbeTerrainDecals& terrainDecals,
		VansReflectionProbeGrassCapture& grass)
	{
		if (face >= 6 || !m_State->m_CaptureRenderPassCreated) return false;
		const uint32_t baseMip = m_State->m_CaptureMipCount - GetProbeMipCount(probeIndex);
		const uint32_t resolution = GetProbeResolution(probeIndex);
		if (!PrepareCaptureTarget(baseMip)) return false;
		static const glm::vec3 directions[6] = { {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1} };
		static const glm::vec3 up[6] = { {0,-1,0},{0,-1,0},{0,0,1},{0,0,-1},{0,-1,0},{0,-1,0} };
		glm::mat4 view = glm::lookAt(probe.capturePosition, probe.capturePosition + directions[face], up[face]);
		glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(90.0f), 1.0f, probe.nearPlane, probe.farPlane);
		CaptureCameraData cameraData{};
		cameraData.viewProjection = projection * view;
		cameraData.inverseViewProjection = glm::inverse(cameraData.viewProjection);
		cameraData.position = glm::vec4(probe.capturePosition, 1.0f);
		if (!m_State->m_CaptureCameraBuffer.SetBufferData(&cameraData, 0, sizeof(cameraData))) return false;
		const bool captureVegetation = device.GetShaderTarget().features.vegetation && (probe.cullingMask & VEGETATION_NODE) != 0;
		if (captureVegetation && !grass.PrepareFace(scene, cameraData.viewProjection, probe.capturePosition))
			return false;

		if (!commandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT)) return false;
		VkClearValue clears[2]{}; clears[0].color = {{ 0.0f, 0.0f, 0.0f, 1.0f }}; clears[1].depthStencil = { 1.0f, 0 };
		VkRenderPassBeginInfo beginInfo{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
		beginInfo.renderPass = m_State->m_CaptureRenderPass.GetRenderPass();
		beginInfo.framebuffer = m_State->m_CaptureFramebuffers[baseMip * 6u + face].GetFrameBuffer();
		beginInfo.renderArea = { {0,0}, {resolution,resolution} }; beginInfo.clearValueCount = 2; beginInfo.pClearValues = clears;
		commandBuffer.BeginRenderPass(beginInfo, VK_SUBPASS_CONTENTS_INLINE);

		GlobalStateData state; state.currentRenderPass = m_State->m_CaptureRenderPass.GetRenderPass(); state.currentSubpass = 0;
		// Cube images use Vulkan's native top-to-bottom t coordinate. A negative
		// viewport vertically mirrored every captured face relative to samplerCube.
		state.viewport = { 0.0f, 0.0f, float(resolution), float(resolution), 0.0f, 1.0f };
		state.scissor = { {0,0}, {resolution,resolution} };
		commandBuffer.SetViewport(0, { state.viewport }); commandBuffer.SetScissor(0, { state.scissor });
		const std::vector<VkDescriptorSetLayout> layouts{ scene.GetGlobalDescriptorSetLayout(), m_State->m_CaptureDescriptorLayout };
		const std::vector<VkDescriptorSet> sets{ scene.GetGlobalDescriptorSet(), m_State->m_CaptureDescriptorSet };
		commandBuffer.EnsureGraphicsShader(*m_State->m_CaptureSkyShader, state, layouts);
		commandBuffer.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_State->m_CaptureSkyShader, 0, sets, {});
		commandBuffer.BindGraphicsPipeline(*m_State->m_CaptureSkyShader->GetGraphicsPipeline());
		commandBuffer.Draw(3, 1, 0, 0);

		if (auto* terrain = scene.GetReflectionBakeTerrain(); terrain && (probe.cullingMask & TERRAIN_NODE))
		{
			if (!terrain->RecordWorldGrid(commandBuffer, state, *m_State->m_CaptureTerrainShader,
				cameraData.viewProjection, cameraData.viewProjection,
				{scene.GetGlobalDescriptorSetLayout(), VK_NULL_HANDLE, m_State->m_CaptureDescriptorLayout, terrainDecals.Layout()},
				{scene.GetGlobalDescriptorSet(), VK_NULL_HANDLE, m_State->m_CaptureDescriptorSet,
					terrainDecals.Set((probe.cullingMask & DECAL_NODE) != 0)}))
			{
				commandBuffer.EndRenderPass();
				commandBuffer.ResetCommandBuffer(false);
				return false;
			}
		}

		std::vector<uint32_t> visibleMeshes;
		meshBounds.QueryClipFrustum(cameraData.viewProjection, probe.cullingMask, visibleMeshes);
		for (const uint32_t meshIndex : visibleMeshes)
		{
			auto* node = nodes[meshIndex];
			CaptureDrawData draw{}; draw.model = node->m_ModelData.ModelMatrix; draw.albedo = glm::vec4(0.6f,0.6f,0.6f,1.0f);
            if (const auto* surface = node->m_Material; surface &&
                (surface->m_Lit || surface->m_Emission || surface->m_Cloth) &&
                (!surface->m_Config.definition || !surface->m_Config.definition->fixedSurface))
                throw std::runtime_error("Unsupported surface for reflection probe capture: " + node->m_NodeName);
			draw.params.w = -1.0f;
			if (auto* material = (node->m_Material ? node->m_Material->m_Lit.get() : nullptr))
			{
				draw.albedo = glm::vec4(material->m_BasePBRParam.m_albedo, 1.0f);
				draw.params.y = material->m_BasePBRParam.m_roughness;
				draw.params.z = material->m_BasePBRParam.m_metallic;
				draw.params.w = float(material->owner.GetGlobalMaterialIndex());
			}
			else if (auto* emissive = (node->m_Material ? node->m_Material->m_Emission.get() : nullptr))
			{
				draw.emissive = glm::vec4(emissive->m_BasePBRParam.m_albedo * emissive->m_BasePBRParam.m_roughness, 1.0f);
				draw.params.x = 1.0f;
				draw.params.w = float(emissive->owner.GetGlobalMaterialIndex());
			}
			auto drawLayouts = layouts;
			auto drawSets = sets;
			auto* shader = m_State->m_CaptureGeometryShader;
			if (auto* cloth = (node->m_Material ? node->m_Material->m_Cloth.get() : nullptr))
			{
				if (!cloth->m_ClothOwnedLayout || cloth->m_ClothOwnedDescSets.empty())
					throw std::runtime_error("Cloth probe capture requires its material descriptors");
				draw.params.w = float(cloth->owner.GetGlobalMaterialIndex());
				shader = m_State->m_CaptureClothShader;
				drawLayouts.push_back(cloth->m_ClothOwnedLayout);
				drawSets.push_back(cloth->m_ClothOwnedDescSets[0]);
			}
			commandBuffer.BindMesh(*node->m_Mesh, 0, state);
			commandBuffer.EnsureGraphicsShader(*shader, state, drawLayouts);
			commandBuffer.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *shader, 0, drawSets, {});
			commandBuffer.UpdatePushConstants(*shader->GetGraphicsPipeline(),
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(draw), &draw);
			commandBuffer.DrawMesh(*node->m_Mesh, *shader, 1);
		}
		if (captureVegetation)
		{
			if (!grass.Record(commandBuffer, state, *m_State->m_CaptureGrassShader, layouts, sets))
			{
				commandBuffer.EndRenderPass();
				commandBuffer.ResetCommandBuffer(false);
				return false;
			}
			for (const auto& batch : treeBatches)
			{
				if (!batch.system->RecordReflectionTrees(commandBuffer, state, layouts, sets,
					*m_State->m_CaptureTreeShader, *m_State->m_CaptureTreeBillboardShader,
					batch.bounds, cameraData.viewProjection, &probe.capturePosition, device.GetFrameResourceSlot()))
				{
					commandBuffer.EndRenderPass();
					commandBuffer.ResetCommandBuffer(false);
					return false;
				}
			}
		}
		commandBuffer.EndRenderPass();
		if (!commandBuffer.EndCommandBufferRecord()) { commandBuffer.ResetCommandBuffer(false); return false; }
		const bool submitted = VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), device.GetLogicDevice(),
			{ commandBuffer.GetVKCommandBuffer() }, {}, {}, commandBuffer.m_CommandBufferFinishSubmitFence);
		commandBuffer.ResetCommandBuffer(false);
		return submitted;
	}

    bool VansReflectionProbeSystem::ReadbackBakedProbe(VansVKDevice& device, VansVKCommandBuffer& commandBuffer,
        size_t probeIndex, std::string& dds, std::string& error)
    {
        if (!m_State->m_CaptureTexture || probeIndex >= m_State->config.m_Probes.size()) return false;
        auto& image = m_State->m_CaptureTexture->GetImage();
        VansReflectionProbeCacheData data; data.resolution = GetProbeResolution(probeIndex);
        const uint32_t baseMip = m_State->m_CaptureMipCount - GetProbeMipCount(probeIndex);
        std::vector<VansReflectionProbeCacheSurface> surfaces; uint64_t bytes = 0;
        if (image.GetImageCreateInfo().format != VK_FORMAT_R16G16B16A16_SFLOAT ||
            !VansReflectionProbeCache::Describe(data.resolution, surfaces, bytes, data.mipCount, error) ||
            data.mipCount + baseMip != image.GetImageCreateInfo().mipLevels) return false;
        VansVKBuffer readback;
        if (!readback.CreatVulkanBuffer(device.GetLogicDevice(), bytes, VK_FORMAT_R16_UINT,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) return false;
        struct Cleanup { VansVKBuffer& buffer; VkDevice device; ~Cleanup() { buffer.DestroyVulkanBuffer(device); } } cleanup{readback, device.GetLogicDevice()};
        if (!readback.PersistentMap() || !commandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT)) return false;
        if (!RecordPrefilterCapture(commandBuffer, baseMip)) { commandBuffer.ResetCommandBuffer(false); return false; }
        std::vector<VkBufferImageCopy> regions;
        for (const auto& surface : surfaces)
        {
            VkBufferImageCopy copy{}; copy.bufferOffset = surface.offset;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, baseMip + surface.mip, surface.face, 1u};
            copy.imageExtent = {surface.size, surface.size, 1u}; regions.push_back(copy);
        }
        VkImageMemoryBarrier toTransfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        toTransfer.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        toTransfer.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        toTransfer.srcQueueFamilyIndex = toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.image = image.GetImage();
        toTransfer.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, baseMip, data.mipCount, 0u, 6u};
        commandBuffer.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {toTransfer});
        VansVKMemoryManager::CopyImageToBuffer(commandBuffer, image, readback, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, regions);
        auto toRead = toTransfer;
        toRead.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; toRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; toRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        commandBuffer.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            {toHost}, {}, {toRead});
        if (!commandBuffer.EndCommandBufferRecord()) { commandBuffer.ResetCommandBuffer(false); return false; }
        const bool submitted = VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), device.GetLogicDevice(),
            {commandBuffer.GetVKCommandBuffer()}, {}, {}, commandBuffer.m_CommandBufferFinishSubmitFence);
        commandBuffer.ResetCommandBuffer(false);
        if (!submitted) return false;
        readback.InvalidateMappedRange(0, bytes);
        const auto* source = static_cast<const uint8_t*>(readback.GetMappedPtr());
        data.texels.assign(source, source + bytes);
        return VansReflectionProbeCache::Encode(data, dds, error);
    }

    bool VansReflectionProbeSystem::BakePartitions(VansScene& scene, VansVKDevice& device,
        VansVKCommandBuffer& command, std::optional<size_t> selection, const std::vector<uint32_t>& lightSlots)
    {
        if (scene.GetLoadMode() != VansSceneLoadMode::Editor || m_PackagedContentMount ||
            !m_State->m_Streaming || m_State->config.m_ProjectRoot.empty())
            return false;
        auto& config = m_State->config;
        if (selection && *selection >= config.m_Probes.size()) return false;
        if (device.GetCurrentRenderSceneSnapshot().sceneEpoch != scene.GetRenderSceneEpoch())
        {
            m_State->m_PlacementError = "Reflection bake requires a prepared render snapshot for the current scene";
            PublishEditorSnapshot();
            return false;
        }

        uint32_t captureMask = 0;
        for (const auto& probe : config.m_Probes)
            if (probe.CanSample() && (!selection || probe.partitionId == config.m_Probes[*selection].partitionId))
                captureMask |= probe.cullingMask;
        auto nodes = scene.CollectReflectionBakeMeshes(device);
        nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [captureMask](const VansRenderNode* node) {
            return (captureMask & uint32_t(node->GetNodeType())) == 0;
        }), nodes.end());
        std::vector<VansRenderBoundsIndex::Entry> meshEntries;
        meshEntries.reserve(nodes.size());
        for (uint32_t index = 0; index < nodes.size(); ++index)
        {
            const auto& node = *nodes[index];
            const auto& mesh = *node.m_Mesh;
            const auto bounds = MakeRenderBoundsFromLocalAABB(
                mesh.GetLocalBoundsMin(), mesh.GetLocalBoundsMax(), node.m_ModelData.ModelMatrix);
            meshEntries.push_back({index, bounds, mesh.HasLocalBounds(), uint32_t(node.GetNodeType())});
        }
        VansRenderBoundsIndex meshBounds;
        meshBounds.Build(std::move(meshEntries));
        const auto* vegetation = (captureMask & VEGETATION_NODE) ? scene.GetReflectionBakeVegetation() : nullptr;
        const auto treeBatches = vegetation ? vegetation->BuildReflectionTreeBatches() : std::vector<VansReflectionTreeBatch>{};
        VansReflectionProbeTerrainDecals terrainDecals(device);
        VansReflectionProbeGrassCapture grass(device, vegetation);
        const auto* terrain = (captureMask & TERRAIN_NODE) ? scene.GetReflectionBakeTerrain() : nullptr;
        if (terrain && !terrainDecals.Initialize(scene, terrain->GetTerrainSize(), (captureMask & DECAL_NODE) != 0))
        {
            m_State->m_PlacementError = "Reflection capture could not prepare projected terrain decals";
            PublishEditorSnapshot();
            return false;
        }
        VansReflectionProbeLightCapture lights(device);
        const auto releaseWorkspace = [](VansReflectionProbeSystem* self) { self->DestroyCaptureWorkspace(); };
        const std::unique_ptr<VansReflectionProbeSystem, decltype(releaseWorkspace)> workspace(this, releaseWorkspace);
        // 单个工作 cubemap，低分辨率捕获使用匹配的 mip。仅显式 Bake 创建。
        m_State->m_CaptureTexture = std::make_unique<VansTexture>();
        if (!m_State->m_CaptureTexture->InitCubeTextureArray(command, m_State->m_CaptureResolution,
            m_State->m_CaptureResolution, 1, 4, true, HDR_PRES_16) ||
            !CreatePrefilterResources(device) || !lights.Initialize(nodes, lightSlots) || !EnsureCaptureResources(scene, device, lights))
        {
            m_State->m_PlacementError = "Reflection capture resources are unavailable";
            return false;
        }
        NameProbeResource(device.GetLogicDevice(), VK_OBJECT_TYPE_IMAGE,
            reinterpret_cast<uint64_t>(m_State->m_CaptureTexture->GetImage().GetImage()), "ReflectionProbe.CaptureWorkspace");

        auto& ies = scene.GetIESProfileManager()->GetIESProfileTexture();
        auto* rect = scene.GetRectLightRenderResources().EmissiveArray();
        const VansGIOffscreenLightInputs giLights{lights.DepthDescriptor(), lights.PunctualDepthDescriptor(),
            {ies.GetSampler(), scene.GetIESProfileManager()->GetIESProfileArrayView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            lights.LightDescriptor(), lights.PunctualLightDescriptor(),
            rect ? VkDescriptorImageInfo{rect->GetImage().GetSampler(), rect->GetImage().GetImageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL} : VkDescriptorImageInfo{}};
        std::string error;
        bool committed = false;
        for (const auto& partition : config.m_Partitions)
        {
            if (!partition.enabled || (selection && config.m_Probes[*selection].partitionId != partition.id)) continue;
            VansReflectionProbePartitionManifest manifest;
            manifest.sceneGuid = config.m_SceneGuid;
            manifest.partitionGuid = partition.id;
            std::vector<size_t> indices;
            VansRenderAABB captureBounds;
            VansRenderAABB influenceBounds;
            uint32_t partitionMask = 0;
            for (size_t i = 0; i < config.m_Probes.size(); ++i)
            {
                const auto& probe = config.m_Probes[i];
                if (!probe.CanSample() || probe.partitionId != partition.id) continue;
                std::vector<VansReflectionProbeCacheSurface> surfaces;
                uint64_t bytes = 0;
                uint32_t mipCount = 0;
                if (!VansReflectionProbeCache::Describe(probe.resolution, surfaces, bytes, mipCount, error) ||
                    mipCount != probe.mipCount)
                {
                    m_State->m_PlacementError = "Invalid bake mip chain for " + probe.name;
                    return false;
                }
                manifest.probes.push_back({probe.id, ToArray(probe.capturePosition), probe.nearPlane, probe.farPlane,
                    probe.cullingMask, probe.resolution, mipCount, 128u, bytes + VansReflectionProbeCache::HeaderBytes, {}});
                indices.push_back(i);
                const glm::vec3 captureRadius(probe.farPlane);
                captureBounds.min = glm::min(captureBounds.min, probe.capturePosition - captureRadius);
                captureBounds.max = glm::max(captureBounds.max, probe.capturePosition + captureRadius);
                const glm::vec3 influenceRadius(probe.radius);
                influenceBounds.min = glm::min(influenceBounds.min, probe.shape == ReflectionProbeShape::Box ?
                    probe.boxMin : probe.position - influenceRadius);
                influenceBounds.max = glm::max(influenceBounds.max, probe.shape == ReflectionProbeShape::Box ?
                    probe.boxMax : probe.position + influenceRadius);
                partitionMask |= probe.cullingMask;
            }
            if (indices.empty()) continue;
            VansReflectionProbeBakeStorage disk;
            if (!disk.Prepare(config.m_ProjectRoot, std::move(manifest), error))
            {
                m_State->m_PlacementError = error;
                return false;
            }
            VansGIOffscreenBake gi(device);
            const auto prepareGILights = [&](const VansRenderAABB& receivers, const VansRenderAABB& detail) {
                return lights.Render(scene, command, receivers, detail, partitionMask, treeBatches);
            };
            const auto giDescriptors = gi.Prepare(scene, command, nodes, partitionMask,
                captureBounds, influenceBounds, giLights, prepareGILights, error) ? gi.Descriptors() : std::nullopt;
            if (!giDescriptors)
            {
                m_State->m_PlacementError = error.empty() ? "Reflection GI descriptors are unavailable" : error;
                PublishEditorSnapshot();
                VANS_LOG_ERROR("[ReflectionProbe] " << partition.name << ": " << m_State->m_PlacementError);
                return false;
            }
            auto* descriptors = VansVKDescriptorManager::GetInstance();
            const auto set = m_State->m_CaptureDescriptorSet;
            descriptors->BeginDescriptorUpdate();
            descriptors->WriteImageDescriptor(set, 4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, giDescriptors->irradiance);
            descriptors->WriteImageDescriptor(set, 5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, giDescriptors->visibility);
            descriptors->WriteBufferDescriptor(set, 6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, giDescriptors->probeState);
            descriptors->WriteBufferDescriptor(set, 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, giDescriptors->layout);
            descriptors->CommitDescriptorUpdates();

            auto& stream = *m_State->m_Streaming;
            if (!stream.PauseForBake(partition.id, m_State->m_BakeResults))
            {
                m_State->m_PlacementError = "Reflection readers did not drain before bake";
                PublishEditorSnapshot();
                return false;
            }
            const bool deleted = disk.DeletePrevious(error);
            stream.ResumeAfterBake(partition.id, disk.DeletionCommitted(), config.m_Probes, m_State->m_BakeResults);
            if (disk.DeletionCommitted())
            {
                for (size_t index : indices)
                {
                    auto& status = m_State->m_BakeResults[index];
                    status.valid = false;
                    status.status = "Baking partition";
                }
                RefreshMetadata();
                UpdateGlobalDescriptors(m_State->m_GlobalDescriptorSets);
            }
            bool success = deleted;
            for (size_t index : indices)
            {
                if (!success) break;
                const auto& probe = config.m_Probes[index];
                if (!lights.Render(scene, command, probe, treeBatches))
                {
                    error = "Static light shadow capture failed: " + probe.name;
                    success = false;
                    break;
                }
                for (uint32_t face = 0; face < 6; ++face)
                {
                    if (!CaptureFaceGPU(scene, device, command, probe, index, face, nodes, meshBounds, treeBatches,
                        terrainDecals, grass))
                    {
                        error = "Capture failed: " + probe.name + " face " + std::to_string(face);
                        success = false;
                        break;
                    }
                }
                if (!success) break;
                std::string dds;
                success = ReadbackBakedProbe(device, command, index, dds, error) && disk.StageCube(probe.id, dds, error);
                if (!success && error.empty()) error = "Filtering or readback failed: " + probe.name;
            }
            if (success) success = disk.Commit(error);
            if (!success)
            {
                if (disk.DeletionCommitted())
                    for (size_t index : indices) m_State->m_BakeResults[index].status = error;
                m_State->m_PlacementError = error;
                PublishEditorSnapshot();
                VANS_LOG_ERROR("[ReflectionProbe] Partition bake failed: " << partition.name << " " << error);
                return false;
            }
            for (size_t index : indices)
            {
                auto& status = m_State->m_BakeResults[index];
                status.valid = false;
                status.status = "Baked / Cold";
                status.cachePath = (disk.Target() /
                    Vans::VansDerivedArtifactLayout::ReflectionProbeCubeName(config.m_Probes[index].id)).u8string();
            }
            PublishEditorSnapshot();
            committed = true;
            VANS_LOG("[ReflectionProbe] Partition disk committed: " << partition.name << " probes=" << indices.size());
        }
        m_State->m_PlacementError = committed ? "" : "No enabled reflection probes in the requested partitions";
        return committed;
    }
}
