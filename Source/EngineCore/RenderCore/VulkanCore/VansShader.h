#pragma once
#include <cstdint>
#include <vector>
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"
#include "VansPipeline.h"
#include "VansPipelineRegistry.h"
#include "VansVKBuffer.h"
#include "../VansAsset.h"
#include "../VansMaterialPassBinding.h"
#include <memory>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <map>
#include <unordered_map>
#include <mutex>
using namespace VansGraphics;

namespace Vans { struct VansShaderArtifactSelection; }

namespace VansGraphics
{
	struct ShaderModuleData
	{
		std::string m_ShaderTextResourceFileName;

		std::string m_ShaderType;

		//A single module may contain code for multiple shader stages
		//一般包含一个stage
		VkShaderModule m_ShaderModule = VK_NULL_HANDLE;

		//需要通过glsl翻译
		std::vector<unsigned char> m_ShaderSPIRVCode;
	};

	VkShaderStageFlagBits ResolveVulkanShaderStage(std::string_view name);

    using VansStageBinaries = std::map<VkShaderStageFlagBits, std::vector<std::uint32_t>>;
    using VansShaderUpdate = std::map<std::string, VansStageBinaries>;

    struct VansPreparedShaderModules
    {
        VansPreparedShaderModules() = default;
        VansPreparedShaderModules(const VansPreparedShaderModules&) = delete;
        VansPreparedShaderModules& operator=(const VansPreparedShaderModules&) = delete;
        ~VansPreparedShaderModules();
        VkDevice device = VK_NULL_HANDLE;
        std::map<VkShaderStageFlagBits, ShaderModuleData> modules;
    };

	class VansShader : public VansAsset
	{
	public:
		//每个shader一个路径，路径里都是对应的所有shader
		bool InitShader(VkDevice& logic_device, const std::string& shader_folder,
			const std::map<VkShaderStageFlagBits, std::string>& stageFiles,
			Vans::VansShaderArtifactSelection* deferredArtifact = nullptr);

        bool PrepareShaderModules(const VansStageBinaries& stages, bool preserveInterface,
            VansPreparedShaderModules& pending, std::string& error) const;
        void PublishShaderModules(VansPreparedShaderModules& pending);

		bool InitRayTracingShader(VkDevice& logic_device, const std::string& shader_folder,
			const std::map<VkShaderStageFlagBits, std::string>& stageFiles,
			Vans::VansShaderArtifactSelection* deferredArtifact = nullptr);

		void SetPushConstant(int size) { m_PushConstantSize = size; m_PipelineProgramDesc.pushConstantSize = size; }

		int GetPushConstantSize() const { return m_PushConstantSize; }

		void SetPushConstantData(void* data) { m_PushConstantData = data; }

		void* GetPushConstantData() { return m_PushConstantData; }

		std::string GetShaderFolder() { return m_ShaderFolder; }
		void SetArtifactRoot(std::filesystem::path artifactRoot)
		{
			m_ArtifactRoot = std::move(artifactRoot);
		}
		const std::filesystem::path& GetArtifactRoot() const { return m_ArtifactRoot; }

		void SetDefinitionPath(const std::filesystem::path& path) { m_DefinitionPath = path; }
        void SetPipelineProgramDesc(const VansPipelineProgramDesc& desc)
		{
			const std::uint64_t activeBinaryHash = m_PipelineProgramDesc.shaderBinaryHash;
			m_PipelineProgramDesc = desc;
			if (m_PipelineProgramDesc.shaderBinaryHash == 0)
				m_PipelineProgramDesc.shaderBinaryHash = activeBinaryHash;
		}

		const VansPipelineProgramDesc& GetPipelineProgramDesc() const { return m_PipelineProgramDesc; }
		std::uint64_t GetShaderBinaryHash() const { return m_PipelineProgramDesc.shaderBinaryHash; }

		std::map<VkShaderStageFlagBits, ShaderModuleData> m_ShaderModuleDataMap;

		virtual ~VansShader()
		{
			DestroyShaderMoulde();
		}
	private:
		std::string m_ShaderFolder;
		std::filesystem::path m_ArtifactRoot, m_DefinitionPath;
		std::map<VkShaderStageFlagBits, std::string> m_ExplicitStageFiles;

	protected:
		VkDevice m_LogicDevice = VK_NULL_HANDLE;

		void DestroyShaderMoulde();

		bool m_SupportMRTOutput = false;

		int m_PushConstantSize = 0;

		void* m_PushConstantData = nullptr;

		VansPipelineProgramDesc m_PipelineProgramDesc;
	};

	class VansComputeShader : public VansShader
	{
	public:
		VansComputeShader() { m_PipelineProgramDesc.kind = Vans::VansShaderProgramKind::Compute; }

		VansVKComputePipeline* GetComputePipeline(VkDevice& logic_device,
			const std::vector<VkDescriptorSetLayout>& descriptorset_layouts, VansPipelineBuild* prewarm = nullptr);

