#define VK_NO_PROTOTYPES
#include "MaterialTestSurface.h"
#include "EditorPresentationGpuContractTests.h"
#include <limits>
#include "EditorScenePreviewFixture.h"
#include "../EngineCore/RenderCore/Animation/VansAnimationRenderBinding.h"
#include "../EngineCore/AnimationCore/VansAnimationController.h"
#include "AnimationScenePreviewContractTests.h"
#include "../EditorBackend/Vulkan/VansGUIVulkanBackEnd.h"
#include "../EditorBackend/Vulkan/VansGUIVulkanSurface.h"
#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#include "../EngineCore/RenderCore/VulkanCore/VansRenderPass.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/RenderCore/CloudCore/VansVolumetricCloudSystem.h"
#include "../EngineCore/RenderCore/AtmosphereCore/VansNearMediaSystem.h"
#include "../EngineCore/RenderCore/AtmosphereCore/VansAtmosphereSystem.h"
#include "../EngineCore/RenderCore/WaterCore/VansWaterSystem.h"
#include "../EngineCore/PcgCore/VansPcgSplineField.h"
#include "../EngineCore/VansTimer.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/SceneRuntime/VansRuntimeComponentTypes.h"
#include "../EngineCore/SceneRuntime/Transform/VansTransformStore.h"
#include "../EngineCore/TimelineCore/VansTimelineSerialization.h"
#include "../EngineCore/AudioCore/VansAudioSystem.h"
#include "../EngineCore/GameplayActionCore/VansGameplayRuntime.h"
#include "../EngineCore/TimelineRuntime/Events/VansTimelineRuntimeEvents.h"
#include "../EngineCore/EventCore/VansEventBus.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <array>
#include <atomic>
#include <string_view>
#include <cstdlib>
#include <unordered_set>
#include <thread>

namespace VansGraphics
{
// 测试只读私有合成结果，不新增 Editor 业务 API 或运行时导出接口。
struct VansGUIVulkanPresentationTestAccess
{
    static std::size_t Count(const VansGraphicsGUIBackEnd& gui) { return gui.m_Viewports.size(); }
    static void Capture(VansGraphicsGUIBackEnd& gui, const std::filesystem::path& path, ImGuiID viewportId = 0)
    {
        using VansTests::Check;
        auto state = viewportId ? gui.m_Viewports.at(viewportId) : gui.m_MainViewport;
        auto& surface = *state->surface;
        auto& frame = surface.m_Frames[(surface.m_FrameIndex + surface.FrameCount - 1) % surface.FrameCount];
        Check(surface.m_ReportedFirstPresent && !surface.m_Failed, "Editor-owned presentation has not succeeded");
        auto& device = surface.m_Backend; auto logic = device.GetLogicDevice(); auto queue = device.GetGraphicsQueue();
        VansVKBuffer readback; VansVKCommandBuffer command; VkFence complete = VK_NULL_HANDLE;
        struct Cleanup { VkDevice& device; VansVKBuffer& buffer; VansVKCommandBuffer& command; VkFence& complete;
            ~Cleanup() { vkDeviceWaitIdle(device); if (complete) vkDestroyFence(device, complete, nullptr); command.DestroyVulkanCommandBuffer(device); buffer.DestroyVulkanBuffer(device); }
        } cleanup{logic, readback, command, complete};
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        Check(vkCreateFence(logic, &fence, nullptr, &complete) == VK_SUCCESS, "GUI readback fence");
        const auto size = static_cast<VkDeviceSize>(frame.width) * frame.height * 4;
        Check(readback.CreatVulkanBuffer(logic, size, VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && readback.PersistentMap(), "GUI readback allocation");
        CommandBufferCreateParams create{VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        Check(command.CreateVulkanCommandBuffer(device, device.GetGraphicsQueueFamilyIndex(), create) &&
            command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "GUI readback command");
        VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {frame.width, frame.height, 1};
        vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(), frame.composition.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            readback.GetNativeBuffer(), 1, &copy);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{host});
        Check(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(queue,logic,{command.GetVKCommandBuffer()},
            {},{},complete,true), "GUI readback submit");
        readback.InvalidateMappedRange(0,size);
        const auto* bytes = static_cast<const unsigned char*>(readback.GetMappedPtr());
        std::vector<unsigned char> rgb(static_cast<size_t>(frame.width) * frame.height * 3);
        const bool bgra = surface.m_Format.format == VK_FORMAT_B8G8R8A8_SRGB;
        for (size_t pixel=0;pixel<rgb.size()/3;++pixel)
        { rgb[pixel*3]=bytes[pixel*4+(bgra?2:0)];rgb[pixel*3+1]=bytes[pixel*4+1];rgb[pixel*3+2]=bytes[pixel*4+(bgra?0:2)]; }
        const auto red=(static_cast<size_t>(4)*frame.width+4)*3;
        const auto green=(static_cast<size_t>(frame.height/2)*frame.width+frame.width-4)*3;
        Check(rgb[red]==255 && rgb[red+1]==0 && rgb[red+2]==0, "GUI composition lost red header or changed sRGB conversion");
        Check(rgb[green]==0 && rgb[green+1]==255 && rgb[green+2]==0, "GUI composition geometry does not match native framebuffer extent");
        std::ofstream output(path,std::ios::binary);output<<"P6\n"<<frame.width<<' '<<frame.height<<"\n255\n";
        output.write(reinterpret_cast<const char*>(rgb.data()),static_cast<std::streamsize>(rgb.size()));
        Check(bool(output),"GUI capture write failed");
        std::cout<<"EDITOR_GUI_COMPOSITION_CAPTURE_PASS extent="<<frame.width<<'x'<<frame.height<<" color_and_geometry=exact\n";
    }
};
}

namespace
{
using namespace VansGraphics;
using VansTests::Check;

struct NativeWindow final : INativeWindowProvider
{
    GLFWwindow* handle = nullptr;
    void* GetNativeWindowHandle() const override { return handle; }
    ~NativeWindow() { if (handle) glfwDestroyWindow(handle); glfwTerminate(); }
};

struct GuiHarness
{
    VansTests::ScenePreviewFixture& fixture;
    VansGraphicsGUIBackEnd backend;
    std::uint64_t normalRegistration = 0;
    unsigned diagnosticDraws = 0;
    ImGuiID toolViewport = 0;
    bool showTool = false, toolDetached = true;
    ImVec2 toolSize{360, 240};
    explicit GuiHarness(VansTests::ScenePreviewFixture& fixture, GLFWwindow* window) : fixture(fixture)
    {
        ImGui::CreateContext(); ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_ViewportsEnable | ImGuiConfigFlags_DockingEnable;
        m_GUIBackEnd = &backend;
        try
        {
            backend.InitBackEnd(fixture.device, window, fixture.renderer);
            Check(fixture.renderer.ExecuteRenderThreadTransaction(backend.CreateRenderThreadInitialization()), "GUI renderer initialization failed");
        }
        catch (...)
        {
            backend.DestroyPlatformWindows();
        fixture.renderer.ExecuteRenderThreadTransaction(backend.CreateRenderThreadShutdown());
            backend.ShutdownBackEnd();m_GUIBackEnd=nullptr;ImGui::DestroyContext();throw;
        }
    }
    ~GuiHarness()
    {
        fixture.renderer.WaitForIdle();
        fixture.api.ReleaseRuntimePreviewResources();
        fixture.renderer.WaitForIdle();
        backend.DestroyPlatformWindows();
        fixture.renderer.ExecuteRenderThreadTransaction(backend.CreateRenderThreadShutdown());
        backend.ShutdownBackEnd();
        m_GUIBackEnd = nullptr;
        ImGui::DestroyContext();
    }
    std::unique_ptr<IVansRenderFrameOverlay> Draw()
    {
        backend.BeginFrame(); ImGui_ImplGlfw_NewFrame(); ImGui::NewFrame();
        auto* main = ImGui::GetMainViewport();
        const auto origin = main->Pos;
        const auto point = [origin](float x, float y) { return ImVec2(origin.x+x, origin.y+y); };
        auto* draw = ImGui::GetBackgroundDrawList();const auto size = ImGui::GetIO().DisplaySize;
        draw->AddRectFilled(origin, point(size.x,16), IM_COL32(255,0,0,255));
        const auto preview = fixture.api.GetViewportPreview(0);
        Check(preview.texture && preview.width && preview.height, "Scene viewport output unavailable to Editor GUI");
        draw->AddImage(preview.texture, point(0,24), point(size.x,size.y));
        if (!normalRegistration)
            for (const auto& source : fixture.api.QueryAvailableRenderTextures({}))
                if (source.resourceKey == "gbuffer.normal")
                {
                    Vans::EditorAPI::RenderTexturePreviewViewSpec view; view.opaque = true;
                    const auto registered = fixture.api.RegisterRenderTexturePreview(source.resourceKey, view);
                    Check(registered.accepted, "Normal preview registration failed");
                    normalRegistration = registered.registration;
                    break;
                }
        for (const auto& diagnostic : fixture.api.QueryRegisteredRenderTexturePreviews())
            if (diagnostic.registration == normalRegistration && diagnostic.texture)
            {
                draw->AddImage(diagnostic.texture, point(16,32), point(160,112));
                ++diagnosticDraws;
            }
        draw->AddRectFilled(point(size.x-8,0),point(size.x,size.y),IM_COL32(0,255,0,255));
        if (showTool)
        {
            ImGui::SetNextWindowPos(point(toolDetached ? size.x+32 : 32, 48), ImGuiCond_Always);
            ImGui::SetNextWindowSize(toolSize, ImGuiCond_Always);
            if (!toolDetached) ImGui::SetNextWindowViewport(main->ID);
            ImGui::Begin("Detached output contract", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar);
            auto* viewport = ImGui::GetWindowViewport();toolViewport = viewport->ID;
            auto* toolDraw = ImGui::GetWindowDrawList();
            const auto pos = ImGui::GetWindowPos(), extent = ImGui::GetWindowSize();
            toolDraw->AddImage(preview.texture,{pos.x,pos.y+24},{pos.x+extent.x,pos.y+extent.y});
            for (const auto& diagnostic : fixture.api.QueryRegisteredRenderTexturePreviews())
                if (diagnostic.registration == normalRegistration && diagnostic.texture)
                    toolDraw->AddImage(diagnostic.texture,{pos.x+16,pos.y+32},{pos.x+160,pos.y+112});
            toolDraw->AddRectFilled(pos,{pos.x+extent.x,pos.y+24},IM_COL32(255,0,0,255));
            toolDraw->AddRectFilled({pos.x+extent.x-8,pos.y},{pos.x+extent.x,pos.y+extent.y},IM_COL32(0,255,0,255));
            ImGui::End();
        }
        ImGui::Render();return backend.CaptureDrawData(ImGui::GetDrawData());
    }
};
class CaptureComposition final : public IVansRenderThreadTransaction
{
public:
    CaptureComposition(VansGraphicsGUIBackEnd& backend,std::filesystem::path path, ImGuiID viewportId = 0):backend(backend),path(std::move(path)),viewportId(viewportId){}
    bool Execute(VansGraphicsDevice&) override { VansGUIVulkanPresentationTestAccess::Capture(backend,path,viewportId);return true; }
private:
    VansGraphicsGUIBackEnd& backend;std::filesystem::path path; ImGuiID viewportId;
};

struct CameraCullingFrame
{
    std::unordered_set<uint64_t> packets;
    VansMainCameraVisibilityDebugSnapshot visibility;
    size_t frustumRejected = 0;
};

class ReadCameraCullingFrame final : public IVansRenderThreadTransaction
{
public:
    ReadCameraCullingFrame(VansScene& scene, CameraCullingFrame& output, bool includeCulledNodes)
        : scene(scene), output(output), includeCulledNodes(includeCulledNodes) {}

    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        output.visibility = device.CaptureMainCameraVisibilityDebugSnapshot(includeCulledNodes);
        for (const auto& packet : scene.GetOpaqueDrawSubmissionScratch().packets)
            if (packet.mainCameraProxy.IsValid())
                output.packets.insert(MakeRenderProxyStableId(packet.mainCameraProxy));
        const auto& view = device.GetCurrentRenderViewSnapshot();
        const VansRenderClipFrustum frustum(view.projection * view.view);
        for (const auto& input : device.GetCurrentRenderSceneSnapshot().mainCameraCull.Inputs())
        {
            if (input.cullClass != VansMainCameraCullClass::Opaque)
                continue;
            const auto data = device.ResolveCurrentMainCameraCullData(input);
            if (!data.bounds || !data.bounds->IsValid() || frustum.Intersects(*data.bounds))
                continue;
            ++output.frustumRejected;
            Check(output.packets.count(MakeRenderProxyStableId(input.proxy)) == 0,
                "Frustum-rejected object remained in opaque submission");
        }
        return true;
    }

private:
    VansScene& scene;
    CameraCullingFrame& output;
    bool includeCulledNodes;
};

class CheckSceneFrameSelection final : public IVansRenderThreadTransaction
{
public:
    CheckSceneFrameSelection(VansScene& scene, std::uint32_t& deviceSlot, const char* stage)
        : scene(scene), deviceSlot(deviceSlot), stage(stage) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        deviceSlot = static_cast<VansVKDevice&>(backend).GetFrameResourceSlot();
        const auto& globals = scene.GetGlobalDescriptorSets();
        const auto selected = std::find(globals.begin(), globals.end(), scene.GetGlobalDescriptorSet());
        Check(selected != globals.end(), "Scene has no selected Global descriptor replica");
        const auto sceneSlot = static_cast<std::uint32_t>(selected - globals.begin());
        const auto expected = scene.GetDecalPassDescriptorSet(sceneSlot);
        Check(expected && !scene.GetDecalRenderNodes().empty(), "Decal reload fixture is empty");
        std::cout << "EDITOR_SCENE_FRAME_SELECTION stage=" << stage << " device_slot=" << deviceSlot
            << " scene_slot=" << sceneSlot << " decal_nodes=" << scene.GetDecalRenderNodes().size() << '\n';
        return true;
    }
private:
    VansScene& scene;
    std::uint32_t& deviceSlot;
    const char* stage;
};

void ReloadEditorFixture(VansTests::ScenePreviewFixture& fixture, Vans::EditorAPI::RuntimeSceneLoadMode mode)
{
    Check(fixture.renderer.WaitForIdle(), "Reload could not retire the preceding frame");
    fixture.api.ReleaseRuntimePreviewResources();
    const auto path = std::filesystem::path(fixture.project.GetPathResolver().GetProjectRoot()) /
        fixture.project.GetSceneManager().GetDefaultScenePath();
    auto document = Vans::VansSceneDocumentLoader::Load(path,
        Vans::VansPrefabEditService::Lookup(fixture.api), fixture.api.GetSceneProjectIdentity());
    Check(bool(document), "Reload document expansion failed");
    Vans::EditorAPI::RuntimeSceneLoadRequest request;
    request.document = document.document->CreateRuntimeSnapshot();
    request.mode = mode;
    Check(fixture.api.LoadRuntimeScene(request).success && fixture.scene.IsSceneReady(), "Editor fixture scene reload failed");
}

struct Validation final
{
    std::atomic<unsigned> errors{0};
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    PFN_vkDestroyDebugUtilsMessengerEXT destroy = nullptr;

    static VKAPI_ATTR VkBool32 VKAPI_CALL Report(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void* context)
    {
        if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
        {
            ++static_cast<Validation*>(context)->errors;
            std::cerr << "[EditorPresentationValidation] " << data->pMessage << '\n';
        }
        return VK_FALSE;
    }
    explicit Validation(VansVKDevice& device) : instance(device.GetInstance())
    {
        const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        Check(create && destroy, "Vulkan validation messenger functions unavailable");
        VkDebugUtilsMessengerCreateInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
        info.pfnUserCallback = Report; info.pUserData = this;
        Check(create(instance, &info, nullptr, &messenger) == VK_SUCCESS, "Validation messenger creation failed");
    }
    ~Validation() { if (messenger) destroy(instance, messenger, nullptr); }
};

// 先真实排空 GPU，再注入等待失败；不会使物理设备丢失，仍走完整生产清理链。
struct FrameFailureObserver
{
    static inline FrameFailureObserver* active = nullptr;
    PFN_vkWaitForFences wait = nullptr;
    PFN_vkDestroyFence destroy = nullptr;
    std::unordered_set<VkFence> destroyed;
    unsigned waits = 0;
    unsigned destroyedFenceWaits = 0;

    static VKAPI_ATTR VkResult VKAPI_CALL Wait(VkDevice, uint32_t count,
        const VkFence* fences, VkBool32, uint64_t)
    {
        ++active->waits;
        for (uint32_t index = 0; index < count; ++index)
            active->destroyedFenceWaits += active->destroyed.count(fences[index]) != 0;
        return VK_ERROR_DEVICE_LOST;
    }
    static VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice device, VkFence fence,
        const VkAllocationCallbacks* allocator)
    {
        if (fence) active->destroyed.insert(fence);
        active->destroy(device, fence, allocator);
    }
    void Arm()
    {
        Check(!active, "Nested frame-failure observer");
        wait = vkWaitForFences; destroy = vkDestroyFence; active = this;
        vkWaitForFences = Wait; vkDestroyFence = Destroy;
    }
    ~FrameFailureObserver()
    {
        if (active != this) return;
        vkWaitForFences = wait; vkDestroyFence = destroy; active = nullptr;
    }
};

class ArmFrameFailure final : public IVansRenderThreadTransaction
{
public:
    explicit ArmFrameFailure(FrameFailureObserver& observer) : observer(observer) {}
    bool RequiresIdle() const override { return false; }
    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend);
        Check(vkDeviceWaitIdle(device.GetLogicDevice()) == VK_SUCCESS,
            "Real GPU work must complete before injected wait failure");
        observer.Arm();
        return true;
    }
private:
    FrameFailureObserver& observer;
};
}

namespace
{
// 读回真实视频上传图像；只在 render-thread transaction 和空闲帧边界执行。
class CaptureTimelineVideo final : public IVansRenderThreadTransaction
{
public:
    CaptureTimelineVideo(VansTexture& texture, float& value) : texture(texture), value(value) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device = static_cast<VansVKDevice&>(backend); auto logic = device.GetLogicDevice();
        VansVKBuffer buffer; VansVKCommandBuffer command; VkFence fence = VK_NULL_HANDLE;
        struct Cleanup {
            VkDevice& device; VansVKBuffer& buffer; VansVKCommandBuffer& command; VkFence& fence;
            ~Cleanup() { vkDeviceWaitIdle(device); if(fence) vkDestroyFence(device,fence,nullptr);
                command.DestroyVulkanCommandBuffer(device); buffer.DestroyVulkanBuffer(device); }
        } cleanup{logic,buffer,command,fence};
        const VkDeviceSize bytes=VkDeviceSize(texture.GetWidth())*texture.GetHeight()*4;
        Check(buffer.CreatVulkanBuffer(logic,bytes,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)&&buffer.PersistentMap(),"Video readback buffer failed");
        CommandBufferCreateParams create{VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
        Check(command.CreateVulkanCommandBuffer(device,device.GetGraphicsQueueFamilyIndex(),create)&&
            command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Video readback command failed");
        auto& image=texture.GetImage(); const auto layout=image.GetImageLayout();
        image.SetImageMemoryBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            {image.GetImage(),VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,
                layout,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,VK_IMAGE_ASPECT_COLOR_BIT});
        VkBufferImageCopy copy{}; copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.imageExtent={uint32_t(texture.GetWidth()),uint32_t(texture.GetHeight()),1};
        vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(),image.GetImage(),VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffer.GetNativeBuffer(),1,&copy);
        image.SetImageMemoryBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            {image.GetImage(),VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,layout,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,VK_IMAGE_ASPECT_COLOR_BIT});
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{host});
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        Check(vkCreateFence(logic,&info,nullptr,&fence)==VK_SUCCESS&&command.EndCommandBufferRecord()&&
            VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),logic,{command.GetVKCommandBuffer()},{},{},fence,true),"Video readback submit failed");
        buffer.InvalidateMappedRange(0,bytes);const auto* pixels=static_cast<const uint8_t*>(buffer.GetMappedPtr());
        double total=0;for(size_t i=0;i<bytes;i+=4)total+=pixels[i];value=float(total/(bytes/4));return true;
    }
