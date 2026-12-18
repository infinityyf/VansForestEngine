#include "VansGUIVulkanBackEnd.h"
#include "VansGUIVulkanSurface.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "../../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../../EngineCore/Util/VansLog.h"
#include "../../EngineCore/Util/VansProfiler.h"
#include "../../EngineCore/Util/VansInputManager.h"

#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_vulkan.h"

#include "../../Graphics/Vulkan/VansVKFunctions.h"

#include <memory>
#include <utility>
#include <vector>
#include <stdexcept>
#include <chrono>

namespace
{
    struct VansImGuiViewportFrame final
    {
        std::shared_ptr<VansGraphics::VansGUIVulkanViewport> viewport;
        ImDrawData drawData{};
        const bool mainWindow;
        explicit VansImGuiViewportFrame(std::shared_ptr<VansGraphics::VansGUIVulkanViewport> owner,
            const ImDrawData& source, bool isMainWindow) : viewport(std::move(owner)), mainWindow(isMainWindow)
        {
            drawData.Valid = source.Valid;
            drawData.DisplayPos = source.DisplayPos;
            drawData.DisplaySize = source.DisplaySize;
            drawData.FramebufferScale = source.FramebufferScale;
            drawData.OwnerViewport = &viewport->rendererViewport;
            for (auto* list : source.CmdLists)
            {
                auto* clone = list->CloneOutput();
                drawData.CmdLists.push_back(clone);
                drawData.TotalVtxCount += clone->VtxBuffer.Size;
                drawData.TotalIdxCount += clone->IdxBuffer.Size;
            }
            drawData.CmdListsCount = drawData.CmdLists.Size;
        }
        ~VansImGuiViewportFrame()
        {
            for (auto* list : drawData.CmdLists) IM_DELETE(list);
        }
    };

    class VansImGuiFrameOverlay final : public VansGraphics::IVansRenderFrameOverlay
    {
    public:
        VansImGuiFrameOverlay(std::vector<std::unique_ptr<VansImGuiViewportFrame>> viewports,
            std::unordered_map<void*, VansGraphics::VansGUITextureInput> textureResources,
            std::unordered_map<void*, std::shared_ptr<VansGraphics::IVansRenderFrameTextureBinding>> frameTextureBindings)
            : m_Viewports(std::move(viewports)), m_TextureResources(std::move(textureResources)),
              m_FrameTextureBindings(std::move(frameTextureBindings)) {}

        bool Record(VansGraphics::VansGraphicsDevice& device) override
        {
            if (!device.CanRecordCurrentFrame()) return true;
            VANS_PROFILE_SCOPE("Render::RecordEditorOverlay", Vans::ProfileCategory::CommandRecord);
            auto* vkDevice = dynamic_cast<VansGraphics::VansVKDevice*>(&device);
            if (!vkDevice) return false;
            if (!m_FrameTextureBindings.empty()) vkDevice->RefreshRuntimeRenderTextureCatalog();
            // 同一资源在多个窗口可见时，只解析一次当前帧身份。
            std::unordered_map<void*, void*> resolved;
            for (auto& frame : m_Viewports)
                for (auto* list : frame->drawData.CmdLists)
                    for (int index = list->CmdBuffer.Size - 1; index >= 0; --index)
                    {
                        auto& command = list->CmdBuffer[index];
                        const auto binding = m_FrameTextureBindings.find(command.TextureId);
                        if (binding == m_FrameTextureBindings.end() || command.UserCallback) continue;
                        auto found = resolved.find(command.TextureId);
                        if (found == resolved.end())
                            found = resolved.emplace(command.TextureId, binding->second->Resolve(device)).first;
                        if (found->second && command.ElemCount) command.TextureId = found->second;
                        // 零元素命令也会绑定 descriptor，失效 token 必须移除整个命令。
                        else list->CmdBuffer.erase(&command);
                    }
            for (auto& frame : m_Viewports)
                for (const auto* list : frame->drawData.CmdLists)
                    for (const auto& command : list->CmdBuffer)
                    {
                        const auto resource = m_TextureResources.find(command.TextureId);
                        if (command.ElemCount && resource != m_TextureResources.end())
                            vkDevice->RecordOverlaySampledImage(reinterpret_cast<VkImage>(resource->second.image),
                                static_cast<VkImageLayout>(resource->second.layout));
                    }
            auto* command = static_cast<VkCommandBuffer*>(device.GetNativeCommandBuffer());
            if (!command || !*command) return false;
            VANS_GPU_SCOPE(*command, "Editor Overlay");
            for (auto& frame : m_Viewports) frame->viewport->surface->Record(frame->drawData);
            for (auto& [token, binding] : m_FrameTextureBindings) binding->Finish(device);
            std::vector<std::shared_ptr<const void>> inputLeases;
            for (const auto& [texture, input] : m_TextureResources)
                if (input.nativeLifetime) inputLeases.push_back(input.nativeLifetime);
            if (!inputLeases.empty()) device.RetireAfterCurrentFrame([leases = std::move(inputLeases)] {});
            return true;
        }

