#pragma once

#include "../VansScene.h"
#include "../../SceneCore/VansSceneResourceLoadContext.h"
#include "../../SceneCore/VansSceneResourcePlan.h"
#include <unordered_set>

namespace VansGraphics
{
	enum class VansTextureResidencyStatus;

    // 帧提取只交付既有可见性数据，资源层决定哪些纹理形成需求。
    class VansSceneTextureUsageCollector
    {
    public:
        VansSceneTextureUsageCollector(const VansScene& scene, const VansRenderViewSnapshot& view,
            std::vector<VansTextureStreamDemand>& output);
        void Observe(const VansRenderNode& node, const VansMesh* mesh,
            const VansRenderMainCameraCullInput& visibility) const;

    private:
        const VansRenderViewSnapshot& m_View;
        std::vector<VansTextureStreamDemand>& m_Output;
        std::optional<VansRenderClipFrustum> m_Frustum;
    };

	class VansPendingTextureResidency
	{
	public:
		VansPendingTextureResidency();
		~VansPendingTextureResidency();
		VansPendingTextureResidency(const VansPendingTextureResidency&) = delete;
		VansPendingTextureResidency& operator=(const VansPendingTextureResidency&) = delete;

		bool Begin(VansScene& scene, const std::vector<Vans::VansSceneTextureResourceRequest>& requests,
			const Vans::VansSceneResourceLoadContext& loadContext, VansVKDevice& device, std::string& error,
            const std::unordered_set<std::string>& coldTextures);
        std::unique_ptr<VansTexture> TakeColdTextureAtIdle(const std::string& guid, VansVKDevice& device);
		VansTextureResidencyStatus Status(std::string& error) const;
		VansTextureResidencyStatus Revalidate(VansScene& scene, VansVKDevice& device, std::string& error);
		void CommitAtIdle(VansScene& scene, VansVKDevice& device);
		void Cancel(VansVKDevice& device);

	private:
		struct Entry;
		std::vector<Entry> m_Entries;
	};

	class VansPreparedTextureResidency
	{
	public:
		VansPreparedTextureResidency();
		~VansPreparedTextureResidency();
		VansPreparedTextureResidency(const VansPreparedTextureResidency&) = delete;
		VansPreparedTextureResidency& operator=(const VansPreparedTextureResidency&) = delete;
		void CommitAtIdle(VansScene& scene);

	private:
		friend class VansSceneProjectResourceBuilder;
		struct Replacement;
		std::vector<Replacement> m_Replacements;
	};

	class VansSceneProjectResourceBuilder
	{
	public:
        enum class FixedTextureAccess { Prepared, AllowColdLoad };
        static VansTexture* ResolveFixedTextureForBinding(VansScene& scene, const std::string& guid,
            FixedTextureAccess access);
        static bool ResolveImportedTextureForBinding(VansScene& scene, const std::string& path, bool srgb,
            VansTexture*& texture, std::string& error);
        static bool IncludeImportedModelTextures(VansScene& scene, const Vans::VansSerializedValue& document,
            std::vector<Vans::VansSceneTextureResourceRequest>& textures, std::string& error);

		static bool LoadMeshes(
			VansScene& scene,
			const std::vector<Vans::VansSceneMeshResourceRequest>& meshes,
			const Vans::VansSceneResourceLoadContext& loadContext,
			VkDevice& device,
			VansVKDevice* vkDevice);

		static bool LoadShadersFromRegistry(
			VansScene& scene,
			const std::string& pathPrefix,
			VkDevice& device);

		static bool RegisterShaders(
			VansScene& scene,
			const std::vector<Vans::VansSceneShaderResourceRequest>& shaders,
			const Vans::VansSceneResourceLoadContext& loadContext,
			VkDevice& device,
			bool loadRegisteredShaders = true);

		static bool LoadTextures(
			VansScene& scene,
			const std::vector<Vans::VansSceneTextureResourceRequest>& textures,
			const Vans::VansSceneResourceLoadContext& loadContext,
			VansVKDevice* vkDevice,
			bool includeDefaultTextureSet = true);
		static bool PrepareTexturesAtIdle(VansScene& scene,
			const std::vector<Vans::VansSceneTextureResourceRequest>& textures,
			const Vans::VansSceneResourceLoadContext& loadContext, VansVKDevice& device,
			bool includeDefaultTextureSet, VansPreparedTextureResidency& residency);
		static bool RegisterTextureStream(VansScene& scene, VansTexture& texture,
			const Vans::VansSceneTextureResourceRequest& request,
			const Vans::VansSceneResourceLoadContext& loadContext, VansVKDevice& device);
		static void AdmitResidentTextureStreamsAtIdle(VansScene& scene,
			const std::vector<Vans::VansSceneTextureResourceRequest>& requests,
			const Vans::VansSceneResourceLoadContext& loadContext, VansVKDevice& device);
		static bool MatchesTextureStreamSampler(const VansTexture& texture, const std::string& addressMode);
		static bool ReplaceTextureStreamSource(VansScene& scene, VansTexture& texture,
			const Vans::VansSceneTextureResourceRequest& request,
			const Vans::VansSceneResourceLoadContext& loadContext, std::string& error);

		static VansTexture* LoadOrGetTexture(
			VansScene& scene,
			const std::string& absPath,
			bool isSRGB);

	private:
		static void ImportDefaultTexture(
			VansScene& scene,
			const std::string& name,
			VansVKDevice& vkDevice,
			bool isSRGB);
	};
}