private:
    VansTexture& texture;float& value;
};
}

bool RunEditorAnimationScenePreviewGpuContractTests()
{
    try
    {
        VANS_INIT_MAIN_THREAD();
        const char* project=std::getenv("FORESTENGINE_EDITOR_PRESENTATION_PROJECT");
        const char* layers=std::getenv("VK_INSTANCE_LAYERS");
        Check(project&&*project&&layers&&std::string(layers).find("VK_LAYER_KHRONOS_validation")!=std::string::npos,
            "Actual project and Vulkan validation are required");
        Check(!m_GraphicsDevice&&!m_Scene,"Separate process required");
        NativeWindow window;Check(glfwInit()==GLFW_TRUE,"GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
        window.handle=glfwCreateWindow(64,64,"Editor original scene preview contract",nullptr,nullptr);
        Check(window.handle,"Native window creation failed");
        auto device=std::make_unique<VansVKDevice>(VkExtent2D{640,360},&window,VansPresentationMode::Offscreen,true);
        Check(device->IsInitialized(),"Editor render device initialization failed");Validation validation(*device);
        // 复用同一实际 Scene/Preview 合同，只由现有 Release Editor harness 提供设备和验证回调。
        TestAnimationScenePreviewGpu(*device,project);
        Check(validation.errors.load()==0,"Vulkan validation errors in original Scene/animation preview lifecycle");
        std::cout<<"EDITOR_ORIGINAL_ANIMATION_PREVIEW_GPU_PASS actual_project=1 validation_errors=0 configuration=Release\n";
        return true;
    }
    catch(const std::exception& error)
    { std::cerr<<"EDITOR_ORIGINAL_ANIMATION_PREVIEW_GPU_FAIL "<<error.what()<<'\n';return false; }
}

bool RunEditorTimelineControlGpuContractTests()
{
    try
    {
        using namespace Vans;
        using namespace Vans::EditorAPI;
        VANS_INIT_MAIN_THREAD();
        const char* project=std::getenv("FORESTENGINE_EDITOR_PRESENTATION_PROJECT");
        const char* output=std::getenv("FORESTENGINE_EDITOR_TIMELINE_DOMAIN_OUTPUT");
        const char* layers=std::getenv("VK_INSTANCE_LAYERS");
        Check(project&&output&&layers&&std::string(layers).find("VK_LAYER_KHRONOS_validation")!=std::string::npos,
            "Owned project, output and Vulkan validation are required");
        Check(!m_GraphicsDevice&&!m_Scene,"Separate process required");
        NativeWindow window;Check(glfwInit()==GLFW_TRUE,"GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
        window.handle=glfwCreateWindow(64,64,"Editor Timeline control contract",nullptr,nullptr);
        Check(window.handle,"Native window creation failed");
        auto device=std::make_unique<VansVKDevice>(VkExtent2D{640,360},&window,VansPresentationMode::Offscreen,true);
        Check(device->IsInitialized(),"Editor render device initialization failed");Validation validation(*device);
        {
            VansTests::ScenePreviewFixture fixture(*device);const auto root=fixture.Load(project,{},true);
            VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
            const auto findEntity=[&](const char* name) {
                for(const auto& item:root.at("entities"))if(item.at("name")==name)
                    return fixture.scene.GetRuntimeWorld()->Entities().FindByGuid(item.at("id").get<std::string>());
                return VansEntityHandle{};
            };
            const auto transformId=[&](const char* name) {
                auto& world=*fixture.scene.GetRuntimeWorld();const auto entity=findEntity(name);
                const auto* value=world.FindStorage<VansRuntimeTransformComponent>(VansRuntimeComponentType_Transform)->Get(
                    world.FindComponentOwnedBy(entity,VansRuntimeComponentType_Transform));
                Check(value,"Actual Transform is missing");return value->transformStoreId;
            };
            const auto cube=transformId("DomainCube");const auto originalCube=VansTransformStore::Read(cube);
            auto cameraBase=fixture.camera.CaptureView();cameraBase.pose.position={0,2,8};cameraBase.pose.rotationDegrees={-7,-90,0};
            fixture.camera.ApplyView(cameraBase);
            const auto assetPath=std::filesystem::path(project)/"Assets/ControlAcceptance.vtimeline";
            std::ifstream input(assetPath);VansTimelineSerialization::Json json;input>>json;
            std::string error;VansTimelineAsset asset;Check(VansTimelineSerialization::Decode(json,asset,error),error);
            VansFileFingerprint before,after;Check(ComputeFileFingerprint(assetPath,before,&error),error);
            const auto selected=[&](std::initializer_list<std::string_view> names) {
                auto result=asset;result.tracks.erase(std::remove_if(result.tracks.begin(),result.tracks.end(),[&](const auto& track) {
                    return std::find(names.begin(),names.end(),track.type.stableName)==names.end();
                }),result.tracks.end());Check(result.tracks.size()==names.size(),"Selected control tracks are missing");return result;
            };
            const auto update=[&](double dt=0) {
                fixture.scene.BeginCameraControlFrame();fixture.scene.CaptureCameraControlBase();
                fixture.scene.UpdateTimelinePreviewsPostScript(dt);fixture.scene.UpdateTimelinePreviewsCamera(0);
                fixture.scene.ResolveCameraControlFrame();
            };
            const auto start=[&](const VansTimelineAsset& value,const std::string& id,std::int64_t tick=30000,bool safe=false) {
                TimelinePreviewStartRequest request;request.previewId=id;request.canonicalJson=VansTimelineSerialization::Encode(value).dump();
                request.sourceAssetPath=assetPath.string();request.includeSubTimelines=true;request.safeEvents=safe;
                auto result=fixture.api.StartTimelinePreview(request);Check(result.success,"Preview start failed: "+result.message);
                result=fixture.api.SeekTimelinePreview(id,tick,false);Check(result.success,"Preview seek failed: "+result.message);update();
                const auto state=fixture.api.GetTimelinePreview(id);Check(state.state!=TimelinePreviewState::Error,"Preview evaluation failed: "+state.message);
            };
            const auto stop=[&](const std::string& id) { Check(fixture.api.StopTimelinePreview(id).success,"Editor Stop failed");update(); };
            const auto frame=[&](const std::string& name) {
                VansTimer::Update();Check(fixture.renderer.BeginFrame(fixture.camera)&&bool(fixture.renderer.SubmitFrame())&&fixture.renderer.WaitForIdle(),"Editor frame failed");
                if(!name.empty())Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
                    std::filesystem::path(output)/(name+".ppm"))),"Editor control capture failed");
            };
            const auto cameraRestored=[&]() { const auto view=fixture.camera.CaptureView();
                Check(glm::length(view.pose.position-cameraBase.pose.position)<.0001f&&
                    glm::length(view.pose.rotationDegrees-cameraBase.pose.rotationDegrees)<.0001f&&
                    std::abs(view.lens.fieldOfView-cameraBase.lens.fieldOfView)<.0001f,"Camera contribution was not restored"); };
            frame("baseline");
            auto cut=selected({TimelineNames::CameraProperty,TimelineNames::CameraCut});start(cut,"cut");
            const auto shot=VansTransformStore::Read(transformId("ShotSource"));
            Check(glm::length(fixture.camera.CaptureView().pose.position-shot.m_Position)<.0001f&&
                std::abs(fixture.camera.CaptureView().lens.fieldOfView-75.0f)<.0001f,"Actual CameraCut did not consume source pose/lens");
            for(int i=0;i<3;++i) { update();Check(glm::length(fixture.camera.CaptureView().pose.position-shot.m_Position)<.0001f,"Stationary CameraCut drifted"); }
            frame("camera-cut");stop("cut");cameraRestored();frame("camera-cut-restored");
            auto shake=selected({TimelineNames::CameraShake});start(shake,"shake");const auto shaken=fixture.camera.CaptureView();
            Check(std::abs(glm::length(shaken.pose.position-cameraBase.pose.position)-.25f)<.0001f,
                "CameraShake did not apply the sampled local offset with amplitude");
            for(int i=0;i<3;++i) { update();Check(glm::length(fixture.camera.CaptureView().pose.position-shaken.pose.position)<.0001f,"Stationary CameraShake accumulated"); }
            frame("camera-shake");stop("shake");cameraRestored();frame("camera-shake-restored");
            auto joint=selected({TimelineNames::CameraProperty,TimelineNames::CameraCut,TimelineNames::CameraShake});start(joint,"joint-camera");
            Check(std::abs(glm::length(fixture.camera.CaptureView().pose.position-shot.m_Position)-.25f)<.0001f,"CameraCut/Shake did not compose on the same output camera");
            frame("joint-camera");stop("joint-camera");cameraRestored();
            std::cout<<"EDITOR_TIMELINE_CAMERA_CONTROL_PASS cut=source_pose_lens shake=local_offset stationary=stable stop=restored joint=actual\n";
            auto& bus=VansEventBus::Get();std::vector<VansTimelineSignalFiredEvent> signals;std::size_t childReleases=0;
            auto signalConnection=bus.Subscribe<VansTimelineSignalFiredEvent>([&](const auto& event) { if(event.signalId=="Control.Signal")signals.push_back(event); },VansEventLane::MainThread);
            auto lifecycle=bus.Subscribe<VansTimelineSessionLifecycleEvent>([&](const auto& event) {
                if(event.context.parent.IsValid()&&event.kind==VansTimelineLifecycleKind::Released)++childReleases;
            },VansEventLane::GameLogic);
            auto signal=selected({TimelineNames::EventSignal});
            start(signal,"unsafe-signal",0);Check(fixture.api.PlayTimelinePreview("unsafe-signal").success,"Signal Play failed");update(.3);bus.Flush(VansEventLane::MainThread);
            Check(signals.empty(),"Unsafe Editor preview emitted a signal");stop("unsafe-signal");
            start(signal,"safe-signal",0,true);Check(fixture.api.PlayTimelinePreview("safe-signal").success,"Safe signal Play failed");update(.3);bus.Flush(VansEventLane::MainThread);
            Check(signals.size()==1&&signals.back().payload.objectFields.front().second.intValue==37,"Actual EventCore signal/payload was not dispatched once");
            Check(fixture.api.PauseTimelinePreview("safe-signal").success,"Signal Pause failed");update();bus.Flush(VansEventLane::MainThread);Check(signals.size()==1,"Stationary signal retriggered");stop("safe-signal");
            auto delayed=VansTimelineSerialization::Encode(signal);delayed["tracks"][0]["extensionData"]["dispatchTiming"]="NextFrame";
            delayed["tracks"][0]["sections"][0]["extensionData"]["dispatchTiming"]="NextFrame";
            Check(VansTimelineSerialization::Decode(delayed,signal,error),error);start(signal,"next-frame",0,true);
            Check(fixture.api.PlayTimelinePreview("next-frame").success,"Delayed signal Play failed");update(.3);bus.Flush(VansEventLane::MainThread);
            Check(signals.size()==1,"NextFrame signal was delivered too early");bus.BeginFrame();bus.Flush(VansEventLane::MainThread);
            Check(signals.size()==2,"NextFrame signal was not delivered by EventCore");stop("next-frame");
            std::cout<<"EDITOR_TIMELINE_SIGNAL_PASS safe_gate=actual payload=37 same_frame=once next_frame=deferred hold=no_retrigger\n";
            auto sub=selected({TimelineNames::SubTimeline});start(sub,"sub");
            Check(std::abs(VansTransformStore::Read(cube).m_Position.x-1.0f)<.0001f,"Actual child Timeline did not drive its inherited cube binding");
            update();frame("subtimeline");TimelinePreviewPlaybackRequest configure;configure.previewId="sub";configure.includeSubTimelines=false;
            Check(fixture.api.ConfigureTimelinePreviewPlayback(configure).success,"Disabling child Timeline failed");update();
            Check(VansTransformStore::Read(cube).m_Position==originalCube.m_Position,"Disabling child Timeline did not restore the real Transform");
            configure.includeSubTimelines=true;Check(fixture.api.ConfigureTimelinePreviewPlayback(configure).success,"Re-enabling child Timeline failed");update();
            Check(std::abs(VansTransformStore::Read(cube).m_Position.x-1.0f)<.0001f,"Re-enabled child Timeline did not reconstruct the current frame");
            stop("sub");bus.Flush(VansEventLane::GameLogic);Check(childReleases>0&&VansTransformStore::Read(cube).m_Position==originalCube.m_Position,
                "Child Timeline was not released/restored with its parent");
            auto warped=selected({TimelineNames::SubTimeline,TimelineNames::TimeScale});start(warped,"warp",0);
            Check(fixture.api.PlayTimelinePreview("warp").success,"TimeScale preview Play failed");update(.5);
            Check(fixture.api.GetTimelinePreview("warp").currentTick==15000&&std::abs(VansTransformStore::Read(cube).m_Position.x-.5f)<.0001f,
                "Local TimeScale did not warp parent time and actual child output together");
            frame("time-scale-child");stop("warp");Check(VansTransformStore::Read(cube).m_Position==originalCube.m_Position,"TimeScale child output was not restored");
            std::cout<<"EDITOR_TIMELINE_CHILD_TIME_PASS child=actual_transform toggle=restored_rebuilt released="<<childReleases<<" scale=.5 tick=15000 output=.5\n";
            // 六类 Action 的 preview gate 是生产语义；实际生效走同一 Editor 的 Play Scene。
            std::ifstream actionInput(std::filesystem::path(project)/"Assets/RuntimeActions.vtimeline");VansTimelineSerialization::Json actionJson;actionInput>>actionJson;
            VansTimelineAsset actions;Check(VansTimelineSerialization::Decode(actionJson,actions,error),error);
            start(actions,"action-preview",30000,true);stop("action-preview");
            ReloadEditorFixture(fixture,RuntimeSceneLoadMode::Runtime);VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
            auto* gameplay=fixture.scene.GetGameplayRuntime();Check(gameplay&&gameplay->IsInitialized(),"Actual Scene GAF runtime is unavailable");
            auto host=gameplay->FindHost(findEntity("DomainCube"));Check(bool(host),"Actual ActionHost was not assembled");
            gameplay->TickEarly(0);Check(host->ActiveActions().size()==1,"Original configured observer action did not auto-activate");
            const auto parent=host->ActiveActions().front().handle;const auto variable=VansMakeStableId<VansActionFieldIdTag>("TimelineValue");
            const auto readValue=[&]() { VansSerializedValue value;Check(host->ReadVariable(parent,variable,value,error),error);return value.floatValue; };
            Check(std::abs(readValue()-.25)<.00001,"Actual Action variable baseline is incorrect");
            std::vector<VansActionEventNotification> notifications;std::size_t childrenStarted=0,childrenEnded=0;
            auto actionEvents=bus.Subscribe<VansActionEventNotification>([&](const auto& event) { if(event.owner==host->Owner())notifications.push_back(event); },VansEventLane::GameLogic);
            const auto childId=VansMakeStableId<VansActionIdTag>("Gameplay.Control.Child");
            auto childStarted=bus.Subscribe<VansActionStartedEvent>([&](const auto& event) { if(event.definition==childId)++childrenStarted; },VansEventLane::GameLogic);
            auto childEnded=bus.Subscribe<VansActionEndedEvent>([&](const auto& event) { if(event.definition==childId)++childrenEnded; },VansEventLane::GameLogic);
            const auto count=[&](std::string_view name) { return std::count_if(notifications.begin(),notifications.end(),[&](const auto& event){return event.event.stableName==name;}); };
            const auto runtimeUpdate=[&](double dt=0) {
                bus.BeginFrame();gameplay->TickEarly(dt);fixture.scene.BeginCameraControlFrame();fixture.scene.CaptureCameraControlBase();
                fixture.scene.UpdateTimelinesPostScript(dt);fixture.scene.RunActionLateContinuation();fixture.scene.UpdateTimelinesCamera(0);
                fixture.scene.ResolveCameraControlFrame();bus.Flush(VansEventLane::GameLogic);
            };
            const auto leases=[&]() { return VansEngine::VansAudioSystem::GetInstance().GetActiveSourceLeaseCount(); };
            const auto baselineLeases=leases();const auto baselineCues=host->Cues().ActiveCount();
            const std::string component="1040a52c-a09e-5265-ace1-ac3e25199616";
            Check(fixture.scene.PlayRuntimeTimeline(component,true),"Actual Timeline component Play failed");runtimeUpdate(.5);
            std::string state;std::int64_t tick=0;Check(fixture.scene.GetRuntimeTimelineState(component,state,tick),"Runtime Timeline state is unavailable");
            std::cout<<"EDITOR_ACTION_TIMELINE_OBSERVED state="<<state<<" tick="<<tick<<" parameter="<<readValue()<<" cues="<<host->Cues().ActiveCount()
                <<" leases="<<leases()<<" event="<<count("Control.Event")<<" marker="<<count("Action.Marker.ControlMarker")
                <<" window_open="<<count("Action.Window.Control.Open")<<" child_started="<<childrenStarted<<" child_ended="<<childrenEnded<<'\n';
            Check(state!="Error"&&std::abs(readValue()-.75)<.00001,"Action.Parameter did not write actual ActionHost state");
            Check(count("Control.Event")==1&&count("Action.Marker.ControlMarker")==1&&count("Action.Window.Control.Open")==1&&
                count("Action.Window.Control.Update")>=1,"Actual Action events/window/marker were not delivered");
            Check(childrenStarted==1&&childrenEnded==1,"Action.SubAction did not activate and complete the real child Action");
            Check(host->Cues().ActiveCount()==baselineCues+1&&leases()==baselineLeases+1,"Sustained Action.Cue did not create an actual Audio service resource");
            Check(fixture.scene.PauseRuntimeTimeline(component),"Runtime Timeline Pause failed");runtimeUpdate();runtimeUpdate();
            Check(count("Control.Event")==1&&count("Action.Marker.ControlMarker")==1&&count("Action.Window.Control.Open")==1&&childrenStarted==1,
                "Stationary Action tracks replayed point/enter effects");
            Check(fixture.scene.StopRuntimeTimeline(component),"Runtime Timeline Stop failed");runtimeUpdate();
            Check(std::abs(readValue()-.25)<.00001&&count("Action.Window.Control.Close")==1&&
                host->Cues().ActiveCount()==baselineCues&&leases()==baselineLeases,"Action Stop did not restore parameter/close window/release actual Cue Audio resource");
            frame("actions-stopped");
            std::cout<<"EDITOR_ACTION_TIMELINE_PASS tracks=6 events=actual_host window=one_open_close parameter=.25_to_.75_to_.25 cue=actual_audio_released subaction=actual_started_completed preview=ignored\n";
            Check(ComputeFileFingerprint(assetPath,after,&error)&&before.contentHash==after.contentHash&&before.writeTime==after.writeTime,"Preview modified its authoring source");
        }
        Check(validation.errors.load()==0,"Vulkan validation errors during actual control-domain acceptance");
        std::cout<<"EDITOR_TIMELINE_CONTROL_GPU_PASS remaining_tracks=11 camera=real signal=EventCore child=real_transform action=real_scene_gaf validation_errors=0\n";return true;
    }
    catch(const std::exception& error) { std::cerr<<"EDITOR_TIMELINE_CONTROL_GPU_FAIL "<<error.what()<<'\n';return false; }
}