        bool AfterSubmit(VansGraphics::VansGraphicsDevice& device, bool submitted) override
        {
            std::exception_ptr failure;
            for (auto& frame : m_Viewports)
            {
                try
                {
                    if (frame->viewport->surface->AfterSubmit(submitted) && frame->mainWindow)
                    {
                        // 主窗口每帧只计一次；附属窗口不能把应用帧率乘以窗口数。
                        Vans::VansProfiler::Get().RecordPresentQueued();
                        Vans::VansProfiler::Get().RecordInputBackendSerial(
                            static_cast<VansGraphics::VansVKDevice&>(device).GetFrameRecordingSerial());
                    }
                }
                catch (...) { if (!failure) failure = std::current_exception(); }
            }
            if (failure) std::rethrow_exception(failure);
            return true;
        }
    private:
        std::vector<std::unique_ptr<VansImGuiViewportFrame>> m_Viewports;
        std::unordered_map<void*, VansGraphics::VansGUITextureInput> m_TextureResources;
        std::unordered_map<void*, std::shared_ptr<VansGraphics::IVansRenderFrameTextureBinding>> m_FrameTextureBindings;
    };
}

VansGraphics::VansGUIVulkanViewport::VansGUIVulkanViewport() = default;
VansGraphics::VansGUIVulkanViewport::~VansGUIVulkanViewport() = default;

VansGraphics::VansGraphicsGUIBackEnd::VansGraphicsGUIBackEnd() = default;

VansGraphics::VansGraphicsGUIBackEnd::~VansGraphicsGUIBackEnd()
{
	ShutdownBackEnd();
}

void VansGraphics::VansGraphicsGUIBackEnd::InitBackEnd(VansGraphicsDevice& device, GLFWwindow* window,
    IVansRenderThreadTransactionExecutor& executor)
{
	ShutdownBackEnd();

	m_Executor = &executor;
	m_VkDevice = dynamic_cast<VansVKDevice*>(&device);
	if (!m_VkDevice || ImGui::GetCurrentContext() == nullptr || window == nullptr)
	{
		m_VkDevice = nullptr;
		return;
	}
    m_InputRouter.Initialize(window);
	m_PlatformInitialized = ImGui_ImplGlfw_InitForVulkan(window, true);
    if (!m_PlatformInitialized) return;
    // 输入管理器按 window 参数筛选来源；所有 ImGui 平台窗口共用原回调链。
    ImGui_ImplGlfw_SetCallbacksChainForAllWindows(true);
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (glfwCreateWindowSurface(m_VkDevice->GetInstance(), window, nullptr, &surface) != VK_SUCCESS)
        throw std::runtime_error("Editor native surface creation failed");
    m_MainViewport = std::make_shared<VansGUIVulkanViewport>();
    m_MainViewport->rendererViewport.ID = ImGui::GetMainViewport()->ID;
    m_MainViewport->surface = std::make_unique<VansGUIVulkanSurface>(*m_VkDevice, surface);
    m_Viewports.emplace(m_MainViewport->rendererViewport.ID, m_MainViewport);
}

class VansGraphics::VansGraphicsGUIBackEnd::RendererInitializationTransaction final
	: public IVansRenderThreadTransaction
{
public:
	explicit RendererInitializationTransaction(VansGraphicsGUIBackEnd& owner)
		: m_Owner(owner) {}

	bool Execute(VansGraphicsDevice& backend) override
	{
		return m_Owner.InitializeRendererOnRenderThread(backend);
	}

private:
	VansGraphicsGUIBackEnd& m_Owner;
};

class VansGraphics::VansGraphicsGUIBackEnd::RendererShutdownTransaction final
	: public IVansRenderThreadTransaction
{
public:
	explicit RendererShutdownTransaction(VansGraphicsGUIBackEnd& owner)
		: m_Owner(owner) {}
	bool CanExecuteAfterFatal() const override { return true; }

	bool Execute(VansGraphicsDevice&) override
	{
		return m_Owner.ShutdownRendererOnRenderThread();
	}

private:
	VansGraphicsGUIBackEnd& m_Owner;
};

