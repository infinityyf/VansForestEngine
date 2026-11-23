#pragma once
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#endif

#include "vulkan/vulkan.h"
#include "VulkanCore/VansShader.h"
#include "VulkanCore/VansPipelineDescriptor.h"
#include "VansMaterial.h"
#include "../AssetCore/Importers/Shader/VansShaderArtifactCache.h"

#include <functional>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace VansGraphics
{
    enum class VansManagedShaderKind
    {
        Graphics,
        Compute,
        RayTracing
    };

    enum class VansShaderStatus
    {
        Unloaded,
        Valid,
        Fallback,
        Broken
    };

    struct VansShaderEntry
    {
        std::string name;
        std::string relativePath;
        VkBool32 depthTest = VK_TRUE;
        VkBool32 depthWrite = VK_TRUE;
        VkCompareOp depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkCullModeFlags cullMode = VK_CULL_MODE_BACK_BIT;
        int pushConstantSize = 0;
        bool enableAlphaBlend = false;
        bool enableDecalBlend = false;
        int colorAttachmentCount = -1;
        bool enableAdditiveBlend = false;
        uint32_t additiveBlendAttachmentMask = 0;
        bool enablePremultipliedAlphaBlend = false;
        VansManagedShaderKind kind = VansManagedShaderKind::Graphics;
        std::map<VkShaderStageFlagBits, std::string> explicitStageFiles;
        std::vector<std::string> materialPasses;
        VkPolygonMode polygonMode = VK_POLYGON_MODE_FILL;
        VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        VkPrimitiveTopology primitiveTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        uint32_t patchControlPoints = 1;
		std::filesystem::path artifactRoot;
        // 项目资产身份；内建程序注册可以为空，不能借同名记录替代项目 GUID。
        std::string assetGuid;
        std::vector<std::string> colorAttachmentBlends;
    };

    VansShaderEntry MakeGraphicsShaderEntry(const std::string& shaderName, VansShaderEntry entry);
    VansShaderEntry MakeComputeShaderEntry(std::string shaderName, std::string relativePath,
        int pushConstantSize = 0, std::string computeFile = {});
    VansShaderEntry MakeRayTracingShaderEntry(std::string shaderName, std::string relativePath,
        int pushConstantSize = 0);

    struct VansShaderRecord
    {
        VansShaderEntry entry;
        VansShaderStatus status = VansShaderStatus::Unloaded;
        std::string lastError;
        VansPipelineProgramDesc pipelineDesc;
        std::unique_ptr<VansShader> shader;
        bool projectOwned = false;
    };

    struct VansPreparedProjectShaderReplacement
    {
        std::string previousName;
        VansShaderRecord candidate;
        Vans::VansShaderArtifactSelection artifact;
    };

    class VansShaderManager
    {
    public:
        static VansShaderManager& Get();

        void RegisterShader(VansShaderEntry entry);
        void RegisterGraphicsShader(const std::string& shaderName, VansShaderEntry entry);
        void RegisterComputeShader(const std::string& shaderName, const std::string& relativePath, int pushConstantSize = 0);
		void RegisterComputeShaderFile(
			const std::string& shaderName,
			const std::string& relativePath,
			const std::string& computeFile,
			int pushConstantSize = 0);
        void RegisterRayTracingShader(const std::string& shaderName, const std::string& relativePath, int pushConstantSize = 0);

        const VansShaderEntry* FindShaderEntry(const std::string& shaderName) const;
        const VansShaderEntry* FindProjectShaderEntryByAsset(const std::string& assetGuid) const;
        const VansPipelineProgramDesc* FindPipelineDesc(const std::string& shaderName) const;
        VansShader* FindShader(const std::string& shaderName) const;
        VansGraphicsShader* FindGraphicsShader(const std::string& shaderName) const;
        bool MatchesRegisteredVertexProgram(const VansShader& shader,
            std::initializer_list<const char*> referenceNames) const;
        VansComputeShader* FindComputeShader(const std::string& shaderName) const;
        VansRayTracingShader* FindRayTracingShader(const std::string& shaderName) const;

        void RegisterMaterialPasses(VansMaterialType type, std::unordered_map<std::string, std::string> passMap);
        const std::unordered_map<std::string, std::string>& GetMaterialPassMap(VansMaterialType type) const;

		bool LoadAll(const std::string& pathPrefix,
			const std::filesystem::path& defaultArtifactRoot, VkDevice& device);
		// Programs have passed scene identity admission. Load the requested modules before publishing registry changes.
        bool InstallProjectShaderPrograms(const std::vector<VansShaderEntry>& programs, VkDevice& device,
            bool loadModules, std::string& error, std::vector<std::string>* addedNames = nullptr);
        bool PrepareProjectShaderReplacements(const std::vector<VansShaderEntry>& programs, VkDevice& device,
            std::vector<VansPreparedProjectShaderReplacement>& replacements, std::string& error);
        void CommitProjectShaderReplacementsAtIdle(std::vector<VansPreparedProjectShaderReplacement>& replacements);
		bool ApplyCompiledShaderCandidate(
			const std::string& shaderName,
			const std::map<VkShaderStageFlagBits, std::vector<std::uint32_t>>& stageSpirv,
			std::string& error);

        void ForEachShader(const std::function<void(const VansShaderRecord&)>& fn) const;
        // 注册/源元数据的变更事实；纯 SPIR-V 替换不会改变源依赖关系。
        std::uint64_t GetSourceRegistryRevision() const { return m_SourceRegistryRevision.load(std::memory_order_acquire); }
        std::vector<VansShader*> GetLoadedShaderAssets() const;
        bool ConfigureGraphicsShader(VansGraphicsShader& shader, const std::string& shaderName, const std::string& fullPath) const;
        bool ConfigureGraphicsShader(VansGraphicsShader& shader, const VansShaderEntry& entry, const std::string& fullPath) const;

        void ReleaseLoadedShaderAssets();
        bool HasProjectShaderPrograms() const;
        // Project close runs behind the scene and render idle barriers.
        void ReleaseProjectShaderProgramsAtIdle();
        // 调用方保证 GPU 空闲且没有已发布消费者；用于候选资源加载的失败回滚。
        void RemoveUnpublishedShaderAtIdle(const std::string& shaderName);
        void Clear();

    private:
        VansShaderManager() = default;

        bool LoadShaderRecord(VansShaderRecord& record, const std::string& pathPrefix,
            const std::filesystem::path& defaultArtifactRoot, VkDevice& device,
            Vans::VansShaderArtifactSelection* deferredArtifact = nullptr);
        VansPipelineProgramDesc BuildPipelineDesc(const VansShaderEntry& entry, const std::string& fullPath) const;
        void ApplyGraphicsState(VansGraphicsShader& shader, const VansPipelineProgramDesc& desc) const;

        std::unordered_map<std::string, VansShaderRecord> m_Shaders;
        std::atomic<std::uint64_t> m_SourceRegistryRevision{1};
        std::unordered_map<int, std::unordered_map<std::string, std::string>> m_MaterialPasses;

        static const std::unordered_map<std::string, std::string> s_EmptyPassMap;
    };
}

void RegisterEngineShaders(bool registerScreenProbeRayQuery = false);
