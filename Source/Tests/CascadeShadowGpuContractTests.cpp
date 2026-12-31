#define VK_NO_PROTOTYPES
#include "CascadeShadowGpuContractTests.h"
#include "EditorScenePreviewFixture.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneMaterialBuilder.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderPass.h"
#include "../EngineCore/AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../EngineCore/VansTimer.h"
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDescriptorManager.h"
#include "../EngineCore/RenderCore/VulkanCore/VansShader.h"
#include "../EngineCore/RenderCore/ShadowCore/VansPunctualShadowManager.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <bitset>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <algorithm>

namespace
{
using namespace VansGraphics;
void Check(bool value,const char* message) { if(!value)throw std::runtime_error(message); }
struct alignas(16) Input
{
    glm::mat4 matrix;
    glm::vec4 position,normal,parameters;
    glm::uvec4 extent;
};
struct alignas(16) Output { glm::vec4 projection,gradientBiasClearance,depths,comparisons,planeDistances; };
static_assert(sizeof(Input)==128 && sizeof(Output)==80,"Cascade receiver GPU ABI");
struct Resources
{
    VansVKDevice& device;
    VansVKBuffer input,output;
    VansVKBuffer depthUpload,rectViews;
    VansVKImage depth;
    VkSampler rawSampler=VK_NULL_HANDLE;
    VansComputeShader shader;
    VkDescriptorSetLayout layout=VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets;
    ~Resources()
    {
        device.WaitForDevice();
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(sets);
        if(layout)descriptors->ReleaseDescriptorSetLayout(layout);
        input.DestroyVulkanBuffer(device.GetLogicDevice());
        output.DestroyVulkanBuffer(device.GetLogicDevice());
        depthUpload.DestroyVulkanBuffer(device.GetLogicDevice());
        rectViews.DestroyVulkanBuffer(device.GetLogicDevice());
        depth.DestroyVulkanImage(device.GetLogicDevice());
        if(rawSampler)vkDestroySampler(device.GetLogicDevice(),rawSampler,nullptr);
    }
};


const Output* DispatchReceiverContract(Resources& resources,const std::vector<Input>& inputs,const char* shaderFile,bool rectTexture=false)
{
    auto& device=resources.device;auto logic=device.GetLogicDevice();
    const auto allocate=[&](VansVKBuffer& buffer,std::size_t bytes)
    {
        Check(buffer.CreatVulkanBuffer(logic,bytes,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)&&buffer.PersistentMap(),"CSM test buffer allocation");
    };
    allocate(resources.input,inputs.size()*sizeof(Input));allocate(resources.output,inputs.size()*sizeof(Output));
    resources.input.SetBufferData(inputs.data(),0,inputs.size()*sizeof(Input));
    auto* descriptors=VansVKDescriptorManager::GetInstance();
    std::vector<VkDescriptorSetLayoutBinding> bindings{{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
    if(rectTexture)
    {
        bindings.push_back({2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        bindings.push_back({4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    }
    Check(descriptors->CreateDesciptorSetLayout(bindings,resources.layout)&&descriptors->AllocateDescriptorSet({resources.layout},resources.sets),"CSM test descriptors");
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteBufferDescriptor(resources.sets[0],0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{resources.input.GetNativeBuffer(),0,resources.input.GetBufferSize()}});
    descriptors->WriteBufferDescriptor(resources.sets[0],1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{resources.output.GetNativeBuffer(),0,resources.output.GetBufferSize()}});
    if(rectTexture)
    {
        descriptors->WriteImageDescriptor(resources.sets[0],2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{resources.rawSampler,resources.depth.GetImageView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
        descriptors->WriteImageDescriptor(resources.sets[0],3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{resources.depth.GetSampler(),resources.depth.GetImageView(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
        descriptors->WriteBufferDescriptor(resources.sets[0],4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{resources.rectViews.GetNativeBuffer(),0,resources.rectViews.GetBufferSize()}});
    }
    descriptors->CommitDescriptorUpdates();
    resources.shader.SetArtifactRoot(std::filesystem::current_path()/"Library/Artifacts/Shaders");
    Check(resources.shader.InitShader(logic,"Source/Tests/Shaders",{{VK_SHADER_STAGE_COMPUTE_BIT,shaderFile}}),"CSM production helper shader load");
    auto& command=device.GetImmediateGraphicsCommandBuffer();
    Check(command.ResetCommandBuffer(false)&&command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"CSM test begin");
    if(rectTexture)
    {
        VkImageMemoryBarrier image{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        image.srcQueueFamilyIndex=image.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        image.image=resources.depth.GetImage();image.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1};
        image.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;image.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        image.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&image);
        VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,0,0,1};copy.imageExtent={512,512,1};
        vkCmdCopyBufferToImage(command.GetVKCommandBuffer(),resources.depthUpload.GetNativeBuffer(),
            resources.depth.GetImage(),VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
        image.oldLayout=image.newLayout;image.newLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        image.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;image.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,0,nullptr,1,&image);
    }
    command.EnsureComputeShader(resources.shader,{resources.layout});
    command.DispatchCompute(resources.shader,uint32_t((inputs.size()+31)/32),1,1,resources.sets);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{barrier});
    Check(command.EndCommandBufferRecord()&&VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),logic,
        {command.GetVKCommandBuffer()},{},{},command.m_CommandBufferFinishSubmitFence,true),"CSM test submit");
    resources.output.InvalidateMappedRange(0,resources.output.GetBufferSize());
    return static_cast<const Output*>(resources.output.GetMappedPtr());
}

}

void VerifyPunctualShadowReceiverGpu(VansGraphics::VansVKDevice& device)
{
    using namespace VansGraphics;
#ifdef _DEBUG
    struct RestoreRole { VansThreadRole previous=g_CurrentThreadRole; ~RestoreRole(){g_CurrentThreadRole=previous;} } restoreRole;
#endif
    VANS_INIT_RENDER_THREAD();
    std::vector<Input> inputs;
    for(float fov : {45.f,92.f,160.f})
    for(unsigned resolution : {128u,512u})
    for(float angle : {0.f,45.f,80.f})
    for(float normalBias : {0.f,.1f})
    {
        Input value{};
        value.matrix=glm::perspective(glm::radians(fov),1.f,.02f,12.f);
        value.position={.37f,-.21f,-3.f,1};
        const auto lightDirection=glm::normalize(-glm::vec3(value.position));
        const auto tangent=glm::normalize(glm::cross(lightDirection,glm::vec3(0,1,0)));
        value.normal=glm::vec4(lightDirection*std::cos(glm::radians(angle))+tangent*std::sin(glm::radians(angle)),0);
        value.parameters={1.f/resolution,.01f,normalBias,float(resolution-8)};
        value.extent={resolution,resolution,0,0};inputs.push_back(value);
    }
    const auto shadowCount=inputs.size();
    for(const auto position : {glm::vec3(0,0,.005f),glm::vec3(0,0,.1f),glm::vec3(0,0,1),
        glm::vec3(.03f,.5f,.1f),glm::vec3(.4f,.5f,.15f),glm::vec3(.7f,1.5f,7),glm::vec3(0,0,-.1f),glm::vec3(0,0,0)})
    for(float twoSided : {0.f,1.f})
    {
        Input value{};value.position=glm::vec4(position,1);value.parameters={.075f,.8f,twoSided,0};
        value.extent.z=1;inputs.push_back(value);
    }
    Resources resources{device};
    const auto* results=DispatchReceiverContract(resources,inputs,"PunctualShadowReceiverContract.comp");
    const std::array<glm::dvec2,4> offsets{{{-2,-1},{0,0},{1,2},{2,-2}}};
    std::size_t legacyAcne=0;double maximumPlaneError=0,maximumSolidAngleRelativeError=0;
    for(std::size_t i=0;i<shadowCount;++i)
    {
        const auto& value=inputs[i];const auto& result=results[i];
        const auto inverse=glm::inverse(glm::dmat4(value.matrix));
        // 独立双精度参考：从每个阴影 texel 发射射线，与世界接收平面相交后再投影。
        const auto depth=[&](glm::dvec2 uv,double normalGap=0.)
        {
            auto a=inverse*glm::dvec4(uv*2.-1.,-1,1),b=inverse*glm::dvec4(uv*2.-1.,1,1);
            a/=a.w;b/=b.w;
            const glm::dvec3 n(value.normal),p=glm::dvec3(value.position)+n*normalGap;
            const auto hit=glm::dvec3(a)+(glm::dvec3(b)-glm::dvec3(a))*glm::dot(n,p-glm::dvec3(a))/glm::dot(n,glm::dvec3(b)-glm::dvec3(a));
            const auto clip=glm::dmat4(value.matrix)*glm::dvec4(hit,1);
            return clip.z/clip.w*.5+.5;
        };
        const double resolution=value.extent.x;
        for(unsigned j=0;j<4;++j)
        {
            const auto uv=glm::dvec2(result.projection)+(offsets[j]+glm::dvec2(.37,-.31))/resolution;
            const double actualPlane=result.depths[j]+result.gradientBiasClearance.z+result.gradientBiasClearance.w;
            maximumPlaneError=(std::max)(maximumPlaneError,std::abs(actualPlane-depth(uv)));
            Check(std::isfinite(actualPlane)&&std::abs(actualPlane-depth(uv))<2e-6,"Punctual projected plane differs from ray-plane reference");
            const auto base=glm::floor(uv*resolution-.5);
            for(int y=0;y<2;++y)for(int x=0;x<2;++x)
            {
                const auto reference=depth((base+glm::dvec2(x,y)+.5)/resolution);
                Check(result.comparisons[j]<=reference+2e-6,"Punctual hardware PCF footprint reintroduces planar acne");
                const auto legacyPosition=glm::vec3(value.position)+glm::vec3(value.normal)*(12.f/float(resolution))*value.parameters.z*
                    (1+2*(1-glm::dot(glm::vec3(value.normal),glm::normalize(-glm::vec3(value.position)))));
                const auto legacyClip=value.matrix*glm::vec4(legacyPosition,1);
                if(legacyClip.z/legacyClip.w*.5+.5-value.parameters.y/resolution>reference+2e-6)++legacyAcne;
            }
            if(depth(uv)>0 && depth(uv)<1)
            {
                // 宽视角低分辨率下 2.5 texel 可能跨过灯光位置，只检查灯与接收面之间的遮挡。
                const double gap=(std::min)(result.planeDistances.w*2.5,
                    .5*std::abs(glm::dot(glm::dvec3(value.normal),glm::dvec3(value.position))));
                Check(depth(uv,gap)<result.comparisons[j],"Punctual bias loses a nearby blocker between light and receiver");
            }
        }
    }
    Check(legacyAcne>0,"Punctual regression must reproduce the previous planar acne");
    for(std::size_t i=shadowCount;i<inputs.size();++i)
    {
        const auto& value=inputs[i];const glm::dvec3 p(value.position);
        double expected=0;
        if(p.z!=0 && (p.z>0 || value.parameters.z>.5f))
        {
            // 面积数值积分独立验证 dOmega=|z|/r^3*dA，覆盖细长灯、近场、离轴和双面。
            const unsigned nx=256,ny=2048;const double dx=2.*value.parameters.x/nx,dy=2.*value.parameters.y/ny;
            for(unsigned y=0;y<ny;++y)for(unsigned x=0;x<nx;++x)
            {
                const glm::dvec3 d(-double(value.parameters.x)+(x+.5)*dx-p.x,-double(value.parameters.y)+(y+.5)*dy-p.y,-p.z);
                const double r2=glm::dot(d,d);expected+=std::abs(p.z)*dx*dy/(r2*std::sqrt(r2));
            }
        }
        const double actual=results[i].projection.x;
        Check(std::isfinite(actual)&&actual>=0&&actual<=6.283186,"Rect fog solid angle is non-finite or exceeds a hemisphere");
        const double relative=std::abs(actual-expected)/(std::max)(expected,1e-5);
        maximumSolidAngleRelativeError=(std::max)(maximumSolidAngleRelativeError,relative);
        Check(relative<.002,"Rect fog solid angle differs from independent area integration");
    }
    Check(device.GetImmediateGraphicsCommandBuffer().ResetCommandBuffer(false),"Punctual receiver test reset");
    std::cout<<"PUNCTUAL_SHADOW_RECT_FOG_GPU_PASS shadowCases="<<shadowCount<<" fogCases="<<inputs.size()-shadowCount
        <<" legacyAcne="<<legacyAcne<<" planeMaxError="<<maximumPlaneError<<" solidAngleMaxRelativeError="<<maximumSolidAngleRelativeError<<'\n';
}

void VerifyRectShadowPCSSGpu(VansGraphics::VansVKDevice& device)
{
    using namespace VansGraphics;
#ifdef _DEBUG
    struct RestoreRole { VansThreadRole previous=g_CurrentThreadRole; ~RestoreRole(){g_CurrentThreadRole=previous;} } restoreRole;
#endif
    VANS_INIT_RENDER_THREAD();
    Resources resources{device};
    auto logic=device.GetLogicDevice();
    constexpr unsigned size=512,steps=129,groups=12;
    const auto projection=glm::perspective(glm::radians(90.f),1.f,.02f,12.f);
    const auto projectedDepth=[&](float z){const auto clip=projection*glm::vec4(0,0,-z,1);return clip.z/clip.w*.5f+.5f;};
    const float a=-projection[2][2],b=projection[3][2];
    const glm::vec2 unproject(2.f/b,(-1.f-a)/b);
    // 本页外填最近深度，专门检测搜索/过滤跨页；页内是一张独立的平面遮挡。
    std::vector<float> depths(size*size,0.f);
    for(unsigned y=128;y<384;++y)for(unsigned x=128;x<384;++x)
        depths[y*size+x]=x<256?projectedDepth(1.f):1.f;
    // Separate page: a real distant blocker determines the broad footprint,
    // while the receiver's tiny surface relief must not become a second shadow.
    for(unsigned y=0;y<128;++y)for(unsigned x=0;x<128;++x)
        depths[y*size+x]=projectedDepth(x<64?1.f:2.f-.008f*std::sin(float(x+y)));
    std::array<VansPunctualShadowViewGPU,6> cubeViews;
    VansPunctualShadowLightInput cubeLight;cubeLight.type=VansPunctualShadowLightType::Point;
    cubeLight.radius=12;cubeLight.settings.nearPlaneOverride=.02f;
    for(unsigned face=0;face<6;++face)
    {
        VansShadowAtlasBlock block;block.resolution=64;
        auto& view=cubeViews[face];view.worldToShadow=BuildPunctualShadowMatrix(cubeLight,face,block);
        view.atlasScaleBias={64.f/size,64.f/size,float(face*64)/size,416.f/size};
        view.atlasClamp={float(face*64+1.5f)/size,417.5f/size,float(face*64+62.5f)/size,478.5f/size};
        view.depthToInverseZ=unproject;
        for(unsigned y=416;y<480;++y)for(unsigned x=face*64;x<(face+1)*64;++x)
            depths[y*size+x]=face==0?projectedDepth(1.f):1.f;
    }
    depths[448*size+332]=projectedDepth(1.f);
    for(unsigned y=450;y<=452;++y)for(unsigned x=346;x<=348;++x)
        depths[y*size+x]=projectedDepth(1.f);
    Check(resources.rectViews.CreatVulkanBuffer(logic,sizeof(cubeViews),VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),"Rect PCSS cube views allocation");
    Check(resources.rectViews.SetBufferData(cubeViews.data(),0,sizeof(cubeViews)),"Rect PCSS cube views upload");
    Check(resources.depth.CreateVulkanImage(logic,{size,size,1},VK_FORMAT_D32_SFLOAT,1,1,VK_IMAGE_TYPE_2D,
        VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        VK_SAMPLE_COUNT_1_BIT,false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,true,VK_COMPARE_OP_LESS_OR_EQUAL),
        "Rect PCSS depth image allocation");
    Check(resources.depthUpload.CreatVulkanBuffer(logic,depths.size()*sizeof(float),VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),"Rect PCSS upload allocation");
    Check(resources.depthUpload.SetBufferData(depths.data(),0,depths.size()*sizeof(float)),"Rect PCSS depth upload");
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter=sampler.minFilter=VK_FILTER_NEAREST;
    sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    Check(vkCreateSampler(logic,&sampler,nullptr,&resources.rawSampler)==VK_SUCCESS,"Rect PCSS raw sampler");
    std::vector<Input> inputs;
    for(unsigned group=0;group<groups;++group)for(unsigned i=0;i<steps;++i)
    {
        const unsigned geometry=group%4,quality=group/4+1;
        const float z=geometry==2?1.05f:(geometry==3?3.f:2.f);
        Input v{};
        v.matrix[0]=geometry==1?glm::vec4(0,.16f,.016f,0):glm::vec4(.16f,0,0,.016f);
        v.matrix[1]=glm::vec4(129.5f/size,129.5f/size,382.5f/size,382.5f/size);
        v.matrix[2]=glm::vec4(0.f);
        v.position={.38f+.24f*float(i)/float(steps-1),.5f,projectedDepth(z),1.f/z};
        v.normal={0,0,0,float(quality)};v.parameters=glm::vec4(unproject,2.f*z/256.f,0);v.extent={size,size,0,0};
        inputs.push_back(v);
    }
    for(const auto uv:{glm::vec2(.74f,.74f),glm::vec2(.26f,.26f)})
    {
        Input v=inputs[0];v.position.x=uv.x;v.position.y=uv.y;inputs.push_back(v);
    }
    for(int quality=1;quality<=3;++quality)
    {
        Input v=inputs[0];v.matrix[0]={.08f,0,0,.008f};
        v.matrix[1]={1.5f/size,1.5f/size,126.5f/size,126.5f/size};
        v.position={.205f,.125f,projectedDepth(2.f),.5f};
        v.normal.w=float(quality);v.parameters.z=4.f/128.f;inputs.push_back(v);
    }
    const auto singlePageIndex=inputs.size();
    {
        Input v=inputs[0];v.matrix[0]={.3f,0,0,.03f};v.matrix[1]=cubeViews[0].atlasClamp;
        v.position={.0625f,.875f,projectedDepth(2.f),.5f};v.parameters.z=4.f/64.f;
        v.normal.w=2;inputs.push_back(v);
        v.extent.w=1;inputs.push_back(v);
    }
    const auto crossPageIndex=singlePageIndex+1;
    const auto tiltedPageIndex=inputs.size();
    {
        Input v=inputs[crossPageIndex];v.matrix[2].x=1.5f;inputs.push_back(v);
    }
    const auto farPageIndex=inputs.size();
    {
        Input v=inputs[0];const float rayAxis=1.f/.609375f;
        v.position={.0625f+rayAxis*.0625f,.875f+rayAxis/64.f*.0625f,1.001f,0};
        v.extent.z=2;inputs.push_back(v);
    }
    const auto seamStart=inputs.size();
    for(const auto direction:{glm::vec3(1,0,0),glm::vec3(1,1,0),glm::vec3(1,1,1),
        glm::vec3(1,.9999f,0),glm::vec3(.9999f,1,0),glm::vec3(1,.9f,0),
        glm::vec3(1,.8999f,0),glm::vec3(-1,-1,-1),glm::vec3(0)})
    {
        Input v{};v.extent.z=1;v.position=glm::vec4(direction,0);inputs.push_back(v);
    }
    const auto* result=DispatchReceiverContract(resources,inputs,"RectShadowPCSSContract.comp",true);
    std::array<float,groups> transitionWidth{};
    float maximumError=0.f;
    for(unsigned group=0;group<groups;++group)
    {
        float first=-1,last=-1;
        for(unsigned i=0;i<steps;++i)
        {
            const auto index=group*steps+i;const float value=result[index].projection.x;
            Check(std::isfinite(value)&&value>=0.f&&value<=1.f,"Rect PCSS invalid visibility");
            const float radius=(group%4==1?.016f:.16f)*(1.f-inputs[index].position.w);
            const float reference=glm::clamp((inputs[index].position.x-.5f+radius)/(2.f*radius),0.f,1.f);
            maximumError=(std::max)(maximumError,std::abs(reference-value));
            const float tolerance=group/4==0?.14f:(group/4==1?.09f:.07f);
            if(std::abs(reference-value)>=tolerance)
                std::cerr<<"Rect PCSS source coverage: group="<<group<<" sample="<<i<<" expected="<<reference<<" actual="<<value<<'\n';
            Check(std::abs(reference-value)<tolerance,"Rect PCSS differs from independent planar source coverage");
            if(value>.1f&&value<.9f){if(first<0)first=inputs[index].position.x;last=inputs[index].position.x;}
        }
        transitionWidth[group]=last-first;
    }
    for(unsigned first=0;first<groups;first+=4)
    {
        Check(transitionWidth[first]>transitionWidth[first+1]*4.f,"Rect PCSS lost rectangular source orientation");
        Check(transitionWidth[first+2]<transitionWidth[first]*.3f,"Rect PCSS did not harden near contact");
        Check(transitionWidth[first+3]>transitionWidth[first]*1.15f,"Rect PCSS did not soften with blocker separation");
    }
    Check(result[groups*steps].projection.x>.999f&&result[groups*steps+1].projection.x<.001f,"Rect PCSS crossed atlas page boundary");
    for(unsigned index=groups*steps+2;index<singlePageIndex;++index)
        Check(result[index].projection.x>.999f,"Rect PCSS broad filter shadows receiver microgeometry");
    Check(result[singlePageIndex].projection.x<.001f,
        "Rect PCSS single-page control did not reproduce the clipped-kernel hard shadow");
    Check(std::abs(result[crossPageIndex].projection.x-.5f)<1e-5f,
        "Rect PCSS dropped out-of-face taps and collapsed a broad penumbra to a hard shadow");
    Check(std::abs(result[tiltedPageIndex].projection.x-.625f)<1e-5f,
        "Rect PCSS treated an oblique source as a parallel plane or shadowed a source point beyond the blocker");
    Check(result[farPageIndex].projection.x<.001f,
        "Rect PCSS prematurely cleared known occlusion at a face far-plane boundary");
    for(auto index=seamStart;index<inputs.size();++index)
    {
        const auto w=glm::vec3(result[index].projection);
        Check(std::isfinite(w.x)&&std::isfinite(w.y)&&std::isfinite(w.z) &&
            glm::all(glm::greaterThanEqual(w,glm::vec3(0))) && std::abs(w.x+w.y+w.z-1.f)<1e-6f,
            "Rect PCSS seam weights lost normalized coverage");
    }
    Check(glm::length(glm::vec3(result[seamStart].projection)-glm::vec3(1,0,0))<1e-6f &&
        glm::length(glm::vec3(result[seamStart+1].projection)-glm::vec3(.5f,.5f,0))<1e-6f &&
        glm::length(glm::vec3(result[seamStart+2].projection)-glm::vec3(1.f/3.f))<1e-6f &&
        glm::length(result[seamStart+3].projection-result[seamStart+4].projection)<1e-4f &&
        glm::length(result[seamStart+5].projection-result[seamStart+6].projection)<1e-6f &&
        glm::length(result[seamStart+2].projection-result[seamStart+7].projection)<1e-6f,
        "Rect PCSS face or corner transition is discontinuous");
    for(float translation:{0.f,100000.f})
    {
        VansPunctualShadowManager manager(1024,128,2);
        VansPunctualShadowLightInput light;
        light.stableLightId=1;light.type=VansPunctualShadowLightType::Rect;
        light.position={translation,3,-translation};light.direction={0,0,1};
        light.radius=12;light.intensity=100;light.settings.castShadows=true;
        light.settings.nearPlaneOverride=.02f;light.settings.policy=VansShadowPolicy::Hero;
        VansPunctualShadowCameraData camera;
        camera.position=light.position+glm::vec3(0,0,4);camera.forward={0,0,-1};
        manager.PrepareFrame(camera,{light},1);
        Check(manager.GetGPUShadowViews().size()==6,"Rect PCSS cube coverage incomplete");
        const auto& view=manager.GetGPUShadowViews()[4];
        Check(std::abs(view.depthToInverseZ.y-50.f)<1e-5f &&
            std::abs(view.depthToInverseZ.x+view.depthToInverseZ.y-1.f/12.f)<5e-6f,
            "Rect PCSS prepared depth loses precision under world translation");
        Check(std::abs(view.rectSourceAxes.x*view.rectSourceAxes.w-view.rectSourceAxes.y*view.rectSourceAxes.z)>1e-9f,
            "Rect PCSS prepared emitter axes are degenerate");
        const auto originalAxes=view.rectSourceAxes;
        manager.NotifyRenderJobsSubmitted();
        light.halfWidth*=2.f;
        manager.PrepareFrame(camera,{light},2);
        Check(manager.GetRenderJobs().empty(),"Rect source resize redrew unchanged cube depth");
        Check(std::abs(manager.GetGPUShadowViews()[4].rectSourceAxes.x-originalAxes.x*2.f)<1e-6f,
            "Rect source resize left a stale PCSS footprint");
    }
    Check(device.GetImmediateGraphicsCommandBuffer().ResetCommandBuffer(false),"Rect PCSS test reset");
    std::cout<<"RECT_SHADOW_PCSS_GPU_PASS cases="<<inputs.size()<<" planarMaxError="<<maximumError
        <<" widths="<<transitionWidth[0]<<','<<transitionWidth[1]<<','<<transitionWidth[2]<<','<<transitionWidth[3]<<'\n';
}

namespace
{
// 独立参考：将 texel 的光射线与真实世界平面相交，不复写生产梯度公式。
double PlaneDepth(const Input& value,glm::dvec2 uv)
{
    const auto inverse=glm::inverse(glm::dmat4(value.matrix));
    auto start=inverse*glm::dvec4(uv.x*2-1,1-uv.y*2,-1,1);
    auto end=inverse*glm::dvec4(uv.x*2-1,1-uv.y*2,1,1);
    start/=start.w;end/=end.w;
    const glm::dvec3 n(value.normal),p(value.position),a(start),d=glm::dvec3(end)-a;
    return glm::dot(n,p-a)/glm::dot(n,d);
}
}

void VerifyCascadeShadowReceiverGpu(VansGraphics::VansVKDevice& device)
{
    using namespace VansGraphics;
#ifdef _DEBUG
    struct RestoreRole { VansThreadRole previous=g_CurrentThreadRole; ~RestoreRole(){g_CurrentThreadRole=previous;} } restoreRole;
#endif
    VANS_INIT_RENDER_THREAD();
    std::vector<Input> inputs;
    for(const glm::vec3 direction : {glm::vec3(.2f,.8f,.4f),glm::vec3(-.6f,.3f,.7f),glm::vec3(.1f,.1f,-.9f)})
    for(const float radius : {16.f,64.f,256.f})
    for(const float angle : {0.f,30.f,60.f,80.f,87.f,88.f,89.f,89.5f})
    for(const float azimuth : {0.f,.7f,1.4f})
    for(const float sign : {-1.f,1.f})
    {
        const glm::vec3 l=glm::normalize(direction),right=glm::normalize(glm::cross(glm::vec3(0,1,0),l));
        const glm::vec3 up=glm::normalize(glm::cross(l,right)),center(1000,30,-900);
        Input value{};
        value.matrix=glm::ortho(-radius,radius,-radius,radius,-4*radius,4*radius)*glm::lookAt(center+l*radius,center,up);
        value.position=glm::vec4(center+right*(radius*.13f)+up*(radius*.17f),1);
        const float a=glm::radians(angle);
        value.normal=glm::vec4(sign*(l*std::cos(a)+(right*std::cos(azimuth)+up*std::sin(azimuth))*std::sin(a)),0);
        const float texel=2*radius/2048;
        value.parameters={texel,1/(8*radius),texel*.25f,0};value.extent={2048,2048,0,0};inputs.push_back(value);
    }
    Resources resources{device};
    const auto* results=DispatchReceiverContract(resources,inputs,"CascadeShadowReceiverContract.comp");
    const std::array<glm::dvec2,4> offsets{{{-2,-1},{0,0},{1,2},{2,-2}}};
    double maximumError=0,maximumNormalTexelError=0;std::size_t previousMissed=0;
    for(std::size_t i=0;i<inputs.size();++i)
    {
        const auto& value=inputs[i];const auto& result=results[i];
        Check(result.projection.w==1,"CSM test point must be inside cascade");
        Check(result.gradientBiasClearance.z<=value.parameters.x*value.parameters.y*.51f+3e-7f,"CSM numeric bias must stay sub-texel");
        glm::dvec3 axis(value.matrix[0][2],value.matrix[1][2],value.matrix[2][2]);axis=-glm::normalize(axis);
        const double cosine=(std::min)(std::abs(glm::dot(glm::normalize(glm::dvec3(value.normal)),axis)),1.0);
        const double normalTexelScale=cosine/(value.parameters.x*value.parameters.y);
        const glm::dvec2 uv(result.projection),resolution(value.extent);
        for(std::size_t j=0;j<offsets.size();++j)
        {
            const double reference=PlaneDepth(value,uv+offsets[j]/resolution);
            const double reconstructed=result.depths[j]+double(result.gradientBiasClearance.z)+double(result.gradientBiasClearance.w);
            maximumError=(std::max)(maximumError,std::abs(reference-reconstructed));
            const double normalTexelError=std::abs(reference-reconstructed)*normalTexelScale;
            maximumNormalTexelError=(std::max)(maximumNormalTexelError,normalTexelError);
            // 掠射角的光深度条件数很高，按实际几何法线距离限制为 0.01 texel。
            Check(std::isfinite(reconstructed)&&normalTexelError<.01,"CSM slope/UV/depth reconstruction differs from ray-plane intersection");
            const auto sample=uv+(offsets[j]+glm::dvec2(.37,-.31))/resolution;
            const auto base=glm::floor(sample*resolution-.5);
            for(int y=0;y<2;++y)for(int x=0;x<2;++x)
                Check((result.comparisons[j]-PlaneDepth(value,(base+glm::dvec2(x,y)+.5)/resolution))*normalTexelScale<=.01,"CSM hardware footprint reintroduces planar acne");
        }
        const double gap=value.parameters.x*value.parameters.y*.75/cosine;
        const double blocker=PlaneDepth(value,uv)-gap;
        Check(blocker<result.depths[1],"CSM bias loses a blocker separated by 0.75 texel along the geometric normal");
        const double slope=(std::min)(std::sqrt(1-cosine*cosine)/cosine,4.0);
        const double oldBias=value.parameters.x*value.parameters.y*1.5*(1+.75*slope);
        if(gap<oldBias)++previousMissed;
    }
    Check(previousMissed>0,"CSM test must reject the previous bias algorithm");
    Check(device.GetImmediateGraphicsCommandBuffer().ResetCommandBuffer(false),"CSM test reset");
    std::cout<<"CSM_RECEIVER_GPU_PASS cases="<<inputs.size()<<" rayPlaneMaxError="<<maximumError<<" normalTexelMaxError="<<maximumNormalTexelError<<" previousBiasMissed="<<previousMissed<<'\n';
    std::vector<Input> contactInputs;
    const std::array<glm::vec3,3> directions{{glm::normalize(glm::vec3(.7f,.2f,.1f)),glm::normalize(glm::vec3(-.5f,.1f,.9f)),{0,0,1}}};
    for(float fov : {45.f,75.f})for(float depth : {.5f,2.f,20.f,80.f})
    for(float x : {0.f,.4f})for(unsigned direction=0;direction<3;++direction)
    for(float distance : {.25f,1.75f})for(glm::vec3 normal : {glm::vec3(0,1,0),glm::normalize(glm::vec3(.3f,.8f,.1f))})
    {
        Input value{};value.matrix=glm::perspective(glm::radians(fov),16.f/9.f,.01f,1000.f);
        value.matrix[2][0]=.0007f;value.matrix[2][1]=-.0004f;
        value.position={x*depth,-.2f*depth,-depth,1};value.normal=glm::vec4(normal,0);
        value.parameters={.005f,distance,.01f,0};value.extent={1920,1080,direction,0};contactInputs.push_back(value);
    }
    auto invalid=contactInputs.front();invalid.parameters.y=0;contactInputs.push_back(invalid);
    Resources contactResources{device};
    const auto* contactResults=DispatchReceiverContract(contactResources,contactInputs,"ContactShadowRayContract.comp");
    double maximumProjectionError=0,maximumPlaneError=0;std::size_t validRays=0;
    const std::array<double,4> fractions{{0,.33,.67,1}};
    for(std::size_t i=0;i<contactInputs.size();++i)
    {
        const auto& value=contactInputs[i];const auto& output=contactResults[i];
        if(output.gradientBiasClearance.y==0)continue;
        ++validRays;
        Check(output.gradientBiasClearance.x>=.5f,"Contact ray must cover at least half a pixel");
        Check(output.comparisons.w<=value.parameters.y+1e-5,"Contact clipping exceeded maximum world distance");
        const glm::dvec3 start=glm::dvec3(value.position)+glm::dvec3(value.normal)*double(value.parameters.x);
        const glm::dvec3 end=start+glm::dvec3(directions[value.extent.z])*double(output.comparisons.w);
        const auto startClip=glm::dmat4(value.matrix)*glm::dvec4(start,1);
        const auto endClip=glm::dmat4(value.matrix)*glm::dvec4(end,1);
        const auto depthAt=[&](double fraction)
        {
            const double k=(1-fraction)/startClip.w+fraction/endClip.w;
            const glm::dvec3 point=((1-fraction)*start/startClip.w+fraction*end/endClip.w)/k;
            return -point.z;
        };
        uint32_t expectedIntervalMask=0;
        const std::array<float,4> sceneOffsets{{-.04f,.12f,-.2f,0}};
        for(std::size_t j=0;j<fractions.size();++j)
        {
            const glm::dvec3 point=glm::dvec3(value.position)+glm::dvec3(value.normal)*double(value.parameters.x)+
                glm::dvec3(directions[value.extent.z])*double(output.comparisons[j]);
            const auto clip=glm::dmat4(value.matrix)*glm::dvec4(point,1);
            const glm::dvec2 expectedUV(clip.x/clip.w*.5+.5,.5-clip.y/clip.w*.5);
            const auto uv=glm::mix(glm::dvec2(output.projection),glm::dvec2(output.projection.z,output.projection.w),fractions[j]);
            const double error=glm::length(expectedUV-uv);
            maximumProjectionError=(std::max)(maximumProjectionError,error);
            Check(error<2e-5&&std::abs(-point.z-output.depths[j])<2e-5,"Contact DDA differs from independent world-point projection");
            Check(output.depths[j]>=value.parameters.z*.999f,"Contact ray crossed the near plane");
            Check(uv.x>=-1e-5&&uv.y>=-1e-5&&uv.x<=1.00001&&uv.y<=1.00001,"Contact ray escaped the clipped viewport");
            const double distance=glm::dot(glm::dvec3(value.normal),point-glm::dvec3(value.position));
            const double planeError=std::abs(distance-output.planeDistances[j]);
            maximumPlaneError=(std::max)(maximumPlaneError,planeError);
            Check(planeError<2e-5,"Contact receiver-plane rejection differs from geometric distance");
            const double a=depthAt((std::max)(fractions[j]-.03,0.0));
            const double b=depthAt((std::min)(fractions[j]+.03,1.0));
            for(std::size_t k=0;k<sceneOffsets.size();++k)
            {
                const float sceneDepth=output.depths[j]+sceneOffsets[k];
                if((std::max)(a,b)>sceneDepth+.001f && (std::min)(a,b)<sceneDepth+.08f)
                    expectedIntervalMask|=1u<<uint32_t(j*4+k);
            }
        }
        Check(uint32_t(output.gradientBiasClearance.z)==expectedIntervalMask,"Contact homogeneous interval differs from world-ray depth slab intersection");
    }
    Check(validRays>0&&contactResults[contactInputs.size()-1].gradientBiasClearance.y==0,"Contact zero-length ray must exit");
    Check(device.GetImmediateGraphicsCommandBuffer().ResetCommandBuffer(false),"Contact test reset");
    std::cout<<"CONTACT_RAY_GPU_PASS cases="<<contactInputs.size()<<" valid="<<validRays<<" projectionMaxError="<<maximumProjectionError<<" planeMaxError="<<maximumPlaneError<<'\n';

}

namespace
{
struct DepthView
{
    std::string name;
    VkDescriptorImageInfo image;
    glm::uvec4 rect;
    uint32_t covered = 0;
    std::vector<uint32_t> mask;
    uint32_t Words() const { return (rect.z * rect.w + 31u) / 32u; }
    VkDeviceSize offset = 0;
};

// 只通过已有的只读视图采样。局部光只统计已发布的面，图集的空白页没有有效深度。
class ReadDepthCoverage final : public IVansRenderThreadTransaction
{
public:
    explicit ReadDepthCoverage(std::vector<DepthView>& result) : views(result) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        auto& passes = *VansRenderPassManager::GetInstance();
        auto sampler = passes.GetCascadeShadowSampler();
        const auto add = [&](const std::string& name, VkImageView view, VkExtent3D size) {
            views.push_back({name, {sampler, view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                {0, 0, size.width, size.height}});
        };
        auto& depth = passes.GetDepth(device.GetCurrentGBufferTargetSlot());
        add("main", depth.GetImageView(), depth.GetImageDimension());
        views.back().image.imageLayout = depth.GetImageLayout();
        const auto& cascades = passes.GetShadowMap().GetImageCreateInfo();
        for (unsigned layer = 0; layer < cascades.arrayLayers; ++layer)
            add("cascade" + std::to_string(layer), passes.GetCascadeShadowLayerView(layer), cascades.extent);
        const auto atlas = passes.GetPunctualShadowRawDescriptorInfos(sampler);
        const auto snapshot = device.RequestPunctualShadowDebugSnapshot();
        Check(snapshot && snapshot->statistics.residentViews, "Missing resident point-light shadow views");
        for (const auto& light : snapshot->lights)
            for (unsigned face = 0; face < light.activeBlocks.size(); ++face)
            {
                const auto& block = light.activeBlocks[face];
                // 调试信息在提交前发布，重绘的面当时仍标为失效。这里已等待提交完成，检查真实分配区。
                if (!block.IsValid()) continue;
                Check(block.resolution && block.x + block.resolution <= snapshot->atlasSize &&
                    block.y + block.resolution <= snapshot->atlasSize, "Punctual view outside atlas");
                views.push_back({"light" + std::to_string(light.stableLightId) + "." + std::to_string(face),
                    atlas.at(block.atlasIndex), {block.x, block.y, block.resolution, block.resolution}});
            }

        Resources resources{device};
        auto logic = device.GetLogicDevice();
        auto& buffer = resources.output;
        VkDeviceSize bytes = 0;
        for (auto& v : views)
        {
            v.offset = bytes;
            bytes += ((v.Words() + 5u) * sizeof(uint32_t) + 255u) & ~VkDeviceSize(255);
        }
        Check(buffer.CreatVulkanBuffer(logic, bytes, VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && buffer.PersistentMap(),
            "Coverage counter storage");
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        const std::vector<VkDescriptorSetLayoutBinding> bindings{
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
        Check(descriptors->CreateDesciptorSetLayout(bindings, resources.layout) &&
            descriptors->AllocateDescriptorSet(std::vector<VkDescriptorSetLayout>(views.size(), resources.layout), resources.sets),
            "Coverage descriptor allocation");
        descriptors->BeginDescriptorUpdate();
        for (size_t i = 0; i < views.size(); ++i)
        {
            const glm::uvec4 data[] = {views[i].rect, glm::uvec4(0)};
            Check(buffer.SetBufferData(data, views[i].offset, sizeof(data)), "Coverage counter initialization");
            descriptors->WriteImageDescriptor(resources.sets[i], 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {views[i].image});
            descriptors->WriteBufferDescriptor(resources.sets[i], 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{buffer.GetNativeBuffer(), views[i].offset, (views[i].Words() + 5u) * sizeof(uint32_t)}});
        }
        descriptors->CommitDescriptorUpdates();
        resources.shader.SetArtifactRoot(std::filesystem::current_path() / "Library/Artifacts/Shaders");
        Check(resources.shader.InitShader(logic, "Source/Tests/Shaders",
            {{VK_SHADER_STAGE_COMPUTE_BIT, "MaterialDepthCoverage.comp"}}), "Depth coverage shader");
        auto& cmd = device.GetImmediateGraphicsCommandBuffer();
        Check(cmd.ResetCommandBuffer(false) && cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),
            "Coverage command begin");
        cmd.EnsureComputeShader(resources.shader, {resources.layout});
        for (size_t i = 0; i < views.size(); ++i)
            cmd.DispatchCompute(resources.shader, (views[i].Words() + 63) / 64, 1, 1, {resources.sets[i]});
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {barrier});
        Check(cmd.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), logic,
            {cmd.GetVKCommandBuffer()}, {}, {}, cmd.m_CommandBufferFinishSubmitFence, true), "Coverage command submission");
        buffer.InvalidateMappedRange(0, buffer.GetBufferSize());
        for (size_t i = 0; i < views.size(); ++i)
        {
            auto& v = views[i];
            const auto* row = static_cast<const uint32_t*>(buffer.GetMappedPtr()) + v.offset / sizeof(uint32_t);
            Check(!row[4], "Non-finite or out-of-range depth");
            v.mask.assign(row + 5, row + 5 + v.Words());
            for (auto bits : v.mask) v.covered += static_cast<uint32_t>(std::bitset<32>(bits).count());
        }
        return true;
    }
private:
    std::vector<DepthView>& views;
};
}

