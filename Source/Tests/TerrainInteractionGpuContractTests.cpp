#include "../EngineCore/RenderCore/VansGBufferLayout.h"
#define VK_NO_PROTOTYPES
#include "TerrainInteractionContractTests.h"
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/TerrainCore/VansTerrain.h"
#include "../EngineCore/RenderCore/TerrainCore/VansTerrainRvtFeedback.h"
#include "../../EngineAssets/Shaders/Terrain/TerrainRvtFeedbackLayout.h"
#include "../EngineCore/RenderCore/VansRenderFrame.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/BRDFData/VansLightFrameTypes.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDescriptorManager.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/packing.hpp>
#include <iostream>
#include <stdexcept>

namespace
{
using namespace VansGraphics;
void Check(bool valid,const char* message) { if (!valid) throw std::runtime_error(message); }
struct Targets
{
    VansVKDevice& device;
    std::array<VansVKImage,VansGBufferColorAttachmentCount> images;
    VansVKImage shadowImage;
    VansVKBuffer readback,shadowReadback,camera,weather,metadata,light;
    VkRenderPass pass=VK_NULL_HANDLE;
    VkRenderPass shadowPass=VK_NULL_HANDLE;
    VkFramebuffer framebuffer=VK_NULL_HANDLE;
    VkFramebuffer shadowFramebuffer=VK_NULL_HANDLE;
    VkDescriptorSetLayout globalLayout=VK_NULL_HANDLE,fieldsLayout=VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> globals,fields;
    ~Targets()
    {
        device.WaitForDevice();
        for (const auto* name : {"Terrain","TerrainTess"})
            if (auto* shader=VansShaderManager::Get().FindGraphicsShader(name)) shader->RetireRenderPassPipelineVariants(pass);
        if (auto* shader=VansShaderManager::Get().FindGraphicsShader("TerrainShadow")) shader->RetireRenderPassPipelineVariants(shadowPass);
        if (shadowFramebuffer) vkDestroyFramebuffer(device.GetLogicDevice(),shadowFramebuffer,nullptr);
        if (shadowPass) vkDestroyRenderPass(device.GetLogicDevice(),shadowPass,nullptr);
        if (framebuffer) vkDestroyFramebuffer(device.GetLogicDevice(),framebuffer,nullptr);
        if (pass) vkDestroyRenderPass(device.GetLogicDevice(),pass,nullptr);
        auto* manager=VansVKDescriptorManager::GetInstance();
        manager->DestroyDescriptorSet(globals);manager->DestroyDescriptorSet(fields);
        if (globalLayout) manager->ReleaseDescriptorSetLayout(globalLayout);
        if (fieldsLayout) manager->ReleaseDescriptorSetLayout(fieldsLayout);
        for (auto& image : images) image.DestroyVulkanImage(device.GetLogicDevice());
        shadowImage.DestroyVulkanImage(device.GetLogicDevice());
        for (auto* buffer : {&readback,&shadowReadback,&camera,&weather,&metadata,&light}) buffer->DestroyVulkanBuffer(device.GetLogicDevice());
    }
};
void Buffer(VansVKDevice& device,VansVKBuffer& buffer,std::size_t size,VkBufferUsageFlags usage,const void* bytes=nullptr)
{
    Check(buffer.CreatVulkanBuffer(device.GetLogicDevice(),size,VK_FORMAT_UNDEFINED,usage,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && buffer.PersistentMap(),"Terrain GPU buffer allocation");
    if (bytes) buffer.SetBufferData(const_cast<void*>(bytes),0,size);
}
}
void VerifyTerrainInteractionGpu(VansGraphics::VansVKDevice& device)
{
    using namespace VansGraphics;
    VANS_INIT_RENDER_THREAD();
    auto logic=device.GetLogicDevice();auto& shaders=VansShaderManager::Get();
    VansShaderEntry shader;shader.depthTest=shader.depthWrite=VK_FALSE;shader.cullMode=VK_CULL_MODE_NONE;shader.colorAttachmentCount=VansGBufferColorAttachmentCount;
    shader.relativePath="EngineAssets/Shaders/Terrain/Deferred";
    shader.explicitStageFiles={{VK_SHADER_STAGE_VERTEX_BIT,"Terrain.vert"},{VK_SHADER_STAGE_FRAGMENT_BIT,"Terrain.frag"}};
    shaders.RegisterGraphicsShader("Terrain",shader);
    shader.relativePath="EngineAssets/Shaders/Terrain/DeferredTess";shader.primitiveTopology=VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;shader.patchControlPoints=3;
    shader.explicitStageFiles={{VK_SHADER_STAGE_VERTEX_BIT,"TerrainTess.vert"},{VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,"TerrainTess.tesc"},
        {VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,"TerrainTess.tese"},{VK_SHADER_STAGE_FRAGMENT_BIT,"TerrainTess.frag"}};
    shaders.RegisterGraphicsShader("TerrainTess",shader);
    shader.relativePath="EngineAssets/Shaders/Terrain/Shadow";shader.primitiveTopology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;shader.patchControlPoints=1;
    shader.colorAttachmentCount=1;shader.pushConstantSize=4;
    shader.explicitStageFiles={{VK_SHADER_STAGE_VERTEX_BIT,"TerrainShadow.vert"},{VK_SHADER_STAGE_FRAGMENT_BIT,"TerrainShadow.frag"}};
    shaders.RegisterGraphicsShader("TerrainShadow",shader);
    shaders.RegisterComputeShaderFile("TerrainRvtBake", "EngineAssets/Shaders/Terrain/Rvt", "TerrainRvtBake.comp", 16);
    shaders.RegisterComputeShaderFile("TerrainRvtFeedback", "EngineAssets/Shaders/TerrainRvtFeedback", "TerrainRvtFeedback.comp", 32);
    Check(shaders.LoadAll(std::filesystem::current_path().generic_string()+"/",std::filesystem::current_path()/"Library/Artifacts/Shaders",logic),"Production Terrain Shader load");
    Targets targets{device};
    constexpr std::uint32_t width=32;
    constexpr std::size_t imageBytes=width*width*4*sizeof(float);
    std::array<VkAttachmentDescription,VansGBufferColorAttachmentCount> attachments{};std::array<VkAttachmentReference,VansGBufferColorAttachmentCount> references{};std::array<VkImageView,VansGBufferColorAttachmentCount> views{};
    for (std::uint32_t i=0; i<VansGBufferColorAttachmentCount; ++i)
    {
        const auto format=i==2?VK_FORMAT_R16G16B16A16_SFLOAT:VK_FORMAT_R32G32B32A32_SFLOAT;
        Check(targets.images[i].CreateVulkanImage(logic,{width,width,1},format,1,1,VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_SAMPLE_COUNT_1_BIT,false,false,true),"Terrain GPU target allocation");
        auto& attachment=attachments[i];attachment.format=format;attachment.samples=VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;attachment.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        attachment.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;attachment.finalLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        references[i]={i,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};views[i]=targets.images[i].GetImageView();
    }
    VkSubpassDescription subpass{};subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;subpass.colorAttachmentCount=VansGBufferColorAttachmentCount;subpass.pColorAttachments=references.data();
    VkSubpassDependency dependency{};dependency.srcSubpass=0;dependency.dstSubpass=VK_SUBPASS_EXTERNAL;
    dependency.srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;dependency.dstStageMask=VK_PIPELINE_STAGE_TRANSFER_BIT;
    dependency.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;dependency.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};info.attachmentCount=VansGBufferColorAttachmentCount;info.pAttachments=attachments.data();info.subpassCount=1;info.pSubpasses=&subpass;
    info.dependencyCount=1;info.pDependencies=&dependency;Check(vkCreateRenderPass(logic,&info,nullptr,&targets.pass)==VK_SUCCESS,"Terrain GPU render pass");
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fb.renderPass=targets.pass;fb.attachmentCount=VansGBufferColorAttachmentCount;fb.pAttachments=views.data();fb.width=fb.height=width;fb.layers=1;
    Check(vkCreateFramebuffer(logic,&fb,nullptr,&targets.framebuffer)==VK_SUCCESS,"Terrain GPU framebuffer");
    Buffer(device,targets.readback,imageBytes*VansGBufferColorAttachmentCount,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Check(targets.shadowImage.CreateVulkanImage(logic,{width,width,1},VK_FORMAT_R32G32B32A32_SFLOAT,1,1,VK_IMAGE_TYPE_2D,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_SAMPLE_COUNT_1_BIT),"Terrain shadow target");
    subpass.colorAttachmentCount=1;info.attachmentCount=1;
    Check(vkCreateRenderPass(logic,&info,nullptr,&targets.shadowPass)==VK_SUCCESS,"Terrain shadow pass");
    const auto shadowView=targets.shadowImage.GetImageView();fb.renderPass=targets.shadowPass;fb.attachmentCount=1;fb.pAttachments=&shadowView;
    Check(vkCreateFramebuffer(logic,&fb,nullptr,&targets.shadowFramebuffer)==VK_SUCCESS,"Terrain shadow framebuffer");
    Buffer(device,targets.shadowReadback,imageBytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VansCameraDataGPU camera{};camera.cameraPosition={0,4,0,1};camera.viewMatrix=glm::mat4(1);camera.projectionMatrix=glm::mat4(1);
    glm::mat4 projection(0);projection[0][0]=1;projection[2][1]=1;projection[1][2]=.1f;projection[3][2]=.5f;projection[3][3]=1;
    camera.viewProjectionMatrix=camera.unjitteredViewProjectionMatrix=camera.lastUnjitteredViewProjectionMatrix=projection;
    camera.screenParams={width,width,1.0f/width,1.0f/width};
    Buffer(device,targets.camera,sizeof(camera),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,&camera);
    struct alignas(16) ShadowLights {glm::uvec4 counts{};glm::vec4 softShadow{};VansDirectionalLightGPU direction{};} lights;
    for (auto& matrix : lights.direction.m_ShadowMatrix) matrix=projection;
    Buffer(device,targets.light,sizeof(lights),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,&lights);
    const std::array<glm::vec4,7> weather{};const std::array<glm::uvec4,2> metadata{};
    Buffer(device,targets.weather,sizeof(weather),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,weather.data());
    Buffer(device,targets.metadata,sizeof(metadata),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,metadata.data());
    std::array<VansTexture,6> textures;
    const std::array<glm::vec4,6> texels{{{.2f,.4f,.6f,1},{.5f,.5f,1,1},{0,1,0,.5f},
        {.6f,.075f,.15f,.75f},{.35f,.45f,.25f,.5f},{-.075f,0,0,0}}};
    for (std::size_t i=0;i<textures.size();++i)
    {
        if (i==2)
        {
            std::array<glm::vec4,16> mask;
            for (std::size_t pixel=0;pixel<mask.size();++pixel)
                mask[pixel]={0,1,pixel%4<2?0.0f:1.0f,.5f};
            textures[i].LoadFromMemory(device.GetCommandBuffer(),mask.data(),sizeof(mask),4,4,VK_FORMAT_R32G32B32A32_SFLOAT);
        }
        else textures[i].LoadFromMemory(device.GetCommandBuffer(),&texels[i],sizeof(glm::vec4),1,1,VK_FORMAT_R32G32B32A32_SFLOAT);
    }
    const auto descriptor=[](VansTexture& texture)
    { auto& image=texture.GetImage();return VkDescriptorImageInfo{image.GetSampler(),image.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}; };
    VansDescriptorSetLayoutFactory::CreateAndAllocate_Global(targets.globalLayout,targets.globals,MAX_BINDLESS_TEXTURES,1);
    VansDescriptorSetLayoutFactory::CreateAndAllocate_PcgSplineField(targets.fieldsLayout,targets.fields,1);
    auto* manager=VansVKDescriptorManager::GetInstance();manager->BeginDescriptorUpdate();
    manager->WriteBufferDescriptor(targets.globals[0],0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,{{targets.camera.GetNativeBuffer(),0,sizeof(camera)}});
    manager->WriteBufferDescriptor(targets.globals[0],1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{targets.light.GetNativeBuffer(),0,sizeof(lights)}});
    manager->WriteBufferDescriptor(targets.globals[0],41,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,{{targets.weather.GetNativeBuffer(),0,sizeof(weather)}});
    manager->WriteImageDescriptor(targets.globals[0],42,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{descriptor(textures[1])});
    manager->WriteBufferDescriptor(targets.fields[0],0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{targets.metadata.GetNativeBuffer(),0,sizeof(metadata)}});
    for (std::uint32_t binding=1;binding<=6;++binding) manager->WriteImageDescriptor(targets.fields[0],binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{descriptor(textures[0])});
    manager->CommitDescriptorUpdates();
    auto asset=std::make_shared<Vans::VansTerrainAsset>();asset->width=asset->height=2;asset->heights.resize(4);
    asset->splatPixels[0].resize(16);asset->splatPixels[1].resize(16);for(std::size_t i=0;i<4;++i) asset->splatPixels[0][i*4]=255;
    asset->settings.terrainSize=64;asset->settings.maxHeight=1;asset->settings.heightOffset=0;asset->settings.heightDetailEnabled=false;
    asset->settings.tessellationTargetPixels=1;
    TerrainConfig config;config.assetGuid=Vans::VansAssetGuid::FromStableName("TerrainGPU","terrain");config.asset=asset;
    config.layers={{&textures[0],&textures[1],&textures[2],1}};
    VansTerrain terrain;terrain.Init(&device,config);
    Check(terrain.m_DescriptorSets.size()==VansCommandRecordingConfig::MaximumFramesInFlight,"Terrain must allocate per-frame descriptors");
    std::string error;
    for (std::size_t i=0;i<3;++i)
    {
        VansRuntimeRenderTextureCatalog::Source source;source.key="external:terrain-test-"+std::to_string(i);source.name="Terrain test";source.owner="Generic external producer";
        source.ownerGeneration=1;source.images={&textures[i+3].GetImage()};
        source.worldRect=glm::vec4(-.8f,-.8f,1.6f,1.6f);
        Check(device.RegisterRuntimeRenderTextureSource(std::move(source),error),error.c_str());
    }
    struct SourcesCleanup {VansVKDevice& device;~SourcesCleanup(){device.WaitForDevice();for(int i=0;i<3;++i)device.UnregisterRuntimeRenderTextureSource("external:terrain-test-"+std::to_string(i));}} cleanup{device};
    const auto previousBrowserSnapshot = device.QueryRuntimeRenderTextures();
    device.RefreshRuntimeRenderTextureCatalog(false);
    Check(device.QueryRuntimeRenderTextures() == previousBrowserSnapshot,
        "Terrain source capture rebuilt browser metadata");
    Check(device.ResolveSampledRenderTexture("external:terrain-test-0").worldRect ==
        std::optional<glm::vec4>{glm::vec4(-.8f,-.8f,1.6f,1.6f)},
        "Terrain source capture omitted the produced world rectangle");
    Vans::VansTerrainInteraction input;input.window.worldRect={-.8f,-.8f,1.6f,1.6f};input.edgeFadeMeters=0;
    std::array<float,20> detailReference{};
    for (const auto slots : {1u,2u}) for (int test=0;test<9;++test)
    {
        const auto slot=static_cast<std::uint32_t>(test)%slots;
        input.enabled=test!=0&&test!=7&&test!=8;input.albedo=input.normal=input.height="";
        if (test>=2) {input.albedo="external:terrain-test-0";input.normal="external:terrain-test-1";input.height="external:terrain-test-2";}
        input.window.worldRect=test==3?glm::vec4(10,10,1.6f,1.6f):glm::vec4(-.8f,-.8f,1.6f,1.6f);
        input.window.cameraCentered=test==6;
        if (test==6) input.window.worldRect={10,10,1.6f,1.6f}; // 相机要求的新窗口不能取代仍对应旧图像的生产窗口。
        if (test==4) {input.albedo="external:missing";input.normal=input.height="";}
        terrain.SetTessellationEnabled(test!=5&&test!=7);
        terrain.SetTessellationDistance(300);terrain.SetMaxTessellationLevel(32);terrain.SetTessellationTargetPixels(1);
        terrain.SetHeightDetailEnabled(test==8);terrain.SetHeightDetailStrength(4);terrain.SetHeightDetailFadeStart(.7f);
        terrain.UpdateInteraction(slot,input);
        terrain.Update(slot,test==7?glm::vec3(10000,4,10000):glm::vec3(camera.cameraPosition),projection);
        auto& command=device.GetCommandBuffer();Check(command.ResetCommandBuffer(false)&&command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Terrain GPU draw begin");
        std::array<VkClearValue,VansGBufferColorAttachmentCount> clear{};VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};begin.renderPass=targets.pass;begin.framebuffer=targets.framebuffer;
        begin.renderArea={{0,0},{width,width}};begin.clearValueCount=VansGBufferColorAttachmentCount;begin.pClearValues=clear.data();command.BeginRenderPass(begin);
        GlobalStateData state;state.currentRenderPass=targets.pass;state.viewport={0,0,width,width,0,1};state.scissor={{0,0},{width,width}};
        command.SetViewport(0,{state.viewport});command.SetScissor(0,{state.scissor});
        std::vector<VkDescriptorSetLayout> layouts{targets.globalLayout,terrain.m_DescriptorSetLayout,targets.fieldsLayout};
        std::vector<VkDescriptorSet> sets{targets.globals[0],terrain.m_DescriptorSets[0],targets.fields[0]};
        terrain.Draw(command,state,layouts,sets);command.EndRenderPass();
        VkClearValue shadowClear{};shadowClear.color.float32[0]=1;
        begin.renderPass=targets.shadowPass;begin.framebuffer=targets.shadowFramebuffer;begin.clearValueCount=1;begin.pClearValues=&shadowClear;
        command.BeginRenderPass(begin);state.currentRenderPass=targets.shadowPass;state.cascadeIndex=0;
        terrain.DrawShadow(command,state,layouts,sets);command.EndRenderPass();
        VkBufferImageCopy shadowCopy{};shadowCopy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};shadowCopy.imageExtent={width,width,1};
        vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(),targets.shadowImage.GetImage(),VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,targets.shadowReadback.GetNativeBuffer(),1,&shadowCopy);
        for(std::size_t i=0;i<VansGBufferColorAttachmentCount;++i)
        {
            VkBufferImageCopy copy{};copy.bufferOffset=i*imageBytes;copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={width,width,1};
            vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(),targets.images[i].GetImage(),VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,targets.readback.GetNativeBuffer(),1,&copy);
        }
        VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;host.buffer=targets.readback.GetNativeBuffer();host.size=VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&host,0,nullptr);
        host.buffer=targets.shadowReadback.GetNativeBuffer();
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&host,0,nullptr);
        Check(command.EndCommandBufferRecord(),"Terrain GPU draw end");
        if (slots==2)
        {
            // The first command is executable but has not consumed its uploads.
            // Prepare a different slot, including growth, changed culling/LOD,
            // VS/TES routing and parameters, before executing the first draw.
            const auto other=1u-slot;
            terrain.SetTessellationEnabled(test==7);
            terrain.SetTessellationDistance(1);terrain.SetMaxTessellationLevel(1);terrain.SetTessellationTargetPixels(64);
            terrain.SetHeightDetailEnabled(false);terrain.SetHeightDetailStrength(0);terrain.SetHeightDetailFadeStart(0);
            terrain.UpdateInteraction(other,{});
            terrain.Update(other,test==7?glm::vec3(camera.cameraPosition):glm::vec3(10000,4,10000),projection);
        }
        Check(VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),logic,{command.GetVKCommandBuffer()},{},{},command.m_CommandBufferFinishSubmitFence,true),"Terrain GPU submit");
        targets.readback.InvalidateMappedRange(0,imageBytes*VansGBufferColorAttachmentCount);const auto* bytes=static_cast<const float*>(targets.readback.GetMappedPtr());
        const auto pixel=(16*width+16)*4;const auto* normal=bytes+pixel;const auto* color=bytes+imageBytes/sizeof(float)+pixel;const auto* position=bytes+3*imageBytes/sizeof(float)+pixel;
        const bool active=test==2||test==5||test==6;
        const auto* material=reinterpret_cast<const std::uint16_t*>(bytes+2*imageBytes/sizeof(float))+pixel;
        const float shadowHeightOffset=glm::unpackHalf1x16(material[0]);
        Check(glm::unpackHalf1x16(material[3])==-1024.0f && std::isfinite(shadowHeightOffset) &&
            std::abs(position[1]-shadowHeightOffset-(active?-.075f:0))<.0005f+std::abs(shadowHeightOffset)*.0005f,
            "CSM receiver must retain the original triangle height while TES/material displacement remains visible");
        targets.shadowReadback.InvalidateMappedRange(0,imageBytes);
        const auto shadow=static_cast<const float*>(targets.shadowReadback.GetMappedPtr())[pixel];
        Check(std::abs(shadow-(.75f+(active?-.075f:0)*.05f))<.001f,"Terrain actual shadow must retain its frame instance buffer, firstInstance and interaction parameters");
        Check(std::abs(position[0]-.03125f)<.002f,"Terrain GPU must produce actual geometry at the sampled world position");
        if (test==8)
        {
            Check(std::abs(position[1])>.001f,"Terrain detail regression must exercise actual TES displacement");
            for (std::size_t target=0;target<5;++target) for (std::size_t component=0;component<4;++component)
            {
                const auto value=target==2?glm::unpackHalf1x16(material[component]):bytes[target*imageBytes/sizeof(float)+pixel+component];
                const auto index=target*4+component;
                if (slots==1) detailReference[index]=value;
                else Check(std::abs(value-detailReference[index])<.001f,"Another frame slot must preserve recorded TES parameters and GBuffer results");
            }
        }
        else Check(std::abs(position[1]-(active?-.075f:0))<.001f,"Terrain actual TES/VS position must use interaction height, or remain neutral");
        Check(std::abs(color[0]-(active?.65f:.2f))<.001f && std::abs(color[1]-(active?.175f:.4f))<.001f,"Terrain actual deferred albedo/coverage");
        if (test!=8) Check(std::abs(normal[0]-(active?.2297529f:0))<.002f && std::abs(normal[1]-(active?.973249f:1))<.002f,"Terrain actual deferred world normal with partial premultiplied coverage");
        Check(command.ResetCommandBuffer(false),"Terrain GPU draw reset");
    }
    std::cout<<"[TerrainInteractionGPU] production Terrain TES/VS/Deferred, external RT, albedo/normal/height, disabled/empty/outside/missing/produced-window PASS\n";
    std::cout<<"[TerrainShadowReceiverGPU] R16F original triangle height, TES detail, VS neutral, interaction, frame slots PASS\n";
    std::cout<<"[TerrainFramesGPU] slots=1/2, delayed submission, slot reuse/growth, changed LOD/culling/VS/TES/Shadow/interaction/detail parameters PASS\n";

    auto rvtAsset = std::make_shared<Vans::VansTerrainAsset>();
    rvtAsset->width = rvtAsset->height = 4;
    rvtAsset->heights.resize(16);
    for (auto& splat : rvtAsset->splatPixels)
        splat.resize(16 * 4);
    for (std::size_t texel = 0; texel < 16; ++texel)
        rvtAsset->splatPixels[0][texel * 4] = 255;
    rvtAsset->settings.terrainSize = 32.0f;
    rvtAsset->settings.maxHeight = 1.0f;
    rvtAsset->settings.heightOffset = 0.0f;
    rvtAsset->settings.tessellationEnabled = false;
    rvtAsset->settings.heightDetailEnabled = false;
    rvtAsset->settings.rvt.texelsPerMeter = 8.0f;
    TerrainConfig rvtConfig;
    rvtConfig.assetGuid = Vans::VansAssetGuid::FromStableName("TerrainGPU", "rvt");
    rvtConfig.asset = rvtAsset;
    rvtConfig.layers = {{&textures[3], &textures[1], &textures[3], 1.0f},
        {&textures[4], &textures[1], &textures[3], 1.0f}};
    VansTerrain rvtTerrain;
    rvtTerrain.Init(&device, rvtConfig);

    // 32 m × 8 texels/m gives 2×2 fine pages and a root. Exercise one
    // feedback-driven fine page separately from the unconditional root.
    camera.frameParams.z = 3.0f;
    Check(targets.camera.SetBufferData(&camera, 0, sizeof(camera)), "Terrain RVT camera upload");
    std::vector<VansTerrainRvtRequest> feedback{{0, 1, 1, 64}};
    auto& context = const_cast<VansFrameContext&>(device.GetCurrentFrameContext());
    struct RestoreSerial
    {
        VansFrameContext& context;
        uint64_t previous;
        ~RestoreSerial() { context.frameNumber = previous; }
    } restoreSerial{context, context.frameNumber};

    const auto drawRvt = [&](std::uint32_t frameSlot, const std::vector<std::uint8_t>& edit = {},
        uint32_t feedbackAxis = 2, bool unavailable = false)
    {
        ++context.frameNumber;
        device.ResetFrameStageUploadAllocator();
        rvtTerrain.UpdateInteraction(frameSlot, {});
        rvtTerrain.Update(frameSlot, glm::vec3(camera.cameraPosition), projection);
        auto& command = device.GetCommandBuffer();
        Check(command.ResetCommandBuffer(false) &&
            command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Terrain RVT draw begin");
        if (!edit.empty())
            Check(rvtTerrain.RecordRegionUpload(command, 1, 1, 1, 2, 2, edit), "Terrain RVT splat region edit");
        rvtTerrain.RecordRvt(command, frameSlot, {feedbackAxis, &feedback});
        if (unavailable)
            rvtTerrain.DisableRvtForFrame(frameSlot, "GPU contract capability failure");

        std::array<VkClearValue, VansGBufferColorAttachmentCount> clear{};
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = targets.pass;
        begin.framebuffer = targets.framebuffer;
        begin.renderArea = {{0, 0}, {width, width}};
        begin.clearValueCount = static_cast<std::uint32_t>(clear.size());
        begin.pClearValues = clear.data();
        command.BeginRenderPass(begin);
        GlobalStateData state;
        state.currentRenderPass = targets.pass;
        state.viewport = {0, 0, static_cast<float>(width), static_cast<float>(width), 0, 1};
        state.scissor = {{0, 0}, {width, width}};
        command.SetViewport(0, {state.viewport});
        command.SetScissor(0, {state.scissor});
        std::vector<VkDescriptorSetLayout> layouts{targets.globalLayout, rvtTerrain.m_DescriptorSetLayout, targets.fieldsLayout};
        std::vector<VkDescriptorSet> sets{targets.globals[0], rvtTerrain.m_DescriptorSets[frameSlot], targets.fields[0]};
        rvtTerrain.Draw(command, state, layouts, sets);
        command.EndRenderPass();

        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {width, width, 1};
        vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(), targets.images[1].GetImage(),
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, targets.readback.GetNativeBuffer(), 1, &copy);
        VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host.buffer = targets.readback.GetNativeBuffer();
        host.size = imageBytes;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {}, {host}, {});
        Check(command.EndCommandBufferRecord(), "Terrain RVT draw end");
        const bool submitted = VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), logic,
            {command.GetVKCommandBuffer()}, {}, {}, command.m_CommandBufferFinishSubmitFence, true);
        rvtTerrain.FinishRvtFrame(submitted);
        Check(submitted, "Terrain RVT draw submit");
        targets.readback.InvalidateMappedRange(0, imageBytes);
        const auto* pixels = static_cast<const glm::vec4*>(targets.readback.GetMappedPtr());
        const glm::vec4 color = pixels[(width / 2) * width + width / 2];
        Check(command.ResetCommandBuffer(false), "Terrain RVT draw reset");
        return color;
    };

    const float roughness = 1.0f - texels[3].a;
    const glm::vec4 first{glm::vec3(texels[3]), roughness};
    const glm::vec4 second{glm::vec3(texels[4]), roughness};
    const auto packed = [](const glm::vec4& value) { return glm::unpackUnorm4x8(glm::packUnorm4x8(value)); };
    const auto matches = [](const glm::vec4& a, const glm::vec4& b)
    {
        return glm::all(glm::lessThan(glm::abs(a - b), glm::vec4(0.00015f)));
    };
    Check(matches(drawRvt(0), first), "Terrain RVT direct path must preserve original material precision");
    rvtTerrain.SetRvtSettings({true, rvtAsset->settings.rvt.texelsPerMeter});
    Check(matches(drawRvt(1, {}, 4), packed(first)), "Terrain Deferred must read the computed RGBA8 root cache");
    const auto cold = rvtTerrain.GetRvtDiagnostics();
    Check(cold && cold->effective && cold->built == 1 && cold->basePagesPerAxis == 2,
        "Terrain RVT must compute the fixture root and ignore feedback for another axis");
    Check(matches(drawRvt(0), packed(first)), "Terrain RVT must keep the root while consuming feedback");
    const auto detailed = rvtTerrain.GetRvtDiagnostics();
    Check(detailed && detailed->built == 1 && std::any_of(detailed->pages.begin(), detailed->pages.end(),
        [](const auto& page) { return page.mip == 0 && page.x == 1 && page.z == 1 && page.mapped; }),
        "Terrain RVT feedback must build and map the requested fine page");
    Check(matches(drawRvt(1), packed(first)), "Terrain RVT must reuse cache in another frame slot");
    const auto warm = rvtTerrain.GetRvtDiagnostics();
    Check(warm && warm->built == 0, "Terrain RVT stable frame must not rebake");
    Check(matches(drawRvt(0, {}, 2, true), first) && !rvtTerrain.GetRvtDiagnostics()->effective,
        "Unavailable RVT capability must disable the actual table consumer for that frame");
    Check(matches(drawRvt(0), packed(first)) && rvtTerrain.GetRvtDiagnostics()->effective &&
        rvtTerrain.GetRvtDiagnostics()->built == 0,
        "RVT capability recovery must restore the mapped header and retain warm pages");

    // Central 2×2 control texels switch the sampled interior from layer 0 to layer 1.
    std::vector<std::uint8_t> edit(2 * 2 * 4);
    for (std::size_t texel = 0; texel < 4; ++texel)
        edit[texel * 4 + 1] = 255;
    Check(matches(drawRvt(1, edit), packed(second)), "Terrain RVT splat edit must update the sampled page immediately");
    const auto dirty = rvtTerrain.GetRvtDiagnostics();
    Check(dirty && dirty->built == 2, "Terrain RVT splat region upload must rebake the root and affected fine page");
    rvtTerrain.SetRvtSettings({false, rvtAsset->settings.rvt.texelsPerMeter});
    Check(matches(drawRvt(0), second), "Terrain RVT disable must sample the edited source material directly");
    std::cout << "[TerrainRvtGPU] root and feedback bake, stale axis, RGBA8 Deferred readback, warm slot reuse, splat edit rebake, disable PASS\n";

    // Fill the physical cache, then exercise measured-demand admission. Tiny
    // new requests retain exact direct shading; stronger requests replace an
    // unreferenced slot without increasing capacity or waiting for the GPU.
    rvtTerrain.SetRvtSettings({true, 64.0f});
    feedback.clear();
    for (uint32_t x = 0; x < 255; ++x)
        feedback.push_back({0, x % 16, x / 16, 100});
    for (uint32_t frame = 0; frame < 34; ++frame)
        drawRvt(frame % 2, {}, 16);
    Check(rvtTerrain.GetRvtDiagnostics()->pages.size() == 256 &&
        rvtTerrain.GetRvtDiagnostics()->built == 0, "Terrain RVT full cache must converge");
    feedback = {{0, 15, 15, 1}};
    drawRvt(0, {}, 16);
    const auto deferred = rvtTerrain.GetRvtDiagnostics();
    Check(deferred->built == 0 && deferred->evicted == 0 && deferred->queued == 1,
        "A tiny new GPU request must not evict a stronger recent cached page");
    feedback[0].pixels = 200;
    drawRvt(1, {}, 16);
    const auto admitted = rvtTerrain.GetRvtDiagnostics();
    Check(admitted->built == 1 && admitted->evicted == 1,
        "A stronger measured GPU request must replace an unreferenced page");
    rvtTerrain.SetRvtSettings({false, 64.0f});
    Check(matches(drawRvt(0), second), "Base admission must preserve direct material evaluation");
    std::cout << "[TerrainRvtAdmissionGPU] capacity=256 full-cache convergence, weaker demand retained, stronger demand admitted, direct fallback PASS\n";

    // Feed the actual Terrain GBuffer through the production GPU feedback pass.
    // This headless contract submits explicitly, so give its retired context a
    // recording serial; production obtains this serial from the frame ring.
    context.frameNumber = std::max(uint64_t{1}, context.frameNumber);
    const auto feedbackSerial = device.GetFrameRecordingSerial();
    VansTerrainRvtFeedback gpuFeedback(logic, device.GetConfiguredFramesInFlight());
    auto& feedbackCommand = device.GetCommandBuffer();
    Check(feedbackCommand.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
        "Terrain feedback command begin");
    std::vector<VkImageMemoryBarrier> sampled;
    for (const auto index : {2u, 3u})
    {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = targets.images[index].GetImage();
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        sampled.push_back(barrier);
    }
    feedbackCommand.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {}, {}, sampled);
    constexpr uint32_t feedbackAxis = 128;
    const uint32_t occupancyBits = (4 * feedbackAxis * feedbackAxis - 1) / 3;
    const std::vector<uint32_t> occupancy((occupancyBits + 31) / 32, UINT32_MAX);
    constexpr uint64_t coverageGeneration = 7, sceneEpoch = 42;
    Check(gpuFeedback.Prepare(feedbackCommand, 0, feedbackSerial, targets.images[2], targets.images[3],
        occupancy.size() * sizeof(uint32_t)), "Terrain feedback capability preparation");
    constexpr float inverseFocal = 0.001f;
    const auto sourceHeight = static_cast<float>(targets.images[3].GetImageDimension().height);
    const float projectionY = (2.0f / inverseFocal) / sourceHeight;
    gpuFeedback.Record(feedbackCommand, 0, feedbackSerial, 32.0f, projectionY,
        0.0f, feedbackAxis, feedbackAxis, occupancy, coverageGeneration, sceneEpoch);
    Check(feedbackCommand.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(
        device.GetGraphicsQueue(), logic, {feedbackCommand.GetVKCommandBuffer()}, {}, {},
        feedbackCommand.m_CommandBufferFinishSubmitFence, true), "Terrain feedback GPU submit");
    gpuFeedback.FinishFrame(0, true);
    gpuFeedback.ConsumeRetired(0, sceneEpoch);
    const auto baseDemand = gpuFeedback.BaseDemand();
    const auto pcgDemand = gpuFeedback.PcgDemand(feedbackAxis, coverageGeneration);
    Check(baseDemand.axis == feedbackAxis && !baseDemand.Pages().empty() &&
        pcgDemand.axis == feedbackAxis && !pcgDemand.Pages().empty(),
        "Terrain actual GPU feedback must decode both caches");
    const auto hasMip = [](const auto& pages, uint32_t mip)
    {
        return std::any_of(pages.begin(), pages.end(), [mip](const auto& page) { return page.mip == mip && page.pixels; });
    };
    Check(hasMip(baseDemand.Pages(), 5) && hasMip(baseDemand.Pages(), 6) &&
        hasMip(pcgDemand.Pages(), 6) && hasMip(pcgDemand.Pages(), 7),
        "Low-resolution feedback must retain full-resolution Terrain gradients and adjacent mip requests");
    Check(gpuFeedback.PcgDemand(feedbackAxis, coverageGeneration + 1).Pages().empty(),
        "Terrain feedback must reject stale PCG coverage");
    const auto previews = gpuFeedback.PreviewImages();
    Check(!previews.empty() && previews[0]->GetImageDimension().width == width / TERRAIN_RVT_FEEDBACK_SCALE &&
        previews[0]->GetImageDimension().height == width / TERRAIN_RVT_FEEDBACK_SCALE,
        "Terrain feedback must use the shared reduced-resolution output size");
    Check(feedbackCommand.ResetCommandBuffer(false), "Terrain feedback command reset");
    gpuFeedback.ResetDemand();
    Check(gpuFeedback.BaseDemand().Pages().empty() && gpuFeedback.PreviewImages().empty(),
        "Terrain feedback reset must retire demand and preview publication");
    std::cout << "[TerrainRvtFeedbackGPU] actual Terrain GBuffer, reduced output, floor/ceil mip+page hash, retired readback, stale generation and reset PASS\n";
}
