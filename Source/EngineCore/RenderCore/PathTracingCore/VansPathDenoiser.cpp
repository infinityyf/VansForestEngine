#include "VansPathDenoiser.h"
#include "../VansCameraFrameData.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansPipelineCacheService.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../VansWindowsModulePath.h"
#include <delayimp.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace VansGraphics
{
namespace
{
using R = nrd::ResourceType;
using F = nrd::Format;
constexpr nrd::DenoiserDesc relax{1,nrd::Denoiser::RELAX_DIFFUSE_SPECULAR};
constexpr R signals[] = {R::IN_DIFF_RADIANCE_HITDIST, R::IN_SPEC_RADIANCE_HITDIST, R::IN_NORMAL_ROUGHNESS,
    R::IN_VIEWZ, R::IN_MV, R::OUT_DIFF_RADIANCE_HITDIST, R::OUT_SPEC_RADIANCE_HITDIST};
static_assert(std::size(signals)+1==PTDenoiser::Signals);
struct ImageFormat { VkFormat format; unsigned bytes; };
ImageFormat Format(F type)
{
    switch (type)
    {
    case F::R8_UNORM: return {VK_FORMAT_R8_UNORM,1};
    case F::R16_SFLOAT: return {VK_FORMAT_R16_SFLOAT,2};
    case F::R32_SFLOAT: return {VK_FORMAT_R32_SFLOAT,4};
    case F::RG16_SFLOAT: return {VK_FORMAT_R16G16_SFLOAT,4};
    case F::RGBA8_UNORM: return {VK_FORMAT_R8G8B8A8_UNORM,4};
    case F::RGBA16_SFLOAT: return {VK_FORMAT_R16G16B16A16_SFLOAT,8};
    case F::R10_G10_B10_A2_UNORM: return {VK_FORMAT_A2B10G10R10_UNORM_PACK32,4};
    default: throw std::runtime_error("Unsupported RELAX pool format");
    }
}
void Check(bool success, const char* operation)
{
    if (!success) throw std::runtime_error(operation);
}
unsigned Divide(unsigned n, unsigned factor) { return (n+factor-1)/factor; }
}

PTDenoiser::~PTDenoiser()
{
    if (!device) return;
    for (auto pipeline : pipelines) vkDestroyPipeline(device,pipeline,nullptr);
    vkDestroyPipelineLayout(device,pipelineLayout,nullptr);
    vkDestroyDescriptorPool(device,pool,nullptr);
    for (auto layout : layouts) vkDestroyDescriptorSetLayout(device,layout,nullptr);
    for (auto sampler : samplers) vkDestroySampler(device,sampler,nullptr);
    uniforms.DestroyVulkanBuffer(device);
    if (instance) nrd::DestroyInstance(*instance);
}

std::uint64_t PTDenoiser::Prepare(VansVKDevice& owner, VkExtent2D size, unsigned slots)
{
    device = owner.GetLogicDevice();
    extent = size;
    Check(size.width<=UINT16_MAX && size.height<=UINT16_MAX &&
        owner.GetDeviceFeatures().shaderStorageImageWriteWithoutFormat,"RELAX requires untyped storage image writes");
    static const bool loaded = [] {
        const auto folder = Vans::VansCurrentModuleDirectory();
        if (folder.empty()) return false;
        const auto path = Vans::VansWindowsModulePath((folder / L"NRD.dll").native());
        HMODULE sdk = LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!sdk) return false;
        const bool bound = SUCCEEDED(__HrLoadAllImportsForDll("NRD.dll"));
        FreeLibrary(sdk);
        return bound;
    }();
    Check(loaded,"NRD.dll unavailable. Disable RELAX or install the matching Vulkan runtime");
    const auto* lib = nrd::GetLibraryDesc();
    Check(lib->versionMajor==NRD_VERSION_MAJOR && lib->versionMinor==NRD_VERSION_MINOR && lib->versionBuild==NRD_VERSION_BUILD &&
        lib->normalEncoding==nrd::NormalEncoding::R10_G10_B10_A2_UNORM && lib->roughnessEncoding==nrd::RoughnessEncoding::LINEAR,
        "NRD runtime and shader interface differ");
    Check(nrd::CreateInstance({{},&relax,1},instance)==nrd::Result::SUCCESS,"Cannot create NRD RELAX");
    nrd::RelaxSettings settings{};
    settings.atrousIterationNum = 3;
    Check(nrd::SetDenoiserSettings(*instance,relax.identifier,&settings)==nrd::Result::SUCCESS,"Cannot configure NRD RELAX");
    desc = nrd::GetInstanceDesc(*instance);
    Check(desc->resourcesSpaceIndex==0 && desc->constantBufferAndSamplersSpaceIndex==1 && desc->samplersNum==2,
        "Unsupported NRD descriptor spaces");
    const auto alignment = unsigned(owner.GetDeviceProperties().limits.minUniformBufferOffsetAlignment);
    stride = Divide(desc->constantBufferMaxDataSize,alignment)*alignment;
    capacity = desc->descriptorPoolDesc.setsMaxNum;
    resources.resize(slots*capacity);
    constants.resize(slots);
    specifications = {{F::RGBA16_SFLOAT,1},{F::RGBA16_SFLOAT,1},{F::R10_G10_B10_A2_UNORM,1},
        {F::R32_SFLOAT,1},{F::RG16_SFLOAT,1},{F::RGBA16_SFLOAT,1},{F::RGBA16_SFLOAT,1},{F::RGBA16_SFLOAT,1}};
    specifications.insert(specifications.end(),desc->permanentPool,desc->permanentPool+desc->permanentPoolSize);
    specifications.insert(specifications.end(),desc->transientPool,desc->transientPool+desc->transientPoolSize);
    std::uint64_t bytes = stride*resources.size();
    for (auto spec : specifications)
        bytes += std::uint64_t(Divide(size.width,spec.downsampleFactor))*Divide(size.height,spec.downsampleFactor)*Format(spec.format).bytes;
    return bytes;
}

