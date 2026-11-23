#include "VansVKUIDocumentPreview.h"

#include "VansVKDevice.h"
#include "VansRenderPass.h"
#include "VansVKPreviewTextureSink.h"
#include "../VansRenderSystem.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../RuntimeUI/Public/VansUISystem.h"
#include "../../Util/VansLog.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"

#include <array>
#include <exception>
#include <utility>

namespace VansGraphics
{
namespace
{
void RecordPreviewImageBarrier(
	VkCommandBuffer cmd,
	VkImage image,
	VkImageLayout oldLayout,
	VkImageLayout newLayout,
	VkAccessFlags srcAccess,
	VkAccessFlags dstAccess,
	VkPipelineStageFlags srcStage,
	VkPipelineStageFlags dstStage)
{
	VkImageMemoryBarrier barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.srcAccessMask = srcAccess;
	barrier.dstAccessMask = dstAccess;
	barrier.oldLayout = oldLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	barrier.subresourceRange.baseMipLevel = 0;
	barrier.subresourceRange.levelCount = 1;
	barrier.subresourceRange.baseArrayLayer = 0;
	barrier.subresourceRange.layerCount = 1;
	VansGraphics::vkCmdPipelineBarrier(
		cmd,
		srcStage,
		dstStage,
		0,
		0,
		nullptr,
		0,
		nullptr,
		1,
		&barrier);
}

bool CreateUIPreviewRenderPass(
	VkDevice device,
	VkFormat format,
	VkFormat stencilFormat,
	VkRenderPass& renderPass,
	std::string& error)
{
	VkAttachmentDescription colorAttachment{};
	colorAttachment.format = format;
	colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
	colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	colorAttachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	colorAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkAttachmentReference colorReference{};
	colorReference.attachment = 0;
	colorReference.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	const VkAttachmentDescription stencilAttachment{
		0, stencilFormat, VK_SAMPLE_COUNT_1_BIT,
		VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
		VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
		VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
	};
	const VkAttachmentReference stencilReference{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
	const std::array<VkAttachmentDescription, 2> attachments{colorAttachment, stencilAttachment};

	VkSubpassDescription subpass{};
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.colorAttachmentCount = 1;
	subpass.pColorAttachments = &colorReference;
	subpass.pDepthStencilAttachment = &stencilReference;

	VkSubpassDependency dependencies[2]{};
	dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[0].dstSubpass = 0;
	dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
		VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	dependencies[0].srcAccessMask = 0;
	dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	dependencies[1].srcSubpass = 0;
	dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

	VkRenderPassCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	createInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
	createInfo.pAttachments = attachments.data();
	createInfo.subpassCount = 1;
	createInfo.pSubpasses = &subpass;
	createInfo.dependencyCount = 2;
	createInfo.pDependencies = dependencies;

	const VkResult result = VansGraphics::vkCreateRenderPass(
		device,
		&createInfo,
		nullptr,
		&renderPass);
	if (result != VK_SUCCESS)
	{
		error = "Failed to create UI preview render pass.";
		return false;
	}
	return true;
}

}

class VansVKUIDocumentPreview::RenderTransaction final : public IVansRenderThreadTransaction
{
public:
    RenderTransaction(std::shared_ptr<IVansVKPreviewTextureSink> sink,
        std::shared_ptr<VansRuntime::VansUIDocument> document, std::string owner,
        std::uint32_t width, std::uint32_t height,
        std::shared_ptr<VansVKUIDocumentPreview>& image, std::string& error)
        : m_Sink(std::move(sink)), m_Document(std::move(document)), m_Owner(std::move(owner)),
          m_Width(width), m_Height(height), m_Image(image), m_Error(error) {}

    bool Execute(VansGraphicsDevice& backend) override;

private:
    bool Fail(std::string message)
    {
        m_Error = std::move(message);
        return false;
    }

    bool RejectRecording(VansVKCommandBuffer& commands, std::string message)
    {
        commands.ResetCommandBuffer(false);
        return Fail(std::move(message));
    }

    std::shared_ptr<IVansVKPreviewTextureSink> m_Sink;
    std::shared_ptr<VansRuntime::VansUIDocument> m_Document;
    std::string m_Owner;
    std::uint32_t m_Width, m_Height;
    std::shared_ptr<VansVKUIDocumentPreview>& m_Image;
    std::string& m_Error;
};

struct VansVKUIDocumentPreview::Resource
{
    Resource(VkDevice device, std::shared_ptr<IVansVKPreviewTextureSink> textureSink,
             std::uint32_t width, std::uint32_t height)
        : device(device), sink(std::move(textureSink)), width(width), height(height) {}

