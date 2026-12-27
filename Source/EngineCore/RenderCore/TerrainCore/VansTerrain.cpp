#include "VansTerrain.h"

#include "../VansRenderBounds.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include "../../Util/VansFileFingerprint.h"
#include "../../../../EngineAssets/Shaders/Terrain/TerrainWorldGrid.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <glm/gtc/packing.hpp>
#include <stdexcept>

namespace VansGraphics
{
    namespace
    {
        bool IsFinitePositive(float value)
        {
            return std::isfinite(value) && value > 0.0f;
        }

        bool HasCompleteLayer(const TerrainLayerConfig& layer)
        {
            return layer.albedo && layer.normal && layer.roughness;
        }

        glm::uvec2 HeightSampleRange(uint32_t cell, uint32_t cells, uint32_t texels)
        {
            // 双线性采样经过边界 texel，预留两格覆盖分数坐标与浮点舍入。
            const uint32_t start = uint32_t(uint64_t(cell) * texels / cells);
            const uint32_t end = uint32_t((uint64_t(cell+1u) * texels + cells-1u) / cells);
            return {start > 2u ? start-2u : 0u, std::min(texels,end+2u)};
        }
    }

    VansTerrain::~VansTerrain()
    {
        delete m_BasePatchMesh;
        delete m_HeightMap;
        delete m_Splatmap0;
        delete m_Splatmap1;

        m_TerrainShader = nullptr;
        m_TerrainShadowShader = nullptr;
        m_TerrainTessShader = nullptr;

        if (m_Device)
        {
            VkDevice device = m_Device->GetLogicDevice();
            m_ParamsUBO.DestroyVulkanBuffer(device);
            for (auto& frame : m_FrameResources)
            {
                frame.instances.DestroyVulkanBuffer(device);
                frame.tessellationParams.DestroyVulkanBuffer(device);
                frame.materialParams.DestroyVulkanBuffer(device);
                frame.interactionParams.DestroyVulkanBuffer(device);
            }
        }

        if (m_DescriptorSetLayout != VK_NULL_HANDLE)
        {
            auto* descriptorManager = VansVKDescriptorManager::GetInstance();
            descriptorManager->DestroyDescriptorSet(m_DescriptorSets);
            descriptorManager->ReleaseDescriptorSetLayout(m_DescriptorSetLayout);
        }
    }

    void VansTerrain::ValidateConfig(const TerrainConfig& config) const
    {
        if (!config.assetGuid.IsValid() || !config.asset || !config.asset->HasPixelData())
            throw std::invalid_argument("Terrain requires a complete immutable terrain asset snapshot.");
        if (config.layers.empty() || config.layers.size() > TERRAIN_MAX_LAYERS)
            throw std::invalid_argument("Terrain requires between one and eight complete material layers.");
        const Vans::VansTerrainAssetSettings& settings = config.asset->settings;
        if (!IsFinitePositive(settings.terrainSize) || !IsFinitePositive(settings.maxHeight))
            throw std::invalid_argument("Terrain size and maximum height must be finite positive values.");
        if (!std::isfinite(settings.heightOffset) || !IsFinitePositive(settings.lodBaseDistance) ||
            !std::isfinite(settings.lodRangeRatio) || settings.lodRangeRatio < 2.0f ||
            !std::isfinite(settings.morphStartRatio) || settings.morphStartRatio <= 0.0f || settings.morphStartRatio >= 1.0f)
        {
            throw std::invalid_argument("Terrain CDLOD settings are invalid.");
        }
        if (!IsFinitePositive(settings.tessellationDistance) || !IsFinitePositive(settings.maxTessellationLevel) ||
            settings.maxTessellationLevel > 64.0f || !IsFinitePositive(settings.tessellationTargetPixels))
        {
            throw std::invalid_argument("Terrain tessellation settings are invalid.");
        }
        if (!std::isfinite(settings.heightDetailStrength) || settings.heightDetailStrength < 0.0f ||
            !std::isfinite(settings.heightDetailFadeStart) || settings.heightDetailFadeStart < 0.0f || settings.heightDetailFadeStart >= 1.0f)
        {
            throw std::invalid_argument("Terrain material height detail settings are invalid.");
        }
        if (!std::isfinite(settings.ambientOcclusionFloor) || settings.ambientOcclusionFloor < 0.0f || settings.ambientOcclusionFloor > 1.0f)
            throw std::invalid_argument("Terrain material ambient occlusion floor must be in [0,1].");
        const auto& wetness=settings.wetSurface;
        if (!std::isfinite(wetness.albedoScale) || wetness.albedoScale<0 || wetness.albedoScale>1 ||
            !std::isfinite(wetness.roughness) || wetness.roughness<0 || wetness.roughness>1 ||
            !IsFinitePositive(settings.puddle.scaleMeters) ||
            !std::isfinite(settings.puddle.detailScale) || settings.puddle.detailScale<=1.0f ||
            !std::isfinite(settings.puddle.threshold) || settings.puddle.threshold<0.0f || settings.puddle.threshold>1.0f ||
            !std::isfinite(settings.puddle.softness) || settings.puddle.softness<=0.0f || settings.puddle.softness>0.5f ||
            !std::isfinite(settings.puddle.strength) || settings.puddle.strength<0.0f || settings.puddle.strength>1.0f ||
            !std::isfinite(settings.puddle.seed))
        {
            throw std::invalid_argument("Terrain wet-surface or puddle-noise settings are invalid.");
        }

        for (const TerrainLayerConfig& layer : config.layers)
        {
            if (!HasCompleteLayer(layer) || !IsFinitePositive(layer.tiling))
            {
                throw std::invalid_argument(
                    "Each terrain layer requires three preloaded texture assets and a positive tiling value.");
            }
        }
    }

    void VansTerrain::ConfigureLodSelector()
    {
        TerrainLodSettings settings;
        settings.terrainSize = m_TerrainSize;
        settings.minPatchSize = MinPatchWorldSize;
        settings.minHeight = m_HeightOffset;
        settings.maxHeight = m_HeightOffset + m_MaxHeight;
        settings.baseDistance = m_LodBaseDistance;
        settings.distanceRatio = m_LodRangeRatio;
        settings.morphStartRatio = m_MorphStartRatio;

        std::string error;
        if (!m_LodSelector.Configure(settings, &error))
            throw std::invalid_argument("Terrain CDLOD configuration failed: " + error);
    }