bool RunEditorTimelineAssetsGpuContractTests()
{
    try
    {
        using namespace Vans;
        using namespace Vans::EditorAPI;
        VANS_INIT_MAIN_THREAD();
        const char* project = std::getenv("FORESTENGINE_EDITOR_PRESENTATION_PROJECT");
        const char* output = std::getenv("FORESTENGINE_EDITOR_TIMELINE_DOMAIN_OUTPUT");
        const char* layers = std::getenv("VK_INSTANCE_LAYERS");
        Check(project && output && layers && std::string(layers).find("VK_LAYER_KHRONOS_validation") != std::string::npos,
            "Owned project, evidence path and Vulkan validation are required");
        Check(!m_GraphicsDevice && !m_Scene, "Separate process required");
        NativeWindow window;
        Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API); glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(64, 64, "Editor Timeline asset contract", nullptr, nullptr);
        Check(window.handle, "Native window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{640, 360}, &window, VansPresentationMode::Offscreen, true);
        Check(device->IsInitialized(), "Editor render device initialization failed");
        Validation validation(*device);
        {
            VansTests::ScenePreviewFixture fixture(*device);
            const auto root = fixture.Load(project, {}, true);
            VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
            auto& world = *fixture.scene.GetRuntimeWorld();
            const auto entity = [&](const char* name) {
                for (const auto& item : root.at("entities"))
                    if (item.at("name") == name) return world.Entities().FindByGuid(item.at("id").get<std::string>());
                return VansEntityHandle{};
            };
            const auto actor = entity("ALSMannequinCharacter");
            auto* animation = world.FindStorage<VansRuntimeAnimationComponent>(VansRuntimeComponentType_Animation)->Get(
                world.FindComponentOwnedBy(actor, VansRuntimeComponentType_Animation));
            Check(animation && animation->animationNode, "Actual SWAT source-proxy animation is required");
            auto* node = animation->animationNode;
            auto* target = node->GetController(); auto* source = node->GetRetargetSourceController();
            Check(target && source && node->GetSkeleton().bones.size() == 91 &&
                node->GetRetargetSourceSkeleton().bones.size() == 79, "Original target/source runtime skeletons were replaced");
            Check(!target->FindSlotDefinition("slot-als-action") && source->FindSlotDefinition("slot-als-action"),
                "The real actor must route its action slot to the source controller");
            auto view = fixture.camera.CaptureView();
            view.pose.position = {0, 1.15f, -6}; view.pose.rotationDegrees = {-3, -90, 0}; fixture.camera.ApplyView(view);
            node->Play({VansAnimationEvaluationPurpose::EditorPreview, 0});
            fixture.scene.EvaluateAnimations(0);
            Check(node->GetFinalPoseView().IsValid(), "Original actor did not produce a real animation pose");
            const auto assetPath = std::filesystem::path(project) / "Assets/TimelineAcceptance/AssetsAcceptance.vtimeline";
            VansFileFingerprint before, after; std::string error;
            Check(ComputeFileFingerprint(assetPath, before, &error), error);
            std::ifstream input(assetPath); VansTimelineSerialization::Json json; input >> json;
            VansTimelineAsset asset; Check(VansTimelineSerialization::Decode(json, asset, error), error);
            Check(asset.tracks.size() == 6, "Exactly six current production track types are required");
            const auto isolated = [&](std::string_view type) {
                auto result = asset;
                result.tracks.erase(std::remove_if(result.tracks.begin(), result.tracks.end(), [&](const auto& track) {
                    return track.type.stableName != type;
                }), result.tracks.end());
                Check(result.tracks.size() == 1, "Expected one selected asset domain"); return result;
            };
            const auto update = [&](double dt = 0) {
                fixture.scene.BeginCameraControlFrame(); fixture.scene.CaptureCameraControlBase();
                fixture.scene.UpdateTimelinePreviewsPostScript(dt); fixture.scene.UpdateTimelinePreviewsCamera(0);
                fixture.scene.ResolveCameraControlFrame();
            };
            const auto start = [&](const VansTimelineAsset& value, const std::string& id, std::int64_t tick = 30000) {
                TimelinePreviewStartRequest request; request.previewId = id;
                request.canonicalJson = VansTimelineSerialization::Encode(value).dump(); request.sourceAssetPath = assetPath.string();
                const auto started = fixture.api.StartTimelinePreview(request);
                Check(started.success, "Actual Editor preview start failed: " + started.message);
                const auto seek = fixture.api.SeekTimelinePreview(id, tick, false);
                Check(seek.success, "Actual Editor seek failed: " + seek.message); update();
            };
            const auto stop = [&](const std::string& id) { Check(fixture.api.StopTimelinePreview(id).success, "Editor Stop failed"); update(); };
            const auto frame = [&](const std::string& name) {
                VansTimer::Update(); fixture.scene.EvaluateAnimations(0);
                Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
                    fixture.renderer.WaitForIdle(), "Actual Editor asset frame failed");
                if (!name.empty()) Check(fixture.renderer.ExecuteRenderThreadTransaction(
                    std::make_unique<VansTests::CaptureEditorFrame>(std::filesystem::path(output) / (name + ".ppm"))), "Asset capture failed");
            };
            const auto sameFloat = [](float a, float b) { return std::abs(a-b) < .0001f; };
            const auto sameMatrix = [](const glm::mat4& a, const glm::mat4& b) {
                for (int c=0;c<4;++c) if (glm::length(a[c]-b[c]) > .0001f) return false; return true;
            };
            frame("baseline");
            std::vector<std::string> failures;
            // 同一真实源代理角色，禁止用另一份自造 Animator 避开槽路由。
            start(isolated(TimelineNames::AnimationClip), "source-slot");
            const bool slotStarted = source->IsSlotActive("slot-als-action");
            std::cout << "EDITOR_TIMELINE_SOURCE_SLOT active=" << slotStarted << " target_active=" << target->IsSlotActive("slot-als-action") << '\n';
            if (!slotStarted) failures.push_back("AnimationClip did not route to the actual source controller");
            if (slotStarted)
            {
                auto handle = source->GetSlotLifecycleEvents().back().handle;
                Check(sameFloat(source->GetSlotStatus(handle).playbackTime, .5f), "Timeline did not drive the source slot to .5 seconds");
                frame("animation-source-slot"); update(); frame("");
                Check(sameFloat(source->GetSlotStatus(handle).playbackTime, .5f), "Stationary source slot advanced its playback time");
            }
            stop("source-slot"); frame("animation-restored");
            Check(!source->IsSlotActive("slot-als-action"), "Stop leaked source slot playback after animation publication");
            const float parameterBefore = target->GetFloat("AimPitch");
            start(isolated(TimelineNames::AnimatorParameter), "parameter");
            Check(sameFloat(target->GetFloat("AimPitch"), 27), "Actual Animator parameter was not applied");
            frame("animator-parameter"); update();
            Check(sameFloat(target->GetFloat("AimPitch"), 27), "Stationary Animator parameter changed");
            Check(sameFloat(source->GetFloat("AimPitch"), 27), "Target Animator parameter did not reach the actual source controller");
            stop("parameter"); Check(sameFloat(target->GetFloat("AimPitch"), parameterBefore), "Stop did not restore the real Animator parameter");
            // 骨骼捕获输入和停止后的 override 有无均经真实 AnimationNode 读取。
            const std::string bone = "head"; glm::mat4 boneBefore, previousOverride;
            Check(node->TryGetCurrentBoneLocalTransform(bone, boneBefore), "Original head bone is unavailable");
            const bool hadOverride = node->TryGetBoneLocalTransform(bone, previousOverride);
            start(isolated(TimelineNames::BoneOverride), "bone");
            glm::mat4 first, repeated;
            Check(node->TryGetBoneLocalTransform(bone, first), "Bone Override was not published");
            Check(glm::length(glm::vec3(first[3])-glm::mix(glm::vec3(boneBefore[3]),glm::vec3(0,0,15),.5f))<.0001f,
                "Bone partial weight did not blend from the actual captured pose");
            update(); Check(node->TryGetBoneLocalTransform(bone, repeated), "Bone Override disappeared");
            std::cout << "EDITOR_TIMELINE_BONE_STATIONARY first=" << first[3].x << ',' << first[3].y << ',' << first[3].z
                << " repeated=" << repeated[3].x << ',' << repeated[3].y << ',' << repeated[3].z << '\n';
            if (!sameMatrix(first, repeated)) failures.push_back("BoneOverride accumulated a prior stationary result");
            frame("bone-override"); stop("bone");
            glm::mat4 restored;
            Check(node->TryGetBoneLocalTransform(bone, restored) == hadOverride && (!hadOverride || sameMatrix(restored, previousOverride)),
                "Stop did not restore the original bone override state");
            frame("bone-restored");
            auto& particles = fixture.scene.GetParticleManager();
            const auto* particleComponent = world.FindStorage<VansRuntimeParticleComponent>(VansRuntimeComponentType_Particle)->Get(
                world.FindComponentOwnedBy(entity("particle"), VansRuntimeComponentType_Particle));
            Check(particleComponent, "Actual particle component is missing");
            const auto particleHandle = particleComponent->instance;
            const auto flushParticles = [&]() { particles.TickMainThread(0); particles.WaitForUpdateAndSwap(); };
            flushParticles(); const auto* particle = particles.Resolve(particleHandle); Check(particle, "Actual particle instance is missing");
            const auto seedBefore = particle->GetRandomSeed(); const auto rateBefore = particle->GetSimulationRate();
            const auto timeBefore = particle->GetPlayTime(); const auto playingBefore = particle->IsPlaying();
            const auto stateBefore = particle->GetState();
            start(isolated(TimelineNames::Particle), "particle", 6000); flushParticles(); particle=particles.Resolve(particleHandle);
            std::cout<<"EDITOR_TIMELINE_PARTICLE_OBSERVED seed="<<particle->GetRandomSeed()<<" time="<<particle->GetPlayTime()
                <<" instances="<<particle->GetFrameData().instances.size()<<" pending="<<particles.PendingResimulations()
                <<" effective="<<particle->IsEffectivelyEnabled()<<'\n';
            Check(particle->GetRandomSeed()==137 && sameFloat(particle->GetPlayTime(),.1f) && !particle->GetFrameData().instances.empty(),
                "Particle commands did not produce actual simulated instances");
            const auto instances = particle->GetFrameData().instances.size();
            frame("particle"); update(); flushParticles();
            Check(sameFloat(particles.Resolve(particleHandle)->GetPlayTime(),.1f), "Stationary particle simulation drifted");
            stop("particle"); flushParticles(); particle=particles.Resolve(particleHandle);
            Check(particle->GetRandomSeed()==seedBefore && sameFloat(particle->GetSimulationRate(),rateBefore) &&
                sameFloat(particle->GetPlayTime(),timeBefore) && particle->IsPlaying()==playingBefore &&
                particle->GetState()==stateBefore && particle->GetFrameData().instances.empty(), "Particle Stop failed to restore state");
            std::cout << "EDITOR_TIMELINE_PARTICLE simulated_instances=" << instances << " restored=1\n";
            auto* video = fixture.scene.GetVideoManager()->GetByAssetGuid("14dd465e-9e61-41d3-80c2-6c7b36c5c261");
            Check(video && video->IsReady() && video->GetWidth()==64, "Actual AVI decoder is not ready");
            const auto mediaBefore = video->GetSourcePosition(); const auto rate = video->GetPlaybackRate();
            const auto mediaPixels = [&]() { float value=0; Check(fixture.renderer.ExecuteRenderThreadTransaction(
                std::make_unique<CaptureTimelineVideo>(*video->GetTexture(),value)),"Actual video readback failed");return value; };
            const float videoBefore=mediaPixels();
            start(isolated(TimelineNames::Media), "media");
            Check(std::abs(video->GetSourcePosition()-.5)<.0001 && !video->IsPlaying(), "TimelineClock did not seek the real video");
            for(int i=0;i<12;++i) { fixture.scene.GetVideoManager()->TickAll(0); frame(""); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
            Check(video->GetImageView()!=VK_NULL_HANDLE, "Media decoder did not retain its actual GPU image");
            const float videoSample=mediaPixels();
            Check(videoBefore<2 && videoSample>250,"TimelineClock requested time but did not upload the expected white AVI frame");
            update(); Check(std::abs(video->GetSourcePosition()-.5)<.0001, "Stationary media clock drifted");
            stop("media"); Check(std::abs(video->GetSourcePosition()-mediaBefore)<.0001 &&
                video->GetPlaybackRate()==rate && !video->IsPlaying(), "Media Stop failed to restore transport");
            for(int i=0;i<12;++i) { fixture.scene.GetVideoManager()->TickAll(0); frame(""); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
            const float videoRestored=mediaPixels();Check(videoRestored<2,"Stop restored the media clock but not its actual GPU pixels");
            std::cout<<"EDITOR_TIMELINE_MEDIA_PIXELS baseline="<<videoBefore<<" sampled="<<videoSample<<" restored="<<videoRestored<<'\n';
            // Audio 是点沿 one-shot，Scrub 不发声；正常跨沿仅触发一次，生命周期归 AudioCore。
            auto* audio = fixture.scene.GetAudioManager();
            const auto voices = [&]() { return VansEngine::VansAudioSystem::GetInstance().GetActiveSourceLeaseCount(); };
            const auto voiceBefore = voices();
            auto audioAsset = isolated(TimelineNames::Audio); audioAsset.tracks.front().sections.front().startTick=6000;
            audioAsset.tracks.front().sections.front().durationTicks=108000;
            start(audioAsset, "audio", 30000); Check(voices()==voiceBefore, "Scrub incorrectly fired an Audio one-shot"); stop("audio");
            start(audioAsset, "audio", 0); Check(fixture.api.PlayTimelinePreview("audio").success, "Audio preview Play failed");
            update(.15);
            std::cout<<"EDITOR_TIMELINE_AUDIO_LEASES baseline="<<voiceBefore<<" crossed="<<voices()<<'\n';
            Check(voices()==voiceBefore+1, "Normal audio edge did not start exactly one actual voice");
            Check(fixture.api.PauseTimelinePreview("audio").success, "Audio preview Pause failed"); update();
            Check(voices()==voiceBefore+1, "Stationary audio evaluation retriggered the one-shot"); stop("audio");
            const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(3);
            while(voices()!=voiceBefore && std::chrono::steady_clock::now()<deadline)
            { audio->TickAll(.01,0,0,0,0,0,-1,0,1,0); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
            Check(voices()==voiceBefore, "AudioCore failed to release the completed one-shot voice");
            std::cout<<"EDITOR_TIMELINE_AUDIO_RELEASED leases="<<voices()<<" stationary_retrigger=0\n";
            frame("all-restored");
            Check(ComputeFileFingerprint(assetPath,after,&error) && before.contentHash==after.contentHash && before.writeTime==after.writeTime,
                "Preview modified the authoring asset");
            for(const auto& failure:failures) std::cerr << "[AssetDomainFailure] " << failure << '\n';
            Check(failures.empty(), "Actual animation asset domain failures were observed");
        }
        Check(validation.errors.load()==0, "Vulkan validation errors were observed");
        std::cout << "EDITOR_TIMELINE_ASSETS_GPU_PASS tracks=6 source_proxy=original stationary=stable restore=pass validation_errors=0\n";
        return true;
    }
    catch(const std::exception& error) { std::cerr << "EDITOR_TIMELINE_ASSETS_GPU_FAIL " << error.what() << '\n'; return false; }
}

namespace
{
class ReadHalfField final : public IVansRenderThreadTransaction
{
public:
    ReadHalfField(VansVKImage& image,int layers,std::vector<glm::vec4>& data)
        :image(image),layers(layers),data(data){}
    bool Execute(VansGraphicsDevice& backend) override
    {
        auto& device=static_cast<VansVKDevice&>(backend);auto logic=device.GetLogicDevice();
        VansVKBuffer buffer;VansVKCommandBuffer command;VkFence fence=VK_NULL_HANDLE;
        struct Cleanup {VkDevice& d;VansVKBuffer& b;VansVKCommandBuffer& c;VkFence& f;
            ~Cleanup(){vkDeviceWaitIdle(d);if(f)vkDestroyFence(d,f,nullptr);c.DestroyVulkanCommandBuffer(d);b.DestroyVulkanBuffer(d);}}
            cleanup{logic,buffer,command,fence};
        const auto& source=image.GetImageCreateInfo();
        const bool motion=source.format==VK_FORMAT_R16G16_SFLOAT;
        Check(motion || source.format==VK_FORMAT_R16G16B16A16_SFLOAT,"Unexpected readback format");
        const int channels=motion?2:4;
        const size_t pixels=size_t(source.extent.width)*source.extent.height*layers;
        const VkDeviceSize bytes=pixels*channels*2;
        Check(buffer.CreatVulkanBuffer(logic,bytes,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)&&buffer.PersistentMap(),"FP16 readback buffer");
        CommandBufferCreateParams create{VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
        Check(command.CreateVulkanCommandBuffer(device,device.GetGraphicsQueueFamilyIndex(),create)&&
            command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"FP16 readback command");
        const auto layout=image.GetImageLayout();
        image.SetImageMemoryBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            {image.GetImage(),VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,
            layout,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,VK_IMAGE_ASPECT_COLOR_BIT});
        VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,uint32_t(layers)};copy.imageExtent=source.extent;
        vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(),image.GetImage(),VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffer.GetNativeBuffer(),1,&copy);
        image.SetImageMemoryBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            {image.GetImage(),VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,layout,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,VK_IMAGE_ASPECT_COLOR_BIT});
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{host});
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        Check(vkCreateFence(logic,&info,nullptr,&fence)==VK_SUCCESS&&command.EndCommandBufferRecord()&&
            VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),logic,{command.GetVKCommandBuffer()},{},{},fence,true),"FP16 readback submit");
        buffer.InvalidateMappedRange(0,bytes);const auto* raw=static_cast<const glm::uint16*>(buffer.GetMappedPtr());
        data.assign(pixels,glm::vec4(0));
        for(size_t i=0;i<data.size();++i)for(int c=0;c<channels;++c)data[i][c]=glm::unpackHalf1x16(raw[i*channels+c]);
        return true;
    }
private:
    VansVKImage& image;int layers;std::vector<glm::vec4>& data;
};
}

