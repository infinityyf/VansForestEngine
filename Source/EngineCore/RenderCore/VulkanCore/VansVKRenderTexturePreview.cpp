#include "VansVKRenderTexturePreview.h"

#include "VansVKPreviewTextureSink.h"
#include "VansVKDevice.h"
#include "VansVKDescriptorManager.h"
#include "../VansRenderSystem.h"
#include "../VansShaderManager.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <utility>

namespace VansGraphics
{
namespace
{
enum class PreviewNumericClass { Float, SignedInteger, UnsignedInteger, Unsupported };
enum class PreviewSampleClass { Single, Multisample };

struct PreviewProgramDefinition
{
    const char* id;
    const char* stageFile;
};

constexpr PreviewProgramDefinition PreviewPrograms[][2] = {
    {{"Editor/RenderTexturePreview/Float", "Float.comp"},
     {"Editor/RenderTexturePreview/FloatMS", "FloatMS.comp"}},
    {{"Editor/RenderTexturePreview/Int", "Int.comp"},
     {"Editor/RenderTexturePreview/IntMS", "IntMS.comp"}},
    {{"Editor/RenderTexturePreview/UInt", "UInt.comp"},
     {"Editor/RenderTexturePreview/UIntMS", "UIntMS.comp"}},
};

PreviewNumericClass ClassifyPreviewFormat(VkFormat format)
{
    switch(format)
    {
    case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8_SINT: case VK_FORMAT_R8G8B8A8_SINT:
    case VK_FORMAT_R16_SINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16B16_SINT: case VK_FORMAT_R16G16B16A16_SINT:
    case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32_SINT: case VK_FORMAT_R32G32B32A32_SINT:
        return PreviewNumericClass::SignedInteger;
    case VK_FORMAT_S8_UINT: case VK_FORMAT_R8_UINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8B8_UINT: case VK_FORMAT_R8G8B8A8_UINT:
    case VK_FORMAT_R16_UINT: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16B16_UINT: case VK_FORMAT_R16G16B16A16_UINT:
    case VK_FORMAT_R32_UINT: case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32B32_UINT: case VK_FORMAT_R32G32B32A32_UINT:
    case VK_FORMAT_A2B10G10R10_UINT_PACK32: case VK_FORMAT_A2R10G10B10_UINT_PACK32:
        return PreviewNumericClass::UnsignedInteger;
    case VK_FORMAT_R64_SINT: case VK_FORMAT_R64_UINT: case VK_FORMAT_R64G64_SINT: case VK_FORMAT_R64G64_UINT:
    case VK_FORMAT_R64G64B64_SINT: case VK_FORMAT_R64G64B64_UINT: case VK_FORMAT_R64G64B64A64_SINT: case VK_FORMAT_R64G64B64A64_UINT:
        return PreviewNumericClass::Unsupported;
    default: return PreviewNumericClass::Float;
    }
}
void Barrier(VansVKDevice& backend,VansVKImage& image,VkImageLayout from,VkImageLayout to,VkAccessFlags src,VkAccessFlags dst)
{
    VkImageMemoryBarrier barrier{};barrier.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask=src;barrier.dstAccessMask=dst;barrier.oldLayout=from;barrier.newLayout=to;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;barrier.image=image.GetImage();
    barrier.subresourceRange={image.GetImageAspect(),0,image.GetImageCreateInfo().mipLevels,0,image.GetImageCreateInfo().arrayLayers};
    const auto command=backend.GetCommandBuffer().GetVKCommandBuffer();
    VansGraphics::vkCmdPipelineBarrier(command,from==VK_IMAGE_LAYOUT_UNDEFINED ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&barrier);
}
struct PreviewBudget {std::uint64_t bytes=0;static constexpr std::uint64_t Limit=128ull*1024*1024;};
struct PreviewParameters
{
    std::array<float,4> mapping;
    std::array<std::uint32_t,4> view,extent;
};
static_assert(sizeof(PreviewParameters)==48,"Preview push constant ABI");

bool DirectView(VansVKImage& source,const VansRenderTexturePreviewViewSpec& view)
{
    const auto& info=source.GetImageCreateInfo();
    const auto format=info.format;
    const bool color=format==VK_FORMAT_R8G8B8A8_UNORM || format==VK_FORMAT_R8G8B8A8_SRGB ||
        format==VK_FORMAT_B8G8R8A8_UNORM || format==VK_FORMAT_B8G8R8A8_SRGB ||
        format==VK_FORMAT_R16G16B16A16_SFLOAT || format==VK_FORMAT_R32G32B32A32_SFLOAT ||
        format==VK_FORMAT_R8_UNORM || format==VK_FORMAT_R8G8_UNORM ||
        format==VK_FORMAT_R16_UNORM || format==VK_FORMAT_R16_SFLOAT || format==VK_FORMAT_R16G16_SFLOAT ||
        format==VK_FORMAT_R32_SFLOAT || format==VK_FORMAT_R32G32_SFLOAT ||
        format==VK_FORMAT_B10G11R11_UFLOAT_PACK32 || format==VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    return color && info.samples==VK_SAMPLE_COUNT_1_BIT && (info.usage&VK_IMAGE_USAGE_SAMPLED_BIT) &&
        (source.GetImageLayout()==VK_IMAGE_LAYOUT_GENERAL || source.GetImageLayout()==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) &&
        view.channel==VansRenderTexturePreviewChannel::RGBA && view.minimum==0 && view.maximum==1 && view.exposure==0 && view.gamma==1;
}
struct PreviewGpuResources
{
    struct Slot
    {
        VansVKImage proxy, copy;
        VkImageView sourceView = VK_NULL_HANDLE;
        VkImage sampledImage = VK_NULL_HANDLE;
        VkImageLayout registeredLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImageView descriptorSourceView = VK_NULL_HANDLE;
        VkImageLayout descriptorSourceLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        void* texture = nullptr;
        std::uint64_t registration = 0;
        bool initialized = false;
    };
    VkDevice device=VK_NULL_HANDLE;
    std::shared_ptr<PreviewBudget> budget;
    std::shared_ptr<IVansVKPreviewTextureSink> registry;
    std::uint64_t bytes=0,generation=0;
    std::vector<Slot> slots;
    VkDescriptorSetLayout layout=VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets;
    VkSampler sampler=VK_NULL_HANDLE;
    std::unique_ptr<VansComputeShader> shader;
    std::uint32_t width=0,height=0,sourceWidth=0,sourceHeight=0;
    VkFormat format=VK_FORMAT_UNDEFINED;VkSampleCountFlagBits samples=VK_SAMPLE_COUNT_1_BIT;
    bool copySource=false,direct=false;
    ~PreviewGpuResources()
    {
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(sets);descriptors->ReleaseDescriptorSetLayout(layout);
        for(auto& slot:slots) {
            if (registry) registry->ReleaseTextureNow(slot.registration);
            VansVKImage::DestroyImageView(device,slot.sourceView);
            slot.proxy.DestroyVulkanImage(device);slot.copy.DestroyVulkanImage(device);
        }
        if(sampler) VansGraphics::vkDestroySampler(device,sampler,nullptr);
        if(budget)budget->bytes-=bytes;
    }
};
}

struct VansVKRenderTexturePreview::Cache
{
    VansVKDevice& device;
    std::shared_ptr<IVansVKPreviewTextureSink> registry;
    std::filesystem::path shaderRoot,artifactRoot;
    std::shared_ptr<PreviewBudget> budget;
    std::shared_ptr<PreviewGpuResources> gpu;
    std::atomic<bool> retired{false};
    std::uint64_t lastSerial = UINT64_MAX;
    VkImage lastSource = VK_NULL_HANDLE;
    VkImageLayout lastSourceLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    std::uint32_t lastSlot = UINT32_MAX;
    mutable std::mutex mutex;
    VansVKRenderTexturePreview::Status status;
    Cache(VansVKDevice& device, std::shared_ptr<IVansVKPreviewTextureSink> registry,
          std::filesystem::path shaderRoot, std::filesystem::path artifactRoot,
          std::shared_ptr<PreviewBudget> budget)
        : device(device), registry(std::move(registry)), shaderRoot(std::move(shaderRoot)),
          artifactRoot(std::move(artifactRoot)), budget(std::move(budget)) {}