void PTDenoiser::Allocate(VansVKDevice& owner)
{
    for (auto spec : specifications)
        Check(textures.emplace_back().InitTextureWithoutData(owner.GetMaintenanceGraphicsCommandBuffer(),
            Divide(extent.width,spec.downsampleFactor), Divide(extent.height,spec.downsampleFactor),1,Format(spec.format).format,
            VK_IMAGE_VIEW_TYPE_2D,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE),"RELAX image allocation failed");
    Check(uniforms.CreatVulkanBuffer(device,stride*resources.size(),VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && uniforms.PersistentMap(),
        "RELAX constant buffer allocation failed");
    pipelines.resize(desc->pipelinesNum);
    const auto& offsets = nrd::GetLibraryDesc()->spirvBindingOffsets;
    const auto& sizes = desc->descriptorPoolDesc;
    const auto layout = [&](unsigned space, const std::vector<VkDescriptorSetLayoutBinding>& bindings) {
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = unsigned(bindings.size()); info.pBindings = bindings.data();
        Check(vkCreateDescriptorSetLayout(device,&info,nullptr,&layouts[space])==VK_SUCCESS,"RELAX descriptor layout failed");
    };
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (unsigned i=0;i<sizes.perSetTexturesMaxNum;++i)
        bindings.push_back({offsets.textureOffset+i,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT});
    for (unsigned i=0;i<sizes.perSetStorageTexturesMaxNum;++i)
        bindings.push_back({offsets.storageTextureAndBufferOffset+i,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT});
    layout(0,bindings);
    bindings.clear();
    for (unsigned i=0;i<2;++i)
    {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.minFilter = info.magFilter = desc->samplers[i]==nrd::Sampler::NEAREST_CLAMP ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        Check(vkCreateSampler(device,&info,nullptr,&samplers[i])==VK_SUCCESS,"RELAX sampler creation failed");
        bindings.push_back({offsets.samplerOffset+i,VK_DESCRIPTOR_TYPE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,&samplers[i]});
    }
    bindings.push_back({offsets.constantBufferOffset,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1,VK_SHADER_STAGE_COMPUTE_BIT});
    layout(1,bindings);
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 2; info.pSetLayouts = layouts;
    Check(vkCreatePipelineLayout(device,&info,nullptr,&pipelineLayout)==VK_SUCCESS,"RELAX pipeline layout failed");
    const unsigned count = unsigned(resources.size()), slots = unsigned(constants.size());
    VkDescriptorPoolSize budget[] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,count*sizes.perSetTexturesMaxNum},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,count*sizes.perSetStorageTexturesMaxNum},
        {VK_DESCRIPTOR_TYPE_SAMPLER,slots*2},{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,slots}};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.maxSets = count+slots; create.poolSizeCount = 4; create.pPoolSizes = budget;
    Check(vkCreateDescriptorPool(device,&create,nullptr,&pool)==VK_SUCCESS,"RELAX descriptor pool failed");
    const auto allocate = [&](unsigned space, std::vector<VkDescriptorSet>& sets) {
        std::vector<VkDescriptorSetLayout> list(sets.size(),layouts[space]);
        const VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,nullptr,pool,unsigned(list.size()),list.data()};
        Check(vkAllocateDescriptorSets(device,&alloc,sets.data())==VK_SUCCESS,"RELAX descriptor allocation failed");
    };
    allocate(0,resources); allocate(1,constants);
    for (unsigned slot=0;slot<slots;++slot)
    {
        VkDescriptorBufferInfo data{uniforms.GetNativeBuffer(),slot*capacity*stride,desc->constantBufferMaxDataSize};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,constants[slot],offsets.constantBufferOffset,
            0,1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,nullptr,&data};
        vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    }
}

VkPipeline PTDenoiser::Pipeline(unsigned index)
{
    auto& result = pipelines[index];
    if (result) return result;
    const auto& code = desc->pipelines[index].computeShaderSPIRV;
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = code.size; info.pCode = static_cast<const std::uint32_t*>(code.bytecode);
    VkShaderModule module{};
    Check(code.size && vkCreateShaderModule(device,&info,nullptr,&module)==VK_SUCCESS,"RELAX SPIR-V module failed");
    VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    compute.layout = pipelineLayout;
    compute.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_COMPUTE_BIT,module,desc->shaderEntryPoint};
    auto cache = VansPipelineCacheService::AcquireForDevice(device);
    auto status = vkCreateComputePipelines(device,cache.GetHandle(),1,&compute,nullptr,&result);
    vkDestroyShaderModule(device,module,nullptr);
    Check(status==VK_SUCCESS,"RELAX pipeline failed");
    return result;
}