		VansVKComputePipeline* GetComputePipeline() const { return m_ComputePipeline.get(); };

		void TriggerReCreateComputePipeline()
		{
			m_ComputePipeline.reset();
			m_LastComputePipelineVariant = nullptr;
			m_ComputePipelineVariants.clear();
		}

	private:
		struct ComputePipelineVariantEntry
		{
			VansPipelineVariantIdentity identity;
			std::shared_ptr<VansVKComputePipeline> pipeline;
		};

		std::shared_ptr<VansVKComputePipeline> m_ComputePipeline;
		std::unordered_multimap<uint64_t, ComputePipelineVariantEntry> m_ComputePipelineVariants;
		const ComputePipelineVariantEntry* m_LastComputePipelineVariant = nullptr;

	};



    class VansMesh;
    class VansMaterial;
    // 资源 owner 发布不可变 vertex/layout 来源；不同 pass context 的 native 状态独立持有。
    struct VansGraphicsDrawBinding final
    {
        const VansMaterialPassBinding* passBinding=nullptr;
        std::vector<VkDescriptorSetLayout> layouts;
        std::vector<VkVertexInputBindingDescription> vertexBindings;
        std::vector<VkVertexInputAttributeDescription> vertexAttributes;
    private:
        friend class VansGraphicsShader;
        VansGraphicsDrawBinding()=default;
        VansGraphicsDrawBinding(const VansGraphicsDrawBinding&)=delete;
        VansGraphicsDrawBinding& operator=(const VansGraphicsDrawBinding&)=delete;
        std::size_t bindingIndex=0;
        std::size_t activeNodeReferences=0;
    };
    struct VansPreparedGraphicsDrawBinding final
    {
        VkPipeline pipeline=VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout=VK_NULL_HANDLE;
        std::uint64_t pipelineHash=0;
    };

	class VansGraphicsShader : public VansShader
	{
	public :
		VansVKGraphicsPipeline* GetGraphicsPipeline(VkDevice& logic_device, GlobalStateData& global_state_data, const std::vector<VkDescriptorSetLayout>& descriptorset_layouts,
			VansPipelineBuild* prewarm = nullptr);

		VansVKGraphicsPipeline* GetGraphicsPipeline() const { return m_GraphicsPipeline.get(); };
		bool CanReplaceMaterialPass(const VansGraphicsShader& current, std::string& error) const;
        // Resource/material write boundary only; readers consume the published pointer.
        const VansMaterialPassBinding& PublishMaterialPassBinding();
        void RefreshMaterialPassBinding();
        void NotifyMaterialContentsChanged();
        void RegisterMaterialDependent(VansMaterial& material);
        void UnregisterMaterialDependent(VansMaterial& material);
        const VansGraphicsDrawBinding& PublishDrawBinding(VansMesh& mesh,
            const std::vector<VkDescriptorSetLayout>& layouts);
        const VansPreparedGraphicsDrawBinding& PublishNativeDrawBinding(
            const VansGraphicsDrawBinding& binding,const GlobalStateData& state);
        const VansPreparedGraphicsDrawBinding& PrepareNativeDrawBinding(VkDevice& device,
            const VansGraphicsDrawBinding& binding,GlobalStateData state);
        bool PrepareDrawBindings(VkDevice& device,GlobalStateData state);
        void RetainDrawBinding(const VansGraphicsDrawBinding& binding);
        void ReleaseDrawBinding(const VansGraphicsDrawBinding& binding);

		void SetDrawStateData(VkBool32 depthTestEnable, VkBool32 depthWriteEnable, VkCompareOp depthCompareOp, VkCullModeFlags cullmode);
		void ApplyGraphicsStateDesc(const VansGraphicsPipelineStateDesc& graphicsState);

		void SetPolygonMode(VkPolygonMode mode);

		void SetFrontFace(VkFrontFace frontFace) { m_DrawStateData.frontFace = frontFace; SyncPipelineGraphicsStateDesc(); TriggerReCreateGraphicsPipeline(); }

		void SetEnableAlphaBlend(VkBool32 enable) { m_DrawStateData.enableAlphaBlend = enable; SyncPipelineGraphicsStateDesc(); }

		// 贴花专用：MRT 3 附件 Alpha Blend，GBuffer1 colorMask 仅 R+G
		void SetEnableDecalBlend(VkBool32 enable) { m_DrawStateData.enableDecalBlend = enable; SyncPipelineGraphicsStateDesc(); }
		void SetEnableAdditiveBlend(VkBool32 enable) { m_DrawStateData.enableAdditiveBlend = enable; SyncPipelineGraphicsStateDesc(); }
		void SetEnablePremultipliedAlphaBlend(VkBool32 enable) { m_DrawStateData.enablePremultipliedAlphaBlend = enable; SyncPipelineGraphicsStateDesc(); }
		void SetAdditiveBlendAttachmentMask(uint32_t mask) { m_DrawStateData.additiveBlendAttachmentMask = mask; SyncPipelineGraphicsStateDesc(); }