std::unique_ptr<VansGraphics::IVansRenderThreadTransaction>
VansGraphics::VansGraphicsGUIBackEnd::CreateRenderThreadInitialization()
{
	return std::make_unique<RendererInitializationTransaction>(*this);
}

std::unique_ptr<VansGraphics::IVansRenderThreadTransaction>
VansGraphics::VansGraphicsGUIBackEnd::CreateRenderThreadShutdown()
{
	return std::make_unique<RendererShutdownTransaction>(*this);
}

bool VansGraphics::VansGraphicsGUIBackEnd::InitializeRendererOnRenderThread(
	VansGraphicsDevice& backend)
{
	VANS_ASSERT_RENDER_THREAD();
	if (m_RendererInitialized)
		return true;
	auto* vkDevice = dynamic_cast<VansVKDevice*>(&backend);
	if (!m_PlatformInitialized || !vkDevice || vkDevice != m_VkDevice ||
		ImGui::GetCurrentContext() == nullptr)
	{
		return false;
	}

	VkDescriptorPoolSize pool_sizes[] =
	{
		{ VK_DESCRIPTOR_TYPE_SAMPLER, 1000 },
		{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000 },
		{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000 },
		{ VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000 },
		{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000 },
		{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000 },
		{ VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000 }
	};

	VkDescriptorPoolCreateInfo pool_info = {};
	pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
	pool_info.maxSets = 1000;
	pool_info.poolSizeCount = std::size(pool_sizes);
	pool_info.pPoolSizes = pool_sizes;

	m_Device = vkDevice->GetLogicDevice();
	VkInstance imguiInstance = vkDevice->GetInstance();
	VkPhysicalDevice imguiPhysicalDevice = vkDevice->GetPhysicalDevice();
	VkQueue imguiGraphicsQueue = vkDevice->GetGraphicsQueue();
    if (!m_MainViewport || !m_MainViewport->surface) return false;
    try { m_MainViewport->surface->Initialize(); }
    catch (const std::exception& failure)
    {
        VANS_LOG_ERROR("[GUI] " << failure.what());
        m_MainViewport->surface.reset();
        return false;
    }
	VkRenderPass imguiRenderPass = m_MainViewport->surface->RenderPass();
	if (VansGraphics::vkCreateDescriptorPool(
		m_Device, &pool_info, nullptr, &m_ImGUIPool) != VK_SUCCESS)
	{
		m_ImGUIPool = VK_NULL_HANDLE;
		m_MainViewport->surface.reset();
		return false;
	}

	ImGui_ImplVulkan_InitInfo init_info = {};
	init_info.Instance = imguiInstance;
	init_info.PhysicalDevice = imguiPhysicalDevice;
	init_info.Device = m_Device;
	init_info.Queue = imguiGraphicsQueue;
	init_info.QueueFamily = vkDevice->GetGraphicsQueueFamilyIndex();
	init_info.DescriptorPool = m_ImGUIPool;
	init_info.MinImageCount = 3;
	init_info.ImageCount = 3;
	init_info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
	init_info.RenderPass = imguiRenderPass;
	init_info.Subpass = 0;
	init_info.ExternalViewportManagement = true;

	const bool rendererInitialized = ImGui_ImplVulkan_Init(&init_info);
	bool fontsUploaded = false;
	if (rendererInitialized)
	{
		// 字库上传包含实际 GPU 拷贝完成等待；与普通帧的几何上传分开记账。
		VANS_PROFILE_SCOPE("EditorUI::UploadFontAtlas", Vans::ProfileCategory::CommandRecord);
		const auto started = std::chrono::steady_clock::now();
		fontsUploaded = ImGui_ImplVulkan_CreateFontsTexture();
		if (fontsUploaded)
		{
			const auto milliseconds = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - started).count();
			const auto& atlas = *ImGui::GetIO().Fonts;
			VANS_LOG("[GUI] Font atlas upload complete: " << atlas.TexWidth << "x" << atlas.TexHeight
				<< " RGBA8, " << milliseconds << " ms (allocation/copy/completion)");
		}
	}
	if (!rendererInitialized || !fontsUploaded)
	{
		ImGui_ImplVulkan_Shutdown();
		VansGraphics::vkDestroyDescriptorPool(
			m_Device, m_ImGUIPool, nullptr);
		m_ImGUIPool = VK_NULL_HANDLE;
		m_Device = VK_NULL_HANDLE;
		m_MainViewport->surface.reset();
		return false;
	}
    m_MainViewport->rendererViewport.RendererUserData = ImGui::GetMainViewport()->RendererUserData;
    auto& platform = ImGui::GetPlatformIO();
    platform.Renderer_CreateWindow = CreatePlatformRenderer;
    platform.Renderer_DestroyWindow = DestroyPlatformRenderer;
    // 几何由不可变帧包传入；不安装 Main 线程直接提交 Vulkan 的回调。
    platform.Renderer_SetWindowSize = nullptr;
    platform.Renderer_RenderWindow = nullptr;
    platform.Renderer_SwapBuffers = nullptr;
    m_RendererInitialized = true;
    return true;
}

