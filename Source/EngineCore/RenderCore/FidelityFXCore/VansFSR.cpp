#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansFSR.h"

#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKImage.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <codecvt>
#include <cmath>
#include <locale>
#include <string>
#include <string_view>
#include <vector>

#if defined(_MSC_VER) && !defined(_DEBUG)
#include "../../VansWindowsModulePath.h"
#include <delayimp.h>
#include <ffx_api/ffx_api_loader.h>
#endif

namespace
{
	bool HasFSRRuntime()
	{
#if defined(_MSC_VER) && !defined(_DEBUG)
		// 只从渲染模块所在目录取 SDK。确认入口完整再绑定，缺件时基础渲染仍可启动。
		static const bool ready = [] {
			const auto directory = Vans::VansCurrentModuleDirectory();
			if (directory.empty()) return false;
			const auto path = Vans::VansWindowsModulePath((directory / L"amd_fidelityfx_vk.dll").native());
			HMODULE sdk = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
			if (!sdk) return false;
			ffxFunctions api{};
			ffxLoadFunctions(&api, sdk);
			const bool bound = api.CreateContext && api.DestroyContext && api.Query && api.Dispatch &&
				SUCCEEDED(__HrLoadAllImportsForDll("amd_fidelityfx_vk.dll"));
			FreeLibrary(sdk);
			return bound;
		}();
		return ready;
#else
		return true;
#endif
	}

	std::string NarrowSDKMessage(const wchar_t* message)
	{
		if (message == nullptr)
			return {};
		try
		{
			std::wstring_convert<std::codecvt_utf8_utf16<wchar_t>> converter;
			return converter.to_bytes(message);
		}
		catch (...)
		{
			return "<invalid UTF-16 message from FSR SDK>";
		}
	}

	void FSRMessageCallback(std::uint32_t type, const wchar_t* message)
	{
		const std::string text = NarrowSDKMessage(message);
		if (type == FFX_API_MESSAGE_TYPE_ERROR)
			VANS_LOG_ERROR("[FSR SDK] " << text);
		else
			VANS_LOG_WARN("[FSR SDK] " << text);
	}

	void DestroyFSRContexts(ffx::Context& upscale,ffx::Context& reactive,bool& destructionFailed)
	{
		if (reactive)
		{
			if (!destructionFailed)
			{
				const ffx::ReturnCode result = ffx::DestroyContext(reactive);
				if (result != ffx::ReturnCode::Ok)
				{
					destructionFailed = true;
					VANS_LOG_ERROR("[FSR] Reactive context destruction failed, code="
						<< static_cast<std::uint32_t>(result));
				}
			}
			reactive = nullptr;
		}

		if (upscale)
		{
			const ffx::ReturnCode result = ffx::DestroyContext(upscale);
			if (result != ffx::ReturnCode::Ok)
			{
				destructionFailed = true;
				VANS_LOG_ERROR("[FSR] Context destruction failed, code="
					<< static_cast<std::uint32_t>(result));
			}
			upscale = nullptr;
		}

	}

	bool IsValidImageInput(
		VkImage image,
		const VkImageCreateInfo& createInfo,
		std::uint32_t requiredWidth,
		std::uint32_t requiredHeight)
	{
		return image != VK_NULL_HANDLE &&
			createInfo.sType == VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO &&
			createInfo.extent.width >= requiredWidth &&
			createInfo.extent.height >= requiredHeight &&
			createInfo.format != VK_FORMAT_UNDEFINED;
	}
}

namespace VansGraphics
{
	VansFSR::~VansFSR()
	{
		Cleanup();
	}

	bool VansFSR::SupportsMasks(VkPhysicalDevice device)
	{
		// SDK storage output is R32f. Both composition paths read normalized R8 masks.
		const auto supports = [device](VkFormat format, VkFormatFeatureFlags required) {
			VkFormatProperties props{};
			vkGetPhysicalDeviceFormatProperties(device, format, &props);
			return (props.optimalTilingFeatures & required) == required;
		};
		constexpr auto common = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
			VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
		return device && supports(VK_FORMAT_R32_SFLOAT, common | VK_FORMAT_FEATURE_BLIT_SRC_BIT) &&
			supports(VK_FORMAT_R8_UNORM, common | VK_FORMAT_FEATURE_BLIT_DST_BIT);
	}