void TestSharedMaterialTimeline(VansGraphics::VansVKDevice& device, const char* project)
{
    using namespace Vans;
    using namespace Vans::EditorAPI;
    using VansTests::Check;
    VansTests::ScenePreviewFixture fixture(device);
    const auto root = fixture.Load(project, {}, true);
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto& world = *fixture.scene.GetRuntimeWorld();
    const auto node = [&](const char* name) {
        for (const auto& entity : root.at("entities"))
        {
            if (entity.at("name") != name) continue;
            const auto object = world.Entities().FindByGuid(entity.at("id").get<std::string>());
            const auto handle = world.FindComponentOwnedBy(object, VansRuntimeComponentType_Render);
            const auto* render = world.FindStorage<VansRuntimeRenderComponent>(VansRuntimeComponentType_Render)->Get(handle);
            Check(render != nullptr, "Material test renderer missing");
            return render->renderNode ? render->renderNode : render->renderNodes.at(0);
        }
        throw std::runtime_error("Missing shared material fixture entity");
    };
    auto* first = node("Green");
    auto* second = node("Green Reverse");
    auto* rigid = node("Green Rigid");
    auto* third = node("Red");
    auto* shared = first->m_Material;
    auto* other = third->m_Material;
    Check(shared && shared->m_Lit && second->m_Material == shared && rigid->m_Material == shared && other && other->m_Lit && other != shared,
        "Three shared uses and an independent reference required");
    const auto original = shared->m_Lit->m_BasePBRParam.m_roughness;
    const auto independent = other->m_Lit->m_BasePBRParam.m_roughness;
    // 在同一个实景测试中用已发布网格和材质检查帧边界。独立队列不修改场景待绘制数据。
    VansFrameDraws draws;
    VansDrawRequest request;
    request.mesh = "dcc01151-b1e4-4c7b-82f7-f1db880431e5";
    request.material = shared->m_AssetName;
    request.instances.emplace_back();
    auto& scene = fixture.scene;
    request.sceneEpoch = scene.GetRenderSceneEpoch();
    std::string reason;
    draws.Begin();
    Check(!draws.SubmitDraw(scene, request, reason) && reason.find("world") != std::string::npos,
        "Cross-world draw was accepted");
    request.world = &scene;
    ++request.sceneEpoch;
    Check(!draws.SubmitDraw(scene, request, reason), "Stale scene epoch was accepted");
    --request.sceneEpoch;
    Check(draws.SubmitDraw(scene, request, reason), reason);
    request.instances.front().transform[0][0] = -1;
    request.instances.front().previous = glm::mat4(1.f);
    Check(draws.SubmitDraw(scene, request, reason), reason);
    request.material = other->m_AssetName;
    Check(draws.SubmitDraw(scene, request, reason), reason);
    request.mode = VansDrawMode::Instanced;
    request.instances.resize(VansFrameDraws::Capacity);
    Check(!draws.SubmitDraw(scene, request, reason) && reason.find("capacity") != std::string::npos,
        "Split requests bypassed aggregate transform capacity");
    request.instances.resize(2);
    Check(draws.SubmitDraw(scene, request, reason), reason);
    VansFrameDrawSnapshot snapshot;
    VansProjectRenderPassFrameInput passes;
    draws.Seal(snapshot, passes);
    const auto& meshes = snapshot.meshes;
    Check(snapshot.stats.accepted == 4 && snapshot.stats.rejected == 3 && snapshot.stats.draws == 3 &&
        meshes.size() == 5 && !meshes[0].history && meshes[1].history && meshes[1].transform[0][0] == -1 &&
        meshes[1].previous[0][0] == 1 && meshes[0].orderGroup == meshes[1].orderGroup &&
        meshes[1].orderGroup != meshes[2].orderGroup && meshes[2].orderGroup != meshes[3].orderGroup &&
        meshes[3].orderGroup == meshes[4].orderGroup && meshes[0].materialIndex == shared->GetGlobalMaterialIndex() &&
        meshes[2].materialIndex == other->GetGlobalMaterialIndex() && meshes[2].materialIndex != meshes[0].materialIndex,
        "Rejected requests polluted the snapshot or distinct materials batched incorrectly");
    Check(!draws.SubmitDraw(scene, request, reason) && reason.find("closed") != std::string::npos,
        "Late draw was accepted after sealing");
    draws.Begin();
    draws.Seal(snapshot, passes);
    Check(snapshot.meshes.empty() && snapshot.stats.accepted == 0, "Transient draws leaked into the next frame");
    std::cout << "DRAW_LIFETIME_PASS accepted=4 groups=3 instances=5 stale=1 crossWorld=1 capacity=1 late=1 replay=0\n";
    const auto source = std::filesystem::path(project) / "Shared.vtimeline";
    const auto material = std::filesystem::path(project) / "Assets/Materials/Green.mat";
    VansFileFingerprint before, after;
    std::string error;
    Check(ComputeFileFingerprint(material, before, &error), error);
    VansTimelineSerialization::Json timeline;
    std::ifstream(source) >> timeline;
    const auto update = [&] {
        fixture.scene.BeginCameraControlFrame();
        fixture.scene.CaptureCameraControlBase();
        fixture.scene.UpdateTimelinePreviewsPostScript(0.);
        fixture.scene.UpdateTimelinePreviewsCamera(0.);
        fixture.scene.ResolveCameraControlFrame();
    };
    const auto verify = [&](float value) {
        Check(first->m_Material == shared && second->m_Material == shared && rigid->m_Material == shared && third->m_Material == other &&
            std::abs(shared->m_Lit->m_BasePBRParam.m_roughness - value) < .00001f &&
            other->m_Lit->m_BasePBRParam.m_roughness == independent, "Shared material playback or isolation failed");
        VansTimer::Update();
        Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
            fixture.renderer.WaitForIdle(), "Shared timeline frame was not submitted");
        Check(ComputeFileFingerprint(material, after, &error) && after.contentHash == before.contentHash,
            "Runtime material playback wrote the asset");
    };
    const auto play = [&](const std::string& id, float value, int priority, const char* mode) {
        auto candidate = timeline;
        auto& track = candidate.at("tracks").at(0);
        auto& section = track.at("sections").at(0);
        track["priority"] = priority;
        candidate["defaultCompletionMode"] = mode;
        track["completionMode"] = mode;
        section["completionMode"] = mode;
        section["channels"][0]["keys"][0]["value"] = value;
        VansTimelineAsset checked;
        if (!VansTimelineSerialization::Decode(candidate, checked, error)) throw std::runtime_error(error);
        TimelinePreviewStartRequest request;
        request.previewId = id;
        request.canonicalJson = VansTimelineSerialization::Encode(checked).dump();
        request.sourceAssetPath = source.string();
        const auto result = fixture.api.StartTimelinePreview(request);
        Check(result.success, "Shared material preview: " + result.message);
        const auto seek = fixture.api.SeekTimelinePreview(id, 30000, false);
        Check(seek.success, "Material seek: " + seek.message);
        update();
        const auto status = fixture.api.GetTimelinePreview(id);
        Check(status.state != TimelinePreviewState::Error, status.message);
        verify(value);
    };
    const auto stop = [&](const std::string& id, float value) {
        Check(fixture.api.StopTimelinePreview(id).success, "Shared material stop failed");
        update();
        verify(value);
    };
    verify(original);
    play("first", .15f, 10, "RestoreState");
    play("second", .7f, 20, "RestoreState");
    stop("second", .15f);
    stop("first", original);
    play("keep", .15f, 10, "KeepState");
    stop("keep", .15f);
    std::cout << "SHARED_TIMELINE_PASS references=3 independent=1 priority=20>10 restore=" << original
        << " kept=0.15 frames=7 sourceUnchanged=1\n";
    const auto bindHand = [&](VansRenderNode& target, const std::string& name) {
        auto actor = std::make_unique<VansAnimationNode>(name);
        Skeleton skeleton;
        skeleton.bones.resize(2);
        for (int i=0;i<2;++i)
        {
            auto& bone=skeleton.bones[i];
            bone.id=i;
            bone.name=i?"hand":"root";
            bone.canonicalPath=i?"/root/hand":"/root";
            bone.parentIndex=i-1;
            skeleton.boneNameToIndex.emplace(bone.name,i);
        }
        skeleton.bones[0].children={1};
        skeleton.BuildTopologicalOrder();
        actor->SetSkeleton(skeleton);
        Check(actor->SetController(std::make_unique<VansAnimationController>()), "Cannot bind hand skeleton");
        VertexBoneData weight;
        weight.AddBoneInfluence(1,1.f);
        auto binding=std::make_unique<VansAnimationRenderBinding>();
        Check(binding->Initialize(device.GetLogicDevice(),VansCommandRecordingConfig::MaximumFramesInFlight,
            actor->GetBoneSSBO(), name) && binding->UploadSkinWeights(
            {std::vector<VertexBoneData>(target.m_Mesh->GetMeshVertexCount(),weight)},name), "Hand GPU resources");
        binding->SetRenderNodes({&target}, *actor);
        target.SetSkeletonBoneEnabled(true);
        target.SetAnimationEnabled(true);
        target.SetVertexDeformationState({VANS_VERTEX_FEATURE_SKELETAL_SKINNING,actor.get(),binding.get(),0,
            &binding->GetBoneIdBuffer(0), &binding->GetBoneWeightBuffer(0)});
        target.MarkAnimationDescriptorDirty();
        Check(scene.RegisterAnimationRuntime(actor.get(),std::move(binding)), "Register hand pose");
        auto* registered=actor.release();
        Check(scene.BeginExternalAnimationEvaluation(registered), "External hand pose control");
        return registered;
    };
    // 同一网格、同一材质、静止根节点，局部手骨相反运动。左侧刚体仍共用该材质。
    auto* top=bindHand(*first,"TopHand");
    auto* bottom=bindHand(*second,"BottomHand");
    auto view=fixture.camera.CaptureView();
    view.pose.position={0,0,-4};
    view.pose.rotationDegrees=Vans::VansCameraLookRotation({0,0,1},{0,1,0});
    view.lens.fieldOfView=60.f;
    fixture.camera.ApplyView(view);
    fixture.camera.NotifyCameraCut();
    const auto frame=[&](float displacement) {
        const auto pose=[](VansAnimationNode& actor,float y) {
            Check(actor.GetController()->SubmitExternalModelPose(
                {glm::mat4(1.f),glm::translate(glm::mat4(1.f),glm::vec3(0,y,0))},actor.GetSkeleton(),.016f,
                VansExternalPoseEvaluationMode::DirectFinalPose), "Hand pose evaluation failed");
        };
        pose(*top,displacement);
        pose(*bottom,-displacement);
        scene.BeginDrawFrame();
        request.material=shared->m_AssetName;
        request.instances.resize(2);
        for (int i=0;i<2;++i)
        {
            auto& item=request.instances[i];
            item.transform=glm::scale(glm::translate(glm::mat4(1.f),glm::vec3(i?2.3f:-2.3f,0,0)),glm::vec3(.28f));
            item.previous.reset();
        }
        Check(scene.SubmitDraw(request,reason),reason);
        verify(.15f);
    };
    const auto readMotion=[&](int direction) {
        auto& image=VansRenderPassManager::GetInstance()->GetMotionVector(device.GetCurrentGBufferTargetSlot());
        std::vector<glm::vec4> motion;
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ReadHalfField>(image,1,motion)),
            "Deferred motion readback");
        const auto extent=image.GetImageCreateInfo().extent;
        unsigned upper=0,lower=0,reversed=0,lateral=0;
        for (size_t i=0;i<motion.size();++i)
        {
            const auto v=glm::vec2(motion[i])*glm::vec2(extent.width,extent.height);
            Check(std::isfinite(v.x)&&std::isfinite(v.y),"Invalid motion vector");
            if (std::abs(v.x)>.05f) ++lateral;
            if (std::abs(v.y)<.05f) continue;
            const bool high=i/extent.width<extent.height/2;
            ++(high?upper:lower);
            if ((high?-1:1)*direction*v.y<0) ++reversed;
        }
        std::cout<<"[SharedMotion] direction="<<direction<<" upper="<<upper<<" lower="<<lower
            <<" reversed="<<reversed<<" lateral="<<lateral<<'\n';
        Check(!lateral&&!reversed && (direction ? upper>256 && lower>256 : !upper && !lower),
            "Two local poses, rigid or transient instances shared motion history");
    };
    frame(0);
    frame(0);
    readMotion(0);
    frame(.15f);
    readMotion(1);
    frame(0);
    readMotion(-1);
    frame(0);
    readMotion(0);
    std::cout<<"SHARED_MOTION_PASS independentPoses=2 rigid=1 submittedInstances=2\n";

}

