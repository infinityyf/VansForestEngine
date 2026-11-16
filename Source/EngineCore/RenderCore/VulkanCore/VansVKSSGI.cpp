#include "VansVKSSGI.h"
#include "../GICore/VansGIMemoryPublication.h"
#include "VansVKDevice.h"
#include "VansVKDescriptorManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansVKSampler.h"
#include "../VansRuntimeRenderTextureManager.h"
#include "../VansShaderManager.h"
#include <cstring>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include "../../Util/VansLog.h"
#include "../../../../EngineAssets/Shaders/SSGI/SSGIReconstructSplitPolicy.h"
#include <stdexcept>

namespace
{
    using namespace VansGraphics;
    constexpr uint32_t FilteredCoverageWordCount=16u;
    bool DiagnosticFlag(const char* name, bool defaultValue=false)
    {
        const char* value=std::getenv(name);
        if(!value || !value[0])return defaultValue;
        if(std::strcmp(value,"0")==0)return false;
        if(std::strcmp(value,"1")==0)return true;
        throw std::invalid_argument(std::string("Invalid diagnostic environment flag: ")+name);
    }
    const std::string& FilteredCoveragePath()
    {
        static const std::string path=[]()
        {
            const char* value=std::getenv("FORESTENGINE_SSGI_COVERAGE_CSV");
            return value?std::string(value):std::string();
        }();
        return path;
    }
    void WriteFilteredCoverage(uint64_t serial,const uint32_t* counts)
    {
        // 进程级文件跨场景切换保留，直接接收每个已退役帧槽的数据。
        static std::ofstream output=[]()
        {
            std::ofstream file(std::filesystem::u8path(FilteredCoveragePath()),std::ios::binary|std::ios::trunc);
            file.precision(std::numeric_limits<float>::max_digits10);
            file << "renderSerial,validPixels,unsupportedPixels,maxUnsupportedTile16,nonfinitePixels,fp16SaturatedPixels,"
                "cameraX,cameraY,cameraZ,forwardX,forwardY,forwardZ\n";
            if(!file)throw std::runtime_error("Failed to open filtered SSGI coverage capture");
            return file;
        }();
        float pose[8]{};
        std::memcpy(pose,counts+8u,sizeof(pose));
        output << serial << ',' << counts[0] << ',' << counts[1] << ',' << counts[2] << ',' << counts[3] << ',' << counts[4]
            << ',' << pose[0] << ',' << pose[1] << ',' << pose[2]
            << ',' << pose[4] << ',' << pose[5] << ',' << pose[6] << '\n';
        if(!output)throw std::runtime_error("Failed to write filtered SSGI coverage capture");
    }
    struct TextureDescription
    {
        const char* name;
        VkFormat format;
        uint32_t divisor;
    };
    // 创建和释放共用一份清单；顺序与原创建路径一致。
    constexpr TextureDescription kTextures[] =
    {
        {VansVKSSGI::TextureResult, VK_FORMAT_R16G16B16A16_SFLOAT, 2u},
        {VansVKSSGI::TextureProbeCacheRadiance, VK_FORMAT_R16G16B16A16_SFLOAT, VansSSGIParameters::ProbeCacheTileSize},
        {VansVKSSGI::TextureProbeCacheSurface, VK_FORMAT_R16G16B16A16_SFLOAT, VansSSGIParameters::ProbeCacheTileSize},
        {VansVKSSGI::TextureFilterResult, VK_FORMAT_R16G16B16A16_SFLOAT, 1u},
        {VansVKSSGI::TextureTemporalA, VK_FORMAT_R16G16B16A16_SFLOAT, 1u},
        {VansVKSSGI::TextureTemporalB, VK_FORMAT_R16G16B16A16_SFLOAT, 1u},
        {VansVKSSGI::TextureMomentsA, VK_FORMAT_R16G16_SFLOAT, 1u},
        {VansVKSSGI::TextureMomentsB, VK_FORMAT_R16G16_SFLOAT, 1u},
        {VansVKSSGI::TextureSurfaceHistoryA, VK_FORMAT_R32G32B32A32_SFLOAT, 1u},
        {VansVKSSGI::TextureSurfaceHistoryB, VK_FORMAT_R32G32B32A32_SFLOAT, 1u},
        {VansVKSSGI::TextureAtrousA, VK_FORMAT_R16G16B16A16_SFLOAT, 1u},
    };
    constexpr const char* kDirectionalTextures[]={VansVKSSGI::TextureDirectionalRadianceB,
        VansVKSSGI::TextureDirectionalIdentityA,VansVKSSGI::TextureDirectionalIdentityB,
        VansVKSSGI::TexturePartitionRadiance,VansVKSSGI::TexturePartitionLeaves};
}