bool VansGraphics::VansGraphicsGUIBackEnd::ShutdownRendererOnRenderThread()
{
	VANS_ASSERT_RENDER_THREAD();
    if (m_RendererInitialized)
    {
        if (!m_Viewports.empty())
        {
            VANS_LOG_ERROR("[GUI] Main must destroy platform windows before renderer shutdown.");
            return false;
        }
        auto& platform = ImGui::GetPlatformIO();
        platform.Renderer_CreateWindow = nullptr;
        platform.Renderer_DestroyWindow = nullptr;
        ImGui_ImplVulkan_Shutdown();
    }
    if (m_MainViewport) m_MainViewport->surface.reset();
    m_MainViewport.reset();
	if (m_Device != VK_NULL_HANDLE && m_ImGUIPool != VK_NULL_HANDLE)
		VansGraphics::vkDestroyDescriptorPool(
			m_Device, m_ImGUIPool, nullptr);
	m_ImGUIPool = VK_NULL_HANDLE;
	m_Device = VK_NULL_HANDLE;
	m_RendererInitialized = false;
	return true;
}

class VansGraphics::VansGraphicsGUIBackEnd::ViewportInitializationTransaction final : public IVansRenderThreadTransaction
{
public:
    ViewportInitializationTransaction(std::shared_ptr<VansGUIVulkanViewport> viewport, VkSurfaceKHR surface,
        VkFormat format, bool& adopted) : m_Viewport(std::move(viewport)), m_Surface(surface), m_Format(format), m_Adopted(adopted) {}
    bool RequiresIdle() const override { return false; }
    bool Execute(VansGraphicsDevice& backend) override
    {
        VANS_ASSERT_RENDER_THREAD();
        try
        {
            m_Viewport->surface = std::make_unique<VansGUIVulkanSurface>(static_cast<VansVKDevice&>(backend), m_Surface);
            m_Adopted = true;
            m_Viewport->surface->Initialize(m_Format);
            ImGui_ImplVulkan_CreateViewportRenderData(&m_Viewport->rendererViewport);
            return true;
        }
        catch (const std::exception& error)
        {
            VANS_LOG_ERROR("[GUI] Viewport initialization failed: " << error.what());
            m_Viewport->surface.reset();
            return false;
        }
    }
private:
    std::shared_ptr<VansGUIVulkanViewport> m_Viewport;
    VkSurfaceKHR m_Surface;
    VkFormat m_Format;
    bool& m_Adopted;
};

class VansGraphics::VansGraphicsGUIBackEnd::ViewportShutdownTransaction final : public IVansRenderThreadTransaction
{
public:
    explicit ViewportShutdownTransaction(std::shared_ptr<VansGUIVulkanViewport> viewport) : m_Viewport(std::move(viewport)) {}
    bool CanExecuteAfterFatal() const override { return true; }
    bool Execute(VansGraphicsDevice&) override
    {
        VANS_ASSERT_RENDER_THREAD();
        m_Viewport->surface.reset();
        ImGui_ImplVulkan_DestroyViewportRenderData(&m_Viewport->rendererViewport);
        return true;
    }
private:
    std::shared_ptr<VansGUIVulkanViewport> m_Viewport;
};