    ~Resource()
    {
        sink->ReleaseTextureNow(textureRegistration);
        if (framebuffer)
            vkDestroyFramebuffer(device, framebuffer, nullptr);
        if (renderPass)
            vkDestroyRenderPass(device, renderPass, nullptr);
        stencilImage.DestroyVulkanImage(device);
        colorImage.DestroyVulkanImage(device);
    }

    VkDevice device;
    std::shared_ptr<IVansVKPreviewTextureSink> sink;
    std::uint32_t width, height;
    VansVKImage colorImage;
    VansVKImage stencilImage;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    void* texture = nullptr;
    std::uint64_t textureRegistration = 0;
};

bool VansVKUIDocumentPreview::RenderTransaction::Execute(VansGraphicsDevice& backend)
{
    VANS_ASSERT_RENDER_THREAD();
    auto* vulkan = dynamic_cast<VansVKDevice*>(&backend);
    if (!vulkan || !m_Sink || !m_Document)
        return Fail("UI preview requires a Vulkan backend, a texture sink and a valid document.");

    auto& device = *vulkan;
    VkDevice logicalDevice = device.GetLogicDevice();
    const VkFormat previewFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const VkExtent3D extent{m_Width, m_Height, 1};
    auto candidate = std::shared_ptr<VansVKUIDocumentPreview>(
        new VansVKUIDocumentPreview(std::make_unique<Resource>(logicalDevice, m_Sink, m_Width, m_Height)));
    auto& resource = *candidate->m_Resource;
	if (!resource.colorImage.CreateVulkanImage(
		logicalDevice,
		extent,
		previewFormat,
		1,
		1,
		VK_IMAGE_TYPE_2D,
		VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
			VK_IMAGE_USAGE_TRANSFER_DST_BIT,
		VK_SAMPLE_COUNT_1_BIT,
		false,
		false,
		true,
		VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
	{
		return Fail("Failed to create UI preview color target.");
	}

	const VkFormat stencilFormat = VansRenderPassManager::ChooseUIStencilFormat(device.GetPhysicalDevice());
	if (stencilFormat == VK_FORMAT_UNDEFINED ||
		!resource.stencilImage.CreateVulkanImage(logicalDevice, extent, stencilFormat, 1, 1,
			VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_SAMPLE_COUNT_1_BIT))
	{
		return Fail("Failed to create UI preview stencil target.");
	}

	if (!CreateUIPreviewRenderPass(
		logicalDevice, previewFormat, stencilFormat, resource.renderPass, m_Error))
	{
		return false;
	}

	const std::array<VkImageView, 2> attachments{
		resource.colorImage.GetImageView(), resource.stencilImage.GetDepthStencilView()
	};
	VkFramebufferCreateInfo framebufferInfo{};
	framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
	framebufferInfo.renderPass = resource.renderPass;
	framebufferInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
	framebufferInfo.pAttachments = attachments.data();
	framebufferInfo.width = resource.width;
	framebufferInfo.height = resource.height;
	framebufferInfo.layers = 1;
	if (VansGraphics::vkCreateFramebuffer(
		logicalDevice, &framebufferInfo, nullptr, &resource.framebuffer) != VK_SUCCESS)
	{
		return Fail("Failed to create UI preview framebuffer.");
	}

	auto& commandBuffer = device.GetImmediateGraphicsCommandBuffer();
	if (!commandBuffer.ResetCommandBuffer(false) ||
		!commandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
	{
		return Fail("Failed to begin UI preview command buffer.");
	}

	VkCommandBuffer rawCmd = commandBuffer.GetVKCommandBuffer();
	RecordPreviewImageBarrier(
		rawCmd,
		resource.colorImage.GetImage(),
		VK_IMAGE_LAYOUT_UNDEFINED,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		0,
		VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
		VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
	resource.colorImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

	if (!VansRuntime::VansUISystem::Get().PrepareDocumentPreview(
		m_Document,
		static_cast<void*>(rawCmd),
		0.0))
	{
		commandBuffer.EndCommandBufferRecord();
		return RejectRecording(commandBuffer, "Failed to prepare the UI document render tree for preview.");
	}

	std::array<VkClearValue, 2> clearValues{};
	clearValues[0].color = { { 0.02f, 0.02f, 0.035f, 1.0f } };
	clearValues[1].depthStencil = {1.0f, 0};
	VkRenderPassBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	beginInfo.renderPass = resource.renderPass;
	beginInfo.framebuffer = resource.framebuffer;
	beginInfo.renderArea.offset = { 0, 0 };
	beginInfo.renderArea.extent = { resource.width, resource.height };
	beginInfo.clearValueCount = static_cast<uint32_t>(clearValues.size());
	beginInfo.pClearValues = clearValues.data();
	commandBuffer.BeginRenderPass(beginInfo);
	commandBuffer.SetViewport(0, {{0.0f, 0.0f, static_cast<float>(resource.width),
		static_cast<float>(resource.height), 0.0f, 1.0f}});
	commandBuffer.SetScissor(0, {beginInfo.renderArea});
	const bool rendered =
		VansRuntime::VansUISystem::Get().RenderDocumentPreviewPass(
			m_Document,
			static_cast<void*>(resource.renderPass),
			1);
	commandBuffer.EndRenderPass();
	resource.colorImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	if (!rendered || !commandBuffer.EndCommandBufferRecord())
	{
		return RejectRecording(commandBuffer, "Failed to record UI preview command buffer.");
	}

	VkResult submitResult = VK_SUCCESS;
	const bool submitted = VansVKCommandBuffer::SubmitCommands(
		device.GetGraphicsQueue(), logicalDevice, { rawCmd }, {}, {},
		commandBuffer.m_CommandBufferFinishSubmitFence, true, &submitResult);
	if (!submitted && submitResult == VK_SUCCESS && !device.WaitForIdle() && !device.HasDeviceLost())
	{
		VANS_LOG_ERROR("[UIPreview] Could not establish GPU completion after command submission.");
		std::terminate();
	}
	commandBuffer.ResetCommandBuffer(false);
	if (!submitted)
		return Fail("Failed to submit UI preview command buffer.");

	resource.textureRegistration = resource.sink->RegisterTexture(
		m_Owner,
		resource.colorImage,
		resource.colorImage.GetSampler(),
		resource.colorImage.GetImageView(),
		VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		resource.texture);
	if (!resource.texture)
		return Fail("Failed to register UI preview texture for editor.");
	m_Image = std::move(candidate);
	return true;
}

VansVKUIDocumentPreview::VansVKUIDocumentPreview(std::unique_ptr<Resource> resource)
    : m_Resource(std::move(resource))
{
}

VansVKUIDocumentPreview::~VansVKUIDocumentPreview() = default;

void* VansVKUIDocumentPreview::Texture() const
{
    return m_Resource->texture;
}

std::shared_ptr<VansVKUIDocumentPreview> VansVKUIDocumentPreview::Render(VansRenderSystem& renderer,
    std::shared_ptr<IVansVKPreviewTextureSink> sink,
    std::shared_ptr<VansRuntime::VansUIDocument> document, std::string owner,
    std::uint32_t width, std::uint32_t height, std::string& error)
{
    std::shared_ptr<VansVKUIDocumentPreview> result;
    if (!renderer.ExecuteRenderThreadTransaction(std::make_unique<RenderTransaction>(
        std::move(sink), std::move(document), std::move(owner), width, height, result, error)))
    {
        if (error.empty())
            error = "Render-thread UI preview transaction failed.";
        return {};
    }
    return result;
}

void VansVKUIDocumentPreview::ShutdownDocumentRenderer(VansRenderSystem& renderer,
    const std::shared_ptr<VansRuntime::VansUIDocument>& document)
{
    // The preview submission has already completed. The texture has its own
    // lifetime while the editor may still reference it in previous frames.
    class ShutdownTransaction final : public IVansRenderThreadTransaction
    {
    public:
        explicit ShutdownTransaction(const std::shared_ptr<VansRuntime::VansUIDocument>& document)
            : m_Document(document) {}

        bool Execute(VansGraphicsDevice&) override
        {
            VansRuntime::VansUISystem::Get().ShutdownDocumentPreviewRenderer(m_Document);
            return true;
        }

    private:
        std::shared_ptr<VansRuntime::VansUIDocument> m_Document;
    };

    renderer.ExecuteRenderThreadTransaction(std::make_unique<ShutdownTransaction>(document));
}

void VansVKUIDocumentPreview::Retire(VansRenderSystem& renderer,
    std::shared_ptr<VansVKUIDocumentPreview> preview)
{
    if (preview)
        renderer.RetireAfterFrame([preview = std::move(preview)] {});
}
}