bool RunEditorTimelineDomainsGpuContractTests()
{
    try
    {
        using namespace Vans;
        using namespace Vans::EditorAPI;
        VANS_INIT_MAIN_THREAD();
        const char* project = std::getenv("FORESTENGINE_EDITOR_PRESENTATION_PROJECT");
        const char* output = std::getenv("FORESTENGINE_EDITOR_TIMELINE_DOMAIN_OUTPUT");
        const char* layers = std::getenv("VK_INSTANCE_LAYERS");
        Check(project && *project && output && *output, "Owned project and evidence output paths are required");
        Check(layers && std::string(layers).find("VK_LAYER_KHRONOS_validation") != std::string::npos,
            "Vulkan validation must be enabled");
        Check(!m_GraphicsDevice && !m_Scene, "Separate process required");
        NativeWindow window;
        Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(64, 64, "Editor Timeline domain contract", nullptr, nullptr);
        Check(window.handle != nullptr, "Native window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{640, 360}, &window, VansPresentationMode::Offscreen, true);
        Check(device->IsInitialized(), "Editor render device initialization failed");
        Validation validation(*device);
        {
            VansTests::ScenePreviewFixture fixture(*device);
            const auto root = fixture.Load(project, {}, true);
            VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
            auto& world = *fixture.scene.GetRuntimeWorld();
            const auto findEntity = [&](const char* name) {
                for (const auto& entity : root.at("entities"))
                    if (entity.at("name") == name) return world.Entities().FindByGuid(entity.at("id").get<std::string>());
                return VansEntityHandle{};
            };
            const auto cube = findEntity("DomainCube");
            Check(cube.IsValid(), "Owned DomainCube fixture is missing");
            auto view = fixture.camera.CaptureView();
            view.pose.position = {0.0f, 2.0f, 8.0f}; view.pose.rotationDegrees = {-7.0f, -90.0f, 0.0f};
            fixture.camera.ApplyView(view);
            glm::vec3 projected;
            Check(fixture.camera.ProjectWorldToViewport({0.0f, 1.0f, 0.0f}, projected),
                "Domain capture camera must face the actual cube");
            const auto transformHandle = world.FindComponentOwnedBy(cube, VansRuntimeComponentType_Transform);
            const auto* transform = world.FindStorage<VansRuntimeTransformComponent>(VansRuntimeComponentType_Transform)->Get(transformHandle);
            const auto renderHandle = world.FindComponentOwnedBy(cube, VansRuntimeComponentType_Render);
            const auto* render = world.FindStorage<VansRuntimeRenderComponent>(VansRuntimeComponentType_Render)->Get(renderHandle);
            Check(transform && render, "Actual runtime Transform/Render components are required");
            auto* node = render->renderNode ? render->renderNode : render->renderNodes.at(0);
            auto* originalMaterial = node->m_Material;
            Check(originalMaterial, "Owned fixture requires an actual PBR material");
            const auto originalTransform = VansTransformStore::Read(transform->transformStoreId);
            auto& light = fixture.scene.GetLightManager()->GetDirectionLights().front();
            const auto originalLight = light;
            const auto originalProfile = fixture.scene.GetPostProcessProfile();
            const auto materialRoughness = originalMaterial->m_Lit->m_BasePBRParam.m_roughness;
            const auto sourcePath = std::filesystem::path(project) / "Assets/DomainAcceptance.vtimeline";
            VansFileFingerprint before, after;
            std::string error;
            Check(ComputeFileFingerprint(sourcePath, before, &error), error);
            std::ifstream source(sourcePath);
            VansTimelineSerialization::Json json; source >> json;
            VansTimelineAsset asset;
            Check(VansTimelineSerialization::Decode(json, asset, error), error);
            Check(asset.tracks.size() == 7, "Owned joint-domain fixture must contain seven production track types");
            const auto isolated = [&](std::string_view type) {
                auto result = asset;
                result.tracks.erase(std::remove_if(result.tracks.begin(), result.tracks.end(), [&](const auto& track) {
                    return track.type.stableName != type;
                }), result.tracks.end());
                Check(result.tracks.size() == 1, "Expected exactly one selected domain track");
                result.durationTicks = 60000; result.playbackRange = {0, 60000}; result.workRange = {0, 60000};
                result.tracks.front().sections.front().startTick = 0;
                return result;
            };
            const auto update = [&]() {
                fixture.scene.BeginCameraControlFrame();
                fixture.scene.CaptureCameraControlBase();
                fixture.scene.UpdateTimelinePreviewsPostScript(0.0);
                fixture.scene.UpdateTimelinePreviewsCamera(0.0);
                fixture.scene.ResolveCameraControlFrame();
            };
            const auto start = [&](const VansTimelineAsset& value, const std::string& id) {
                TimelinePreviewStartRequest request; request.previewId = id;
                request.canonicalJson = VansTimelineSerialization::Encode(value).dump();
                request.sourceAssetPath = sourcePath.string();
                const auto result = fixture.api.StartTimelinePreview(request);
                Check(result.success, "Actual Editor preview failed to start: " + result.message);
                const auto seek = fixture.api.SeekTimelinePreview(id, 30000, false);
                Check(seek.success, "Actual Editor seek failed: " + seek.message);
                update();
            };
            const auto stop = [&](const std::string& id) {
                Check(fixture.api.StopTimelinePreview(id).success, "Actual Editor Stop failed");
                update();
            };
            const auto frame = [&](const std::string& name, VansDisplayCapture* capture = nullptr) {
                VansTimer::Update();
                Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
                    fixture.renderer.WaitForIdle(), "Real Editor domain frame failed");
                if (!name.empty()) Check(fixture.renderer.ExecuteRenderThreadTransaction(
                    std::make_unique<VansTests::CaptureEditorFrame>(std::filesystem::path(output) / (name + ".ppm"), capture)),
                    "Domain display readback failed");
            };
            const auto same = [](float a, float b) { return std::abs(a - b) < 0.00001f; };
            VansDisplayCapture baseline;
            frame("baseline", &baseline);
            // 读取方块中心的真实最终像素，避免仅凭 RuntimeWorld 标志就宣称可见性通过。
            const auto cubePatch = [&](const VansDisplayCapture& capture) {
                Check(capture.width == baseline.width && capture.height == baseline.height,
                    "Activation capture extent changed");
                const int centerX = static_cast<int>(projected.x * capture.width);
                const int centerY = static_cast<int>(projected.y * capture.height);
                Check(centerX >= 4 && centerY >= 4 && centerX + 4 < static_cast<int>(capture.width) &&
                    centerY + 4 < static_cast<int>(capture.height), "Cube patch is outside display");
                glm::vec3 result(0.0f);
                for (int y = centerY - 4; y <= centerY + 4; ++y)
                    for (int x = centerX - 4; x <= centerX + 4; ++x)
                    {
                        const auto offset = (static_cast<std::size_t>(y) * capture.width + x) * 3;
                        result += glm::vec3(capture.rgb[offset], capture.rgb[offset + 1], capture.rgb[offset + 2]);
                    }
                return result / 81.0f;
            };
            const auto baselinePatch = cubePatch(baseline);
            Check(baselinePatch.r > baselinePatch.g + 20.0f, "Baseline cube patch must show the authored brown material");
            const auto checkHidden = [&](const VansDisplayCapture& capture) {
                const auto actual = cubePatch(capture);
                std::cout << "EDITOR_ACTIVATION_PIXELS baseline=" << baselinePatch.r << ',' << baselinePatch.g << ',' << baselinePatch.b
                    << " hidden=" << actual.r << ',' << actual.g << ',' << actual.b << '\n';
                Check(glm::length(actual - baselinePatch) > 30.0f &&
                    std::abs(actual.r - actual.g) < 3.0f && std::abs(actual.g - actual.b) < 3.0f,
                    "Activation changed entity state but did not remove the cube from the final display");
            };
            const auto checkVisible = [&](const VansDisplayCapture& capture) {
                Check(glm::length(cubePatch(capture) - baselinePatch) < 3.0f,
                    "Restoring activation did not restore the cube in the final display");
            };

            // 方向光不支持 range：此前合法通道的写入也必须随本次失败原子撤回。
            auto invalidLight = isolated(TimelineNames::Light);
            VansTimelineChannel invalidChannel; invalidChannel.id = "unavailable-range";
            invalidChannel.name = "range"; invalidChannel.type = VansTimelineValueType::Float;
            invalidChannel.keys.push_back({"unavailable-range-key", 0, 99.0f, VansTimelineInterpolation::Constant});
            invalidLight.tracks.front().sections.front().channels.push_back(invalidChannel);
            start(invalidLight, "invalid-light");
            Check(fixture.api.GetTimelinePreview("invalid-light").state == TimelinePreviewState::Error,
                "Unavailable directional-light channel must fault the actual preview");
            std::cout << "EDITOR_TIMELINE_LIGHT_FAILURE_OBSERVED intensity=" << light.m_Intensity
                << " baseline=" << originalLight.m_Intensity << " color=" << light.m_Color.r << ','
                << light.m_Color.g << ',' << light.m_Color.b << '\n';
            Check(same(light.m_Intensity, originalLight.m_Intensity) && light.m_Color == originalLight.m_Color,
                "Failed Light preview left an earlier valid channel applied");
            stop("invalid-light");

            for (const auto type : {TimelineNames::Transform, TimelineNames::Property, TimelineNames::Light,
                TimelineNames::MaterialParameter, TimelineNames::MaterialSwitch, TimelineNames::FadePostProcess,
                TimelineNames::Activation})
            {
                const std::string id(type);
                const auto value = isolated(type);
                start(value, id);
                Check(fixture.api.GetTimelinePreview(id).state != TimelinePreviewState::Error,
                    "Domain preview faulted: " + id + ": " + fixture.api.GetTimelinePreview(id).message);
                for (unsigned held = 0; held < 3; ++held) update();
                const auto current = VansTransformStore::Read(transform->transformStoreId);
                if (type == TimelineNames::Transform) Check(current.m_Position == glm::vec3(1.5f, 1.0f, 0.0f), "Transform output did not reach actual Scene store");
                if (type == TimelineNames::Property) Check(current.m_Scale == glm::vec3(1.25f, 1.5f, 1.75f), "Property output did not reach actual Scene store");
                if (type == TimelineNames::Light) Check(same(light.m_Intensity, 7.0f) && light.m_Color == glm::vec3(.1f, .7f, 1.0f), "Light output or stationary hold is incorrect");
                if (type == TimelineNames::MaterialParameter) {
                    Check(node->m_Material == originalMaterial && same(originalMaterial->m_Lit->m_BasePBRParam.m_roughness, .15f),
                    "Timeline parameter did not update the bound shared material");
            }
                if (type == TimelineNames::MaterialSwitch) Check(node->m_Material != originalMaterial &&
                    node->m_Material == fixture.scene.FindMaterialAsset(value.tracks.front().sections.front().assetGuid), "Material Switch did not reach actual render node");
                if (type == TimelineNames::FadePostProcess) Check(same(fixture.scene.GetPostProcessProfile().m_TimelineFadeOpacity, .7f), "Fade output did not reach actual post-process profile");
                if (type == TimelineNames::Activation) Check(!world.Entities().Get(cube)->selfActive, "Activation output did not reach actual Scene entity");
                VansDisplayCapture appliedCapture;
                frame(id, type == TimelineNames::Activation ? &appliedCapture : nullptr);
                if (type == TimelineNames::Activation) checkHidden(appliedCapture);
                stop(id);
                const auto restored = VansTransformStore::Read(transform->transformStoreId);
                Check(restored.m_Position == originalTransform.m_Position && restored.m_Scale == originalTransform.m_Scale,
                    "Domain Stop failed to restore actual Transform");
                Check(same(light.m_Intensity, originalLight.m_Intensity) && light.m_Color == originalLight.m_Color,
                    "Domain Stop failed to restore actual Light");
                Check(node->m_Material == originalMaterial && same(originalMaterial->m_Lit->m_BasePBRParam.m_roughness, materialRoughness),
                    "Domain Stop failed to restore actual Material");
                Check(same(fixture.scene.GetPostProcessProfile().m_TimelineFadeOpacity, originalProfile.m_TimelineFadeOpacity) &&
                    world.Entities().Get(cube)->selfActive, "Domain Stop failed to restore Fade/Activation");
                VansDisplayCapture restoredCapture;
                frame("restored-" + id, type == TimelineNames::Activation ? &restoredCapture : nullptr);
                if (type == TimelineNames::Activation) checkVisible(restoredCapture);
                std::cout << "EDITOR_TIMELINE_DOMAIN_GPU_PASS type=" << type << " apply=actual hold=3 stop=restored frame=submitted\n";
            }
            // 同一生产 Activation applier 的组件作用域也必须影响最终画面，并保留实体开关。
            auto componentActivation = isolated(TimelineNames::Activation);
            const auto componentBindingIt = std::find_if(componentActivation.bindings.begin(), componentActivation.bindings.end(),
                [](const auto& binding) { return binding.id == "cube"; });
            Check(componentBindingIt != componentActivation.bindings.end(), "Owned cube binding is missing");
            auto& componentBinding = *componentBindingIt;
            componentBinding.kind = VansTimelineBindingKind::SceneComponent;
            componentBinding.componentGuid = world.GetComponentHeader(renderHandle)->stableGuid;
            componentBinding.componentType = "render";
            auto& componentTrack = componentActivation.tracks.front();
            componentTrack.extensionData = VansSerializedValue::Object({
                {"scope", VansSerializedValue::String("ComponentEnabled")},
                {"stateWhenInside", VansSerializedValue::Bool(false)},
                {"stateBefore", VansSerializedValue::String("Restore")},
                {"stateAfter", VansSerializedValue::String("Restore")}});
            componentTrack.sections.front().extensionData = componentTrack.extensionData;
            start(componentActivation, "component-activation");
            Check(fixture.api.GetTimelinePreview("component-activation").state != TimelinePreviewState::Error,
                "Component Activation preview faulted: " + fixture.api.GetTimelinePreview("component-activation").message);
            Check(world.Entities().Get(cube)->selfActive && !world.IsComponentEffectivelyEnabled(renderHandle),
                "Component Activation must disable the renderer while retaining entity activity");
            VansDisplayCapture componentHidden;
            frame("component-activation", &componentHidden); checkHidden(componentHidden);
            stop("component-activation");
            Check(world.IsComponentEffectivelyEnabled(renderHandle), "Component Activation Stop failed to restore renderer");
            VansDisplayCapture componentRestored;
            frame("restored-component-activation", &componentRestored); checkVisible(componentRestored);
            std::cout << "EDITOR_TIMELINE_ACTIVATION_GPU_PASS entity_and_component=hidden stop=visible pixels=actual\n";
            // 暂停或重复求值不能继续叠加上一帧已经写入的混合结果。
            const auto stationary = [&](const VansTimelineAsset& value, const std::string& id,
                const glm::vec3& position, const glm::vec3& scale,
                const glm::quat& rotation = glm::quat(1, 0, 0, 0)) {
                start(value, id);
                Check(fixture.api.GetTimelinePreview(id).state != TimelinePreviewState::Error,
                    "Stationary domain preview faulted: " + id + ": " + fixture.api.GetTimelinePreview(id).message);
                for (unsigned held = 0; held < 4; ++held) {
                    const auto actual = VansTransformStore::Read(transform->transformStoreId);
                    std::cout << "EDITOR_TIMELINE_STATIONARY_OBSERVED case=" << id << " held=" << held
                        << " position=" << actual.m_Position.x << ',' << actual.m_Position.y << ',' << actual.m_Position.z
                        << " scale=" << actual.m_Scale.x << ',' << actual.m_Scale.y << ',' << actual.m_Scale.z << '\n';
                    Check(glm::length(actual.m_Position - position) < .00001f &&
                        glm::length(actual.m_Scale - scale) < .00001f &&
                        std::abs(glm::dot(glm::quat(glm::radians(actual.m_Rotation)), rotation)) > .99999f,
                        "Repeated stationary evaluation accumulated a previous Timeline result: " + id);
                    update();
                }
                frame(id);
                stop(id);
                const auto restored = VansTransformStore::Read(transform->transformStoreId);
                Check(restored.m_Position == originalTransform.m_Position && restored.m_Scale == originalTransform.m_Scale,
                    "Stationary domain Stop failed to restore baseline: " + id);
                std::cout << "EDITOR_TIMELINE_STATIONARY_GPU_PASS case=" << id << " held=4 stop=restored\n";
            };
            auto weightedTransform = isolated(TimelineNames::Transform);
            weightedTransform.tracks.front().sections.front().easeInTicks = 60000;
            stationary(weightedTransform, "weighted-transform", glm::vec3(.75f, 1, 0), originalTransform.m_Scale);
            auto additiveTransform = isolated(TimelineNames::Transform);
            additiveTransform.tracks.front().blendMode = VansTimelineBlendMode::Additive;
            stationary(additiveTransform, "additive-transform", glm::vec3(1.5f, 2, 0), originalTransform.m_Scale);
            auto weightedProperty = isolated(TimelineNames::Property);
            weightedProperty.tracks.front().sections.front().easeInTicks = 60000;
            stationary(weightedProperty, "weighted-property", originalTransform.m_Position, glm::vec3(1.625f, 1.75f, 1.875f));
            auto additiveProperty = isolated(TimelineNames::Property);
            additiveProperty.tracks.front().blendMode = VansTimelineBlendMode::Additive;
            stationary(additiveProperty, "additive-property", originalTransform.m_Position, glm::vec3(3.25f, 3.5f, 3.75f));
            auto weightedRotation = isolated(TimelineNames::Transform);
            weightedRotation.tracks.front().sections.front().easeInTicks = 60000;
            auto& rotationChannel = weightedRotation.tracks.front().sections.front().channels.front();
            rotationChannel.name = "rotation"; rotationChannel.type = VansTimelineValueType::Quaternion;
            const auto rightAngle = glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 1, 0));
            rotationChannel.keys.front().value = VansTimelineQuaternion{{rightAngle.x, rightAngle.y, rightAngle.z, rightAngle.w}};
            stationary(weightedRotation, "weighted-rotation", originalTransform.m_Position, originalTransform.m_Scale,
                glm::angleAxis(glm::radians(45.0f), glm::vec3(0, 1, 0)));
            auto constraint = isolated(TimelineNames::Transform);
            auto& constraintTrack = constraint.tracks.front();
            constraintTrack.type = VansTimelineTrackTypeRef::FromName(std::string(TimelineNames::Constraint));
            constraintTrack.extensionData = DecodeSerializedValueJson(nlohmann::json{
                {"constraintType", "Position"}, {"sourceBindingId", "sun"}, {"maintainOffset", false},
                {"offsetPosition", {4, 3, 2}}, {"offsetBasis", "World"}, {"axisMask", 1}, {"weight", .5f}});
            constraintTrack.sections.front().extensionData = constraintTrack.extensionData;
            constraintTrack.sections.front().channels.clear();
            stationary(constraint, "weighted-constraint", glm::vec3(2, 1, 0), originalTransform.m_Scale);
            auto joint = weightedTransform;
            joint.tracks.push_back(weightedProperty.tracks.front());
            stationary(joint, "weighted-transform-property-overlap", glm::vec3(.75f, 1, 0), glm::vec3(1.625f, 1.75f, 1.875f));
            // 同一目标的后写 Constraint 使用首次接管时的输入；保持既有顺序和 LIFO 停止恢复。
            joint = weightedTransform;
            auto upper = constraint.tracks.front(); upper.id = "constraint-overlap"; upper.order = 1;
            upper.sections.front().id = "constraint-overlap-section";
            joint.tracks.push_back(std::move(upper));
            stationary(joint, "weighted-transform-constraint-overlap", glm::vec3(2.375f, 1, 0), originalTransform.m_Scale);
            Check(ComputeFileFingerprint(sourcePath, after, &error), error);
            Check(before.contentHash == after.contentHash && before.size == after.size,
                "Preview changed Timeline authoring source");
            Check(fixture.api.GetPlayState() == EnginePlayState::Edit, "Domain acceptance must remain in Editor mode");
        }
        Check(validation.errors.load() == 0, "Vulkan validation failed during Timeline domain apply/restore");
        std::cout << "EDITOR_TIMELINE_DOMAINS_GPU_PASS tracks=8 stationary_cases=8 light_failure=atomic validation_errors=0 source=unchanged mode=Editor\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "EDITOR_TIMELINE_DOMAINS_GPU_FAIL " << error.what() << '\n';
        return false;
    }
}

bool RunEditorFrameFailureGpuContractTests()
{
    try
    {
        VANS_INIT_MAIN_THREAD();
        const char* project = std::getenv("FORESTENGINE_EDITOR_PRESENTATION_PROJECT");
        const char* layers = std::getenv("VK_INSTANCE_LAYERS");
        Check(project && *project, "Project path is required");
        Check(layers && std::string(layers).find("VK_LAYER_KHRONOS_validation") != std::string::npos,
            "Vulkan validation must be enabled");
        Check(!m_GraphicsDevice && !m_Scene, "Separate process required");
        NativeWindow window;
        Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(64, 64, "Editor frame-failure contract", nullptr, nullptr);
        Check(window.handle != nullptr, "Native window creation failed");
        FrameFailureObserver observer;
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{640, 360}, &window, VansPresentationMode::Offscreen, true);
        Check(device->IsInitialized(), "Editor render device initialization failed");
        {
            Validation validation(*device);
            {
                VansTests::ScenePreviewFixture fixture(*device);
                fixture.Load(project, {}, true);
                Check(fixture.api.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit,
                    "Failure contract must remain in Editor mode");
                auto recording = fixture.project.GetProjectSettings().GetRenderRuntimeConfig();
                for (const unsigned framesInFlight : {1u, 2u, 1u, 2u})
                {
                    recording.commandRecording.framesInFlight = framesInFlight;
                    const auto applied = ApplyRenderSettings(*device, &fixture.renderer, recording);
                    Check(applied.accepted, "Frame-ring reconfiguration failed: " + applied.error);
                    if (framesInFlight == 1)
                    {
                        // Fail once after the new frame data has been staged, then allow ring recovery.
                        static const auto create = vkCreateSemaphore;
                        struct Restore { ~Restore() { vkCreateSemaphore = create; } } restore;
                        vkCreateSemaphore = [](VkDevice, const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*, VkSemaphore*) {
                            vkCreateSemaphore = create;
                            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
                        };
                        auto grow = recording.commandRecording;
                        grow.framesInFlight = 2;
                        const auto rejected = ApplyRenderSettings(*device, &fixture.renderer, grow);
                        Check(!rejected.accepted && vkCreateSemaphore == create, "Frame growth failure did not roll back");
                    }
                    Check(device->GetConfiguredFramesInFlight() == framesInFlight,
                        "Frame-ring test did not select the requested slot count");
                    for (unsigned slot = 0; slot < VansCommandRecordingConfig::MaximumFramesInFlight; ++slot)
                    {
                        const bool active = slot < framesInFlight;
                        Check(bool(device->GetCameraDataBuffer(slot).GetNativeBuffer()) == active &&
                            bool(device->GetLightDataBuffer(slot).GetNativeBuffer()) == active &&
                            bool(device->GetLightCookieDataBuffer(slot).GetNativeBuffer()) == active &&
                            bool(fixture.scene.GetInstanceTransformDataBuffer(slot).GetNativeBuffer()) == active,
                            "Frame input allocation does not match the active slot count");
                    }
                    for (unsigned frame = 0; frame < 3; ++frame)
                    {
                        VansTimer::Update();
                        Check(fixture.renderer.BeginFrame(fixture.camera), "Reconfigured frame preparation failed");
                        Check(bool(fixture.renderer.SubmitFrame()) && fixture.renderer.WaitForIdle(),
                            "Reconfigured frame graph did not retain its device/queue binding");
                    }
                }
                std::cout << "EDITOR_FRAME_RING_RECONFIGURE_PASS frames_in_flight=1,2,1,2 rollback=2 mode=Editor\n";
                // 保留第二帧槽的待退役图；槽 0 的同步对象在逻辑设备销毁前仍存活。
                for (unsigned frame = 0; frame < 2; ++frame)
                {
                    VansTimer::Update();
                    Check(fixture.renderer.BeginFrame(fixture.camera), "Failure frame preparation failed");
                    Check(bool(fixture.renderer.SubmitFrame()), "Failure frame submission failed");
                }
                Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ArmFrameFailure>(observer)),
                    "Could not arm wait failure after actual GPU completion");
            }
            Check(validation.errors.load() == 0, "Vulkan validation failed during injected frame cleanup");
        }
        device.reset();
        Check(observer.waits > 0 && !observer.destroyed.empty(), "Failure did not exercise pending work and fence destruction");
        Check(observer.destroyedFenceWaits == 0,
            "Frame cleanup waited on destroyed fences: " + std::to_string(observer.destroyedFenceWaits));
        std::cout << "EDITOR_FRAME_FAILURE_GPU_PASS mode=Editor real_gpu_idle=1 injected_wait_failure=1 waits="
            << observer.waits << " destroyed_fences=" << observer.destroyed.size()
            << " destroyed_fence_waits=0 validation_errors=0\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "EDITOR_FRAME_FAILURE_GPU_FAIL " << error.what() << '\n';
        return false;
    }
}

