#define VK_NO_PROTOTYPES
#include "CascadeShadowGpuContractTests.h"
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDescriptorManager.h"
#include "../EngineCore/RenderCore/VulkanCore/VansShader.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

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
    }
};


const Output* DispatchReceiverContract(Resources& resources,const std::vector<Input>& inputs,const char* shaderFile)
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
    const std::vector<VkDescriptorSetLayoutBinding> bindings{{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
    Check(descriptors->CreateDesciptorSetLayout(bindings,resources.layout)&&descriptors->AllocateDescriptorSet({resources.layout},resources.sets),"CSM test descriptors");
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteBufferDescriptor(resources.sets[0],0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{resources.input.GetNativeBuffer(),0,resources.input.GetBufferSize()}});
    descriptors->WriteBufferDescriptor(resources.sets[0],1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{resources.output.GetNativeBuffer(),0,resources.output.GetBufferSize()}});
    descriptors->CommitDescriptorUpdates();
    resources.shader.SetArtifactRoot(std::filesystem::current_path()/"Library/Artifacts/Shaders");
    Check(resources.shader.InitShader(logic,"Source/Tests/Shaders",{{VK_SHADER_STAGE_COMPUTE_BIT,shaderFile}}),"CSM production helper shader load");
    auto& command=device.GetImmediateGraphicsCommandBuffer();
    Check(command.ResetCommandBuffer(false)&&command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"CSM test begin");
    command.EnsureComputeShader(resources.shader,{resources.layout});
    command.DispatchCompute(resources.shader,uint32_t((inputs.size()+31)/32),1,1,resources.sets);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{barrier});
    Check(command.EndCommandBufferRecord()&&VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),logic,
        {command.GetVKCommandBuffer()},{},{},command.m_CommandBufferFinishSubmitFence,true),"CSM test submit");
    resources.output.InvalidateMappedRange(0,resources.output.GetBufferSize());
    return static_cast<const Output*>(resources.output.GetMappedPtr());
}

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