    void VansTerrain::Init(VansVKDevice* device, const TerrainConfig& config)
    {
        ValidateConfig(config);
        const Vans::VansTerrainAssetSettings& settings = config.asset->settings;
        m_Device = device;
        m_AssetGuid = config.assetGuid;
        m_AssetSnapshot = config.asset;
        m_TerrainSize = settings.terrainSize;
        m_MaxHeight = settings.maxHeight;
        m_HeightOffset = settings.heightOffset;
        m_LodBaseDistance = settings.lodBaseDistance;
        m_LodRangeRatio = settings.lodRangeRatio;
        m_MorphStartRatio = settings.morphStartRatio;
        m_EnableTessellation = settings.tessellationEnabled;
        m_TessellationDistance = settings.tessellationDistance;
        m_MaxTessellationLevel = settings.maxTessellationLevel;
        m_TessellationTargetPixels = settings.tessellationTargetPixels;
        m_EnableHeightDetail = settings.heightDetailEnabled;
        m_HeightDetailStrength = settings.heightDetailStrength;
        m_HeightDetailFadeStart = settings.heightDetailFadeStart;
        m_AmbientOcclusionFloor = settings.ambientOcclusionFloor;
        m_WetSurface = settings.wetSurface;
        m_Puddle = settings.puddle;
        ConfigureLodSelector();
        BuildHeightBounds();

        m_HeightMap = new VansTexture();
        m_HeightMap->LoadFromMemory(device->GetCommandBuffer(), config.asset->heights.data(),
            config.asset->heights.size() * sizeof(std::uint16_t),
            static_cast<int>(config.asset->width), static_cast<int>(config.asset->height),
            VK_FORMAT_R16_UNORM, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        m_Splatmap0 = new VansTexture();
        m_Splatmap0->LoadFromMemory(device->GetCommandBuffer(), config.asset->splatPixels[0].data(),
            config.asset->splatPixels[0].size(), static_cast<int>(config.asset->width),
            static_cast<int>(config.asset->height), VK_FORMAT_R8G8B8A8_UNORM,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        m_Splatmap1 = new VansTexture();
        m_Splatmap1->LoadFromMemory(device->GetCommandBuffer(), config.asset->splatPixels[1].data(),
            config.asset->splatPixels[1].size(), static_cast<int>(config.asset->width),
            static_cast<int>(config.asset->height), VK_FORMAT_R8G8B8A8_UNORM,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

        m_LayerCount = static_cast<uint32_t>(config.layers.size());
        for (uint32_t i = 0; i < m_LayerCount; ++i)
        {
            const TerrainLayerConfig& layer = config.layers[i];
            m_LayerAlbedos[i] = layer.albedo;
            m_LayerNormals[i] = layer.normal;
            m_LayerRoughness[i] = layer.roughness;
        }

        // 材质纹理原先只供片元阶段使用，在首次细分采样前发布上传和 mip 写入。
        // 只在地形初始化执行，不增加每帧同步，也不改变其他材质的上传流程。
        auto& uploadCommand = device->GetCommandBuffer();
        if (!uploadCommand.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
            throw std::runtime_error("Terrain height texture publication could not begin.");
        VkMemoryBarrier heightTexturesReady{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        heightTexturesReady.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        heightTexturesReady.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        uploadCommand.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            { heightTexturesReady }, {}, {});
        VkQueue uploadQueue = device->GetGraphicsQueue();
        VkDevice uploadDevice = device->GetLogicDevice();
        if (!uploadCommand.EndCommandBufferRecord() ||
            !VansVKCommandBuffer::SubmitCommands(uploadQueue, uploadDevice,
                { uploadCommand.GetVKCommandBuffer() }, {}, {}, uploadCommand.m_CommandBufferFinishSubmitFence) ||
            !uploadCommand.ResetCommandBuffer(false))
            throw std::runtime_error("Terrain height texture publication failed.");

        BuildPatchMesh();
        m_TerrainInstanceInputAttributeDescriptions = {
            { 3, 1, VK_FORMAT_R32G32_SFLOAT, offsetof(TerrainInstanceData, offset) },
            { 4, 1, VK_FORMAT_R32_SFLOAT, offsetof(TerrainInstanceData, scale) },
            { 5, 1, VK_FORMAT_R32_UINT, offsetof(TerrainInstanceData, edgeFlags) },
            { 6, 1, VK_FORMAT_R32G32_SFLOAT, offsetof(TerrainInstanceData, morphRange) }
        };
        m_TerrainInstanceInputBindingDescriptions = {
            { 1, sizeof(TerrainInstanceData), VK_VERTEX_INPUT_RATE_INSTANCE }
        };
        m_BasePatchMesh->m_VertexInputAttributeDescriptions.insert(
            m_BasePatchMesh->m_VertexInputAttributeDescriptions.end(),
            m_TerrainInstanceInputAttributeDescriptions.begin(),
            m_TerrainInstanceInputAttributeDescriptions.end());
        m_BasePatchMesh->m_VertexInputBindingDescriptions.insert(
            m_BasePatchMesh->m_VertexInputBindingDescriptions.end(),
            m_TerrainInstanceInputBindingDescriptions.begin(),
            m_TerrainInstanceInputBindingDescriptions.end());
        m_TessVertexInputAttributeDescriptions = m_BasePatchMesh->m_VertexInputAttributeDescriptions;
        m_TessVertexInputAttributeDescriptions.push_back(
            { 7, 1, VK_FORMAT_R32G32_SFLOAT, offsetof(TerrainInstanceData, heightBounds) });

        TerrainParamsGPU params{};
        params.layerCountPacked.x = static_cast<int>(m_LayerCount);
        for (uint32_t i = 0; i < TERRAIN_MAX_LAYERS; ++i)
            params.tilingFactors[i * 4] = i < m_LayerCount ? config.layers[i].tiling : 1.0f;
        params.heightfieldParams = glm::vec4(
            m_TerrainSize, m_MaxHeight, m_HeightOffset, static_cast<float>(PatchGridResolution));
        m_ParamsUBO.CreatVulkanBuffer(device->GetLogicDevice(), sizeof(TerrainParamsGPU),
            VK_FORMAT_R32_SFLOAT, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        m_ParamsUBO.SetBufferData(&params, 0, sizeof(params));

        auto& shaderManager = VansShaderManager::Get();
        m_TerrainShader = shaderManager.FindGraphicsShader("Terrain");
        m_TerrainShadowShader = shaderManager.FindGraphicsShader("TerrainShadow");
        m_TerrainTessShader = shaderManager.FindGraphicsShader("TerrainTess");
        if (!m_TerrainShader || !m_TerrainShadowShader || !m_TerrainTessShader)
            throw std::runtime_error("One or more managed terrain shaders are unavailable.");

        for (auto& frame : m_FrameResources)
        {
            if (!frame.tessellationParams.CreatVulkanBuffer(device->GetLogicDevice(), sizeof(TerrainTessellationParamsGPU),
                    VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
                !frame.materialParams.CreatVulkanBuffer(device->GetLogicDevice(), sizeof(TerrainMaterialParamsGPU),
                    VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
                throw std::runtime_error("Terrain frame parameter buffer allocation failed.");
            UpdateFrameParameters(frame);
        }

        VansDescriptorSetLayoutFactory::CreateAndAllocate_Terrain(m_DescriptorSetLayout, m_DescriptorSets,
            VansCommandRecordingConfig::MaximumFramesInFlight);
        if (m_DescriptorSets.empty())
            throw std::runtime_error("Terrain descriptor allocation failed.");

        auto* descriptorManager = VansVKDescriptorManager::GetInstance();
        descriptorManager->BeginDescriptorUpdate();
        for (std::size_t slot=0; slot<m_DescriptorSets.size(); ++slot)
        {
        const auto set=m_DescriptorSets[slot];
        auto& frame=m_FrameResources.at(slot);
        auto& interaction=frame.interactionParams;
        if (!interaction.CreatVulkanBuffer(device->GetLogicDevice(), sizeof(TerrainInteractionParamsGPU),
            VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            throw std::runtime_error("Terrain interaction buffer allocation failed");
        const TerrainInteractionParamsGPU neutral{};
        interaction.SetBufferData(&neutral, 0, sizeof(neutral));
        descriptorManager->WriteBufferDescriptor(set, TERRAIN_BINDING_INTERACTION_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{interaction.GetNativeBuffer(),0,sizeof(neutral)}});
        // 未绑定的语义由 channels=0 返回中性值；占位描述符仅保持合法，shader 不读取它。
        auto& heightImage = m_HeightMap->GetImage();
        const InteractionImageBinding interactionPlaceholder{
            { heightImage.GetSampler(), heightImage.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            heightImage.GetImage() };
        frame.interactionImages.fill(interactionPlaceholder);
        for (const auto binding : {TERRAIN_BINDING_INTERACTION_ALBEDO,TERRAIN_BINDING_INTERACTION_NORMAL,TERRAIN_BINDING_INTERACTION_HEIGHT})
            descriptorManager->WriteImageDescriptor(set,binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                { interactionPlaceholder.descriptor });
        descriptorManager->WriteImageDescriptor(set, TERRAIN_BINDING_HEIGHT_MAP,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ m_HeightMap->GetImage().GetSampler(), m_HeightMap->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
        descriptorManager->WriteImageDescriptor(set, TERRAIN_BINDING_SPLATMAP_0,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ m_Splatmap0->GetImage().GetSampler(), m_Splatmap0->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
        descriptorManager->WriteImageDescriptor(set, TERRAIN_BINDING_SPLATMAP_1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ m_Splatmap1->GetImage().GetSampler(), m_Splatmap1->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});

        std::vector<VkDescriptorImageInfo> albedoInfos(TERRAIN_MAX_LAYERS);
        std::vector<VkDescriptorImageInfo> normalInfos(TERRAIN_MAX_LAYERS);
        std::vector<VkDescriptorImageInfo> roughnessInfos(TERRAIN_MAX_LAYERS);
        for (uint32_t i = 0; i < TERRAIN_MAX_LAYERS; ++i)
        {
            const uint32_t source = std::min(i, m_LayerCount - 1u);
            albedoInfos[i] = { m_LayerAlbedos[source]->GetImage().GetSampler(),
                m_LayerAlbedos[source]->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            normalInfos[i] = { m_LayerNormals[source]->GetImage().GetSampler(),
                m_LayerNormals[source]->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            roughnessInfos[i] = { m_LayerRoughness[source]->GetImage().GetSampler(),
                m_LayerRoughness[source]->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        }
        descriptorManager->WriteImageDescriptor(set, TERRAIN_BINDING_ALBEDO_ARRAY,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, albedoInfos);
        descriptorManager->WriteImageDescriptor(set, TERRAIN_BINDING_NORMAL_ARRAY,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, normalInfos);
        descriptorManager->WriteImageDescriptor(set, TERRAIN_BINDING_ROUGHNESS_ARRAY,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, roughnessInfos);
        descriptorManager->WriteBufferDescriptor(set, TERRAIN_BINDING_PARAMS_UBO,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {{ m_ParamsUBO.GetNativeBuffer(), 0, sizeof(TerrainParamsGPU) }});
        descriptorManager->WriteBufferDescriptor(set, TERRAIN_BINDING_TESSELLATION_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {{ frame.tessellationParams.GetNativeBuffer(), 0, sizeof(TerrainTessellationParamsGPU) }});
        descriptorManager->WriteBufferDescriptor(set, TERRAIN_BINDING_MATERIAL_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {{ frame.materialParams.GetNativeBuffer(), 0, sizeof(TerrainMaterialParamsGPU) }});
        }
        descriptorManager->CommitDescriptorUpdates();
        if (!m_Rvt.Initialize(*device, m_DescriptorSetLayout, m_DescriptorSets, *config.asset,
            m_HeightMap->GetImage()))
            throw std::runtime_error("Terrain RVT neutral descriptors could not be created.");
    }

    void VansTerrain::UpdateInteraction(uint32_t slot, const Vans::VansTerrainInteraction& input)
    {
        auto& frame = m_FrameResources.at(slot);
        auto& params = frame.interaction;
        params = {};
        params.worldRect=input.window.worldRect;
        params.response={input.albedoStrength,input.normalStrength,input.maxDisplacementMeters,input.edgeFadeMeters};
        params.heightWeights=input.heightWeights;
        params.heightFade={m_TessellationDistance*0.7f,m_TessellationDistance,0,0};
        m_InteractionReads.clear(); m_InteractionHeightPadding=0;
        auto& placeholder=m_HeightMap->GetImage();
        const InteractionImageBinding neutral{
            { placeholder.GetSampler(), placeholder.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            placeholder.GetImage() };
        std::array<InteractionImageBinding, 3> images{ neutral, neutral, neutral };
        std::array<VansResolvedRenderTexture,3> resolved;
        const std::array<const std::string*,3> keys{&input.albedo,&input.normal,&input.height};
        std::string error;
        std::optional<glm::vec4> producedRect;
        if (input.enabled) for (std::size_t i=0; i<3; ++i)
        {
            if (keys[i]->empty()) continue;
            resolved[i]=m_Device->ResolveSampledRenderTexture(*keys[i]);
            auto* image=resolved[i].image;
            if (!image) { error="Unproduced or unsupported Terrain interaction texture: "+*keys[i]; continue; }
            const auto& create=image->GetImageCreateInfo();
            if (input.window.cameraCentered &&
                (create.extent.width!=input.window.resolution.x || create.extent.height!=input.window.resolution.y))
            { error="Pixel-snapped Terrain interaction resolution does not match its texture"; resolved[i]={}; continue; }
            if (input.window.cameraCentered && resolved[i].worldRect)
            {
                const auto rect=*resolved[i].worldRect;
                if (rect.z!=input.window.worldRect.z || rect.w!=input.window.worldRect.w || (producedRect && *producedRect!=rect))
                { error="Terrain interaction textures disagree about their produced world rectangle"; params.channels=glm::uvec4(0u); resolved={}; break; }
                producedRect=rect;
            }
            params.channels[i]=1u;
        }
        if (producedRect) params.worldRect=*producedRect;
        for (std::size_t i=0; i<3; ++i) if (params.channels[i] && resolved[i].image)
        {
            auto& image=*resolved[i].image;
            images[i] = { { image.GetSampler(), image.GetImageView(), image.GetImageLayout() },
                image.GetImage(), resolved[i].generation };
            VansSubmitResourceAccess read;
            read.name=std::move(resolved[i].physicalKey); read.image=true; read.persistent=true;
            read.stages=VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT; read.access=VK_ACCESS_SHADER_READ_BIT;
            read.layout=image.GetImageLayout(); read.physical=VansPhysicalResourceIdentity::ForImage(image.GetImage());
            m_InteractionReads.push_back(std::move(read));
        }
        if (params.channels.z) m_InteractionHeightPadding=input.maxDisplacementMeters;
        if (!error.empty() && error!=m_InteractionError) VANS_LOG_WARN("[TerrainInteraction] " << error);
        m_InteractionError=std::move(error);
        if (!frame.interactionParams.SetBufferData(&params,0,sizeof(params)))
            throw std::runtime_error("Terrain interaction upload failed.");
        if (images == frame.interactionImages)
            return;

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        for (std::size_t i = 0; i < images.size(); ++i)
        {
            if (images[i] == frame.interactionImages[i])
                continue;
            descriptors->WriteImageDescriptor(m_DescriptorSets.at(slot),
                TERRAIN_BINDING_INTERACTION_ALBEDO + static_cast<uint32_t>(i),
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { images[i].descriptor });
        }
        descriptors->CommitDescriptorUpdates();
        frame.interactionImages = images;
    }

    VansTerrain::InteractionView VansTerrain::GetInteractionView(uint32_t slot) const
    {
        const auto& frame = m_FrameResources.at(slot);
        const auto& params = frame.interaction;
        InteractionView view{{frame.interactionParams.GetNativeBuffer(),0,sizeof(params)}};
        for (unsigned i=0; i<3; ++i)
        {
            const auto& binding = frame.interactionImages[i];
            view.textures[i] = binding.descriptor;
            if (!params.channels[i]) continue;
            if (!view.identity) view.identity = Vans::ComputeMemoryFnv1a64(&params,sizeof(params));
            view.identity = Vans::ContinueMemoryFnv1a64(view.identity,&binding.generation,sizeof(binding.generation));
            view.identity = Vans::ContinueMemoryFnv1a64(view.identity,&binding.descriptor.imageView,sizeof(VkImageView));
        }
        return view;
    }

    void VansTerrain::BuildPatchMesh()
    {
        delete m_BasePatchMesh;
        m_BasePatchMesh = new VansMesh();

        const int dimension = PatchGridResolution + 1;
        std::vector<TerrainPatchVertex> vertices;
        std::vector<float> rawPositions;
        vertices.reserve(static_cast<size_t>(dimension * dimension));
        rawPositions.reserve(static_cast<size_t>(dimension * dimension * 8));

        for (int z = 0; z < dimension; ++z)
        for (int x = 0; x < dimension; ++x)
        {
            const float fx = static_cast<float>(x);
            const float fz = static_cast<float>(z);
            TerrainPatchVertex vertex{};
            vertex.position[0] = glm::packHalf1x16(fx);
            vertex.position[1] = glm::packHalf1x16(0.0f);
            vertex.position[2] = glm::packHalf1x16(fz);
            vertex.uv[0] = glm::packHalf1x16(fx / static_cast<float>(PatchGridResolution));
            vertex.uv[1] = glm::packHalf1x16(fz / static_cast<float>(PatchGridResolution));
            vertex.normal[0] = glm::packHalf1x16(0.0f);
            vertex.normal[1] = glm::packHalf1x16(1.0f);
            vertex.normal[2] = glm::packHalf1x16(0.0f);
            vertices.push_back(vertex);

            rawPositions.insert(rawPositions.end(), { fx, 0.0f, fz, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f });
        }

        std::vector<uint32_t> indices;
        indices.reserve(static_cast<size_t>(PatchGridResolution * PatchGridResolution * 6));
        for (int z = 0; z < PatchGridResolution; ++z)
        for (int x = 0; x < PatchGridResolution; ++x)
        {
            const uint32_t topLeft = static_cast<uint32_t>(z * dimension + x);
            const uint32_t topRight = topLeft + 1u;
            const uint32_t bottomLeft = static_cast<uint32_t>((z + 1) * dimension + x);
            const uint32_t bottomRight = bottomLeft + 1u;
            indices.insert(indices.end(), { topLeft, bottomLeft, topRight, topRight, bottomLeft, bottomRight });
        }

        std::vector<VkVertexInputBindingDescription> bindings = {
            { 0, sizeof(TerrainPatchVertex), VK_VERTEX_INPUT_RATE_VERTEX }
        };
        std::vector<VkVertexInputAttributeDescription> attributes = {
            { 0, 0, VK_FORMAT_R16G16B16_SFLOAT, offsetof(TerrainPatchVertex, position) },
            { 1, 0, VK_FORMAT_R16G16_SFLOAT, offsetof(TerrainPatchVertex, uv) },
            { 2, 0, VK_FORMAT_R16G16B16_SFLOAT, offsetof(TerrainPatchVertex, normal) }
        };
        m_BasePatchMesh->InitFromRawData(m_Device->GetLogicDevice(), vertices.data(),
            static_cast<uint32_t>(vertices.size()), sizeof(TerrainPatchVertex),
            indices.data(), static_cast<uint32_t>(indices.size()), bindings, attributes, rawPositions);
    }

    void VansTerrain::EnsureInstanceBufferCapacity(TerrainFrameResources& frame, uint32_t requiredCapacity)
    {
        requiredCapacity = std::max(requiredCapacity, 1u);
        if (requiredCapacity <= frame.instanceCapacity)
            return;

        uint32_t newCapacity = std::max(frame.instanceCapacity, 1u);
        while (newCapacity < requiredCapacity)
            newCapacity *= 2u;
        if (frame.instanceCapacity > 0)
            frame.instances.DestroyVulkanBuffer(m_Device->GetLogicDevice());
        frame.instanceCapacity = 0;

        if (!frame.instances.CreatVulkanBuffer(m_Device->GetLogicDevice(),
            sizeof(TerrainInstanceData) * static_cast<VkDeviceSize>(newCapacity), VK_FORMAT_R32_SFLOAT,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            throw std::runtime_error("Terrain frame instance buffer allocation failed.");
        frame.instanceCapacity = newCapacity;
    }

    TerrainInstanceData VansTerrain::BuildInstanceData(const TerrainLodPatch& patch) const
    {
        TerrainInstanceData data;
        data.offset = m_LodSelector.GetPatchWorldOrigin(patch);
        data.scale = m_LodSelector.GetPatchWorldSize(patch) / static_cast<float>(PatchGridResolution);
        data.edgeFlags = patch.edgeFlags;
        data.morphRange = glm::vec2(patch.morphStart, patch.morphEnd);
        return data;
    }

    void VansTerrain::HeightRange::Include(uint16_t lo, uint16_t hi)
    {
        minimum = std::min(minimum,lo);
        maximum = std::max(maximum,hi);
    }

    void VansTerrain::BuildHeightBounds()
    {
        const uint32_t maxLevel = m_LodSelector.GetMaxLevel();
        const uint32_t levels = std::min(maxLevel,7u);
        m_HeightBoundGrid = 1u << levels;
        m_HeightBoundCellLevel = maxLevel - levels;
        m_HeightBounds.clear();
        m_HeightBounds.resize(levels+1u);
        auto& leaves = m_HeightBounds.front();
        leaves.resize(size_t(m_HeightBoundGrid)*m_HeightBoundGrid);
        const auto& asset = *m_AssetSnapshot;
        for (uint32_t z=0;z<m_HeightBoundGrid;++z)
        {
            const auto rows=HeightSampleRange(z,m_HeightBoundGrid,asset.height);
            for (uint32_t x=0;x<m_HeightBoundGrid;++x)
            {
                const auto columns=HeightSampleRange(x,m_HeightBoundGrid,asset.width);
                auto& range=leaves[size_t(z)*m_HeightBoundGrid+x];
                for (uint32_t row=rows.x;row<rows.y;++row)
                {
                    const auto first=asset.heights.begin()+size_t(row)*asset.width+columns.x;
                    const auto extrema=std::minmax_element(first,first+(columns.y-columns.x));
                    range.Include(*extrema.first,*extrema.second);
                }
            }
        }
        UpdateParentHeightBounds();
    }

    void VansTerrain::UpdateParentHeightBounds()
    {
        for (uint32_t level=1u;level<m_HeightBounds.size();++level)
        {
            const uint32_t width=m_HeightBoundGrid>>level;
            const auto& children=m_HeightBounds[level-1u];
            auto& parents=m_HeightBounds[level];
            parents.resize(size_t(width)*width);
            for (uint32_t z=0;z<width;++z)
                for (uint32_t x=0;x<width;++x)
                {
                    HeightRange range;
                    for (uint32_t dz=0;dz<2u;++dz)
                        for (uint32_t dx=0;dx<2u;++dx)
                        {
                            const auto& child=children[size_t(2u*z+dz)*(2u*width)+2u*x+dx];
                            range.Include(child.minimum,child.maximum);
                        }
                    parents[size_t(z)*width+x]=range;
                }
        }
    }

    void VansTerrain::IncludeHeightUploadBounds(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
        const std::vector<std::uint8_t>& bytes)
    {
        const auto& asset=*m_AssetSnapshot;
        if(width==0u || height==0u || uint64_t(x)+width>asset.width || uint64_t(y)+height>asset.height ||
            bytes.size()!=size_t(width)*height*sizeof(uint16_t))
            return;

        HeightRange upload;
        for(size_t offset=0;offset<bytes.size();offset+=sizeof(uint16_t))
        {
            uint16_t value;
            std::memcpy(&value,bytes.data()+offset,sizeof(value));
            upload.Include(value,value);
        }
        // 上传可能取消或跨帧在途，包围旧值和新值。范围扩张不会提前剔除仍在 GPU 上的几何。
        auto& leaves=m_HeightBounds.front();
        for(uint32_t row=0;row<m_HeightBoundGrid;++row)
        {
            const auto rows=HeightSampleRange(row,m_HeightBoundGrid,asset.height);
            if(rows.x>=y+height || rows.y<=y)continue;
            for(uint32_t column=0;column<m_HeightBoundGrid;++column)
            {
                const auto columns=HeightSampleRange(column,m_HeightBoundGrid,asset.width);
                if(columns.x<x+width && columns.y>x)
                    leaves[size_t(row)*m_HeightBoundGrid+column].Include(upload.minimum,upload.maximum);
            }
        }
        UpdateParentHeightBounds();
    }

    glm::vec2 VansTerrain::PatchHeightBounds(const TerrainLodPatch& patch) const
    {
        const uint32_t level=std::max(patch.level,m_HeightBoundCellLevel);
        const uint32_t localLevel=level-m_HeightBoundCellLevel;
        const uint32_t width=m_HeightBoundGrid>>localLevel;
        const auto& range=m_HeightBounds[localLevel][size_t(patch.gridZ>>level)*width+(patch.gridX>>level)];
        constexpr float normalization=1.0f/65535.0f;
        return glm::vec2(range.minimum,range.maximum)*(normalization*m_MaxHeight)+m_HeightOffset;
    }

    void VansTerrain::Update(uint32_t frameSlot, const glm::vec3& cameraPosition, const glm::mat4& viewProjection,
        glm::uvec2 viewport)
    {
        auto& frame = m_FrameResources.at(frameSlot);
        m_Rvt.BeginFrame(frameSlot);
        UpdateFrameParameters(frame);
        m_LodSelector.Select(cameraPosition, m_EnableTessellation,
            m_TessellationDistance, m_SelectedPatches);

#ifndef NDEBUG
        std::string validationError;
        if (!m_LodSelector.ValidateSelection(m_SelectedPatches, &validationError))
            throw std::runtime_error("Terrain CDLOD selection failed validation: " + validationError);
#endif

        m_FarInstanceScratch.clear();
        m_NearInstanceScratch.clear();
        m_ShadowInstanceScratch.clear();
        m_FarInstanceScratch.reserve(m_SelectedPatches.size());
        m_NearInstanceScratch.reserve(m_SelectedPatches.size());
        m_ShadowInstanceScratch.reserve(m_SelectedPatches.size());

        float heightDetailPadding = 0.0f;
        if (m_EnableHeightDetail)
            heightDetailPadding = std::abs(m_HeightDetailStrength);
        heightDetailPadding += m_InteractionHeightPadding+0.01f;
        // 给动态投影抖动留出两个像素，CDLOD 的级别和阴影仍沿用原有路径。
        glm::mat4 cullProjection=viewProjection;
        for(uint32_t column=0;column<4u;++column)
        {
            if(viewport.x>0u)cullProjection[column].x*=float(viewport.x)/(float(viewport.x)+4.0f);
            if(viewport.y>0u)cullProjection[column].y*=float(viewport.y)/(float(viewport.y)+4.0f);
        }
        const VansRenderClipFrustum frustum(cullProjection);
        const float tessellationReach=m_TessellationDistance+0.01f;

        for (const TerrainLodPatch& patch : m_SelectedPatches)
        {
            TerrainInstanceData data = BuildInstanceData(patch);
            m_ShadowInstanceScratch.push_back(data);

            const glm::vec2 origin = data.offset;
            const float size = m_LodSelector.GetPatchWorldSize(patch);
            const glm::vec2 heightBounds=PatchHeightBounds(patch);
            const glm::vec3 boundsMin(origin.x,heightBounds.x-heightDetailPadding,origin.y);
            const glm::vec3 boundsMax(origin.x+size,heightBounds.y+heightDetailPadding,origin.y+size);
            if (!frustum.IntersectsAABB(boundsMin,boundsMax))
                continue;

            // 若整个高度包围盒都在细分和位移半径外，边细分必为 1，
            // 共享边与法线梯度也退回基础网格。
            const glm::vec3 nearest=glm::max(glm::max(boundsMin-cameraPosition,cameraPosition-boundsMax),
                glm::vec3(0.0f));
            if (patch.tessellated && glm::dot(nearest,nearest)<tessellationReach*tessellationReach)
            {
                data.heightBounds = glm::vec2(boundsMin.y, boundsMax.y);
                m_NearInstanceScratch.push_back(data);
            }
            else
                m_FarInstanceScratch.push_back(data);
        }

        m_InstanceDataCPU.clear();
        m_InstanceDataCPU.reserve(
            m_FarInstanceScratch.size() + m_NearInstanceScratch.size() + m_ShadowInstanceScratch.size());
        m_InstanceDataCPU.insert(m_InstanceDataCPU.end(), m_FarInstanceScratch.begin(), m_FarInstanceScratch.end());
        m_InstanceDataCPU.insert(m_InstanceDataCPU.end(), m_NearInstanceScratch.begin(), m_NearInstanceScratch.end());
        m_InstanceDataCPU.insert(m_InstanceDataCPU.end(), m_ShadowInstanceScratch.begin(), m_ShadowInstanceScratch.end());

        EnsureInstanceBufferCapacity(frame, static_cast<uint32_t>(m_InstanceDataCPU.size()));
        if (!m_InstanceDataCPU.empty() && !frame.instances.SetBufferData(m_InstanceDataCPU.data(), 0,
                sizeof(TerrainInstanceData) * m_InstanceDataCPU.size()))
            throw std::runtime_error("Terrain frame instance upload failed.");
        frame.farCount = static_cast<uint32_t>(m_FarInstanceScratch.size());
        frame.nearCount = static_cast<uint32_t>(m_NearInstanceScratch.size());
        frame.shadowOffset = frame.farCount + frame.nearCount;
        frame.shadowCount = static_cast<uint32_t>(m_ShadowInstanceScratch.size());
        m_PreparedFrameSlot = frameSlot;
    }

    bool VansTerrain::RecordRegionUpload(
        VansVKCommandBuffer& cmd,
        std::uint32_t textureIndex,
        std::uint32_t x,
        std::uint32_t y,
        std::uint32_t width,
        std::uint32_t height,
        const std::vector<std::uint8_t>& bytes)
    {
        VansTexture* texture = textureIndex == 0u ? m_HeightMap :
            textureIndex == 1u ? m_Splatmap0 : textureIndex == 2u ? m_Splatmap1 : nullptr;
        const std::size_t bytesPerPixel = textureIndex == 0u ? 2u : 4u;
        if (!m_Device || !texture || width == 0 || height == 0 ||
            x + width > static_cast<std::uint32_t>(texture->GetWidth()) ||
            y + height > static_cast<std::uint32_t>(texture->GetHeight()) ||
            bytes.size() != static_cast<std::size_t>(width) * height * bytesPerPixel)
            return false;
        const bool recorded = m_Device->RecordDeviceImageData(
            texture->GetImage(), cmd, bytes.data(), static_cast<int>(bytes.size()),
            { static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 0 },
            { width, height, 1u }, 0, 0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
            VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT |
            VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT |
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        if (recorded && textureIndex != 0)
            m_Rvt.InvalidateWeights(x, y, width, height);
        return recorded;
    }

    void VansTerrain::RecordRvt(VansVKCommandBuffer& cmd, uint32_t frameSlot,
        const VansTerrainRvtDemand& demand)
    {
        m_Rvt.Record(cmd, frameSlot, demand);
    }

    void VansTerrain::Draw(VansVKCommandBuffer& cmd, GlobalStateData& globalState,
        std::vector<VkDescriptorSetLayout>& layouts, std::vector<VkDescriptorSet>& sets)
    {
        const auto& frame = m_FrameResources.at(m_PreparedFrameSlot);
        sets.at(1)=m_DescriptorSets.at(m_PreparedFrameSlot);
        const auto geometry = m_BasePatchMesh->GetDrawGeometry();
        auto bindGeometry = [&]()
        {
            const auto instances = frame.instances.GetNativeBuffer();
            const VkDeviceSize instanceOffset = 0;
            cmd.BindVertexBuffers(0, 1, &geometry.vertexBuffer, &geometry.vertexOffset);
            cmd.BindVertexBuffers(1, 1, &instances, &instanceOffset);
            cmd.BindIndexBuffer(geometry.indexBuffer, geometry.indexOffset, geometry.indexType);
            globalState.vertexInputAttributeDescriptions = &m_BasePatchMesh->m_VertexInputAttributeDescriptions;
            globalState.vertexInputBindingDescriptions = &m_BasePatchMesh->m_VertexInputBindingDescriptions;
        };

        if (frame.farCount > 0)
        {
            VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(), "GBuffer Terrain Base Grid");
            bindGeometry();
            cmd.EnsureGraphicsShader(*m_TerrainShader, globalState, layouts);
            cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_TerrainShader, 0, sets, {});
            cmd.BindGraphicsPipeline(*m_TerrainShader->GetGraphicsPipeline());
            cmd.DrawIndexed(geometry.indexCount, frame.farCount, geometry.firstIndex, geometry.vertexBase, 0);
        }

        if (frame.nearCount > 0)
        {
            VANS_GPU_SCOPE(cmd.GetVKCommandBuffer(), "GBuffer Terrain Tessellated");
            bindGeometry();
            globalState.vertexInputAttributeDescriptions = &m_TessVertexInputAttributeDescriptions;
            cmd.EnsureGraphicsShader(*m_TerrainTessShader, globalState, layouts);
            globalState.vertexInputAttributeDescriptions = &m_BasePatchMesh->m_VertexInputAttributeDescriptions;
            cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_TerrainTessShader, 0, sets, {});
            cmd.BindGraphicsPipeline(*m_TerrainTessShader->GetGraphicsPipeline());
            cmd.DrawIndexed(geometry.indexCount, frame.nearCount, geometry.firstIndex, geometry.vertexBase, frame.farCount);
        }
    }

    void VansTerrain::DrawShadow(VansVKCommandBuffer& cmd, GlobalStateData& globalState,
        std::vector<VkDescriptorSetLayout>& layouts, std::vector<VkDescriptorSet>& sets)
    {
        const auto& frame = m_FrameResources.at(m_PreparedFrameSlot);
        sets.at(1)=m_DescriptorSets.at(m_PreparedFrameSlot);
        if (frame.shadowCount == 0)
            return;

        const auto geometry = m_BasePatchMesh->GetDrawGeometry();
        const auto instances = frame.instances.GetNativeBuffer();
        const VkDeviceSize instanceOffset = 0;
        cmd.BindVertexBuffers(0, 1, &geometry.vertexBuffer, &geometry.vertexOffset);
        cmd.BindVertexBuffers(1, 1, &instances, &instanceOffset);
        cmd.BindIndexBuffer(geometry.indexBuffer, geometry.indexOffset, geometry.indexType);
        globalState.vertexInputAttributeDescriptions = &m_BasePatchMesh->m_VertexInputAttributeDescriptions;
        globalState.vertexInputBindingDescriptions = &m_BasePatchMesh->m_VertexInputBindingDescriptions;

        cmd.EnsureGraphicsShader(*m_TerrainShadowShader, globalState, layouts);
        cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *m_TerrainShadowShader, 0, sets, {});
        cmd.BindGraphicsPipeline(*m_TerrainShadowShader->GetGraphicsPipeline());
        if (m_TerrainShadowShader->GetPushConstantSize() > 0)
        {
            const int cascadeIndex = globalState.cascadeIndex;
            cmd.UpdatePushConstants(*m_TerrainShadowShader->GetGraphicsPipeline(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(cascadeIndex), &cascadeIndex);
        }
        cmd.DrawIndexed(geometry.indexCount, frame.shadowCount,
            geometry.firstIndex, geometry.vertexBase, frame.shadowOffset);
    }

    void VansTerrain::UpdateFrameParameters(TerrainFrameResources& frame)
    {
        TerrainTessellationParamsGPU params{};
        params.maxTessLevel = m_MaxTessellationLevel;
        params.tessDistance = m_TessellationDistance;
        params.targetEdgePixels = m_TessellationTargetPixels;
        TerrainMaterialParamsGPU detail{};
        detail.heightDetailStrength = m_EnableHeightDetail ? m_HeightDetailStrength : 0.0f;
        detail.fadeStart = m_HeightDetailFadeStart;
        detail.ambientOcclusionFloor = m_AmbientOcclusionFloor;
        if (!frame.tessellationParams.SetBufferData(&params, 0, sizeof(params)) ||
            !frame.materialParams.SetBufferData(&detail, 0, sizeof(detail)))
            throw std::runtime_error("Terrain frame parameter upload failed.");
    }

    void VansTerrain::SetTessellationEnabled(bool value)
    {
        m_EnableTessellation = value;
    }

    void VansTerrain::SetTessellationDistance(float value)
    {
        m_TessellationDistance = std::max(value, 1.0f);
    }

    void VansTerrain::SetMaxTessellationLevel(float value)
    {
        m_MaxTessellationLevel = std::clamp(value, 1.0f, 64.0f);
    }

    void VansTerrain::SetTessellationTargetPixels(float value)
    {
        m_TessellationTargetPixels = std::max(value, 1.0f);
    }

    void VansTerrain::SetLodBaseDistance(float value)
    {
        m_LodBaseDistance = std::max(value, 1.0f);
        ConfigureLodSelector();
    }

    void VansTerrain::SetLodRangeRatio(float value)
    {
        m_LodRangeRatio = std::max(value, 2.0f);
        ConfigureLodSelector();
    }

    void VansTerrain::SetMorphStartRatio(float value)
    {
        m_MorphStartRatio = std::clamp(value, 0.05f, 0.95f);
        ConfigureLodSelector();
    }

    void VansTerrain::SetAmbientOcclusionFloor(float value)
    {
        m_AmbientOcclusionFloor = std::clamp(value, 0.0f, 1.0f);
    }

    void VansTerrain::SetHeightDetailEnabled(bool value)
    {
        m_EnableHeightDetail = value;
    }

    void VansTerrain::SetHeightDetailStrength(float value)
    {
        m_HeightDetailStrength = std::max(value, 0.0f);
    }

    void VansTerrain::SetHeightDetailFadeStart(float value)
    {
        m_HeightDetailFadeStart = std::clamp(value, 0.0f, 0.95f);
    }

    void VansTerrain::SetWetSurfaceResponse(
        float albedoScale,
        float roughness)
    {
        m_WetSurface.albedoScale=std::clamp(albedoScale,0.0f,1.0f);
        m_WetSurface.roughness=std::clamp(roughness,0.0f,1.0f);
    }

    void VansTerrain::SetPuddleResponse(const Vans::VansTerrainPuddleSettings& puddle)
    {
        m_Puddle=puddle;
    }
}

void VansGraphics::VansTerrain::DrawWorldShadow(VansVKCommandBuffer& cmd,GlobalStateData state,VansGraphicsShader& shader,
    const glm::mat4& viewProjection,const glm::mat4& tileViewProjection,
    std::vector<VkDescriptorSetLayout> layouts,std::vector<VkDescriptorSet> sets)
{
    if (!RecordWorldGrid(cmd, state, shader, viewProjection, tileViewProjection, std::move(layouts), std::move(sets)))
        throw std::runtime_error("Terrain world shadow grid unavailable");
}

bool VansGraphics::VansTerrain::RecordWorldGrid(VansVKCommandBuffer& cmd, GlobalStateData state,
    VansGraphicsShader& shader, const glm::mat4& viewProjection, const glm::mat4& cullViewProjection,
    std::vector<VkDescriptorSetLayout> layouts, std::vector<VkDescriptorSet> sets)
{
    if (!m_DescriptorSetLayout || m_PreparedFrameSlot >= m_DescriptorSets.size() ||
        !m_DescriptorSets[m_PreparedFrameSlot]) return false;
    layouts.at(1) = m_DescriptorSetLayout;
    sets.at(1) = m_DescriptorSets[m_PreparedFrameSlot];
    std::vector<VkVertexInputBindingDescription> bindings;
    std::vector<VkVertexInputAttributeDescription> attributes;
    state.vertexInputBindingDescriptions = &bindings;
    state.vertexInputAttributeDescriptions = &attributes;
    auto* pipeline = cmd.EnsureGraphicsShader(shader, state, layouts);
    if (!pipeline) return false;
    cmd.BindGraphicsPipeline(*pipeline);
    cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, shader, 0, sets, {});
    struct alignas(16) WorldGridConstants { glm::mat4 viewProjection; glm::vec4 terrain; };
    static_assert(sizeof(WorldGridConstants) == 80);
    const WorldGridConstants constants{viewProjection, {m_TerrainSize, m_MaxHeight, m_HeightOffset, 0}};
    cmd.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        0, sizeof(constants), &constants);
    constexpr uint32_t patches = TERRAIN_WORLD_GRID_PATCH_AXIS;
    constexpr uint32_t cells = TERRAIN_WORLD_GRID_CELL_AXIS;
    const float size = m_TerrainSize / float(patches);
    for (uint32_t patch = 0; patch < patches * patches; ++patch)
    {
        const glm::vec3 lo((patch % patches) * size - m_TerrainSize * 0.5f, m_HeightOffset,
            (patch / patches) * size - m_TerrainSize * 0.5f);
        const auto hi = lo + glm::vec3(size, m_MaxHeight, size);
        if (RenderAABBIntersectsClipFrustum(lo, hi, cullViewProjection))
            cmd.Draw(cells * cells * 6u, 1, 0, patch);
    }
    return true;
}