bool RunMainCameraCullingGpuContractTests(const char* projectPath, const char* routePath)
{
    using namespace Vans;
    try
    {
        VANS_INIT_MAIN_THREAD();
        NativeWindow window;
        Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(960, 540, "Main camera culling contract", nullptr, nullptr);
        Check(window.handle != nullptr, "Native host window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{960, 540}, &window, VansPresentationMode::Offscreen, true);
        Check(device->IsInitialized(), "Offscreen device initialization failed");
        VansTests::ScenePreviewFixture fixture(*device);
        fixture.Load(projectPath);
        std::ifstream routeFile(routePath);
        const auto route = nlohmann::json::parse(routeFile);
        const auto& key = route.at("keys").at(0);
        const auto position = key.at("position").get<std::array<float, 3>>();
        const auto rotation = key.at("rotation").get<std::array<float, 3>>();
        auto cameraView = fixture.camera.CaptureView();
        cameraView.pose.position = {position[0], position[1], position[2]};
        cameraView.pose.rotationDegrees = {rotation[0], rotation[1], rotation[2]};
        fixture.camera.ApplyView(cameraView);
        fixture.camera.NotifyCameraCut();
        const auto frame = [&](bool includeCulledNodes) {
            VansTimer::Update();
            Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
                fixture.renderer.WaitForIdle(), "Native scene frame failed");
            CameraCullingFrame output;
            Check(fixture.renderer.ExecuteRenderThreadTransaction(
                std::make_unique<ReadCameraCullingFrame>(fixture.scene, output, includeCulledNodes)),
                "Opaque submission readback failed");
            return output;
        };
        const auto initial = frame(false);
        Check(initial.visibility.stats.enabled && !initial.visibility.stats.historyValid &&
            initial.frustumRejected > 0 && !initial.packets.empty(), "Initial frame did not exercise conservative draw and frustum rejection");
        CameraCullingFrame withoutDebug;
        for (unsigned i = 0; i < 16; ++i)
        {
            withoutDebug = frame(false);
            if (withoutDebug.visibility.stats.culledDrawCallCount > 0)
                break;
        }
        Check(withoutDebug.visibility.stats.historyValid && withoutDebug.visibility.stats.culledDrawCallCount > 0 &&
            withoutDebug.packets.size() < initial.packets.size(), "Occlusion must cull draws without a diagnostics reader");
        const auto firstDebug = frame(true);
        Check(firstDebug.visibility.culledNodes.empty(), "Culled-node details were captured before being requested");
        uint64_t hidden = 0;
        CameraCullingFrame settled;
        for (unsigned i = 0; i < 16 && hidden == 0; ++i)
        {
            settled = frame(true);
            if (!settled.visibility.stats.historyValid || settled.visibility.stats.culledDrawCallCount == 0)
                continue;
            for (const auto& node : settled.visibility.culledNodes)
                if (node.cullClass == VansMainCameraCullClass::Opaque &&
                    initial.packets.count(node.nodeId) != 0 && settled.packets.count(node.nodeId) == 0)
                {
                    hidden = node.nodeId;
                    break;
                }
        }
        Check(hidden != 0 && !settled.packets.empty(), "No GPU-occluded opaque object was removed from the real draw submission");
        fixture.camera.NotifyCameraCut();
        const auto cut = frame(true);
        const auto next = frame(true);
        Check(!cut.visibility.stats.historyValid && !next.visibility.stats.historyValid &&
            cut.packets.count(hidden) != 0 && next.packets.count(hidden) != 0, "An old Hi-Z result suppressed draw after a camera cut");

        CameraCullingFrame stationary;
        for (unsigned i = 0; i < 16; ++i)
        {
            stationary = frame(false);
            if (stationary.visibility.stats.culledDrawCallCount > 0)
                break;
        }
        Check(stationary.visibility.stats.culledDrawCallCount > 0, "Occlusion did not recover after the cut");
        // Offscreen can retire in one slot. Two moves must already exceed the
        // budget because a retired result uses depth from before its dispatch.
        const float step = fixture.scene.GetMainCameraHiZCullSettings().cameraMotionDisableDistance * 0.6f;
        Check(step > 0.0f, "Motion test requires a positive camera-motion threshold");
        CameraCullingFrame moving;
        for (unsigned i = 1; i <= 3; ++i)
        {
            auto movedView = cameraView;
            movedView.pose.position.x += step * static_cast<float>(i);
            fixture.camera.ApplyView(movedView);
            moving = frame(false);
            std::cout << "MAIN_CAMERA_CULLING_MOTION step=" << i << " culled="
                << moving.visibility.stats.culledDrawCallCount << '\n';
            Check(moving.visibility.stats.historyValid, "Each camera step must remain individually compatible");
        }
        Check(moving.visibility.stats.culledDrawCallCount == 0 && !moving.packets.empty(),
            "Retired Hi-Z still suppresses draws after cumulative camera motion exceeded its source-view budget");
        for (unsigned i = 0; i < 4 && moving.visibility.stats.culledDrawCallCount == 0; ++i)
            moving = frame(false);
        Check(moving.visibility.stats.culledDrawCallCount > 0,
            "Hi-Z did not recover after new depth from the stationary camera retired");

        auto settings = fixture.scene.GetMainCameraHiZCullSettings();
        settings.depthBiasMeters += 0.15f;
        fixture.scene.SetMainCameraHiZCullSettings(settings);
        const auto changedPolicy = frame(false);
        Check(!changedPolicy.visibility.stats.historyValid && changedPolicy.visibility.stats.culledDrawCallCount == 0,
            "Changing the Hi-Z depth bias must revoke retired results on the same frame");

        settings.enabled = false;
        fixture.scene.SetMainCameraHiZCullSettings(settings);
        const auto disabled = frame(false);
        Check(!disabled.visibility.stats.enabled && !disabled.visibility.stats.historyValid &&
            disabled.visibility.stats.candidateCount == 0 && disabled.visibility.stats.culledDrawCallCount == 0 &&
            disabled.frustumRejected > 0 && !disabled.packets.empty(),
            "Disabling Hi-Z must keep current frustum rejection and stop history queries");
        settings.enabled = true;
        fixture.scene.SetMainCameraHiZCullSettings(settings);
        const auto reenabled = frame(false);
        Check(!reenabled.visibility.stats.historyValid && reenabled.visibility.stats.culledDrawCallCount == 0 &&
            reenabled.visibility.stats.candidateCount > 0,
            "Re-enabling Hi-Z must start with cold visibility history");

        std::cout << "MAIN_CAMERA_CULLING_GPU_PASS frustum_rejected=" << initial.frustumRejected
            << " packets_initial=" << initial.packets.size() << " packets_settled=" << settled.packets.size()
            << " occluded_draws=" << settled.visibility.stats.culledDrawCallCount
            << " culled_without_debug=" << withoutDebug.visibility.stats.culledDrawCallCount
            << " debug_on_demand=1 restored_on_cut=1 restored_following_frame=1 rejected_stale_motion=1"
            << " occlusion_recovered=1 policy_change_invalidates=1"
            << " frustum_rejected_with_hiz_off=" << disabled.frustumRejected << " cold_reenable=1\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "MAIN_CAMERA_CULLING_GPU_FAIL " << error.what() << '\n';
        return false;
    }
}

bool RunSurfaceRippleGpuContractTests(const char* projectPath)
{
    using namespace Vans;
    try
    {
        VANS_INIT_MAIN_THREAD();
        const char* layers = std::getenv("VK_INSTANCE_LAYERS");
        Check(layers && std::string_view(layers).find("VK_LAYER_KHRONOS_validation") != std::string_view::npos,
            "Vulkan validation is required");
        NativeWindow window;
        Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(640, 360, "Surface ripple contract", nullptr, nullptr);
        Check(window.handle != nullptr, "Native host window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{640, 360}, &window, VansPresentationMode::Offscreen, true);
        Check(device->IsInitialized(), "Offscreen device initialization failed");
        Validation validation(*device);
        struct ProfilerLifetime
        {
            VansVKDevice& device;
            ~ProfilerLifetime()
            {
                VansProfiler::Get().SetCaptureEnabled(false);
                device.WaitForDevice();
                VansGpuProfiler::Get().Destroy();
            }
        } gpuProfiler{*device};
        VansTests::ScenePreviewFixture fixture(*device);
        fixture.Load(projectPath);
        fixture.renderer.InitializeGpuProfiler();
        auto& profiler = VansProfiler::Get();
        profiler.SetCaptureEnabled(true);

        struct WeatherCase { const char* name; bool enabled; float rate; };
        constexpr WeatherCase cases[] = {
            {"cold_dry", false, 18.0f}, {"wet", true, 18.0f},
            {"zero_rate", true, 0.0f}, {"wet_again", true, 18.0f}, {"dry_again", false, 18.0f}
        };
        std::array<uint64_t, std::size(cases)> frames{};
        for (size_t i = 0; i < std::size(cases); ++i)
        {
            auto weather = fixture.scene.GetRainSettings();
            weather.enabled = cases[i].enabled;
            weather.rainRateMmPerHour = cases[i].rate;
            std::string error;
            Check(fixture.scene.ApplyRainSettings(weather, error), error);
            VansTimer::Update();
            profiler.BeginFrame();
            frames[i] = profiler.GetActiveFrameIndex();
            Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
                fixture.renderer.WaitForIdle(), "Native weather frame failed");
            profiler.EndFrame();
        }

        // GPU timestamps retire after later frame slots have advanced.
        for (int frame = 0; frame < 3; ++frame)
        {
            VansTimer::Update();
            profiler.BeginFrame();
            Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
                fixture.renderer.WaitForIdle(), "Native weather timing retirement failed");
            profiler.EndFrame();
        }
        for (size_t i = 0; i < std::size(cases); ++i)
        {
            ProfileFrame frame;
            profiler.BuildFrameSnapshot(frames[i], frame);
            Check(frame.gpuStatus == VansProfileGpuStatus::Complete, "Missing GPU timestamp data");
            const auto count = std::count_if(frame.events.begin(), frame.events.begin() + frame.eventCount,
                [](const ProfileEvent& event) {
                    return (event.flags & ProfileEventFlagGpu) && std::string_view(event.name) == "Surface Weather Ripple";
                });
            Check(count == int(cases[i].enabled && cases[i].rate > 0.0f),
                std::string("Unexpected ripple dispatch count for ") + cases[i].name);
            std::cout << "SURFACE_RIPPLE_GPU_STATE " << cases[i].name << " dispatches=" << count << '\n';
        }
        profiler.SetCaptureEnabled(false);
        Check(validation.errors.load() == 0, "Vulkan validation found a surface-ripple lifetime error");
        std::cout << "SURFACE_RIPPLE_GPU_PASS validationErrors=0\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "SURFACE_RIPPLE_GPU_FAIL " << error.what() << '\n';
        return false;
    }
}


namespace
{
void PrintPublishedFixtureImageMap(VansScene& scene,VansVKDevice& device,const char* phase)
{
    // 仅在资源事务/提交均已完成的测试边界枚举现有 owner，不改变任何布局或就绪状态。
    const auto print=[&](const char* owner,const char* name,VkImage image,std::uint32_t slot=UINT32_MAX)
    {
        if(!image)return;
        std::cout<<"[PublishedResourceMap] phase="<<phase<<" frameSlot="<<device.GetFrameResourceSlot()
            <<" owner="<<owner<<" name="<<name<<" resourceSlot="<<slot<<" image=0x"
            <<std::hex<<reinterpret_cast<std::uint64_t>(image)<<std::dec<<'\n';
    };
    if (auto* preview = device.GetPunctualShadowDebugImage())
        print("PunctualShadowPreview", "Runtime.PunctualShadow.DebugPreview", preview->GetImage());
    if (auto* emissive = scene.GetRectLightRenderResources().EmissiveArray())
        print("RectLight", "Runtime.RectLight.EmissiveArray", emissive->GetImage().GetImage());
    if (auto* shadow = device.GetScreenSpaceShadowResult())
        print("ScreenSpaceShadow", "Runtime.ScreenSpaceShadow.Result", shadow->GetImage());
    if (auto* minMax = device.GetCascadeShadowMinMax())
        print("ScreenSpaceShadow", "Runtime.CascadeShadow.MinMax", minMax->GetImage());
    for (std::size_t i = 0; i < static_cast<std::size_t>(VansVKSSGI::Image::Count); ++i)
    {
        const auto target = static_cast<VansVKSSGI::Image>(i);
        if (auto* image = device.GetSSGI().GetImage(target))
            print("SSGI", VansVKSSGI::ImageName(target), image->GetImage());
    }
    if (auto* hzb = device.GetSceneDepthPyramid())
        print("HZB", "Runtime.HZB.Result", hzb->GetImage());
    if (auto* hzb = device.GetOcclusionDepthPyramid())
        print("HZB", "Runtime.HZB.OcclusionResult", hzb->GetImage());
    const auto gtao = device.GetGTAOImages();
    for (const auto& [name, image] : {
        std::pair{ "Runtime.GTAO.Raw", gtao.raw }, std::pair{ "Runtime.GTAO.Depth", gtao.depth },
        std::pair{ "Runtime.GTAO.Edges", gtao.edges }, std::pair{ "Runtime.GTAO.Result", gtao.result } })
    {
        if (image)
            print("GTAO", name, image->GetImage());
    }
    auto& passes=*VansRenderPassManager::GetInstance();
    for (const auto& [name, image] : device.GetSSRImages())
        if (image)
            print("SSR", name, image->GetImage());
    const auto exposure = device.GetExposureImages();
    if (exposure.luminance)
        print("Exposure", "Runtime.PostProcess.Exposure.Luminance", exposure.luminance->GetImage());
    if (exposure.currentEV)
        print("Exposure", "Runtime.PostProcess.Exposure.Current", exposure.currentEV->GetImage());
    if (exposure.multiplier)
        print("Exposure", "Runtime.Upscaler.ExposureMultiplier", exposure.multiplier->GetImage());
    if (auto* dof = device.GetDepthOfFieldResult())
        print("DepthOfField", VansVKDepthOfField::ResultName, dof->GetImage());
    for (const auto& [name, image] : device.GetBloomImages())
        if (image)
            print("Bloom", name, image->GetImage());
    print("RenderPass","sceneColor",passes.GetColor().GetImage());
    print("RenderPass","diffuseExitantHistory",passes.GetDiffuseExitantRadianceHistory().GetImage());
    print("RenderPass","waterBackgroundPyramid",passes.GetWaterBackgroundPyramid().GetImage());
    print("RenderPass","waterNormal",passes.GetWaterGBufNormal().GetImage());
    print("RenderPass","waterScatter",passes.GetWaterGBufScatter().GetImage());
    print("RenderPass","waterAbsorption",passes.GetWaterGBufAbsorption().GetImage());
    print("RenderPass","waterLinearDepth",passes.GetWaterGBufLinearDepth().GetImage());
    print("RenderPass","finalDisplay",passes.GetFinalDisplayColor().GetImage());
    print("RenderPass","emptyDecal",passes.GetEmptyDecal().GetImage());
    if(auto* image=passes.GetDisplayPostProcessInput())print("RenderPass","displayInput",image->GetImage());
    for(std::uint32_t slot=0;slot<passes.GetGBufferFrameTargetCount();++slot)
    {
        print("GBuffer","depth",passes.GetDepth(slot).GetImage(),slot);
        print("GBuffer","motion",passes.GetMotionVector(slot).GetImage(),slot);
        print("GBuffer","normal",passes.GetNormal(slot).GetImage(),slot);
        print("GBuffer","gbuffer0",passes.GetGbuffer0(slot).GetImage(),slot);
        print("GBuffer","gbuffer1",passes.GetGbuffer1(slot).GetImage(),slot);
        print("GBuffer","gbuffer2",passes.GetGbuffer2(slot).GetImage(),slot);
        print("GBuffer","treeVisibility",passes.GetTreeLocalVisibility(slot).GetImage(),slot);
        print("GBuffer","temporalHints",passes.GetOpaqueTemporalHints(slot).GetImage(),slot);
        print("GBuffer","temporalReactive",passes.GetOpaqueTemporalReactive(slot).GetImage(),slot);
    }
    for(std::uint32_t slot=0;slot<passes.GetRawOpaqueSceneColorTargetCount();++slot)
        print("RenderPass","rawOpaqueSceneColor",passes.GetRawOpaqueSceneColor(slot).GetImage(),slot);
    for(std::uint32_t slot=0;slot<passes.GetSceneColorSnapshotTargetCount();++slot)
    {
        print("RenderPass","viewBackground",passes.GetViewBackground(slot).GetImage(),slot);
    }
    const auto& temporalSurface = device.GetTemporalSurface();
    for(std::uint32_t slot=0;slot<temporalSurface.SlotCount();++slot)
    {
        auto& images = temporalSurface.Images(slot);
        print("TemporalSurface","depth",images.depth.GetImage(),slot);
        print("TemporalSurface","motion",images.motion.GetImage(),slot);
        print("TemporalSurface","coverage",images.coverage.GetImage(),slot);
        print("TemporalSurface","reactive",images.reactive.GetImage(),slot);
    }
    for(std::uint32_t slot=0;slot<passes.GetHairFrameTargetCount();++slot)
    {
        print("Hair","color",passes.GetHairColor(slot).GetImage(),slot);
        print("Hair","opticalDepth",passes.GetHairOpticalDepth(slot).GetImage(),slot);
    }
    if(auto* cloud=scene.GetVolumetricCloudSystem())
    {
        const auto images=cloud->GetViewResourceImages();
        print("Cloud","radiance",images.radiance);print("Cloud","depth",images.depth);print("Cloud","opticalDepth",images.opticalDepth);
    }
    if(auto* media=scene.GetNearMediaSystem())
    {
        const auto images=media->GetResourceImages();
        print("NearMedia","rawInjection",images.rawInjection);
        print("NearMedia","materialScatteringExtinction",images.materialScatteringExtinction);
        print("NearMedia","materialLightingPhaseCloud",images.materialLightingPhaseCloud);
        print("NearMedia","materialEmissiveWeight",images.materialEmissiveWeight);
        print("NearMedia","volumetricParticleActivity0",images.volumetricParticleActivity[0]);
        print("NearMedia","volumetricParticleActivity1",images.volumetricParticleActivity[1]);
        print("NearMedia","injection0",images.injection[0]);print("NearMedia","injection1",images.injection[1]);
        print("NearMedia","scattering",images.scattering);print("NearMedia","opticalDepth",images.opticalDepth);
    }
    if(auto* atmosphere=scene.GetAtmosphereSystem())
    {
        const auto images=atmosphere->GetResourceImages();
        print("Atmosphere","transmittance",images.transmittance);print("Atmosphere","multiScattering",images.multiScattering);
        print("Atmosphere","skyView",images.skyView);print("Atmosphere","aerialScattering",images.aerialScattering);
        print("Atmosphere","aerialClearScattering",images.aerialClearScattering);print("Atmosphere","aerialOpticalDepth",images.aerialOpticalDepth);
    }
    if(auto* water=scene.GetWaterSystem())
    {
        const auto images=water->GetResourceImages();
        print("Water","waveDisplacement",images.waveDisplacement);
        print("Water","waveDerivative",images.waveDerivative);
        print("Water","flowMap",images.flowMap);
        print("Water","fftSpectrum",images.fftSpectrum);
        print("Water","fftPing",images.fftPing);
        print("Water","fftPong",images.fftPong);
        print("Water","reflection",images.reflection);
        print("Water","refraction",images.refraction);
        print("Water","thickness",images.thickness);
        print("Water","volumeRawColor",images.volumeRawColor);
        print("Water","volumeRawTransmittance",images.volumeRawTransmittance);
        print("Water","volumeRawDepth",images.volumeRawDepth);
        print("Water","volumeColor",images.volumeColor);
        print("Water","volumeTransmittance",images.volumeTransmittance);
        print("Water","volumeDepth",images.volumeDepth);
    }
}
class ObservePublishedProxySource final : public IVansRenderFrameSource
{
public:
    VansScene* scene=nullptr;
    VansRenderWorld* world=nullptr;
    std::optional<VansRenderFrameSourceOutput> PrepareMainThreadRenderFrame(const VansRenderFramePreparationContext& context) override
    {
        auto output=scene->PrepareMainThreadRenderFrame(context);
        Check(output && world->Apply(output->mutationsBeforeFrame),"Native publication observer rejected proxy mutations");
        return output;
    }
};
__declspec(noinline) void SubmitPublishedGBufferFixtureFrame(VansTests::ScenePreviewFixture& fixture)
{
    VansTimer::Update();
    Check(fixture.renderer.BeginFrame(fixture.camera),"Published GBuffer native frame preparation failed");
    Check(bool(fixture.renderer.SubmitFrame()) && fixture.renderer.WaitForIdle(),"Published GBuffer native frame failed");
}
}