glm::uvec2 VansGraphics::VansVKSSGI::SplitReconstructGroups(uint32_t width,uint32_t height)
{
    if(!width || !height)throw std::invalid_argument("Split SSGI requires nonzero extent");
    const glm::uvec2 groups{uint32_t((uint64_t(width)+SSGI_SPLIT_RECONSTRUCT_PIXEL_SHIFT_X+SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_X-1u)/SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_X),
        uint32_t((uint64_t(height)+SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_Y-1u)/SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_Y)};
    if(uint64_t(groups.x)*groups.y>UINT32_MAX)throw std::overflow_error("Split SSGI uint mask index overflow");
    return groups;
}
VkDeviceSize VansGraphics::VansVKSSGI::SplitReconstructMaskBytes(uint32_t width,uint32_t height)
{
    const auto groups=SplitReconstructGroups(width,height);
    const uint64_t count=uint64_t(groups.x)*groups.y;
    if(count>std::numeric_limits<VkDeviceSize>::max()/SSGI_SPLIT_RECONSTRUCT_MASK_BYTES)
        throw std::overflow_error("Split SSGI mask address overflow");
    return count*SSGI_SPLIT_RECONSTRUCT_MASK_BYTES;
}

void VansGraphics::VansVKSSGI::Initialize(VansVKDevice& device, VansVKCommandBuffer& command,
    VansRuntimeRenderTextureManager& textures, const VansGISettings& gi, uint32_t width, uint32_t height,bool publishMemory)
{
    m_MemoryPublication = device.GetGIMemoryPublication();
    m_ComparisonTotals={};m_ComparisonTotals.resourceCommitGeneration=1u;
    m_ComparisonExtent={width,height};m_ComparisonConsumedSerial.fill(0u);m_ComparisonHasConsumed.fill(false);
    directional=gi.mode==VansGIMode::FixedWorldDDGI;
    if(directional && !FilteredCoveragePath().empty())
    {
        filteredCoverageShader=VansShaderManager::Get().FindComputeShader("SSGIFilteredCoverage");
        if(!filteredCoverageShader)throw std::runtime_error("Filtered SSGI coverage shader is unavailable");
        if(uint64_t(width)*height>UINT32_MAX)
            throw std::overflow_error("Filtered SSGI coverage pixel count exceeds uint ABI");
    }
    partitioned=directional&&!gi.fullAngularScreenReference;
    splitReconstruction=partitioned&&DiagnosticFlag("FORESTENGINE_SSGI_SPLIT_RECONSTRUCT");
    splitValidationEnabled=DiagnosticFlag("FORESTENGINE_SSGI_SPLIT_VALIDATE");
    if(splitValidationEnabled && !splitReconstruction)
        throw std::invalid_argument("Split SSGI validation requires partitioned split reconstruction");
    if(splitValidationEnabled && uint64_t(width)*height>UINT32_MAX)
        throw std::overflow_error("Split SSGI comparison pixel count exceeds uint ABI");
    if(splitReconstruction)
    {
        splitReconstructGroups=SplitReconstructGroups(width,height);
        splitReconstructMaskBytes=SplitReconstructMaskBytes(width,height);
        const auto& limits=device.GetDeviceProperties().limits;
        if(splitReconstructMaskBytes>limits.maxStorageBufferRange ||
            splitReconstructGroups.x>limits.maxComputeWorkGroupCount[0] || splitReconstructGroups.y>limits.maxComputeWorkGroupCount[1])
            throw std::runtime_error("Split SSGI mask/dispatch exceeds device limits");
    }
    auto& ssgi = *this;
    VkDevice logicalDevice = device.GetLogicDevice();
    const uint64_t demandPixels=uint64_t(width)*height;
    const uint64_t storageRange=device.GetDeviceProperties().limits.maxStorageBufferRange;
    const bool demandFits=storageRange>=WorldDemandHeaderBytes &&
        demandPixels<=(storageRange-WorldDemandHeaderBytes)/sizeof(uint32_t) && demandPixels<=UINT32_MAX;
    if(partitioned && !splitReconstruction && demandFits &&
        DiagnosticFlag("FORESTENGINE_GI_COMPACT_DEMAND",true))
    {
        const VkDeviceSize bytes=WorldDemandHeaderBytes+demandPixels*sizeof(uint32_t);
        for(auto& buffer:worldDemandLists)
            if(!buffer.CreatVulkanBuffer(logicalDevice,bytes,VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|
                    VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                throw std::runtime_error("Failed to allocate compact world demand list");
    }
    for (const auto& description : kTextures)
    {
        const bool cache=description.name==TextureProbeCacheRadiance || description.name==TextureProbeCacheSurface;
        const uint32_t divisor=directional && cache?DirectionalTileSize:
            (directional && description.name==TextureResult?1u:description.divisor);
        const uint32_t textureWidth = (width + divisor - 1u) / divisor;
        const uint32_t textureHeight = (height + divisor - 1u) / divisor;
        const bool angular=directional && description.name==TextureProbeCacheRadiance;
        const bool guide=angular && partitioned;
        const uint32_t layers=guide?GuideRootCount:angular?DirectionalCount:1u;
        auto* texture = new VansTexture();
        if(!texture->InitTextureWithoutData(command, textureWidth, textureHeight, layers,
            guide?VK_FORMAT_R32_SFLOAT:description.format, angular?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D, false, true,
            description.divisor > 1u ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT))
        { delete texture; throw std::runtime_error("Failed to allocate SSGI texture"); }
        textures.Add(description.name, texture);
    }
    if(directional)
    {
        if(!VansVKSampler::CreateSampler(logicalDevice,directionalIdentitySampler,VK_FILTER_NEAREST,VK_FILTER_NEAREST,
            VK_SAMPLER_MIPMAP_MODE_NEAREST))throw std::runtime_error("Failed to allocate directional SSGI identity sampler");
        for(uint32_t i=0;i<3u;++i)
        {
            auto* texture=new VansTexture();
            const bool angular=i==0u;
            const uint32_t layers=angular?(partitioned?GuideRootCount:DirectionalCount):1u;
            const VkFormat format=angular?(partitioned?VK_FORMAT_R32_SFLOAT:VK_FORMAT_R16G16B16A16_SFLOAT):VK_FORMAT_R32_UINT;
            if(!texture->InitTextureWithoutData(command,(width+DirectionalTileSize-1u)/DirectionalTileSize,
                (height+DirectionalTileSize-1u)/DirectionalTileSize,layers,format,
                angular?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
            {delete texture;throw std::runtime_error("Failed to allocate directional SSGI history");}
            textures.Add(kDirectionalTextures[i],texture);
        }
        std::array<uint32_t,DirectionalStatisticsWordCount+FilteredCoverageWordCount> zero{};
        const size_t statsBytes=(DirectionalStatisticsWordCount+(filteredCoverageShader?FilteredCoverageWordCount:0u))*sizeof(uint32_t);
        if(partitioned)for(uint32_t i=0;i<2;++i)
        {
            auto* texture=new VansTexture();
            if(!texture->InitTextureWithoutData(command,(width+DirectionalTileSize-1u)/DirectionalTileSize,
                (height+DirectionalTileSize-1u)/DirectionalTileSize,32u,
                i==0?VK_FORMAT_R16G16B16A16_SFLOAT:VK_FORMAT_R32_UINT,VK_IMAGE_VIEW_TYPE_2D_ARRAY,
                false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
            {delete texture;throw std::runtime_error("Failed to allocate SSGI partition");}
            textures.Add(i==0?TexturePartitionRadiance:TexturePartitionLeaves,texture);
        }
        for(auto& buffer:directionalStats)
            if(!buffer.CreatVulkanBuffer(logicalDevice,statsBytes,VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
                !buffer.PersistentMap() || !buffer.SetBufferData(zero.data(),0,statsBytes))
                throw std::runtime_error("Failed to allocate directional SSGI counters");
    }
    if(splitReconstruction)
        for(auto& buffer:splitFallbackMasks)
            if(!buffer.CreatVulkanBuffer(logicalDevice,splitReconstructMaskBytes,VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                throw std::runtime_error("Failed to allocate split SSGI group masks");
    if(splitValidationEnabled)
    {
        auto* reference=new VansTexture();
        if(!reference->InitTextureWithoutData(command,width,height,1u,VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_IMAGE_VIEW_TYPE_2D,false,true,VK_SAMPLER_ADDRESS_MODE_REPEAT))
        {delete reference;throw std::runtime_error("Failed to allocate split SSGI reference raw");}
        textures.Add(TextureSplitReferenceRaw,reference);
        for(auto& buffer:splitReferenceStats)
            if(!buffer.CreatVulkanBuffer(logicalDevice,sizeof(uint32_t)*DirectionalStatisticsWordCount,VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT) || !buffer.PersistentMap())
                throw std::runtime_error("Failed to allocate split SSGI reference counters");
        for(auto& buffer:splitComparisonStats)
            if(!buffer.CreatVulkanBuffer(logicalDevice,sizeof(uint32_t)*ComparisonWordCount,VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT) || !buffer.PersistentMap())
                throw std::runtime_error("Failed to allocate split SSGI comparison counters");
    }
    history.Reset();
    ssgi.shader = VansGraphics::VansShaderManager::Get().FindComputeShader(splitReconstruction?"SSGIPartitionScreenReconstruct":partitioned?"SSGIPartitionReconstruct":directional?"SSGIDirectionalReconstruct":"SSGI");
    if(splitReconstruction)worldFallbackShader=VansShaderManager::Get().FindComputeShader("SSGIPartitionWorldFallbackReconstruct");
    if(splitValidationEnabled)
    {
        referenceReconstructShader=VansShaderManager::Get().FindComputeShader("SSGIPartitionReconstruct");
        reconstructCompareShader=VansShaderManager::Get().FindComputeShader("SSGIReconstructCompare");
    }
    ssgi.probeCacheShader =
        VansGraphics::VansShaderManager::Get().FindComputeShader(partitioned?"SSGIPartitionProbeCache":directional?"SSGIDirectionalProbeCache":"SSGIProbeCache");
    nearTraceShader = partitioned && device.SupportsRayQuery() &&
        device.GetDeviceProperties().limits.maxBoundDescriptorSets >= 5u
        ? VansShaderManager::Get().FindComputeShader("SSGIPartitionNearTrace") : nullptr;

    ssgi.temporalShader = VansGraphics::VansShaderManager::Get().FindComputeShader("SSGITemporal");
    ssgi.atrousShader = VansGraphics::VansShaderManager::Get().FindComputeShader("SSGIAtrous");
    if(!ssgi.shader || !ssgi.probeCacheShader || !ssgi.temporalShader || !ssgi.atrousShader ||
        (splitReconstruction&&!worldFallbackShader) || (splitValidationEnabled&&(!referenceReconstructShader || !reconstructCompareShader)))
        throw std::runtime_error("Selected SSGI shaders are unavailable");

    const VansSSGIParameters data = BuildSSGIParameters(
        gi, width, height);
    if(!ssgi.params.CreatVulkanBuffer(
        logicalDevice, sizeof(data), VK_FORMAT_R32_SFLOAT,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) || !ssgi.params.SetBufferData(&data, 0, sizeof(data)))
        throw std::runtime_error("Failed to initialize SSGI parameters");

    VansSSGIHistoryParameters temporalData{};
    temporalData.screenSize = data.screenSize;
    temporalData.frameParams = glm::vec4(0.0f);
    for (VansVKBuffer& buffer : ssgi.temporalParams)
    {
        if(!buffer.CreatVulkanBuffer(
            logicalDevice, sizeof(temporalData), VK_FORMAT_R32_SFLOAT,
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) || !buffer.SetBufferData(&temporalData, 0, sizeof(temporalData)))
            throw std::runtime_error("Failed to initialize SSGI history parameters");
    }
    for (auto& buffer : lightingInputs)
        if (!buffer.CreatVulkanBuffer(logicalDevice,sizeof(VansSSGIHistoryFrameInput),VK_FORMAT_UNDEFINED,
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            throw std::runtime_error("Failed to allocate SSGI lighting input");
    for (auto& buffer : lightingResponses)
        if (!buffer.CreatVulkanBuffer(logicalDevice,3u*sizeof(glm::vec4),VK_FORMAT_UNDEFINED,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            throw std::runtime_error("Failed to allocate SSGI lighting history");
    m_LightingHistoryShader=VansShaderManager::Get().FindComputeShader("SSGIAdvanceLighting");
    std::vector<VkDescriptorSetLayoutBinding> historyBindings{
        {0u,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
    };
    for (uint32_t binding=1u;binding<=4u;++binding)
        historyBindings.push_back({binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    if (!m_LightingHistoryShader || !VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
        historyBindings,m_LightingHistoryLayout,m_LightingHistorySets,VansCommandRecordingConfig::MaximumFramesInFlight))
        throw std::runtime_error("Failed to initialize SSGI lighting history descriptors");

    VansDescriptorSetLayoutFactory::CreateAndAllocate_SSGI(
        ssgi.layout, ssgi.sets,
        VansCommandRecordingConfig::MaximumFramesInFlight,directional,partitioned,splitReconstruction);
    if(!ssgi.layout || ssgi.sets.size()!=VansCommandRecordingConfig::MaximumFramesInFlight)
        throw std::runtime_error("Failed to allocate SSGI descriptors");
    VansDescriptorSetLayoutFactory::CreateAndAllocate_SSGIProbeCache(
        ssgi.probeCacheLayout,
        ssgi.probeCacheSets,
        2u * VansCommandRecordingConfig::MaximumFramesInFlight,directional,partitioned);
    if(!ssgi.probeCacheLayout || ssgi.probeCacheSets.size()!=2u*VansCommandRecordingConfig::MaximumFramesInFlight)
        throw std::runtime_error("Failed to allocate SSGI cache descriptors");
    VansDescriptorSetLayoutFactory::CreateAndAllocate_SSGITemporal(ssgi.temporalLayout,
        ssgi.temporalSets, 2u * VansCommandRecordingConfig::MaximumFramesInFlight);
    if(!ssgi.temporalLayout || ssgi.temporalSets.size()!=2u*VansCommandRecordingConfig::MaximumFramesInFlight)
        throw std::runtime_error("Failed to allocate SSGI temporal descriptors");
    VansDescriptorSetLayoutFactory::CreateAndAllocate_SSGIAtrous(ssgi.atrousLayout,
        ssgi.atrousSets, 2u * VansCommandRecordingConfig::MaximumFramesInFlight,filteredCoverageShader!=nullptr);
    if(!ssgi.atrousLayout || ssgi.atrousSets.size()!=2u*VansCommandRecordingConfig::MaximumFramesInFlight)
        throw std::runtime_error("Failed to allocate SSGI filter descriptors");
    if(splitReconstruction)
    {
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        for(uint32_t slot=0;slot<sets.size();++slot)
            descriptors->WriteBufferDescriptor(sets[slot],SSGI_SPLIT_RECONSTRUCT_MASK_BINDING,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{splitFallbackMasks[slot].GetNativeBuffer(),0,splitReconstructMaskBytes}});
        descriptors->CommitDescriptorUpdates();
        if(splitValidationEnabled && !descriptors->AllocateDescriptorSet(
            std::vector<VkDescriptorSetLayout>(VansCommandRecordingConfig::MaximumFramesInFlight,layout),splitReferenceSets))
            throw std::runtime_error("Failed to allocate independent split SSGI reference descriptors");
    }
    if(splitValidationEnabled)
    {
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {1u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {2u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {3u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {4u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
        if(!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,reconstructCompareLayout,reconstructCompareSets,
            VansCommandRecordingConfig::MaximumFramesInFlight))throw std::runtime_error("Failed to allocate split SSGI comparison descriptors");
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        auto& actual=textures.Get(TextureResult)->GetImage();
        auto& reference=textures.Get(TextureSplitReferenceRaw)->GetImage();
        descriptors->BeginDescriptorUpdate();
        for(uint32_t slot=0;slot<reconstructCompareSets.size();++slot)
        {
            const auto set=reconstructCompareSets[slot];
            descriptors->WriteImageDescriptor(set,0u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{actual.GetSampler(),actual.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            descriptors->WriteImageDescriptor(set,1u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{reference.GetSampler(),reference.GetImageView(),VK_IMAGE_LAYOUT_GENERAL}});
            const VansVKBuffer* buffers[]={&splitComparisonStats[slot],&directionalStats[slot],&splitReferenceStats[slot]};
            for(uint32_t binding=2u;binding<5u;++binding)
                descriptors->WriteBufferDescriptor(set,binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    {{buffers[binding-2u]->GetNativeBuffer(),0,buffers[binding-2u]->GetBufferSize()}});
        }
        descriptors->CommitDescriptorUpdates();
    }
    VANS_LOG("[SSGI] Reconstruction policy="<<(splitReconstruction?"split-screen-world":partitioned?"direct31":directional?"direct64":"legacy")
        <<" validation="<<splitValidationEnabled<<" groups="<<splitReconstructGroups.x<<"x"<<splitReconstructGroups.y
        <<" maskBytesPerSlot="<<splitFallbackMasks.size());
    if(publishMemory)RefreshMemory(textures);
}

void VansGraphics::VansVKSSGI::CommitReplacement(VkDevice device,VansVKSSGI& candidate,
    VansRuntimeRenderTextureManager& candidateTextures,VansRuntimeRenderTextureManager& textures)
{
    const uint64_t nextGeneration=m_ComparisonTotals.resourceCommitGeneration+1u;
    if(!nextGeneration)throw std::overflow_error("SSGI resource comparison generation exhausted");
    Destroy(device,textures);std::swap(*this,candidate);
    m_ComparisonTotals.resourceCommitGeneration=nextGeneration;
    for(const auto& description:kTextures)
        textures.Add(description.name,candidateTextures.Release(description.name));
    for(const char* name:kDirectionalTextures)
        if(auto* texture=candidateTextures.Release(name))textures.Add(name,texture);
    if(auto* reference=candidateTextures.Release(TextureSplitReferenceRaw))textures.Add(TextureSplitReferenceRaw,reference);
    RefreshMemory(textures);
}

void VansGraphics::VansVKSSGI::Destroy(VkDevice device, VansRuntimeRenderTextureManager& textures)
{
    for (const auto& description : kTextures)
        textures.Remove(description.name);
    for(const char* name:kDirectionalTextures)textures.Remove(name);
    textures.Remove(TextureSplitReferenceRaw);
    for(auto& buffer:worldDemandLists)buffer.DestroyVulkanBuffer(device);
    for(auto& buffer:splitFallbackMasks)buffer.DestroyVulkanBuffer(device);
    for(auto& buffer:splitReferenceStats)buffer.DestroyVulkanBuffer(device);
    for(auto& buffer:splitComparisonStats)buffer.DestroyVulkanBuffer(device);
    for(auto& buffer:directionalStats)buffer.DestroyVulkanBuffer(device);
    VansVKSampler::DestroySampler(device,directionalIdentitySampler);
    for (auto& buffer : temporalParams)
        buffer.DestroyVulkanBuffer(device);
    for (auto& buffer : lightingInputs)
        buffer.DestroyVulkanBuffer(device);
    for (auto& buffer : lightingResponses)
        buffer.DestroyVulkanBuffer(device);
    params.DestroyVulkanBuffer(device);
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->DestroyDescriptorSet(m_LightingHistorySets);
    descriptors->ReleaseDescriptorSetLayout(m_LightingHistoryLayout);
    m_LightingHistoryShader=nullptr;
    descriptors->DestroyDescriptorSet(reconstructCompareSets);
    descriptors->ReleaseDescriptorSetLayout(reconstructCompareLayout);
    descriptors->DestroyDescriptorSet(splitReferenceSets);
    descriptors->DestroyDescriptorSet(sets);
    descriptors->ReleaseDescriptorSetLayout(layout);
    descriptors->DestroyDescriptorSet(probeCacheSets);
    descriptors->ReleaseDescriptorSetLayout(probeCacheLayout);
    descriptors->DestroyDescriptorSet(temporalSets);
    descriptors->ReleaseDescriptorSetLayout(temporalLayout);
    descriptors->DestroyDescriptorSet(atrousSets);
    descriptors->ReleaseDescriptorSetLayout(atrousLayout);
    shader = probeCacheShader = temporalShader = atrousShader = nullptr;
    nearTraceShader = nullptr;
    filteredCoverageShader=nullptr;
    worldFallbackShader=referenceReconstructShader=reconstructCompareShader=nullptr;
    m_ComparisonTotals={};m_ComparisonExtent={};m_ComparisonConsumedSerial.fill(0u);m_ComparisonHasConsumed.fill(false);
    directional=false;partitioned=false;splitReconstruction=false;splitValidationEnabled=false;
    splitReconstructGroups={};splitReconstructMaskBytes=0;
    reconstructionRecordedFrame=0;reconstructionRecordedSlot=UINT32_MAX;
    history.Reset();
    RefreshMemory(textures);
    m_MemoryPublication.reset();
}

void VansGraphics::VansVKSSGI::RefreshMemory(const VansRuntimeRenderTextureManager& textures) const
{
    if (!m_MemoryPublication) return;
    VansGIMemoryUsage usage;
    for (const auto& description : kTextures)
        if (auto* texture = textures.Get(description.name))
            usage.imageAllocationBytes += texture->GetImage().GetAllocationSize();
    for(const char* name:kDirectionalTextures)
        if(auto* texture=textures.Get(name))usage.imageAllocationBytes+=texture->GetImage().GetAllocationSize();
    if(auto* texture=textures.Get(TextureSplitReferenceRaw))usage.imageAllocationBytes+=texture->GetImage().GetAllocationSize();
    usage.bufferCapacityBytes = params.GetBufferSize();
    usage.bufferAllocationBytes = params.GetAllocationSize();
    for (const auto& buffer : temporalParams)
    {
        usage.bufferCapacityBytes += buffer.GetBufferSize();
        usage.bufferAllocationBytes += buffer.GetAllocationSize();
    }
    for (const auto& buffer : lightingInputs)
    {
        usage.bufferCapacityBytes += buffer.GetBufferSize();
        usage.bufferAllocationBytes += buffer.GetAllocationSize();
    }
    for (const auto& buffer : lightingResponses)
    {
        usage.bufferCapacityBytes += buffer.GetBufferSize();
        usage.bufferAllocationBytes += buffer.GetAllocationSize();
    }
    for(const auto& buffer:directionalStats)
    {
        usage.bufferCapacityBytes+=buffer.GetBufferSize();usage.bufferAllocationBytes+=buffer.GetAllocationSize();
    }
    for(const auto* buffers:{&splitFallbackMasks,&splitReferenceStats,&splitComparisonStats,&worldDemandLists})for(const auto& buffer:*buffers)
    {
        usage.bufferCapacityBytes+=buffer.GetBufferSize();usage.bufferAllocationBytes+=buffer.GetAllocationSize();
    }
    m_MemoryPublication->PublishConsumer(&VansGIMemorySnapshot::ssgi, usage);
}

void VansGraphics::VansVKSSGI::RecordLightingHistory(VansVKCommandBuffer& command, uint32_t slot,
    const VansSSGIHistoryFrameInput& input, const VansVKBuffer& probeLighting)
{
    const auto& source=lightingInputs.at(slot);
    const uint32_t target=history.WriteIndex();
    const VkDescriptorSet set=m_LightingHistorySets.at(slot);
    auto* descriptors=VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    const auto bind=[&](uint32_t binding,VkDescriptorType type,const VansVKBuffer& buffer)
    {
        descriptors->WriteBufferDescriptor(set,binding,type,{{buffer.GetNativeBuffer(),0,buffer.GetBufferSize()}});
    };
    bind(0u,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,source);
    bind(1u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,lightingResponses[1u-target]);
    bind(2u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,lightingResponses[target]);
    // 没有探针资源时分支不读取此 binding，仍提供合法的现有缓冲。
    bind(3u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,probeLighting.GetNativeBuffer()?probeLighting:source);
    bind(4u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,temporalParams.at(slot));
    descriptors->CommitDescriptorUpdates();

    command.UpdateBuffer(source.GetNativeBuffer(),0,sizeof(input),&input);
    VkMemoryBarrier dependency{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    dependency.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    dependency.dstAccessMask=VK_ACCESS_UNIFORM_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{dependency});
    command.EnsureComputeShader(*m_LightingHistoryShader,{m_LightingHistoryLayout});
    command.DispatchCompute(*m_LightingHistoryShader,1u,1u,1u,{set});
    dependency.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
    dependency.dstAccessMask=VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_HOST_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT,{dependency});
}

void VansGraphics::VansVKSSGI::BeginDirectionalStats(uint32_t slot,uint64_t serial)
{
    if(!directional || slot>=directionalStats.size())return;
    const std::array<uint32_t,DirectionalStatisticsWordCount+FilteredCoverageWordCount> data{{
        uint32_t(serial),uint32_t(serial>>32u),partitioned?31u:DirectionalCount,0u}};
    auto& buffer=directionalStats[slot];
    buffer.SetBufferData(data.data(),0,buffer.GetBufferSize());
    if(splitValidationEnabled)
    {
        splitReferenceStats[slot].SetBufferData(data.data(),0,DirectionalStatisticsWordCount*sizeof(uint32_t));
        const std::array<uint32_t,ComparisonWordCount> comparison{{uint32_t(serial),uint32_t(serial>>32u),m_ComparisonExtent.x,m_ComparisonExtent.y}};
        if(!splitComparisonStats[slot].SetBufferData(comparison.data(),0,sizeof(comparison)))
            throw std::runtime_error("Failed to clear split SSGI comparison statistics");
    }
}

void VansGraphics::VansVKSSGI::ReadDirectionalStats(uint32_t slot,uint64_t serial,VansSSGIFrameWork& work)
{
    RetireReconstructionComparison(slot,serial,work);
    if(!directional || slot>=directionalStats.size() || !directionalStats[slot].GetMappedPtr())return;
    auto& buffer=directionalStats[slot];buffer.InvalidateMappedRange(0,buffer.GetBufferSize());
    std::array<uint32_t,DirectionalStatisticsWordCount+FilteredCoverageWordCount> data{};
    std::memcpy(data.data(),buffer.GetMappedPtr(),buffer.GetBufferSize());
    if(data[0]!=uint32_t(serial) || data[1]!=uint32_t(serial>>32u))return;
    work.directionalAvailable=true;work.directionCount=data[2];
    work.irradianceFallbackPixels=data[3];
    work.tracedRays=data[4];work.screenHits=data[5];work.worldFallbacks=data[6];work.unknownDirections=data[7];
    work.validAnchors=data[8];work.colorHistoryRejects=data[9];work.sourceHistoryRejects=data[10];work.surfaceHistoryRejects=data[11];
    work.validPixels=data[12];work.unknownPixels=data[13];work.fallbackPixels=data[14];work.skyDirections=data[15];
    if(filteredCoverageShader && work.filteredPixels!=0u)
        WriteFilteredCoverage(serial,data.data()+DirectionalStatisticsWordCount);
}

void VansGraphics::VansVKSSGI::RetireReconstructionComparison(uint32_t slot,uint64_t serial,const VansSSGIFrameWork& work)
{
    if(!work.splitValidationEnabled)return;
    if(slot<m_ComparisonHasConsumed.size() && m_ComparisonHasConsumed[slot] && serial<=m_ComparisonConsumedSerial[slot])return;
    auto& total=m_ComparisonTotals;
    ++total.retiredFrames;
    total.firstFrameSerial=total.firstFrameSerial?std::min(total.firstFrameSerial,serial):serial;
    total.lastFrameSerial=std::max(total.lastFrameSerial,serial);
    if(slot>=splitComparisonStats.size() || !splitValidationEnabled)
    {++total.incompleteFrames;++total.identityMismatchFrames;return;}
    m_ComparisonHasConsumed[slot]=true;m_ComparisonConsumedSerial[slot]=serial;
    auto& buffer=splitComparisonStats[slot];
    std::array<uint32_t,ComparisonWordCount> values{};
    if(buffer.GetBufferSize()!=sizeof(values) || !buffer.GetMappedPtr())
    {++total.incompleteFrames;return;}
    buffer.InvalidateMappedRange(0,sizeof(values));std::memcpy(values.data(),buffer.GetMappedPtr(),sizeof(values));
    const bool identity=serial!=0u && values[0]==uint32_t(serial) && values[1]==uint32_t(serial>>32u) &&
        values[2]==m_ComparisonExtent.x && values[3]==m_ComparisonExtent.y;
    if(!identity || values[11]!=0u)++total.identityMismatchFrames;
    if(!identity){++total.incompleteFrames;return;}
    for(uint32_t i=0;i<4u;++i){total.pixelChecks[i]+=values[4u+i];total.statMismatch[i]+=values[12u+i];}
    float maximum=0.f;std::memcpy(&maximum,&values[8],sizeof(maximum));
    const bool finiteMaximum=std::isfinite(maximum) && maximum>=0.f;
    if(finiteMaximum)total.maximumRGBAbsoluteError=std::max(total.maximumRGBAbsoluteError,maximum);
    total.maximumRGBHalfUlp=std::max(total.maximumRGBHalfUlp,values[9]);
    total.maximumPositiveConfidenceHalfUlp=std::max(total.maximumPositiveConfidenceHalfUlp,values[10]);
    const uint64_t expected=uint64_t(m_ComparisonExtent.x)*m_ComparisonExtent.y;
    if(values[11]!=0u || !finiteMaximum || !expected || work.reconstructedPixels!=expected || values[4]!=expected)++total.incompleteFrames;
    else ++total.frames;
}