void VansGraphics::VansGraphicsGUIBackEnd::CreatePlatformRenderer(ImGuiViewport* viewport)
{
    VANS_ASSERT_MAIN_THREAD();
    auto& owner = *static_cast<VansGraphicsGUIBackEnd*>(m_GUIBackEnd);
    auto state = std::make_shared<VansGUIVulkanViewport>();
    state->rendererViewport.ID = viewport->ID;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (glfwCreateWindowSurface(owner.m_VkDevice->GetInstance(),
        static_cast<GLFWwindow*>(viewport->PlatformHandle), nullptr, &surface) != VK_SUCCESS)
        throw std::runtime_error("Editor tool window surface creation failed");
    bool adopted = false;
    const bool initialized = owner.m_Executor->ExecuteRenderThreadTransaction(
        std::make_unique<ViewportInitializationTransaction>(state, surface, owner.m_MainViewport->surface->Format(), adopted));
    if (!initialized)
    {
        if (!adopted) vkDestroySurfaceKHR(owner.m_VkDevice->GetInstance(), surface, nullptr);
        throw std::runtime_error("Editor tool window renderer creation failed");
    }
    viewport->RendererUserData = state->rendererViewport.RendererUserData;
    owner.m_Viewports.emplace(viewport->ID, std::move(state));
    VANS_LOG("[EditorPresentation] Created native viewport=" << viewport->ID);
}

void VansGraphics::VansGraphicsGUIBackEnd::DestroyPlatformRenderer(ImGuiViewport* viewport)
{
    VANS_ASSERT_MAIN_THREAD();
    auto& owner = *static_cast<VansGraphicsGUIBackEnd*>(m_GUIBackEnd);
    owner.m_InputMethod.BeforeWindowDestroyed(static_cast<GLFWwindow*>(viewport->PlatformHandle));
    owner.m_InputRouter.BeforeWindowDestroyed(static_cast<GLFWwindow*>(viewport->PlatformHandle));
    const auto found = owner.m_Viewports.find(viewport->ID);
    if (found != owner.m_Viewports.end())
    {
        if (!owner.m_Executor->ExecuteRenderThreadTransaction(std::make_unique<ViewportShutdownTransaction>(found->second)))
            throw std::runtime_error("Editor viewport GPU retirement failed");
        owner.m_Viewports.erase(found);
        VANS_LOG("[EditorPresentation] Retired native viewport=" << viewport->ID);
    }
    viewport->RendererUserData = nullptr;
}

void VansGraphics::VansGraphicsGUIBackEnd::DestroyPlatformWindows()
{
    VANS_ASSERT_MAIN_THREAD();
    SetInputViewport(0, VansGUIViewportInputMode::None);
    if (m_PlatformInitialized) ImGui::DestroyPlatformWindows();
}

void VansGraphics::VansGraphicsGUIBackEnd::SetInputViewport(std::uint32_t viewportId, VansGUIViewportInputMode mode)
{
    VANS_ASSERT_MAIN_THREAD();
    m_InputViewportId = viewportId;
    m_InputMode = mode;
    ApplyInputViewport();
}

void VansGraphics::VansGraphicsGUIBackEnd::ApplyInputViewport()
{
    VANS_PROFILE_SCOPE("Editor::ApplyInputViewport", Vans::ProfileCategory::Editor);
    auto* viewport = m_PlatformInitialized && m_InputViewportId
        ? ImGui::FindViewportByID(m_InputViewportId) : nullptr;
    auto* window = viewport && m_InputMode != VansGUIViewportInputMode::None
        ? static_cast<GLFWwindow*>(viewport->PlatformHandle) : nullptr;
    const bool editing = m_InputMode == VansGUIViewportInputMode::GameplayText;
    Vans::VansInputManager::Get().SetInputWindow(
        (editing || m_InputMode == VansGUIViewportInputMode::Gameplay) ? window : nullptr);
    m_InputMethod.SetNonTextWindow(editing ? nullptr : window);
}

void VansGraphics::VansGraphicsGUIBackEnd::BeginFrame()
{
    m_InputRouter.PrepareFrame();
	if (!m_RendererInitialized)
		return;

	ImGui_ImplVulkan_NewFrame();
}