bool RunRenderProxyLifecycleGpuContractTests(const char* projectPath)
{
    using namespace Vans;
    try
    {
        VANS_INIT_MAIN_THREAD();
        NativeWindow window;
        Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(320, 240, "Render proxy lifecycle contract", nullptr, nullptr);
        Check(window.handle != nullptr, "Native host window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{1280, 720}, &window, VansPresentationMode::Offscreen, true);
        Check(device->IsInitialized(), "Offscreen device initialization failed");
        Validation validation(*device);
        VansRenderWorld renderWorld;
        ObservePublishedProxySource observedSource;observedSource.world=&renderWorld;
        auto fixtureOwner=std::make_unique<VansTests::ScenePreviewFixture>(*device,&observedSource);
        auto& fixture=*fixtureOwner;
        observedSource.scene=&fixture.scene;
        fixture.Load(projectPath);
        auto& scene = fixture.scene;
        auto& runtime = *scene.GetRuntimeWorld();
        const auto& nodes = scene.GetOpaqueRenderNodes();
        const auto templateNode = std::find_if(nodes.begin(), nodes.end(), [](const auto* node) {
            if(!node || !node->m_Material || !node->m_Mesh || !node->m_Mesh->HasLocalOBB())return false;
            const auto& binding=node->m_Material->GetShadowPassBinding();
            const auto& punctual=node->m_Material->GetPunctualShadowPassBinding();
            return binding && binding->shader && punctual && punctual->shader && !node->m_Mesh->m_HasAnimation &&
                !node->m_Mesh->m_HasNodeTransformAnimation;
        });
        Check(templateNode != nodes.end(), "Contract scene requires an opaque bounded mesh with loaded Shadow and Punctual bindings");

        const std::string guid = "render-proxy-lifecycle-fixture";
        const auto parent = runtime.CreateEntity({"render-proxy-lifecycle-parent", "Proxy parent"});
        const auto owner = runtime.CreateEntity({guid, "Proxy owner", parent});
        auto nativeDevice = device->GetLogicDevice();
        auto* node = new VansCommonRenderNode(nativeDevice, OPAQUE_NODE);
        node->SetMesh((*templateNode)->m_Mesh);
        // 本合同使用真正已发布的资源绑定和独立实例槽，不以缺材质的假绘制源绕过发布边界。
        node->SetMaterial((*templateNode)->m_Material);
        const auto fixtureTransformSlot=scene.AllocateTransformSlot();
        Check(fixtureTransformSlot!=UINT32_MAX, "Could not allocate the lifecycle fixture transform slot");
        node->SetTransformSlot(static_cast<int>(fixtureTransformSlot));
        node->m_ParentEntityGuid = guid;
        node->SetSupportShadow(true);
        node->SetName(guid);
        node->SetEnabled(true);
        node->CreateDescriptorSets(scene.GetCamera(),*scene.GetLightManager(),*scene.GetMaterialManager());
        scene.RegistRenderNode(node, OPAQUE_NODE);

        const auto unrelated = runtime.AddComponent(parent, VansRuntimeComponentType_Render, VansRuntimeRenderComponent{});
        const auto first = runtime.AddComponent(owner, VansRuntimeComponentType_Render, VansRuntimeRenderComponent{}, {}, false);
        const auto member = runtime.AddComponent(owner, VansRuntimeComponentType_Render,
            VansRuntimeRenderComponent{nullptr, {node}}, {}, false);
        Check(unrelated.IsValid() && first.IsValid() && member.IsValid(), "Could not publish Render components");

        const auto transmissionNodes=scene.GetTransparentRenderNodes();
        const auto transmissionCount=std::count_if(transmissionNodes.begin(),transmissionNodes.end(),[](const auto* value)
        {return value && value->m_Material && value->m_Material->m_Glass;});
        Check(transmissionCount>0,"Descriptor rebuild contract requires a loaded Transmission material node");
        auto recording=fixture.project.GetProjectSettings().GetRenderRuntimeConfig();
        recording.commandRecording.framesInFlight=2;
        const auto applied=ApplyRenderSettings(*device,&fixture.renderer,recording);
        Check(applied.accepted,"GBuffer slot contract could not prepare two frame slots: "+applied.error);
        PrintPublishedFixtureImageMap(scene,*device,"afterSettings");
        // 完整项目设置会重建分辨率相关 pass；在第一帧选择同一 slot 前就必须完成借用关系重发。
        for(const auto* value:transmissionNodes)
            if(value && value->m_Material && value->m_Material->m_Glass)
            {
                std::vector<VkDescriptorSetLayout> layouts;std::vector<VkDescriptorSet> sets;
                const auto binding = device->GetTransmissionGlassBinding(device->GetFrameResourceSlot());
                Check(value->CopyProjectDrawBindings(layouts,sets) &&
                    layouts[1]==binding.layout && sets[1]==binding.set,
                    "Transmission resource rebuild did not republish its descriptor borrower before recording");
            }
        const auto alternate=std::find_if(nodes.begin(),nodes.end(),[&](const auto* candidate)
        {return candidate && candidate->m_Mesh && candidate->m_Mesh!=node->m_Mesh && candidate->m_Mesh->HasGpuGeometry() &&
            candidate->m_Mesh->GetLodSkin().vertices.empty() && !candidate->m_Mesh->m_HasAnimation;});
        Check(alternate!=nodes.end(),"GBuffer LOD contract requires a second loaded static visual mesh");
        auto* alternateMesh=(*alternate)->m_Mesh;
        node->SetDrawLodMeshes({alternateMesh});
        const auto lodOwner=std::find_if(scene.GetSceneObjects().begin(),scene.GetSceneObjects().end(),
            [](const auto* object){return object && object->IsActive();});
        Check(lodOwner!=scene.GetSceneObjects().end(),"GBuffer LOD contract requires an active Scene object");
        auto* lod=new VansScriptLodGroupComponent();lod->m_ComponentName="LODGroup";
        lod->m_ComponentGuid="render-proxy-lifecycle-lod";lod->m_RenderNodes={node};
        lod->m_SelectionMode="screenRelativeHeight";lod->m_Hysteresis=0;
        lod->m_LevelErrors={0,0};lod->m_LevelScreenHeights={0,1};
        (*lodOwner)->AddComponent(lod);
        struct RestoreLod
        {
            VansScriptObject& owner;VansScriptLodGroupComponent* lod;VansCommonRenderNode& node;
            ~RestoreLod(){owner.RemoveComponent(lod);node.SetDrawLodMeshes({});}
        } restoreLod{**lodOwner,lod,*node};
        lod->SetEnabled(false);
        SubmitPublishedGBufferFixtureFrame(fixture);
        PrintPublishedFixtureImageMap(scene,*device,"afterBootstrap");
        const auto& nativeView=device->GetCurrentRenderViewSnapshot();
        const auto& local=node->m_Mesh->GetLocalOBB();
        const float halfExtent=std::max({local.halfExtent.x,local.halfExtent.y,local.halfExtent.z});
        Check(halfExtent>0,"GBuffer LOD fixture mesh has no positive visual extent");
        const float visualScale=0.5f/halfExtent;
        const auto forward=-glm::vec3(nativeView.view[0][2],nativeView.view[1][2],nativeView.view[2][2]);
        node->SetTransformData(nativeView.position+20.0f*forward-local.center*visualScale,glm::vec3(0),glm::vec3(visualScale));
        std::array<bool,2> gbufferSlots{},emittedGBufferLods{};
        std::array<std::unique_ptr<VansRenderSceneFrameSnapshot>,4> frozenGBufferFrames;
        const auto* originalGBufferSource=node->GetPublishedDrawBinding(node->m_Mesh,VansPass::GBUFFER);
        Check(originalGBufferSource,"Opaque resource owner did not publish its GBuffer source");
        for(unsigned frame=0;frame<4;++frame)
        {
            lod->SetEnabled((frame&1u)!=0);
            SubmitPublishedGBufferFixtureFrame(fixture);
            const auto slot=device->GetFrameResourceSlot();Check(slot<gbufferSlots.size(),"Unexpected GBuffer resource slot");gbufferSlots[slot]=true;
            const auto& sets=node->BorrowPrimaryDescriptorSets();
            Check(sets[0]==scene.GetGlobalDescriptorSets()[slot] && sets[2]==scene.GetObjectDescriptorSet(),
                "Published GBuffer descriptors did not select the retired slot");
            auto* expectedMesh=(frame&1u)?alternateMesh:node->m_Mesh;
            const auto* expectedSource=node->GetPublishedDrawBinding(expectedMesh,VansPass::GBUFFER);
            const auto& packets=scene.GetOpaqueDrawSubmissionScratch().packets;
            const auto packet=std::find_if(packets.begin(),packets.end(),
                [&](const auto& value){return value.stableOrder==nodes.size()-1;});
            Check(expectedSource && node->GetDrawMesh()==expectedMesh,
                "Selected LOD resource publication or node draw selection is inconsistent");
            if(packet!=packets.end())
            {
                Check(packet->pipeline && packet->pipelineLayout && packet->geometry==expectedMesh->GetDrawGeometry(),
                    "Emitted GBuffer packet did not use the prepared pipeline and selected LOD geometry");
                emittedGBufferLods[frame&1u]=true;
            }
            frozenGBufferFrames[frame]=std::make_unique<VansRenderSceneFrameSnapshot>(device->GetCurrentRenderSceneSnapshot());
            const auto& inputs=frozenGBufferFrames[frame]->opaqueDraws;
            const auto current=std::find_if(inputs.begin(),inputs.end(),[&](const auto& draw){return draw.stableOrder==nodes.size()-1;});
            const auto drawGeometry=expectedMesh->GetDrawGeometry();
            Check(current!=inputs.end() && current->mesh==expectedMesh && current->resourceBinding==expectedSource &&
                current->geometry==drawGeometry && current->geometryRevision==expectedMesh->GetGeometryContentRevision(),
                "The current selected LOD did not reach the frozen GBuffer input in the same frame");
            const auto& shadowInputs=frozenGBufferFrames[frame]->shadowDraws;
            const auto shadowInput=std::find_if(shadowInputs.begin(),shadowInputs.end(),
                [&](const auto& draw){return draw.stableOrder==nodes.size()-1;});
            Check(shadowInput!=shadowInputs.end() && shadowInput->mesh==expectedMesh &&
                shadowInput->resourceBinding==node->GetPublishedDrawBinding(expectedMesh,VansPass::SHADOW) &&
                shadowInput->punctualResourceBinding==node->GetPublishedDrawBinding(expectedMesh,VansPass::PUNCTUAL_SHADOW),
                "Selected LOD did not publish its cascade and punctual resource bindings in the same frame");
        }
        Check(gbufferSlots[0] && gbufferSlots[1],"Published GBuffer native test did not exercise both slots");
        Check(emittedGBufferLods[0] && emittedGBufferLods[1],
            "Published GBuffer native test did not observe emitted packets for both LOD selections");
        const auto frozenMesh=[&](unsigned frame)
        {const auto& inputs=frozenGBufferFrames[frame]->opaqueDraws;const auto found=std::find_if(inputs.begin(),inputs.end(),
            [&](const auto& draw){return draw.stableOrder==nodes.size()-1;});Check(found!=inputs.end(),"Frozen GBuffer source disappeared");return found->mesh;};
        Check(frozenMesh(0)==node->m_Mesh && frozenMesh(1)==alternateMesh && frozenMesh(2)==node->m_Mesh && frozenMesh(3)==alternateMesh,
            "LOD0-to-LOD1-to-LOD0 publication overwrote older frozen GBuffer pages");
        lod->SetEnabled(false);

        std::uint64_t serial = device->GetFrameRecordingSerial();
        const auto extract = [&] {
            VansRenderFramePreparationContext context;
            context.frameId = VansRenderFrameId{++serial};
            VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
            auto frame = scene.PrepareMainThreadRenderFrame(context);
            VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
            Check(frame && renderWorld.Apply(frame->mutationsBeforeFrame), "RenderWorld rejected extracted mutations");
            return std::make_unique<VansRenderFrameSourceOutput>(std::move(*frame));
        };
        const auto findNode = [&](const auto& frame) {
            const auto& inputs = frame.scene.mainCameraCull.Inputs();
            return std::find_if(inputs.begin(), inputs.end(), [&](const auto& input) {
                return frame.scene.ResolveMainCameraCullData(input, renderWorld).nodeName == node->m_NodeName;
            });
        };
        const auto initial = extract();
        const auto input = findNode(*initial);
        Check(input != initial->scene.mainCameraCull.Inputs().end() &&
            input->detailIndex != VansRenderMainCameraCullInput::Retained, "Non-primary member changed legacy fallback");
        const auto proxy = input->proxy;
        const auto findShadowDraw=[&](const auto& frame)
        {
            return std::find_if(frame.scene.shadowDraws.begin(),frame.scene.shadowDraws.end(),
                [&](const auto& draw){return draw.proxy==proxy;});
        };
        const auto initialShadow=findShadowDraw(*initial);
        const auto findOpaqueDraw=[&](const auto& frame)
        { return std::find_if(frame.scene.opaqueDraws.begin(),frame.scene.opaqueDraws.end(),[&](const auto& draw){return draw.proxy==proxy;}); };
        const auto initialOpaque=findOpaqueDraw(*initial);
        Check(initialOpaque!=initial->scene.opaqueDraws.end() && initialOpaque->resourceBinding==originalGBufferSource &&
            initialOpaque->mesh==node->m_Mesh && initialOpaque->stableOrder==nodes.size()-1 &&
            initial->scene.transforms[initialOpaque->transformIndex].proxy==proxy,
            "Opaque frame publication did not freeze the resolved GBuffer identity and transform index");
        Check(initialShadow!=initial->scene.shadowDraws.end() && initialShadow->mesh==node->m_Mesh &&
            initialShadow->passBinding==node->m_Material->GetShadowPassBinding() &&
            initialShadow->instanceData.transformIndex==node->m_TransfromIndex &&
            initialShadow->requiresGlobalMaterialIndex==node->m_Material->RequiresGlobalMaterialIndex() &&
            initialShadow->casterIndex<initial->scene.shadowCasters.size() &&
            initial->scene.shadowCasters[initialShadow->casterIndex].proxy==proxy &&
            initialShadow->transformIndex<initial->scene.transforms.size() &&
            initial->scene.transforms[initialShadow->transformIndex].proxy==proxy,
            "Prepared Shadow input did not contain the resolved resource/caster/transform binding");
        const auto initialShadowModel=initial->scene.transforms[initialShadow->transformIndex].modelMatrix;
        const auto initialShadowGeometry=initialShadow->geometry;
        const auto initialShadowBinding=initialShadow->passBinding;
        const auto initialPunctualBinding=initialShadow->punctualPassBinding;
        const auto initialSourceCount=initial->scene.shadowOpaqueNodeCount;
        Check(initialSourceCount==scene.GetOpaqueRenderNodes().size() &&
            initialShadow->stableOrder==initialSourceCount-1,
            "Prepared Shadow input lost its original opaque source order");
        {
            // 资源准备端改变 pass 资格；后续帧消费新绑定，旧帧继续持有原 canonical record。
            auto alternateMaterial=std::make_unique<VansMaterial>();
            ForestTests::InitSurface(*alternateMaterial, "Lit");
            alternateMaterial->SetGlobalMaterialIndex(node->m_Material->GetGlobalMaterialIndex());
            struct RestoreMaterial
            {
                VansCommonRenderNode& node;
                VansMaterial* original;
                ~RestoreMaterial(){node.SetMaterial(original);node.PublishMaterialDrawBindings();}
            } restore{*node,node->m_Material};
            node->SetMaterial(alternateMaterial.get());node->PublishMaterialDrawBindings();
            const auto noPass=extract();
            Check(findShadowDraw(*noPass)==noPass->scene.shadowDraws.end(),
                "A material with no Shadow pass still published a Shadow draw");
            Check(findOpaqueDraw(*noPass)==noPass->scene.opaqueDraws.end() &&
                initialOpaque->resourceBinding==originalGBufferSource && originalGBufferSource->passBinding->shader,
                "Removing a GBuffer material relation changed a frozen frame or retained an invalid next-frame draw");
            alternateMaterial->SetPassShader(VansPass::PUNCTUAL_SHADOW,initialPunctualBinding->shader);
            const auto punctualOnly=extract();
            const auto punctualDraw=findShadowDraw(*punctualOnly);
            Check(punctualDraw!=punctualOnly->scene.shadowDraws.end() && !punctualDraw->passBinding &&
                punctualDraw->punctualPassBinding==alternateMaterial->GetPunctualShadowPassBinding() &&
                punctualDraw->punctualPassBinding==initialPunctualBinding &&
                !punctualDraw->worldStaticEligible && !punctualDraw->cascadeStaticEligible &&
                initialShadow->passBinding==initialShadowBinding &&
                initialShadow->punctualPassBinding==initialPunctualBinding,
                "Material pass qualification did not publish a new immutable Punctual-only input");
        }
        const auto proxyData = [&]() -> const VansRenderProxyStaticData& {
            const auto* data = renderWorld.Resolve(proxy);
            Check(data != nullptr, "Live node lost its proxy");
            return *data;
        };

        // 删除另一实体的组件会把最后的 member 移到当前实体的首组件之前。
        Check(runtime.RemoveComponent(unrelated) &&
            runtime.FindComponentOwnedBy(owner, VansRuntimeComponentType_Render) == member,
            "Could not change the canonical component through dense compaction");
        const auto disabled = extract();
        Check(!proxyData().enabled && findNode(*disabled) == disabled->scene.mainCameraCull.Inputs().end(),
            "Dense compaction did not rebind the existing proxy to its disabled primary");
        Check(findShadowDraw(*disabled)==disabled->scene.shadowDraws.end() &&
            findShadowDraw(*initial)!=initial->scene.shadowDraws.end(),
            "Disabled owner changed an older Shadow frame or leaked into the next one");
        Check(findOpaqueDraw(*disabled)==disabled->scene.opaqueDraws.end() && findOpaqueDraw(*initial)!=initial->scene.opaqueDraws.end(),
            "Disabled owner changed an older GBuffer frame or leaked into the next one");
        Check(runtime.SetComponentEnabled(member, true), "Could not enable primary Render component");
        const auto enabled = extract();
        const auto retained = findNode(*enabled);
        Check(retained != enabled->scene.mainCameraCull.Inputs().end() && retained->proxy == proxy &&
            retained->detailIndex == VansRenderMainCameraCullInput::Retained,
            "Enabled expanded submesh did not retain its static proxy");
        Check(findShadowDraw(*enabled)!=enabled->scene.shadowDraws.end(),
            "Re-enabled owner did not publish a prepared Shadow input");
        Check(runtime.SetEntityActive(parent, false), "Could not disable parent");
        extract();
        Check(!proxyData().enabled, "Hierarchy change did not disable the proxy");
        Check(runtime.SetParent(owner, {}), "Could not reparent owner");
        extract();
        Check(proxyData().enabled, "Reparenting did not reactivate the proxy");

        const auto before = proxyData().spatial.bounds;
        node->SetTransformData(glm::vec3(9.0f, 0.0f, 0.0f), glm::vec3(0.0f), glm::vec3(2.0f));
        node->SetName("Renamed proxy fixture");
        node->SetShadowCasterMask(1u);
        const auto moved = extract();
        const auto caster = std::find_if(moved->scene.shadowCasters.begin(), moved->scene.shadowCasters.end(),
            [&](const auto& entry) { return entry.proxy == proxy; });
        const auto movedShadow=findShadowDraw(*moved);
        const auto& movedData = proxyData();
        Check(movedData.spatialDebugName == node->m_NodeName && movedData.spatial.bounds.aabb.min != before.aabb.min &&
            caster != moved->scene.shadowCasters.end() && caster->shadowCasterMask == 1u && caster->hasBounds,
            "Transform, name or shadow changes were not published");
        Check(movedShadow!=moved->scene.shadowDraws.end() &&
            moved->scene.transforms[movedShadow->transformIndex].modelMatrix!=initialShadowModel &&
            moved->scene.shadowCasters[movedShadow->casterIndex].shadowCasterMask==1u &&
            initial->scene.transforms[initialShadow->transformIndex].modelMatrix==initialShadowModel &&
            initialShadow->geometry==initialShadowGeometry && initialShadow->passBinding==initialShadowBinding,
            "Current Shadow transform/mask publication mutated an older frozen frame");

        Check(runtime.DestroyEntity(owner), "Could not destroy bound entity");
        const auto replacement = runtime.CreateEntity({guid, "Replacement owner", {}, false});
        Check(replacement.index == owner.index && replacement.generation != owner.generation, "Entity slot was not recycled");
        extract();
        Check(!proxyData().enabled, "Reused entity generation did not take ownership");
        Check(initialShadow->proxy==proxy && initialShadow->passBinding==initialShadowBinding,
            "Entity generation reuse mutated the previously frozen Shadow identity");
        scene.RemoveRenderNodeFromVector(node);
        std::unique_ptr<VansCommonRenderNode> removed(node);
        extract();
        Check(!renderWorld.Resolve(proxy), "Removing a bucket member did not retire its proxy");
        scene.RegistRenderNode(removed.release(), OPAQUE_NODE);
        const auto recreated = extract();
        Check(std::any_of(recreated->mutationsBeforeFrame.Commands().begin(), recreated->mutationsBeforeFrame.Commands().end(),
            [proxy](const auto& command) {
                const auto* create = std::get_if<VansCreateRenderProxy>(&command);
                return create && create->handle.index == proxy.index && create->handle.generation != proxy.generation;
            }), "Re-registration did not allocate a new proxy generation");
        Check(validation.errors.load()==0,"Vulkan validation rejected prepared GBuffer native frames");
        std::cout << "RENDER_PROXY_LIFECYCLE_PASS canonical=1 hierarchy=1 transform=1 shadow=1 entity_reuse=1 proxy_reuse=1 frozen_shadow=1 prepared_binding=1 pass_qualification=1 gbuffer=1 gbuffer_slots=2 gbuffer_lod_010=1 validationErrors=0\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "RENDER_PROXY_LIFECYCLE_FAIL " << error.what() << '\n';
        return false;
    }
}

bool RunEditorPresentationGpuContractTests()
{
    try
    {
        VANS_INIT_MAIN_THREAD();
        const char* project = std::getenv("FORESTENGINE_EDITOR_PRESENTATION_PROJECT");
        const char* output = std::getenv("FORESTENGINE_EDITOR_PRESENTATION_CAPTURE");
        const char* layers = std::getenv("VK_INSTANCE_LAYERS");
        Check(project && *project && output && *output, "Project and capture paths are required");
        Check(layers && std::string(layers).find("VK_LAYER_KHRONOS_validation") != std::string::npos,
            "Vulkan validation must be enabled");
        Check(!m_GraphicsDevice && !m_Scene, "Editor presentation contract requires a separate process");
        NativeWindow window;
        Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window.handle = glfwCreateWindow(320, 240, "Forest Editor output contract", nullptr, nullptr);
        Check(window.handle != nullptr, "Native host window creation failed");
        auto device = std::make_unique<VansVKDevice>(VkExtent2D{1280, 720}, &window, VansPresentationMode::Offscreen, true);
        Check(device->IsInitialized() && !device->HasWindowPresentation(), "Offscreen device initialization failed");
        Check(device->GetSurface().m_VansVKImageCount == 0, "Offscreen output created a host swapchain");
        Validation validation(*device);
        {
            auto fixtureOwner = std::make_unique<VansTests::ScenePreviewFixture>(*device);
            auto& fixture = *fixtureOwner;
            fixture.Load(project, {}, true);
            Check(fixture.api.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit,
                "Output contract must remain in Editor mode");
            GuiHarness gui(fixture, window.handle);
            const auto width = fixture.renderer.GetRenderWidth();
            const auto height = fixture.renderer.GetRenderHeight();
            const auto epoch = fixture.renderer.GetSurfaceEpoch();
            Check(width && height, "Offscreen output has no render extent");
            Check(VansRenderPassManager::GetInstance()->GetVansUIRenderPass().GetRenderPass() == VK_NULL_HANDLE,
                "Offscreen renderer created a host UI presentation pass");
            for (unsigned frame = 0; frame < 6; ++frame)
            {
                if (frame == 3)
                {
                    glfwSetWindowSize(window.handle, 913, 517);
                    glfwPollEvents();
                    Check(!fixture.renderer.RequestSurfaceResize(913, 517),
                        "Native window resize was accepted as offscreen render-output resize");
                    Check(fixture.renderer.GetSurfaceEpoch() == epoch, "Rejected window resize changed output epoch");
                }
                glfwPollEvents();
                auto overlay = gui.Draw();
                VansTimer::Update();
                Check(fixture.renderer.BeginFrame(fixture.camera), "Offscreen frame preparation failed");
                const auto result = fixture.renderer.SubmitFrame(std::move(overlay));
                Check(static_cast<bool>(result) && fixture.renderer.WaitForIdle(), "Offscreen frame submission failed");
                const auto outcome = fixture.renderer.GetFrameOutcome(result.frameId);
                Check(outcome && outcome->status == VansRenderFrameStatus::SubmittedWithoutPresent,
                    "Offscreen frame did not publish SubmittedWithoutPresent");
                Check(fixture.renderer.GetRenderWidth() == width && fixture.renderer.GetRenderHeight() == height,
                    "Host window geometry changed render output dimensions");
                Check(device->GetSurface().m_VansVKImageCount == 0, "Offscreen frame acquired/created a host swapchain");
            }
            const auto submitToolFrame = [&]
            {
                glfwPollEvents();auto overlay=gui.Draw();VansTimer::Update();
                Check(fixture.renderer.BeginFrame(fixture.camera), "Detached frame preparation failed");
                const auto result=fixture.renderer.SubmitFrame(std::move(overlay));
                Check(bool(result) && fixture.renderer.WaitForIdle(), "Detached frame submission failed");
                Check(fixture.renderer.GetSurfaceEpoch()==epoch && fixture.renderer.GetRenderWidth()==width &&
                    fixture.renderer.GetRenderHeight()==height && !device->HasWindowPresentation(),
                    "Editor viewport geometry leaked into the engine output");
            };
            gui.showTool=true;
            for (int frame=0;frame<4;++frame) submitToolFrame();
            Check(gui.toolViewport!=ImGui::GetMainViewport()->ID &&
                VansGUIVulkanPresentationTestAccess::Count(gui.backend)==2, "Tool did not become a native viewport");
            gui.toolSize={420,280};
            for (int frame=0;frame<4;++frame) submitToolFrame();
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureComposition>(gui.backend,
                std::filesystem::u8path(output).parent_path()/"detached_gui.ppm",gui.toolViewport)), "Detached composition capture failed");
            gui.toolDetached=false;
            for (int frame=0;frame<4;++frame) submitToolFrame();
            Check(gui.toolViewport==ImGui::GetMainViewport()->ID &&
                VansGUIVulkanPresentationTestAccess::Count(gui.backend)==1, "Merged tool retained native GPU resources");
            gui.toolDetached=true;
            for (int frame=0;frame<4;++frame) submitToolFrame();
            Check(VansGUIVulkanPresentationTestAccess::Count(gui.backend)==2,"Tool viewport could not reopen");
            gui.showTool=false;
            for (int frame=0;frame<4;++frame) submitToolFrame();
            Check(VansGUIVulkanPresentationTestAccess::Count(gui.backend)==1,"Closed tool retained native GPU resources");
            std::cout << "EDITOR_NATIVE_VIEWPORT_PASS detach=1 resize=1 merge=1 reopen=1 close=1 output_epoch=unchanged\n";
            Check(gui.diagnosticDraws >= 3, "Normal preview did not exercise successive GBuffer slots");
            std::cout << "EDITOR_GUI_DIAGNOSTIC_PASS normal_frames=" << gui.diagnosticDraws << "\n";
            // Scene 重建从槽 0 开始；让设备保留前一 Scene 的槽 1，并保持分离 GUI 存活。
            // 以真实 GPU validation 检查实际提交，不通过测试钩子读取 RenderNode 私有绑定。
            gui.showTool = true;
            for (int frame = 0; frame < 4; ++frame) submitToolFrame();
            std::uint32_t deviceSlot = UINT32_MAX;
            const auto checkFrameSelection = [&](const char* stage)
            {
                Check(fixture.renderer.ExecuteRenderThreadTransaction(
                    std::make_unique<CheckSceneFrameSelection>(fixture.scene, deviceSlot, stage)),
                    std::string("Scene frame selection invalid at ") + stage);
            };
            checkFrameSelection("before_runtime_reload");
            if (deviceSlot != 1) { submitToolFrame(); checkFrameSelection("align_runtime_reload"); }
            Check(deviceSlot == 1, "Runtime reload must start after device slot 1");
            ReloadEditorFixture(fixture, Vans::EditorAPI::RuntimeSceneLoadMode::Runtime);
            gui.normalRegistration = 0;
            checkFrameSelection("runtime_created");
            for (int frame = 0; frame < 4; ++frame) { submitToolFrame(); checkFrameSelection("runtime_frame"); }
            Check(validation.errors.load() == 0, "Vulkan validation failed after Runtime scene reload");
            if (deviceSlot != 0) { submitToolFrame(); checkFrameSelection("align_editor_reload"); }
            Check(deviceSlot == 0, "Editor reload must start after device slot 0");
            ReloadEditorFixture(fixture, Vans::EditorAPI::RuntimeSceneLoadMode::Editor);
            gui.normalRegistration = 0;
            checkFrameSelection("editor_created");
            for (int frame = 0; frame < 4; ++frame) { submitToolFrame(); checkFrameSelection("editor_frame"); }
            Check(VansGUIVulkanPresentationTestAccess::Count(gui.backend) == 2,
                "Scene reload lost the detached GUI viewport");
            std::cout << "EDITOR_SCENE_RELOAD_BINDING_PASS runtime_after_slot1=1 editor_after_slot0=1 detached_gui_preserved=1\n";
            Check(fixture.renderer.ExecuteRenderThreadTransaction(
                std::make_unique<VansTests::CaptureEditorFrame>(std::filesystem::u8path(output))),
                "Actual offscreen scene output capture failed");
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureComposition>(
                gui.backend, std::filesystem::u8path(output).parent_path()/"gui_frame.ppm")), "Editor GUI composition capture failed");
            std::cout << "EDITOR_OFFSCREEN_OUTPUT_FRAMES_PASS frames=6 host_resize=independent render="
                << width << 'x' << height << " native_swapchain_images=0 ui_presentation_pass=0\n";
        }
        Check(validation.errors.load() == 0, "Vulkan validation reported errors during offscreen frames or teardown");
        std::cout << "EDITOR_PRESENTATION_GPU_PASS scene=real mode=Editor output=offscreen gui_present=editor_owned validation_errors=0\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "EDITOR_PRESENTATION_GPU_FAIL " << error.what() << '\n';
        return false;
    }
}