void PTDenoiser::Record(VansVKCommandBuffer& command, unsigned slot, const VansCameraDataGPU& camera, bool reset)
{
    auto& s = settings;
    const auto jitter = -ExtractTemporalJitterUV(camera.viewProjectionMatrix,camera.unjitteredViewProjectionMatrix) *
        glm::vec2(extent.width,extent.height);
    s.cameraJitter[0] = jitter.x;
    s.cameraJitter[1] = jitter.y;
    const glm::mat4 projection = camera.unjitteredViewProjectionMatrix*camera.inverseViewMatrix;
    std::memcpy(s.viewToClipMatrix,&projection,sizeof(projection));
    std::memcpy(s.worldToViewMatrix,&camera.viewMatrix,sizeof(camera.viewMatrix));
    s.resourceSize[0] = s.resourceSizePrev[0] = s.rectSize[0] = s.rectSizePrev[0] = uint16_t(extent.width);
    s.resourceSize[1] = s.resourceSizePrev[1] = s.rectSize[1] = s.rectSizePrev[1] = uint16_t(extent.height);
    s.accumulationMode = reset || !valid ? nrd::AccumulationMode::CLEAR_AND_RESTART : nrd::AccumulationMode::CONTINUE;
    if (reset || !valid)
    {
        std::memcpy(s.cameraJitterPrev,s.cameraJitter,sizeof(s.cameraJitter));
        std::memcpy(s.viewToClipMatrixPrev,s.viewToClipMatrix,sizeof(s.viewToClipMatrix));
        std::memcpy(s.worldToViewMatrixPrev,s.worldToViewMatrix,sizeof(s.worldToViewMatrix));
    }
    const nrd::DispatchDesc* passes{};
    unsigned count = 0;
    Check(nrd::SetCommonSettings(*instance,s)==nrd::Result::SUCCESS &&
        nrd::GetComputeDispatches(*instance,&relax.identifier,1,passes,count)==nrd::Result::SUCCESS &&
        count && count<=capacity,"Invalid RELAX dispatch list");

    const auto& offsets = nrd::GetLibraryDesc()->spirvBindingOffsets;
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    const auto cmd = command.GetVKCommandBuffer();
    command.InvalidateExternalBindings();
    for (unsigned i=0;i<count;++i)
    {
        const auto& pass = passes[i];
        const auto set = resources[slot*capacity+i];
        VkDescriptorImageInfo images[32];
        VkWriteDescriptorSet writes[32];
        Check(pass.resourcesNum<=std::size(writes),"Too many RELAX resources");
        unsigned srv = offsets.textureOffset, uav = offsets.storageTextureAndBufferOffset;
        for (unsigned j=0;j<pass.resourcesNum;++j)
        {
            const auto& r = pass.resources[j];
            unsigned index = Signals+r.indexInPool;
            if (r.type==R::TRANSIENT_POOL) index += desc->permanentPoolSize;
            else if (r.type!=R::PERMANENT_POOL)
            {
                index = unsigned(std::find(std::begin(signals),std::end(signals),r.type)-signals);
                Check(index<std::size(signals),"Unknown RELAX input or output");
            }
            const bool input = r.descriptorType==nrd::DescriptorType::TEXTURE;
            images[j] = {VK_NULL_HANDLE,textures.at(index).GetImage().GetImageView(),VK_IMAGE_LAYOUT_GENERAL};
            writes[j] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,input ? srv++ : uav++,0,1,
                input ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,&images[j]};
        }
        vkUpdateDescriptorSets(device,pass.resourcesNum,writes,0,nullptr);
        unsigned offset = i*stride;
        if (pass.constantBufferDataSize)
            std::memcpy(static_cast<char*>(uniforms.GetMappedPtr())+slot*capacity*stride+offset,
                pass.constantBufferData,pass.constantBufferDataSize);
        const VkDescriptorSet sets[]{set,constants[slot]};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&ready,0,nullptr,0,nullptr);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,Pipeline(pass.pipelineIndex));
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelineLayout,0,2,sets,1,&offset);
        vkCmdDispatch(cmd,pass.gridWidth,pass.gridHeight,1);
    }
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&ready,0,nullptr,0,nullptr);
}

void PTDenoiser::Resolve(bool submitted)
{
    valid = submitted;
    if (!valid) return;
    ++settings.frameIndex;
    std::memcpy(settings.cameraJitterPrev,settings.cameraJitter,sizeof(settings.cameraJitter));
    std::memcpy(settings.viewToClipMatrixPrev,settings.viewToClipMatrix,sizeof(settings.viewToClipMatrix));
    std::memcpy(settings.worldToViewMatrixPrev,settings.worldToViewMatrix,sizeof(settings.worldToViewMatrix));
}
}