void VerifyMaterialCoverageGpu(VansGraphics::VansVKDevice& device, const char* project)
{
    using namespace VansGraphics;
    using Value = Vans::VansSerializedValue;
    VansTests::ScenePreviewFixture fixture(device);
    fixture.Load(project, {}, true);
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto& scene = fixture.scene;
    auto view = fixture.camera.CaptureView();
    view.pose.position = {0,0,-4};
    view.pose.rotationDegrees = Vans::VansCameraLookRotation({0,0,1},{0,1,0});
    view.lens.fieldOfView = 60.f;
    fixture.camera.ApplyView(view);
    fixture.camera.NotifyCameraCut();
    VansDrawRequest draw;
    draw.world = &scene;
    draw.sceneEpoch = scene.GetRenderSceneEpoch();
    draw.mesh = "dcc01151-b1e4-4c7b-82f7-f1db880431e5";
    draw.material = "981b618f-5378-44ea-b351-b75fd32d1162";
    draw.mode = VansDrawMode::Instanced;
    draw.castShadows = true;
    for (float x : {-1.7f, 1.7f})
        draw.instances.emplace_back().transform = glm::scale(glm::translate(glm::mat4(1.f), glm::vec3(x,0,0)), glm::vec3(.36f));
    auto* material = static_cast<VansMaterial*>(scene.FindMaterialAsset(draw.material));
    Check(material && material->m_Lit && !material->m_Lit->m_AlphaTestEnabled, "Expected shared, unclipped Lit");
    const auto programs = [&] {
        return std::array<VansGraphicsShader*, 3>{material->GetPassShader(VansPass::GBUFFER),
            material->GetPassShader(VansPass::SHADOW), material->GetPassShader(VansPass::PUNCTUAL_SHADOW)};
    };
    const auto original = programs();
    Check(original[0] && original[1] && original[2], "Missing depth usage");
    const auto frame = [&](bool submit, const Value& edit) {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        VansTimer::Update();
        scene.BeginDrawFrame();
        std::string error;
        if (submit) VansTests::Check(scene.SubmitDraw(draw, error), error);
        // 截止前编辑，已提交的实例必须同时读取新值。
        if (!edit.IsNull()) VansTests::Check(VansSceneMaterialBuilder::EditSession(scene, *material, edit, {}, error), error);
        device.RequestPunctualShadowDebugSnapshot();
        Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
            fixture.renderer.WaitForIdle(), "Coverage frame submission");
        Check(original == programs(), "Alpha change replaced graphics programs");
    };
    const auto read = [&](const char* label) {
        std::vector<DepthView> result;
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ReadDepthCoverage>(result)),
            "Coverage readback transaction");
        std::cout << "DEPTH_COVERAGE " << label;
        for (const auto& v : result) std::cout << ' ' << v.name << '=' << v.covered;
        std::cout << std::endl;
        return result;
    };
    for (int n = 0; n < 5; ++n) frame(false, Value::Null());
    const auto baseline = read("baseline");
    frame(true, Value::Null());
    const auto solid = read("solid");
    const auto compiles = Vans::VansShaderArtifactCache::Get().GetStats().compiles;
    frame(true, Value::Object({{"alphaTest",Value::Bool(true)}, {"alphaCutoff",Value::Float(.5f)}}));
    const auto clipped = read("clipped");
    frame(true, Value::Object({{"alphaTest",Value::Null()}, {"alphaCutoff",Value::Null()}}));
    const auto restored = read("restored");
    frame(false, Value::Null());
    const auto persistent = read("persistent");
    Check(compiles == Vans::VansShaderArtifactCache::Get().GetStats().compiles, "Depth changes caused a compile");
    Check(solid.size() == baseline.size() && solid.size() == clipped.size() && solid.size() == restored.size() && solid.size() == persistent.size(),
        "Depth view count changed");
    unsigned cascades = 0, faces = 0, submittedFaces = 0;
    for (size_t i = 0; i < solid.size(); ++i)
    {
        const auto& v = solid[i];
        Check(v.name == baseline[i].name && v.name == clipped[i].name && v.name == restored[i].name && v.name == persistent[i].name, "Depth view changed");
        VansTests::Check(v.mask == restored[i].mask, v.name + ": restored coverage mismatch");
        VansTests::Check(baseline[i].mask == persistent[i].mask, v.name + ": transient caster retained");
        Check(v.mask.size() == clipped[i].mask.size() && v.mask.size() == persistent[i].mask.size(), "Depth size changed");
        for (size_t j = 0; j < v.mask.size(); ++j)
            Check(((clipped[i].mask[j] | persistent[i].mask[j]) & ~v.mask[j]) == 0, "Unexpected new depth writes");
        const bool cut = v.covered > clipped[i].covered;
        const bool gone = v.covered > persistent[i].covered;
        if (v.name == "main") Check(cut && gone && clipped[i].covered, "Main depth did not follow alpha and submission");
        else if (v.name.front() == 'c') cascades += cut;
        else { faces += cut; submittedFaces += gone; }
    }
    Check(cascades == 3 && faces >= 2 && submittedFaces >= 2, "Missing changes on cascade or point-light depth");
    std::cout << "MATERIAL_DEPTH_COVERAGE_PASS cascades=" << cascades << " faces=" << faces
        << " transientFaces=" << submittedFaces << " newCompiles=0 restored=1\n";
}