bool RunWaterSimulationGpuContractTests(const char* projectPath,const char* outputPath)
{
    using namespace Vans;
    try
    {
        VANS_INIT_MAIN_THREAD();
        const char* layers=std::getenv("VK_INSTANCE_LAYERS");
        Check(layers&&std::string(layers).find("VK_LAYER_KHRONOS_validation")!=std::string::npos,"Validation is required");
        NativeWindow window;Check(glfwInit()==GLFW_TRUE,"GLFW");glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);window.handle=glfwCreateWindow(640,360,"Water Release contract",nullptr,nullptr);
        auto device=std::make_unique<VansVKDevice>(VkExtent2D{1280,720},&window,VansPresentationMode::Offscreen,true);
        Check(device->IsInitialized(),"Device");Validation validation(*device);
        struct ProfilerLifetime {VansVKDevice& device;~ProfilerLifetime(){VansProfiler::Get().SetCaptureEnabled(false);
            device.WaitForDevice();VansGpuProfiler::Get().Destroy();}} profilerLifetime{*device};
        {
            VansTests::ScenePreviewFixture fixture(*device);fixture.Load(projectPath);
            auto view=fixture.camera.CaptureView();view.pose.position={0,3.0f,8};view.pose.rotationDegrees={-12,0,0};
            fixture.camera.ApplyView(view);fixture.camera.NotifyCameraCut();
            fixture.renderer.InitializeGpuProfiler();auto& profiler=VansProfiler::Get();profiler.SetCaptureEnabled(true);
            std::vector<std::pair<int,uint64_t>> frameIds;int caseLabel=-1;
            const auto frame=[&](){VansTimer::Update();profiler.BeginFrame();
                frameIds.emplace_back(caseLabel,profiler.GetActiveFrameIndex());
                Check(fixture.renderer.BeginFrame(fixture.camera)&&bool(fixture.renderer.SubmitFrame())&&
                    fixture.renderer.WaitForIdle(),"Water frame");profiler.EndFrame();};
            auto settings=fixture.api.GetWaterSettings();Check(settings.available,"Water missing");
            settings.spectrum.cascadeCount=4;
            settings.flowMap.enabled=false;
            const auto mode=settings.spectrum.mode;
            // 数量零、奇数、上限以及两种旧模式切换，均通过正式设置事务和渲染帧。
            for(int item=0;item<7;++item)
            {
                caseLabel=item;
                settings.spectrum.mode=decltype(mode)(item==1?1:(item==2?0:2));
                settings.waveParticle.particlesPerCascade=item==4?0:(item==5?1:(item==6?2048:1024));
                settings.flowMap.enabled=item==3;settings.flowMap.strength=item==3?1.f:0.f;
                fixture.api.ApplyWaterSettings(settings);for(int i=0;i<4;++i)frame();
                std::vector<glm::vec4> d,derivative;auto* water=fixture.scene.GetWaterSystem();
                Check(water&&fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ReadHalfField>(water->GetDisplacementImage(),4,d)),"Displacement readback");
                Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ReadHalfField>(water->GetDerivativeImage(),8,derivative)),"Derivative readback");
                for(const auto& p:d)for(int c=0;c<4;++c)Check(std::isfinite(p[c]),"Non-finite displacement");
                for(const auto& p:derivative)for(int c=0;c<4;++c)Check(std::isfinite(p[c]),"Non-finite derivative");
                for(int c=0;c<4;++c)
                {
                    double mean=0,energy=0;float maximum=0,error=0,minimumJacobian=std::numeric_limits<float>::max();
                    for(int y=0;y<256;++y)for(int x=0;x<256;++x)
                    {
                        auto at=[&](int px,int py){return d[c*65536+((py+256)%256)*256+(px+256)%256];};
                        minimumJacobian=std::min(minimumJacobian,derivative[(c*2+1)*65536+y*256+x].w);
                        const auto p=at(x,y);mean+=p.y;energy+=double(p.y)*p.y;maximum=std::max(maximum,std::abs(p.y));
                        if(item==0||item>=3)
                        {
                            const float ds=2*settings.spectrum.baseCoverage*std::pow(settings.spectrum.cascadeScale,float(c))/256;
                            const auto dx=glm::vec3(1,0,0)+glm::vec3(at(x+1,y)-at(x-1,y))/ds;
                            const auto dz=glm::vec3(0,0,1)+glm::vec3(at(x,y+1)-at(x,y-1))/ds;
                            error=std::max(error,glm::length(dx-glm::vec3(derivative[c*2*65536+y*256+x])));
                            error=std::max(error,glm::length(dz-glm::vec3(derivative[(c*2+1)*65536+y*256+x])));
                        }
                    }
                    const double rms=std::sqrt(energy/65536);mean/=65536;
                    std::cout<<"WATER_FIELD case="<<item<<" cascade="<<c<<" rms="<<rms<<" mean="<<mean<<" max="<<maximum<<" derivativeError="<<error<<" minimumJacobian="<<minimumJacobian<<'\n';
                    if(item==0||item>=3){Check(std::abs(mean)<.0001,"Wave field changed mean water level");Check(error<.02,"Derivative differs from displaced field");}
                    if(item==4)Check(maximum==0,"Zero particles retained previous field");
                    if(item==0||item==6)Check(minimumJacobian>.1f,"Wave displacement folded");
                    if(item==0||item==6)Check(rms>settings.waveParticle.rmsAmplitude*.2*std::pow(settings.waveParticle.cascadeAmplitudeFalloff,c)&&rms<1,"Wave energy not bounded");
                }
                if(item==0||item==3)Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
                    std::filesystem::path(outputPath)/(item==0?"ocean.png":"ocean_flow.png"))),"Water display capture");
            }
            auto field=std::make_shared<Vans::VansPcgSplineFieldSnapshot>();
            field->worldSize=64;field->resolution=64;field->texelSize=1;
            field->sourceFingerprint=field->terrainFingerprint=1;
            field->effectiveTerrain=std::make_shared<Vans::VansTerrainAsset>();
            auto tile=std::make_shared<Vans::VansPcgSplineFieldTile>();tile->hasRiver=true;
            tile->minimumRiverWidth=12;tile->minimumWaterHeight=tile->maximumWaterHeight=.5f;
            const size_t count=Vans::VANS_SPLINE_TILE_EXTENT*Vans::VANS_SPLINE_TILE_EXTENT;
            tile->coverage.resize(count);tile->heights.resize(count);tile->velocities.resize(count);
            tile->riverProperties.resize(count);tile->waterBlend.resize(count);tile->vegetationExclusion.resize(count);
            for(int z=0;z<int(Vans::VANS_SPLINE_TILE_EXTENT);++z)for(int x=0;x<int(Vans::VANS_SPLINE_TILE_EXTENT);++x)
            {
                const auto i=z*Vans::VANS_SPLINE_TILE_EXTENT+x;
                const float mask=1-glm::smoothstep(6.f,10.f,std::abs(float(x)-32.5f));
                tile->coverage[i]=glm::vec4(0,mask>0?1.f:0.f,0,0);
                tile->heights[i]=glm::vec2(0,.5f);tile->velocities[i]=glm::vec2(0,-2);
                tile->riverProperties[i]=glm::vec4(mask,1,2,1);tile->waterBlend[i]=mask;
            }
            field->tiles.emplace(Vans::VansPcgSplineFieldSnapshot::TileKey(0,0),tile);
            std::string error;Check(fixture.scene.PublishSplineField(field,error),error);
            settings.spectrum.mode=2;settings.waveParticle.particlesPerCascade=1024;
            settings.river.maxHeight=.14f;settings.river.wavelength=2.2f;fixture.api.ApplyWaterSettings(settings);
            caseLabel=7;for(int i=0;i<24;++i)frame();
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
                std::filesystem::path(outputPath)/"river.ppm")),"River display capture");

            caseLabel=-1;for(int i=0;i<3;++i)frame();
            std::array<double,8> gpuTime{};std::array<int,8> gpuCount{};
            for(const auto& [label,id]:frameIds)
            {
                if(label<0)continue;ProfileFrame snapshot;profiler.BuildFrameSnapshot(id,snapshot);
                if(snapshot.gpuStatus!=VansProfileGpuStatus::Complete)continue;
                for(uint32_t e=0;e<snapshot.eventCount;++e)
                    if((snapshot.events[e].flags&ProfileEventFlagGpu)&&std::string_view(snapshot.events[e].name)=="Water Wave Compute")
                    {gpuTime[label]+=snapshot.events[e].endUs-snapshot.events[e].startUs;++gpuCount[label];}
            }
            for(int label=0;label<8;++label)if(gpuCount[label])
                std::cout<<"WATER_GPU_TIMING case="<<label<<" samples="<<gpuCount[label]<<" meanMs="<<gpuTime[label]/gpuCount[label]/1000<<'\n';
            profiler.SetCaptureEnabled(false);

        }
        Check(validation.errors.load()==0,"Water Vulkan validation errors");
        std::cout<<"WATER_SIMULATION_GPU_PASS modes=3 zero=1 odd=1 max=2048 validation=0\n";return true;
    }
    catch(const std::exception& error){std::cerr<<"WATER_SIMULATION_GPU_FAIL "<<error.what()<<'\n';return false;}
}