std::unique_ptr<VansGraphics::IVansRenderFrameOverlay>
VansGraphics::VansGraphicsGUIBackEnd::CaptureDrawData(ImDrawData* drawData)
{
	VANS_PROFILE_SCOPE("Editor::CaptureDrawData", Vans::ProfileCategory::Editor);
	if (!m_RendererInitialized || !drawData)
		return nullptr;
    VANS_ASSERT_MAIN_THREAD();
    // 必须在 BeginFrame 打开场景提交之前调用，低频窗口变更才能与 RenderThread 排序。
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
    {
        VANS_PROFILE_SCOPE("Editor::UpdatePlatformWindows", Vans::ProfileCategory::Editor);
        ImGui::UpdatePlatformWindows();
    }
    // 新分离窗口在 UpdatePlatformWindows 才有原生 handle；下次 PollEvents 前重新解析。
    ApplyInputViewport();
    m_InputRouter.Dispatch();
    std::vector<std::unique_ptr<VansImGuiViewportFrame>> viewports;
    for (auto* viewport : ImGui::GetPlatformIO().Viewports)
    {
        const auto found = m_Viewports.find(viewport->ID);
        auto* source = viewport == ImGui::GetMainViewport() ? drawData : viewport->DrawData;
        if (found != m_Viewports.end() && source && source->Valid && !(viewport->Flags & ImGuiViewportFlags_IsMinimized))
            viewports.push_back(std::make_unique<VansImGuiViewportFrame>(found->second, *source, viewport == ImGui::GetMainViewport()));
    }
    std::unordered_map<void*, VansGUITextureInput> textureResources;
    std::unordered_map<void*, std::shared_ptr<IVansRenderFrameTextureBinding>> frameTextureBindings;
	{
		std::lock_guard<std::mutex> lock(m_FrameTextureMutex);
		const auto captureResource = [this, &textureResources](void* texture)
		{
			const auto resource = m_TextureResources.find(texture);
			if (resource != m_TextureResources.end())
				textureResources.emplace(texture, resource->second);
		};
        for (const auto& viewport : viewports)
            for (const auto* list : viewport->drawData.CmdLists)
                for (const ImDrawCmd& command : list->CmdBuffer)
			{
				const auto binding = m_FrameTextureBindings.find(command.TextureId);
				if (binding != m_FrameTextureBindings.end()) frameTextureBindings.emplace(binding->first,binding->second);
				if (command.ElemCount == 0)
					continue;
				captureResource(command.TextureId);
			}
		// 同一 UI 帧较早的窗口可能已经写入旧 token；先捕获其 binding，再取消注册。
		for (auto* token : m_FrameTextureBindingsPendingRemoval)
			m_FrameTextureBindings.erase(token);
		m_FrameTextureBindingsPendingRemoval.clear();
	}
	return std::make_unique<VansImGuiFrameOverlay>(
		std::move(viewports), std::move(textureResources), std::move(frameTextureBindings));
}
bool VansGraphics::VansGraphicsGUIBackEnd::RegisterFrameTextureBinding(void* texture, std::shared_ptr<IVansRenderFrameTextureBinding> binding)
{
	if (!texture || !binding) return false;
	std::lock_guard<std::mutex> lock(m_FrameTextureMutex);
	m_FrameTextureBindingsPendingRemoval.erase(texture);
	m_FrameTextureBindings[texture] = std::move(binding);
	return true;
}
void VansGraphics::VansGraphicsGUIBackEnd::UnregisterFrameTextureBinding(void* texture)
{
	std::lock_guard<std::mutex> lock(m_FrameTextureMutex);
	if (m_FrameTextureBindings.count(texture)) m_FrameTextureBindingsPendingRemoval.insert(texture);
}

void VansGraphics::VansGraphicsGUIBackEnd::RegisterTextureResource(
	void* texture, const VansGUITextureInput& input)
{
	if (!texture || !input.image || !input.imageView || !input.sampler ||
		!input.width || !input.height || !input.nativeLifetime)
		return;
	std::lock_guard<std::mutex> lock(m_FrameTextureMutex);
	m_TextureResources[texture] = input;
}

void VansGraphics::VansGraphicsGUIBackEnd::UnregisterTextureResource(void* texture)
{
	std::lock_guard<std::mutex> lock(m_FrameTextureMutex);
	m_TextureResources.erase(texture);
}

void VansGraphics::VansGraphicsGUIBackEnd::ShutdownBackEnd()
{
    m_InputMethod.SetNonTextWindow(nullptr);
	{
		std::lock_guard<std::mutex> lock(m_FrameTextureMutex);
		m_TextureResources.clear();
		m_FrameTextureBindings.clear();
		m_FrameTextureBindingsPendingRemoval.clear();
	}
	if (m_RendererInitialized)
	{
		VANS_LOG_ERROR("[GUI] Vulkan backend must be destroyed by RenderThread before platform shutdown.");
		return;
	}
	if (m_PlatformInitialized)
	{
		ImGui_ImplGlfw_Shutdown();
		m_PlatformInitialized = false;
	}
    m_InputRouter.Shutdown();
	m_VkDevice = nullptr;
	m_Executor = nullptr;
	m_InputViewportId = 0;
	m_InputMode = VansGUIViewportInputMode::None;
	m_Viewports.clear();
	m_MainViewport.reset();
}