		// Tessellation support: set primitive topology and patch control points
		void SetPrimitiveTopology(VkPrimitiveTopology topology) { m_DrawStateData.primitiveTopology = topology; SyncPipelineGraphicsStateDesc(); TriggerReCreateGraphicsPipeline(); }
		void SetPatchControlPoints(uint32_t points) { m_DrawStateData.patchControlPoints = points; SyncPipelineGraphicsStateDesc(); TriggerReCreateGraphicsPipeline(); }

		// 显式指定颜色附件数量（用于非主 GBuffer 的 MRT pass，如水面 GBuffer 的 2 个附件）。
		// count > 0 时生成 count 个不混合、写入 RGBA 的 blend state，覆盖自动推断。
		void SetColorAttachmentCount(int count) { m_ColorAttachmentCount = count; SyncPipelineGraphicsStateDesc(); }

		void TriggerReCreateGraphicsPipeline();
		void RetireRenderPassPipelineVariants(VkRenderPass renderPass);

		VansGraphicsShader()
		{

		}

		~VansGraphicsShader();
	private:
        std::unique_ptr<const VansMaterialPassBinding> m_MaterialPassBinding;
        std::vector<std::unique_ptr<const VansMaterialPassBinding>> m_RetiredMaterialPassBindings;
        std::vector<VansMaterial*> m_MaterialDependents;
        struct DrawBindingContext final
        {
            VansGraphicsDrawContextKey key;
            std::uint64_t preparedGeneration=0;
            std::vector<std::unique_ptr<VansPreparedGraphicsDrawBinding>> bindings;
            std::vector<std::uint64_t> bindingGenerations;
        };
        DrawBindingContext& PublishDrawBindingContext(const GlobalStateData& state);
        std::vector<std::unique_ptr<VansGraphicsDrawBinding>> m_DrawBindings;
        std::vector<std::unique_ptr<DrawBindingContext>> m_DrawBindingContexts;
        std::uint64_t m_DrawPipelineGeneration=1;
		//记录当前pipeline的渲染状态,initshader时就可以被设置
		DrawStateData m_DrawStateData;

		// 显式颜色附件数量（-1 = 自动推断），用于非主 GBuffer 的 MRT pass
		int m_ColorAttachmentCount = -1;
		VkColorComponentFlags m_ColorWriteMask = 0xf;
		std::vector<std::string> m_ColorAttachmentBlends;

	private:
		struct GraphicsPipelineVariantEntry
		{
			VansPipelineVariantIdentity identity;
			std::shared_ptr<VansVKGraphicsPipeline> pipeline;
		};

		std::shared_ptr<VansVKGraphicsPipeline> m_GraphicsPipeline;
		std::unordered_multimap<uint64_t, GraphicsPipelineVariantEntry> m_GraphicsPipelineVariants;
		const GraphicsPipelineVariantEntry* m_LastGraphicsPipelineVariant = nullptr;
		mutable std::mutex m_GraphicsPipelineMutex;

		void InitGraphicsPipelineInfo(GraphicsPipeCreateInfo& info, const GlobalStateData& state);
		void SyncPipelineGraphicsStateDesc();
	};

	class VansRayTracingShader : public VansShader
	{
        friend class VansRayTracing;
	public:

		VansVKRayTracingPipeline* GetRayTracingPipeline(VansVKDevice* device, const std::vector<VkDescriptorSetLayout>& descriptorset_layouts);

		VansVKRayTracingPipeline* GetRayTracingPipeline() const { return m_VansVkRayTracingPipeline.get(); };

		VansRayTracingShader()
		{
		}

		/// 场景切换时调用：销毁 pipeline / SBT，使下次 GetRayTracingPipeline 重建
		void CleanupPipeline()
		{
            TriggerReCreateRayTracingPipeline();

			// 销毁旧 VkShaderModule，防止泄漏
			DestroyShaderMoulde();
		}

		void TriggerReCreateRayTracingPipeline()
		{
			m_VansVkRayTracingPipeline.reset();
            m_LastRayTracingVariant=nullptr;
            m_RayTracingVariants.clear();
		}

	private:

		std::shared_ptr<VansVKRayTracingPipeline> m_VansVkRayTracingPipeline;
        struct RayTracingVariant
        {
            VansPipelineVariantIdentity identity;
            std::shared_ptr<VansVKRayTracingPipeline> pipeline;
        };
        std::unordered_multimap<std::uint64_t,RayTracingVariant> m_RayTracingVariants;
        const RayTracingVariant* m_LastRayTracingVariant=nullptr;

        bool CreateShaderBindingTable(VansVKDevice* device,VansVKRayTracingPipeline& pipeline);

        std::shared_ptr<VansVKRayTracingPipeline> CreateRayTracingPipeline(VansVKDevice* device,
            const std::vector<VkDescriptorSetLayout>& descriptorset_layouts);
	};
}