	bool VansFSR::QueryRuntimeCapability(
		std::string& featureVersion,
		std::string& unavailableReason)
	{
		featureVersion.clear();
		unavailableReason.clear();
		if (!HasFSRRuntime())
		{
			unavailableReason = "FidelityFX Vulkan runtime is missing or incomplete";
			return false;
		}

		ffx::QueryDescGetVersions query{};
		query.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
		query.device = nullptr;
		std::uint64_t providerCount = 0;
		query.outputCount = &providerCount;
		const ffx::ReturnCode countResult = ffx::Query(query);
		if (countResult != ffx::ReturnCode::Ok || providerCount == 0)
		{
			unavailableReason = countResult == ffx::ReturnCode::Ok
				? "FidelityFX FSR upscale provider is unavailable"
				: "FidelityFX FSR provider query failed, code=" +
					std::to_string(static_cast<std::uint32_t>(countResult));
			return false;
		}

		std::vector<std::uint64_t> versionIds(providerCount);
		std::vector<const char*> versionNames(providerCount, nullptr);
		std::uint64_t capacity = providerCount;
		query.outputCount = &capacity;
		query.versionIds = versionIds.data();
		query.versionNames = versionNames.data();
		const ffx::ReturnCode versionResult = ffx::Query(query);
		if (versionResult != ffx::ReturnCode::Ok || capacity == 0)
		{
			unavailableReason = "FidelityFX FSR provider version query failed, code=" +
				std::to_string(static_cast<std::uint32_t>(versionResult));
			return false;
		}

		std::size_t newestIndex = 0;
		for (std::size_t index = 1; index < static_cast<std::size_t>(capacity); ++index)
		{
			if ((versionIds[index] & 0x7FFFFFFFu) >
				(versionIds[newestIndex] & 0x7FFFFFFFu))
			{
				newestIndex = index;
			}
		}
		featureVersion = versionNames[newestIndex] != nullptr
			? std::string("FidelityFX FSR ") + versionNames[newestIndex]
			: "FidelityFX FSR";
		return true;
	}