    void RememberFrame(std::uint64_t serial, std::uint32_t slot, VansVKImage& source)
    {
        lastSerial = serial;
        lastSlot = slot;
        lastSource = source.GetImage();
        lastSourceLayout = source.GetImageLayout();
    }
    void SetStatus(std::string value, std::uint64_t serial = 0)
    {
        std::lock_guard<std::mutex> lock(mutex);
        status = { std::move(value), serial };
    }
    bool Build(VansVKImage& source,const VansRenderTexturePreviewViewSpec& view,std::uint64_t generation,bool direct,std::string& error)
    {
        const auto& info=source.GetImageCreateInfo();
        const auto numericClass = ClassifyPreviewFormat(info.format);
        if(info.imageType!=VK_IMAGE_TYPE_2D || numericClass == PreviewNumericClass::Unsupported || view.layer>=info.arrayLayers || view.mipLevel>=info.mipLevels)
        {error="Unsupported image type, numeric format, layer or mip";return false;}
        const auto sw=std::max(1u,info.extent.width>>view.mipLevel),sh=std::max(1u,info.extent.height>>view.mipLevel);
        const auto scale=std::min(1.0,512.0/std::max(sw,sh));
        const auto width=std::max(1u,static_cast<std::uint32_t>(sw*scale)),height=std::max(1u,static_cast<std::uint32_t>(sh*scale));
        const bool copy=!(info.usage&VK_IMAGE_USAGE_SAMPLED_BIT);
        if(copy && !(info.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {error="Source usage disallows sampling and copying";return false;}
        const auto slots=device.GetEffectiveFramesInFlight();
        const std::uint64_t bytes=direct ? 0 : (std::uint64_t(width)*height*4+(copy ? std::uint64_t(sw)*sh*16*info.samples : 0))*slots;
        if(bytes>32ull*1024*1024 || bytes>PreviewBudget::Limit-budget->bytes) {error="Preview image budget exceeded (32 MiB per view, 128 MiB per session)";return false;}
        VkFormatProperties format{};VansGraphics::vkGetPhysicalDeviceFormatProperties(device.GetPhysicalDevice(),info.format,&format);
        if(!(format.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {error="Format cannot be sampled for visualization";return false;}
        if(copy && !(format.optimalTilingFeatures&VK_FORMAT_FEATURE_TRANSFER_DST_BIT)) {error="Format cannot be copied to a sampled visualization image";return false;}
        VkFormatProperties proxyFormat{};VansGraphics::vkGetPhysicalDeviceFormatProperties(device.GetPhysicalDevice(),VK_FORMAT_R8G8B8A8_UNORM,&proxyFormat);
        if(!direct && (proxyFormat.optimalTilingFeatures&(VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT))!=
            (VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT))
        {error="Device does not support the Editor visualization proxy format";return false;}
        auto candidate=std::make_shared<PreviewGpuResources>();candidate->device=device.GetLogicDevice();candidate->budget=budget;candidate->registry=registry;
        candidate->bytes=bytes;candidate->generation=generation;budget->bytes+=bytes;candidate->width=width;candidate->height=height;candidate->sourceWidth=sw;candidate->sourceHeight=sh;
        candidate->format=info.format;candidate->samples=info.samples;candidate->copySource=copy;candidate->direct=direct;candidate->slots.resize(slots);
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        if(!direct && (!descriptors->CreateDesciptorSetLayout({{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}},candidate->layout) ||
            !descriptors->AllocateDescriptorSet(std::vector<VkDescriptorSetLayout>(slots,candidate->layout),candidate->sets,VansDescriptorLifetimeRole::PassPersistent)))
        {error="Preview descriptors allocation failed";return false;}
        VkSamplerCreateInfo sampler{};sampler.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;sampler.magFilter=sampler.minFilter=VK_FILTER_NEAREST;
        if(direct && (format.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) sampler.magFilter=sampler.minFilter=VK_FILTER_LINEAR;
        sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if(VansGraphics::vkCreateSampler(candidate->device,&sampler,nullptr,&candidate->sampler)!=VK_SUCCESS) {error="Preview sampler allocation failed";return false;}
        if(!direct)
        {
            const auto sampleClass = info.samples == VK_SAMPLE_COUNT_1_BIT
                ? PreviewSampleClass::Single : PreviewSampleClass::Multisample;
            const auto& program = PreviewPrograms[static_cast<std::size_t>(numericClass)]
                [static_cast<std::size_t>(sampleClass)];
            candidate->shader = VansShaderManager::Get().LoadComputeInstance(
                MakeComputeShaderEntry(program.id, shaderRoot.string(), sizeof(PreviewParameters), program.stageFile),
                {}, artifactRoot, candidate->device);
            if (!candidate->shader) {error="Editor visualization Shader load failed";return false;}
        }
        for(auto& slot:candidate->slots) {
            if(direct) continue;
            if(!slot.proxy.CreateVulkanImage(candidate->device,{width,height,1},VK_FORMAT_R8G8B8A8_UNORM,1,1,VK_IMAGE_TYPE_2D,
                VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_SAMPLE_COUNT_1_BIT,false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
            {error="Preview proxy allocation failed";return false;}
            if(copy && !slot.copy.CreateVulkanImage(candidate->device,{sw,sh,1},info.format,1,1,VK_IMAGE_TYPE_2D,
                VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,info.samples,false,false,false)) {error="Preview source copy allocation failed";return false;}
            slot.registration=registry->RegisterTexture("RenderTexturePreview",slot.proxy,slot.proxy.GetSampler(),slot.proxy.GetImageView(),VK_IMAGE_LAYOUT_GENERAL,slot.texture);
            if(!slot.texture) {error="Editor texture registration failed";return false;}
        }
        if(gpu) device.RetireAfterCurrentFrame([old=std::move(gpu)]{});
        gpu=std::move(candidate);return true;
    }
    void Retire()
    {
        retired.store(true,std::memory_order_release);
    }
};

namespace
{
class FrameBinding final:public IVansRenderFrameTextureBinding
{
public:
    std::shared_ptr<VansVKRenderTexturePreview::Cache> cache;
    std::string key;std::uint64_t generation=0;
    VansRenderTexturePreviewViewSpec view;
    void* Resolve(VansGraphicsDevice& backend) override
    {
        auto* device=dynamic_cast<VansVKDevice*>(&backend);
        if(!device || cache->retired.load(std::memory_order_acquire)) return nullptr;
        bool weightedKaris=false;
        auto* source=device->ResolveRuntimeRenderTexture(key,generation,view.previousFrame,&weightedKaris);
        if(!source) {cache->SetStatus("missing, uninitialized, or generation changed");return nullptr;}
        const auto& sourceInfo=source->GetImageCreateInfo();
        if (view.layer>=sourceInfo.arrayLayers || view.mipLevel>=sourceInfo.mipLevels || view.mipLevel>=32)
        { cache->SetStatus("Layer or mip is out of range"); return nullptr; }
        const auto serial=device->GetFrameRecordingSerial();
        const auto frameSlot = device->GetFrameResourceSlot();
        if (cache->gpu && cache->gpu->generation == generation &&
            cache->lastSerial == serial && cache->lastSlot == frameSlot &&
            cache->lastSource == source->GetImage() &&
            cache->lastSourceLayout == source->GetImageLayout() &&
            cache->gpu->slots.at(frameSlot).texture)
        {
            return cache->gpu->slots.at(frameSlot).texture;
        }
        const auto& create=source->GetImageCreateInfo();
        const auto sw=std::max(1u,create.extent.width>>view.mipLevel),sh=std::max(1u,create.extent.height>>view.mipLevel);
        auto& gpu=cache->gpu;
        // 源 owner 的新代际必须整组替换视图/descriptor；不能留下另一个帧槽的旧绑定。
        if(gpu && gpu->generation!=generation)
        {
            device->RetireAfterCurrentFrame([old=std::move(gpu)]{});
        }
        const bool direct=!weightedKaris && DirectView(*source,view);
        if(!gpu || gpu->sourceWidth!=sw || gpu->sourceHeight!=sh || gpu->format!=create.format || gpu->samples!=create.samples ||
            gpu->slots.size()!=device->GetEffectiveFramesInFlight() || gpu->copySource!=!(create.usage&VK_IMAGE_USAGE_SAMPLED_BIT) || gpu->direct!=direct)
        {std::string error;if(!cache->Build(*source,view,generation,direct,error)){cache->SetStatus(error);return nullptr;}}
        auto& slot = gpu->slots.at(frameSlot);
        auto& logic=gpu->device;
        VansVKImage* sampled = gpu->copySource ? &slot.copy : source;
        // Cache ownership fixes the view spec, source generation and sampler.
        // Each safe slot independently tracks the physical sampled image and layout.
        const bool replaceView = slot.sampledImage != sampled->GetImage();
        VkImageView candidateView = slot.sourceView;
        if (replaceView)
        {
            VkComponentMapping components{};
            if (gpu->direct && view.opaque)
                components.a = VK_COMPONENT_SWIZZLE_ONE;
            const auto aspect = sampled->GetImageAspect();
            candidateView = sampled->CreateLayerMipView(logic, gpu->copySource ? 0 : view.layer,
                gpu->copySource ? 0 : view.mipLevel, components,
                aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : aspect);
            if (!candidateView)
            {
                cache->SetStatus("Source view creation failed");
                return nullptr;
            }
        }
        const VkImageLayout sourceLayout = source->GetImageLayout();
        const bool replaceRegistration = gpu->direct &&
            (replaceView || !slot.texture || slot.registeredLayout != sourceLayout);
        void* texture = nullptr;
        std::uint64_t registration = 0;
        if (replaceRegistration)
        {
            registration = cache->registry->RegisterTexture("RenderTexturePreview", *source, gpu->sampler,
                candidateView, sourceLayout, texture, view.mipLevel);
            if (!texture)
            {
                if (replaceView)
                    VansVKImage::DestroyImageView(logic, candidateView);
                cache->SetStatus("Editor texture registration failed");
                return nullptr;
            }
        }
        if (replaceView || replaceRegistration)
        {
            const VkImageView oldView = replaceView ? slot.sourceView : VK_NULL_HANDLE;
            const auto oldRegistration = replaceRegistration ? slot.registration : 0;
            if (oldView || oldRegistration)
            {
                device->RetireAfterCurrentFrame(
                    [logic, retiredView = oldView, retiredRegistration = oldRegistration, registry = cache->registry]() mutable
                    {
                        if (retiredRegistration)
                            registry->ReleaseTextureNow(retiredRegistration);
                        if (retiredView)
                            VansVKImage::DestroyImageView(logic, retiredView);
                    });
            }
            slot.sourceView = candidateView;
            slot.sampledImage = sampled->GetImage();
            if (replaceRegistration)
            {
                slot.registration = registration;
                slot.texture = texture;
                slot.registeredLayout = sourceLayout;
            }
        }
        if(gpu->direct)
        {
            const auto layout=source->GetImageLayout();
            device->RetainOverlayTextureInput(*source);
            Barrier(*device,*source,layout,layout,VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
            device->RecordOverlaySampledImage(source->GetImage(),layout);
            cache->RememberFrame(serial, frameSlot, *source);
            cache->SetStatus("valid (direct)", serial);
            return slot.texture;
        }
        auto* command=&device->GetCommandBuffer();
        command->EnsureComputeShader(*gpu->shader,{gpu->layout});
        if(!gpu->shader->GetComputePipeline()) {cache->SetStatus("Visualization pipeline creation failed");return nullptr;}
        device->RetainOverlayTextureInput(*source);
        const auto original=source->GetImageLayout();
        // Share depth with lighting readers in its read-only layout.
        const auto sampleLayout = !gpu->copySource && original == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
            ? original : VK_IMAGE_LAYOUT_GENERAL;
        if(gpu->copySource)
        {
            Barrier(*device,*source,original,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
            Barrier(*device,slot.copy,slot.initialized?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                slot.initialized?VK_ACCESS_SHADER_READ_BIT:0,VK_ACCESS_TRANSFER_WRITE_BIT);
            VkImageCopy copy{};copy.srcSubresource={source->GetImageAspect(),view.mipLevel,view.layer,1};copy.dstSubresource={source->GetImageAspect(),0,0,1};
            copy.extent={sw,sh,1};
            std::array<VkImageCopy, 3> regions;
            std::uint32_t regionCount = 0;
            for (auto aspect : { VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_ASPECT_STENCIL_BIT })
            {
                if (!(source->GetImageAspect() & aspect))
                    continue;
                copy.srcSubresource.aspectMask = copy.dstSubresource.aspectMask = aspect;
                regions[regionCount++] = copy;
            }
            VansGraphics::vkCmdCopyImage(command->GetVKCommandBuffer(), source->GetImage(),
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.copy.GetImage(),
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, regionCount, regions.data());
            Barrier(*device,*source,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,original,VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
            Barrier(*device,slot.copy,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
            device->RecordOverlaySampledImage(source->GetImage(),original,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
        }
        else {
            Barrier(*device,*source,original,sampleLayout,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
            device->RecordOverlaySampledImage(source->GetImage(),original,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
        }
        Barrier(*device,slot.proxy,slot.initialized?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,
            slot.initialized?VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT:0,VK_ACCESS_SHADER_WRITE_BIT);
        const auto descriptorSet = gpu->sets[frameSlot];
        if (slot.descriptorSourceView != slot.sourceView || slot.descriptorSourceLayout != sampleLayout)
        {
            const VkDescriptorImageInfo input{ gpu->sampler, slot.sourceView, sampleLayout };
            const VkDescriptorImageInfo output{ VK_NULL_HANDLE, slot.proxy.GetImageView(), VK_IMAGE_LAYOUT_GENERAL };
            const std::array<VkWriteDescriptorSet, 2> writes{{
                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptorSet, 0, 0, 1,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &input },
                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptorSet, 1, 0, 1,
                    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &output }
            }};
            // The output view and its GENERAL layout are invariant for this allocation.
            const std::uint32_t count = slot.descriptorSourceView ? 1 : 2;
            VansGraphics::vkUpdateDescriptorSets(logic, count, writes.data(), 0, nullptr);
            slot.descriptorSourceView = slot.sourceView;
            slot.descriptorSourceLayout = sampleLayout;
        }
        const PreviewParameters parameters{
            {view.minimum,view.maximum,view.exposure,view.gamma},{static_cast<std::uint32_t>(view.channel==VansRenderTexturePreviewChannel::RGBA && (source->GetImageAspect()&VK_IMAGE_ASPECT_DEPTH_BIT) ? VansRenderTexturePreviewChannel::R : view.channel),view.opaque?1u:0u,sw,sh},
            {gpu->width,gpu->height,static_cast<std::uint32_t>(create.samples),weightedKaris ? 1u : 0u}};
        command->DispatchCompute(*gpu->shader,(gpu->width+7)/8,(gpu->height+7)/8,1,{descriptorSet},&parameters,sizeof(parameters));
        Barrier(*device,slot.proxy,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
        if (!gpu->copySource && sampleLayout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL)
            Barrier(*device,*source,sampleLayout,original,VK_ACCESS_SHADER_READ_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
        slot.proxy.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);slot.copy.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);slot.initialized=true;
        device->RecordOverlaySampledImage(slot.proxy.GetImage(),VK_IMAGE_LAYOUT_GENERAL,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,true);
        cache->RememberFrame(serial, frameSlot, *source);
        cache->SetStatus("valid", serial);
        return slot.texture;
    }
};
}

struct VansVKRenderTexturePreview::State
{
    VansVKDevice& device;
    VansRenderSystem& renderSystem;
    std::shared_ptr<IVansVKPreviewTextureSink> registry;
    std::filesystem::path shaderRoot, artifactRoot;
    std::shared_ptr<PreviewBudget> budget = std::make_shared<PreviewBudget>();
};

VansVKRenderTexturePreview::VansVKRenderTexturePreview(
    VansVKDevice& device, VansRenderSystem& renderSystem,
    std::shared_ptr<IVansVKPreviewTextureSink> registry,
    std::filesystem::path shaderRoot, std::filesystem::path artifactRoot)
    : m_State(std::make_unique<State>(State{
        device, renderSystem, std::move(registry), std::move(shaderRoot), std::move(artifactRoot) }))
{
}

VansVKRenderTexturePreview::~VansVKRenderTexturePreview() = default;

std::shared_ptr<VansVKRenderTexturePreview::Cache> VansVKRenderTexturePreview::CreateCache() const
{
    return std::make_shared<Cache>(m_State->device, m_State->registry, m_State->shaderRoot,
        m_State->artifactRoot, m_State->budget);
}

std::shared_ptr<IVansRenderFrameTextureBinding> VansVKRenderTexturePreview::CreateFrameBinding(
    std::shared_ptr<Cache> cache, const std::string& key, const VansRenderTexturePreviewViewSpec& view,
    std::uint64_t generation) const
{
    auto binding = std::make_shared<FrameBinding>();
    binding->cache = std::move(cache);
    binding->key = key;
    binding->view = view;
    binding->generation = generation;
    return binding;
}

VansVKRenderTexturePreview::Status VansVKRenderTexturePreview::ReadStatus(const Cache& cache) const
{
    std::lock_guard<std::mutex> lock(cache.mutex);
    return cache.status;
}

void VansVKRenderTexturePreview::RetireCache(std::shared_ptr<Cache> cache) const
{
    cache->Retire();
    m_State->renderSystem.RetireAfterFrame([cache = std::move(cache)] { cache->gpu.reset(); });
}
}