	bool VansFSR::InitializeContext(
		VkDevice device,
		VkPhysicalDevice physicalDevice,
		std::uint32_t renderWidth,
		std::uint32_t renderHeight,
		std::uint32_t displayWidth,
		std::uint32_t displayHeight,
		VansVKImage& outputImage,
		std::uint32_t framesInFlight)
	{
		if (!HasFSRRuntime()) return false;
        // Same-sized public images may already be borrowed by this frame's editor draw data.
        const bool reusePublicImages=m_Device==device && m_PhysicalDevice==physicalDevice &&
            m_RenderWidth==renderWidth && m_RenderHeight==renderHeight &&
            m_DisplayWidth==displayWidth && m_DisplayHeight==displayHeight &&
            m_OutputImage==&outputImage && m_AutoReactiveImage && m_ReactiveMaskImage && m_TransparencyAndCompositionImage;
        const auto releaseContextsForInitialization=[&]()
        {
            if(reusePublicImages)
            {
                DestroyFSRContexts(m_UpscalingContext,m_ReactiveMaskContext,m_ContextDestructionFailed);
                m_Diagnostics.contextReady=false;
            }
            else Cleanup();
        };
        releaseContextsForInitialization();
		if (m_ContextDestructionFailed)
		{
			m_Diagnostics.lastError =
				"FSR context destruction failed; context cannot be recreated on this device";
			VANS_LOG_ERROR("[FSR] " << m_Diagnostics.lastError);
			return false;
		}
		m_Diagnostics = {};
		m_Diagnostics.debugCheckerEnabled = true;

		if (device == VK_NULL_HANDLE || !SupportsMasks(physicalDevice) ||
			renderWidth == 0 || renderHeight == 0 ||
			displayWidth < renderWidth || displayHeight < renderHeight)
		{
			m_Diagnostics.lastError = "invalid device, reactive mask formats or render/display extent";
			VANS_LOG_ERROR("[FSR] Context creation rejected: " << m_Diagnostics.lastError);
			return false;
		}

		m_RenderWidth = renderWidth;
		m_RenderHeight = renderHeight;
		m_DisplayWidth = displayWidth;
		m_DisplayHeight = displayHeight;
		m_Device = device;
		m_PhysicalDevice = physicalDevice;
		const VkImageCreateInfo& outputCreateInfo = outputImage.GetImageCreateInfo();
		if (!IsValidImageInput(
			outputImage.GetImage(), outputCreateInfo, displayWidth, displayHeight) ||
			outputCreateInfo.extent.width != displayWidth ||
			outputCreateInfo.extent.height != displayHeight ||
			outputCreateInfo.format != VK_FORMAT_R16G16B16A16_SFLOAT ||
			(outputCreateInfo.usage & VK_IMAGE_USAGE_STORAGE_BIT) == 0)
		{
			m_Diagnostics.lastError = "invalid unified upscaler output image";
			VANS_LOG_ERROR("[FSR] Context creation rejected: " << m_Diagnostics.lastError);
			return false;
		}
		m_OutputImage = &outputImage;

		if (!CreateUpscalingContext(m_UpscalingContext, false))
		{
			m_Diagnostics.lastError = "ffx::CreateContext failed";
			VANS_LOG_ERROR("[FSR] Context creation failed, code="
				<< m_Diagnostics.lastCreateReturnCode);
			return false;
		}

		ffxQueryDescUpscaleGetJitterPhaseCount jitterQuery{};
		jitterQuery.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTERPHASECOUNT;
		jitterQuery.renderWidth = renderWidth;
		jitterQuery.displayWidth = displayWidth;
		jitterQuery.pOutPhaseCount = &m_JitterPhaseCount;
		const ffx::ReturnCode queryResult = ffx::Query(m_UpscalingContext, jitterQuery);
		m_Diagnostics.lastQueryReturnCode = static_cast<std::uint32_t>(queryResult);
		if (queryResult != ffx::ReturnCode::Ok || m_JitterPhaseCount <= 0)
		{
			m_Diagnostics.lastError = "FSR jitter phase query failed";
			VANS_LOG_ERROR("[FSR] Jitter phase query failed, code="
				<< m_Diagnostics.lastQueryReturnCode);
            releaseContextsForInitialization();
			return false;
		}

		auto createMask = [&](std::unique_ptr<VansVKImage>& image, VkFormat format, const char* label)
		{
			image = std::make_unique<VansVKImage>();
			if (!image->CreateVulkanImage(
				device,
				{ renderWidth, renderHeight, 1 },
				format,
				1,
				1,
				VK_IMAGE_TYPE_2D,
				VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
					VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				VK_SAMPLE_COUNT_1_BIT,
				false,
				false,
				true,
				VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
			{
				m_Diagnostics.lastError = std::string("FSR ") + label + " mask creation failed";
				return false;
			}
			return true;
		};
		if (!reusePublicImages && (!createMask(m_AutoReactiveImage, VK_FORMAT_R32_SFLOAT, "auto-reactive") ||
			!createMask(m_ReactiveMaskImage, VK_FORMAT_R8_UNORM, "reactive") ||
			!createMask(m_TransparencyAndCompositionImage, VK_FORMAT_R8_UNORM, "transparency/composition")))
		{
			VANS_LOG_ERROR("[FSR] " << m_Diagnostics.lastError);
            releaseContextsForInitialization();
			return false;
		}

		if (!ConfigureFrameConcurrency(framesInFlight))
		{
			m_Diagnostics.lastError = "FSR context frame concurrency configuration failed";
            releaseContextsForInitialization();
			return false;
		}

		m_Diagnostics.contextReady = true;
		m_Diagnostics.jitterPhaseCount = m_JitterPhaseCount;
		VANS_LOG("[FSR] Context ready: render=" << renderWidth << "x" << renderHeight
			<< " output=" << displayWidth << "x" << displayHeight
			<< " jitterPhases=" << m_JitterPhaseCount << " debugChecker=on");
		return true;
	}

	bool VansFSR::CreateUpscalingContext(ffx::Context& context, bool reactiveOnly)
	{
		ffx::CreateBackendVKDesc backendDesc{};
		backendDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
		backendDesc.vkDevice = m_Device;
		backendDesc.vkPhysicalDevice = m_PhysicalDevice;
		// SDK 仍按 KHR 名称查询内存需求。设备使用 Vulkan 1.2 核心入口。
		backendDesc.vkDeviceProcAddr = [](VkDevice device, const char* name) {
			return VansVKDevice::GetDeviceProcAddr()(device, std::string_view(name) == "vkGetBufferMemoryRequirements2KHR"
				? "vkGetBufferMemoryRequirements2" : name);
		};

		ffx::CreateContextDescUpscale createUpscaling{};
		createUpscaling.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
		// Reactive-mask generation touches only render-resolution resources.
		// Keep the unused temporal/output allocations in that context bounded.
		createUpscaling.maxUpscaleSize = {
			reactiveOnly ? m_RenderWidth : m_DisplayWidth,
			reactiveOnly ? m_RenderHeight : m_DisplayHeight };
		createUpscaling.maxRenderSize = { m_RenderWidth, m_RenderHeight };
		// Both contexts use the same pipeline configuration. The second context
		// records only the reactive pass when two host frames may be in flight.
		createUpscaling.flags =
			FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE |
			FFX_UPSCALE_ENABLE_DEBUG_CHECKING;
		createUpscaling.fpMessage = FSRMessageCallback;

		const ffx::ReturnCode result =
			ffx::CreateContext(context, nullptr, createUpscaling, backendDesc);
		m_Diagnostics.lastCreateReturnCode = static_cast<std::uint32_t>(result);
		if (result != ffx::ReturnCode::Ok)
		{
			context = nullptr;
			return false;
		}
		return true;
	}

	void VansFSR::RefreshGpuMemoryUsage()
	{
		m_Diagnostics.gpuMemoryUsageBytes = 0;
		m_Diagnostics.gpuMemoryAliasableBytes = 0;
		for (ffx::Context context : { m_UpscalingContext, m_ReactiveMaskContext })
		{
			if (context == nullptr)
				continue;
			FfxApiEffectMemoryUsage memoryUsage{};
			ffx::QueryDescUpscaleGetGPUMemoryUsage query{};
			query.gpuMemoryUsageUpscaler = &memoryUsage;
			const ffx::ReturnCode result = ffx::Query(context, query);
			m_Diagnostics.lastQueryReturnCode = static_cast<std::uint32_t>(result);
			if (result == ffx::ReturnCode::Ok)
			{
				m_Diagnostics.gpuMemoryUsageBytes += memoryUsage.totalUsageInBytes;
				m_Diagnostics.gpuMemoryAliasableBytes += memoryUsage.aliasableUsageInBytes;
				VANS_LOG("[FSR] SDK context memory role="
					<< (context == m_UpscalingContext ? "upscale" : "reactive")
					<< " bytes=" << memoryUsage.totalUsageInBytes
					<< " aliasableBytes=" << memoryUsage.aliasableUsageInBytes);
			}
		}
	}

	bool VansFSR::ConfigureFrameConcurrency(std::uint32_t framesInFlight)
	{
		if (m_ContextDestructionFailed || m_UpscalingContext == nullptr ||
			(framesInFlight != 1 && framesInFlight != 2))
			return false;
		if (framesInFlight == 2 && m_ReactiveMaskContext == nullptr &&
			!CreateUpscalingContext(m_ReactiveMaskContext, true))
			return false;
		if (framesInFlight == 1 && m_ReactiveMaskContext != nullptr)
		{
			const ffx::ReturnCode result = ffx::DestroyContext(m_ReactiveMaskContext);
			if (result != ffx::ReturnCode::Ok)
			{
				VANS_LOG_ERROR("[FSR] Reactive context destruction failed, code="
					<< static_cast<std::uint32_t>(result));
				// The SDK can fail after releasing some resources. Never retry this
				// handle or create another FSR context on the same device.
				m_ContextDestructionFailed = true;
				m_Diagnostics.contextReady = false;
				m_Diagnostics.lastError = "FSR reactive context destruction failed";
				return false;
			}
			m_ReactiveMaskContext = nullptr;
		}
		RefreshGpuMemoryUsage();
		return true;
	}

	bool VansFSR::DispatchUpscale(VkCommandBuffer commandBuffer, const VansFSRFrameInput& input)
	{
		m_Diagnostics.lastDispatchSucceeded = false;
		m_Diagnostics.lastDispatchReset = input.reset;
		m_Diagnostics.lastError.clear();

		if (!m_Diagnostics.contextReady || m_UpscalingContext == nullptr ||
			m_OutputImage == nullptr || commandBuffer == VK_NULL_HANDLE)
		{
			m_Diagnostics.lastError = "FSR context/output/command buffer is not ready";
			++m_Diagnostics.failedDispatchCount;
			VANS_LOG_ERROR("[FSR] Dispatch rejected: " << m_Diagnostics.lastError);
			return false;
		}

		const bool dimensionsMatchContext =
			input.renderWidth == m_RenderWidth && input.renderHeight == m_RenderHeight &&
			input.displayWidth == m_DisplayWidth && input.displayHeight == m_DisplayHeight;
		const bool cameraValid =
			std::isfinite(input.cameraFovAngleVerticalRadians) &&
			input.cameraFovAngleVerticalRadians > 0.0f &&
			input.cameraFovAngleVerticalRadians < 3.14159265f &&
			std::isfinite(input.cameraNear) && std::isfinite(input.cameraFar) &&
			input.cameraNear > 0.0f && input.cameraFar > input.cameraNear;
		const bool timingValid =
			std::isfinite(input.frameTimeDeltaMs) && input.frameTimeDeltaMs > 0.0f &&
			std::isfinite(input.preExposure) && input.preExposure > 0.0f;
		const bool resourcesValid =
			IsValidImageInput(input.color, input.colorCreateInfo, m_RenderWidth, m_RenderHeight) &&
			IsValidImageInput(input.depth, input.depthCreateInfo, m_RenderWidth, m_RenderHeight) &&
			IsValidImageInput(input.motionVectors, input.motionVectorsCreateInfo, m_RenderWidth, m_RenderHeight);

		if (!dimensionsMatchContext || !cameraValid || !timingValid || !resourcesValid)
		{
			m_Diagnostics.lastError = "invalid per-frame dimensions, camera, timing, or resource metadata";
			++m_Diagnostics.failedDispatchCount;
			VANS_LOG_ERROR("[FSR] Dispatch input validation failed: render="
				<< input.renderWidth << "x" << input.renderHeight
				<< " output=" << input.displayWidth << "x" << input.displayHeight
				<< " fovRad=" << input.cameraFovAngleVerticalRadians
				<< " near=" << input.cameraNear << " far=" << input.cameraFar);
			return false;
		}

		ffx::DispatchDescUpscale dispatch{};
		dispatch.commandList = commandBuffer;
		dispatch.color = ffxApiGetResourceVK(
			reinterpret_cast<void*>(input.color),
			ffxApiGetImageResourceDescriptionVK(input.color, input.colorCreateInfo, 0),
			FFX_API_RESOURCE_STATE_COMPUTE_READ);
		dispatch.depth = ffxApiGetResourceVK(
			reinterpret_cast<void*>(input.depth),
			ffxApiGetImageResourceDescriptionVK(input.depth, input.depthCreateInfo, 0),
			FFX_API_RESOURCE_STATE_COMPUTE_READ);
		dispatch.motionVectors = ffxApiGetResourceVK(
			reinterpret_cast<void*>(input.motionVectors),
			ffxApiGetImageResourceDescriptionVK(input.motionVectors, input.motionVectorsCreateInfo, 0),
			FFX_API_RESOURCE_STATE_COMPUTE_READ);
		dispatch.output = ffxApiGetResourceVK(
			reinterpret_cast<void*>(m_OutputImage->GetImage()),
			ffxApiGetImageResourceDescriptionVK(
				m_OutputImage->GetImage(), m_OutputImage->GetImageCreateInfo(), 0),
			FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);

		auto makeOptionalResource = [](VkImage image, const VkImageCreateInfo& createInfo)
		{
			if (image == VK_NULL_HANDLE)
				return ffxApiGetResourceVK(
					nullptr, FfxApiResourceDescription(), FFX_API_RESOURCE_STATE_GENERIC_READ);
			return ffxApiGetResourceVK(
				reinterpret_cast<void*>(image),
				ffxApiGetImageResourceDescriptionVK(image, createInfo, 0),
				FFX_API_RESOURCE_STATE_GENERIC_READ);
		};
		dispatch.reactive = makeOptionalResource(input.reactive, input.reactiveCreateInfo);
		dispatch.transparencyAndComposition = makeOptionalResource(
			input.transparencyAndComposition,
			input.transparencyAndCompositionCreateInfo);
		dispatch.exposure = makeOptionalResource(input.exposure, input.exposureCreateInfo);

		// Engine MV 保存 currentUV - previousUV，FSR API 边界统一反向并换算为像素。
		const VansFSRDispatchJitter dispatchJitter = BuildFSRDispatchJitter(
			input.jitterSamplePixelX,
			input.jitterSamplePixelY);
		dispatch.jitterOffset.x = dispatchJitter.x;
		dispatch.jitterOffset.y = dispatchJitter.y;
		dispatch.motionVectorScale.x = -static_cast<float>(m_RenderWidth);
		dispatch.motionVectorScale.y = -static_cast<float>(m_RenderHeight);
		dispatch.reset = input.reset;
		dispatch.enableSharpening = m_Sharpness > 0.0f;
		dispatch.sharpness = m_Sharpness;
		dispatch.frameTimeDelta = input.frameTimeDeltaMs;
		dispatch.preExposure = input.preExposure;
		dispatch.renderSize = { input.renderWidth, input.renderHeight };
		dispatch.upscaleSize = { input.displayWidth, input.displayHeight };
		dispatch.cameraFovAngleVertical = input.cameraFovAngleVerticalRadians;
		dispatch.cameraFar = input.cameraFar;
		dispatch.cameraNear = input.cameraNear;
		dispatch.viewSpaceToMetersFactor = input.viewSpaceToMetersFactor;
		dispatch.flags = m_DebugViewEnabled
			? FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW
			: 0u;

		const ffx::ReturnCode result = ffx::Dispatch(m_UpscalingContext, dispatch);
		m_Diagnostics.lastDispatchReturnCode = static_cast<std::uint32_t>(result);
		if (result != ffx::ReturnCode::Ok)
		{
			m_Diagnostics.lastError = "ffx::Dispatch failed";
			++m_Diagnostics.failedDispatchCount;
			VANS_LOG_ERROR("[FSR] Dispatch failed, code=" << m_Diagnostics.lastDispatchReturnCode);
			return false;
		}

		m_OutputImage->SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
		m_Diagnostics.lastDispatchSucceeded = true;
		++m_Diagnostics.successfulDispatchCount;
		return true;
	}

	bool VansFSR::GenerateReactiveMask(
		VkCommandBuffer commandBuffer,
		VkImage opaqueOnly,
		const VkImageCreateInfo& opaqueOnlyCreateInfo,
		VkImage colorPreUpscale,
		const VkImageCreateInfo& colorPreUpscaleCreateInfo)
	{
		if (!m_Diagnostics.contextReady || m_UpscalingContext == nullptr ||
			m_AutoReactiveImage == nullptr || commandBuffer == VK_NULL_HANDLE ||
			!IsValidImageInput(opaqueOnly, opaqueOnlyCreateInfo, m_RenderWidth, m_RenderHeight) ||
			!IsValidImageInput(colorPreUpscale, colorPreUpscaleCreateInfo, m_RenderWidth, m_RenderHeight))
		{
			m_Diagnostics.lastError = "invalid auto-reactive mask input";
			return false;
		}

		ffx::DispatchDescUpscaleGenerateReactiveMask reactive{};
		reactive.commandList = commandBuffer;
		reactive.colorOpaqueOnly = ffxApiGetResourceVK(
			reinterpret_cast<void*>(opaqueOnly),
			ffxApiGetImageResourceDescriptionVK(opaqueOnly, opaqueOnlyCreateInfo, 0),
			FFX_API_RESOURCE_STATE_COMPUTE_READ);
		reactive.colorPreUpscale = ffxApiGetResourceVK(
			reinterpret_cast<void*>(colorPreUpscale),
			ffxApiGetImageResourceDescriptionVK(colorPreUpscale, colorPreUpscaleCreateInfo, 0),
			FFX_API_RESOURCE_STATE_COMPUTE_READ);
		reactive.outReactive = ffxApiGetResourceVK(
			reinterpret_cast<void*>(m_AutoReactiveImage->GetImage()),
			ffxApiGetImageResourceDescriptionVK(
				m_AutoReactiveImage->GetImage(), m_AutoReactiveImage->GetImageCreateInfo(), 0),
			FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
		reactive.renderSize = { m_RenderWidth, m_RenderHeight };
		reactive.scale = 1.0f;
		reactive.cutoffThreshold = 0.2f;
		reactive.binaryValue = 0.9f;
		reactive.flags = FFX_UPSCALE_AUTOREACTIVEFLAGS_APPLY_THRESHOLD |
			FFX_UPSCALE_AUTOREACTIVEFLAGS_USE_COMPONENTS_MAX;

		const ffx::ReturnCode result = ffx::Dispatch(
			m_ReactiveMaskContext != nullptr ? m_ReactiveMaskContext : m_UpscalingContext, reactive);
		m_Diagnostics.lastReactiveReturnCode = static_cast<std::uint32_t>(result);
		if (result != ffx::ReturnCode::Ok)
		{
			m_Diagnostics.lastError = "FSR auto-reactive dispatch failed";
			return false;
		}
		m_AutoReactiveImage->SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
		++m_Diagnostics.generatedReactiveMaskCount;
		return true;
	}

	void VansFSR::SetSharpness(float sharpness)
	{
		m_Sharpness = std::clamp(sharpness, 0.0f, 1.0f);
	}

	void VansFSR::Cleanup()
	{
		if (m_Diagnostics.contextReady || m_UpscalingContext != nullptr)
		{
			VANS_LOG("[FSR] Releasing context: successfulDispatches="
				<< m_Diagnostics.successfulDispatchCount
				<< " failedDispatches=" << m_Diagnostics.failedDispatchCount
				<< " reactiveMasks=" << m_Diagnostics.generatedReactiveMaskCount);
		}
		m_Diagnostics.contextReady = false;
		m_OutputImage = nullptr;
		for (auto* image : {&m_AutoReactiveImage, &m_ReactiveMaskImage, &m_TransparencyAndCompositionImage})
		{
			if (*image && m_Device != VK_NULL_HANDLE)
				(*image)->DestroyVulkanImage(m_Device);
			image->reset();
		}
		DestroyFSRContexts(m_UpscalingContext,m_ReactiveMaskContext,m_ContextDestructionFailed);

		m_JitterPhaseCount = 0;
		m_RenderWidth = 0;
		m_RenderHeight = 0;
		m_DisplayWidth = 0;
		m_DisplayHeight = 0;
		m_Device = VK_NULL_HANDLE;
		m_PhysicalDevice = VK_NULL_HANDLE;
	}

	bool VansFSR::GetJitterOffset(int32_t index, float& outX, float& outY)
	{
		if (!m_Diagnostics.contextReady || m_UpscalingContext == nullptr || m_JitterPhaseCount <= 0)
			return false;

		ffxQueryDescUpscaleGetJitterOffset query{};
		query.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTEROFFSET;
		query.index = index;
		query.phaseCount = m_JitterPhaseCount;
		query.pOutX = &outX;
		query.pOutY = &outY;
		const ffx::ReturnCode result = ffx::Query(m_UpscalingContext, query);
		m_Diagnostics.lastQueryReturnCode = static_cast<std::uint32_t>(result);
		return result == ffx::ReturnCode::Ok;
	}
}
