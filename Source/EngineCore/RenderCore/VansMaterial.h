#pragma once
#include "../SceneCore/VansSceneMaterialConfig.h"
#include "../TimelineCore/VansTimelineTypes.h"
#include "../MaterialCore/VansHairMaterialParameters.h"
#include "../MaterialCore/VansClothMaterialParameters.h"
#include "../MaterialCore/VansTreeLeafMaterialParameters.h"
#include "GICore/VansGIVoxelMaterial.h"

#include "VansMaterialPassBinding.h"
#include "VulkanCore/VansShader.h"

#include "VulkanCore/VansTexture.h"

#include "VulkanCore/VansVKBuffer.h"

#include "TextureStreaming/VansTextureViewChangeSink.h"

#include "VulkanCore/VansVKDescriptorManager.h"
#include "VulkanCore/VansVKBindlessTextureTable.h"

#include "VulkanCore/VansDescriptorSetLayouts.h"

#include "BRDFData/VansPBR.h"

#include "BRDFData/VansLight.h"

#include "VansAsset.h"

#include "VansRenderRuntimeConfig.h"

#include <vector>
#include <array>

#include <unordered_map>

#include <string>

#include <cstddef>

#include <cstdint>

#include <memory>
#include <mutex>
#include <optional>

#include <variant>

using namespace VansGraphics;

namespace VansGraphics

{
	class VansRenderNode;
    struct VansMaterialSession;
    struct VansMaterialContentPublication;
    struct VansMaterialContentEvents;
    enum class VansMaterialTextureDomain : std::size_t { Bindless=0,Owned=1 };

    class VansMaterial;
    struct VansRenderMaterialFrameData;
    struct VansClothGPUParam;
    struct VansHairParamsGPU;
    struct VansLitInputs;
    struct VansEmissionInputs;
    struct VansSkinInputs;
    struct VansClothInputs;
    struct VansHairInputs;
    struct VansGlassInputs;
    struct VansSubsurfaceInputs;
    struct VansGrassInputs;

	static constexpr int VANS_CUSTOM_MATERIAL_VEC4_COUNT = 8;

	// Four ivec indices and four scalar indices in values[5]; payload ABI is unchanged.
	static constexpr int VANS_CUSTOM_MATERIAL_TEXTURE_COUNT = 8;

	using VansMaterialParameterValue = std::variant<
		std::monostate,
		bool,
		std::int32_t,
		std::uint32_t,
		float,
		glm::vec2,
		glm::vec3,
		glm::vec4,
		std::string>;

	struct alignas(16) VansCustomMaterialPayload

	{

		glm::vec4 values[VANS_CUSTOM_MATERIAL_VEC4_COUNT] = {};

		glm::ivec4 textureIndices = glm::ivec4(-1);

	};

	static_assert(sizeof(VansCustomMaterialPayload) == 144, "Custom material payload layout must match GLSL");

	struct alignas(16) VansTreeLeafParamsGPU
	{
		VansTreeLeafParamsGPU(const Vans::VansTreeLeafMaterialParameters& value = {})
			: subsurfaceColorAndStrength(value.subsurfaceColor[0], value.subsurfaceColor[1], value.subsurfaceColor[2], value.transmission),
			  scattering(value.wrap, value.scatterRoughness, value.specularScale, value.alphaClip) {}
		Vans::VansTreeLeafMaterialParameters Parameters() const
		{
			return {{subsurfaceColorAndStrength.x, subsurfaceColorAndStrength.y, subsurfaceColorAndStrength.z},
				subsurfaceColorAndStrength.w, scattering.x, scattering.y, scattering.z, scattering.w};
		}
		glm::vec4 subsurfaceColorAndStrength;
		glm::vec4 scattering;
		glm::vec4 reserved = glm::vec4(0.0f);
	};

	static_assert(sizeof(VansTreeLeafParamsGPU) == 48, "Tree leaf parameter layout must match GLSL");

	struct alignas(16) VansSkinGPUParam
	{
		glm::vec4 scatterColorAmount = glm::vec4(1.0f, 0.34f, 0.22f, 0.65f);
		glm::vec4 roughnessNormalSpecular = glm::vec4(0.62f, 0.35f, 1.0f, 1.0f);
		glm::vec4 lobeIOR = glm::vec4(0.75f, 1.75f, 1.4f, 0.72f);
		// x = diffusion radius, y = thinness, z = optical depth, w = ambient scatter.
		glm::vec4 profileControls = glm::vec4(1.0f, 1.0f, 1.0f, 0.35f);
		// rgb = per-channel diffusion radius scale, w = boundary color bleed.
		glm::vec4 profileShape = glm::vec4(1.0f);
		// x = profile LUT layer, -1 = legacy 2D LUT fallback; y = authored thinness map weight.
		glm::vec4 profileLUT = glm::vec4(-1.0f, 0.0f, 0.0f, 0.0f);
		// x = debug view mode, yzw reserved.
		glm::vec4 debugControls = glm::vec4(0.0f);
	};

	static_assert(sizeof(VansSkinGPUParam) == 112, "Skin parameter layout must match GLSL");

	constexpr int VANS_SKIN_PROFILE_LUT_SIZE = 256;
	constexpr int VANS_BUILTIN_SKIN_PROFILE_LUT_LAYER_COUNT = 4;
	constexpr int VANS_FIRST_DYNAMIC_SKIN_PROFILE_LUT_LAYER = VANS_BUILTIN_SKIN_PROFILE_LUT_LAYER_COUNT;
	constexpr int VANS_SKIN_PROFILE_LUT_LAYER_COUNT = 16;

	using VansSkinProfileLUTFingerprint = std::array<int32_t, 10>;

	bool IsDynamicSkinProfileLUTLayer(int layer);
	VansSkinProfileLUTFingerprint BuildSkinProfileLUTFingerprint(const VansSkinGPUParam& profile);
	std::string NormalizeSkinProfilePresetName(std::string profileName);
	bool ResolveSkinProfilePresetPayload(
		const std::string& profileName,
		VansBasePBRParam& legacy,
		VansSkinGPUParam& params);
	const char* GetBuiltInSkinProfileLUTLayerName(int layer);
	bool GenerateSkinProfileLUTPixels(
		const VansSkinGPUParam& profile,
		int width,
		int height,
		std::vector<uint8_t>& outPixels);
	bool GenerateBuiltInSkinProfileLUTLayer(
		int layer,
		int width,
		int height,
		std::vector<uint8_t>& outPixels);

	class VansSceneAssetRegistry;
    class VansScene;
    class VansGraphicsDevice;

    struct VansMaterialContribution
    {
        std::uint64_t writer = 0;
        std::int32_t bias = 0, priority = 0, order = 0;
        double weight = 1;
        bool discrete = false;
        Vans::VansTimelineBlendMode mode = Vans::VansTimelineBlendMode::Override;
        Vans::VansSerializedValue sample;
    };

    struct VansAnimatedMaterialField
    {
        Vans::VansSerializedValue base;
        std::vector<VansMaterialContribution> contributions;
    };

    class VansMaterialManager : public IVansTextureViewChangeSink

	{

		friend class VansMaterial;

		friend class VansRenderNode;
        friend class VansScene;

	private:
        VansScene* m_OwnerScene = nullptr;
        // Scene's stable-ID reference owner publishes a unique active roster.
        // External arbitrary input continues through the checked public capture.
        VansRenderMaterialFrameData CaptureUniqueOwnerRenderMaterialFrameData(
            const std::vector<VansMaterial*>& activeMaterials);
		std::vector<int> m_FreeRuntimePBRIndices;
		VansTexture* m_RuntimePbrFallback = nullptr;
		VansVKBindlessTextureTable m_GlobalBindlessTable;
		std::array<std::shared_ptr<VansVKBindlessTextureTable::Replica>,
			VansCommandRecordingConfig::MaximumFramesInFlight> m_GlobalBindlessReplicas;
		std::vector<std::weak_ptr<VansVKBindlessTextureTable>> m_OtherBindlessTables;
		void SetGlobalBindlessTextureLocked(std::size_t index, VansTexture* texture);
		void RecyclePbrMaterialSlot(int index);
		bool m_MaterialTextureBindingsChanged = false;
		uint64_t m_ClothLightingRevision = 0;
        std::shared_ptr<VansGIVoxelMaterialInputs> m_GIVoxelMaterials;

		struct SkinProfileLUTCacheEntry
		{
			VansSkinProfileLUTFingerprint fingerprint{};
			int layer = -1;
			int refCount = 0;
		};

		struct PendingSkinProfileLUTUpload
		{
			VansSkinProfileLUTFingerprint fingerprint{};
			int layer = -1;
			std::vector<uint8_t> pixels;
		};

		std::vector<SkinProfileLUTCacheEntry> m_SkinProfileDynamicLUTCache;
		std::vector<PendingSkinProfileLUTUpload> m_PendingSkinProfileLUTUploads;
		std::unordered_map<int, int> m_SkinMaterialDynamicLUTLayers;

		void InitMaterialDataDescriptors();
		void ReleaseSkinProfileLUTLayerForMaterial(int materialIndex);

	public:

        bool PrepareSharedBindings(VansMaterial& material, const Vans::VansSerializedValue& parameters,
            std::string& error, VansGraphicsDevice* backend = nullptr, const VansMaterial* candidate = nullptr);
        bool BindSurfaceTextures(VansMaterial& material, const VansMaterial& candidate, std::string& error,
            std::vector<VansTexture*>* initial = nullptr);
        void PrepareLightingLookupTextures(VansVKCommandBuffer& maintenance, const VansLightingFeatures& lighting, bool vegetation);
        void PrepareSceneMaterials(VansSceneAssetRegistry& assets, std::size_t runtimeInstanceCapacity,
            VkDevice device, VansVKCommandBuffer& maintenance, uint32_t framesInFlight);
        bool GrowFramesAtIdle(VkDevice device, uint32_t count, VansSceneAssetRegistry& assets);
        void TrimFramesAtIdle(VkDevice device, uint32_t count);
        void WriteGlobalDescriptorBindings(VansVKDescriptorManager& descriptors,
            VkDescriptorSet globalSet, std::uint32_t slot) const;
        VkDescriptorBufferInfo HairMaterialBinding(std::uint32_t slot) const;
		void ClearScenePBRData(VkDevice device);

		// Main-only CPU staging; GPU buffers are uploaded from the published frame on RT.
		bool FlushMaterialPayload(VansMaterial& material);
        void RegisterMaterialContentObserver(VansMaterial& material);
        void UnregisterMaterialContentObserver(std::uint64_t materialIdentity);
        void ResetMaterialContentObservers();
        std::vector<std::uint64_t> ConsumeChangedMaterialContents();
        void RegisterGIVoxelMaterial(const VansLitInputs& material);
        void UnregisterGIVoxelMaterial(const VansLitInputs& material);
        // 只在 Main 或 Main 已暂停的场景/维护事务中取作者快照；普通 RT 帧使用发布的 frame data。
        std::shared_ptr<const VansGIVoxelMaterialInputs> GetGIVoxelMaterialInputs() const {return m_GIVoxelMaterials;}
		VansRenderMaterialFrameData CaptureRenderMaterialFrameData(
			const std::vector<VansMaterial*>& activeMaterials);
		bool UploadRenderMaterialFrameData(
			const VansRenderMaterialFrameData& frameData,
			std::uint32_t slot);
		void ResetSkinProfileLUTCache();
		bool ResolveSkinProfileLUTForMaterial(
			VansSkinInputs& skin,
			VansSkinGPUParam& payload,
			VansVKCommandBuffer* immediateCommandBuffer = nullptr);
		bool RecordPendingSkinProfileLUTUploads(VansVKCommandBuffer& commandBuffer);

		bool SetMaterialContribution(VansMaterial& material, const std::string& key,
            VansMaterialContribution contribution, const VansMaterialParameterValue& sample, std::string& error);
        bool EndMaterialContribution(VansMaterial& material, const std::string& key,
            std::uint64_t writer, bool keep);
        bool ApplyMaterialParameters(VansMaterial& material, const Vans::VansSerializedValue& changes, std::string& error);
        bool ApplyMaterialParameter(

			VansMaterial& material,

			const std::string& parameterPath,

			const VansMaterialParameterValue& value);

        static std::size_t AdditionalSurfaceSlots(const std::vector<VansAsset*>& materials);
        void ReserveGeneratedPbrRows(std::size_t count, VansTexture* fallbackTexture);
		bool AcquirePbrMaterialSlot(VansLitInputs& material);
		void ReleasePbrMaterialSlot(VansLitInputs& material);

		bool ReplaceGlobalBindlessTexture(std::size_t textureIndex, VansTexture* texture);
		bool HasGlobalBindlessSlot(std::size_t index) const;
		std::optional<std::size_t> GetPreparedClothTextureBase(const VansClothInputs& cloth) const;
		int FindCustomTextureBindingIndex(const VansMaterial& material, int slot) const;
		bool UsesBindlessTexture(const VansTexture& texture) const;
		void OnTextureViewChanged(VansTexture& texture, bool contentChanged) override;
		void InitializeGlobalTextureBindings(const std::vector<VansAsset*>& materials, std::vector<VansTexture*> textures);
		void InvalidateGlobalBindlessReplicas();
		bool ApplyGlobalBindlessBindings(VkDevice device, VkDescriptorSet set, std::uint32_t slot);
		bool ApplyGlobalBindlessReplica(VkDevice device, VkDescriptorSet set,
			std::shared_ptr<VansVKBindlessTextureTable::Replica>& replica);
		std::shared_ptr<VansVKBindlessTextureTable> CreateBindlessTextureTable(
			const std::vector<VansMaterialTextureBinding>& bindings);
		bool ApplyBindlessTextureView(VansVKBindlessTextureTable& view, VkDevice device, VkDescriptorSet set,
			std::shared_ptr<VansVKBindlessTextureTable::Replica>& replica,
            std::uint32_t imageBinding = GLOBAL_BINDING_BINDLESS_TEXTURES, std::uint32_t samplerBinding = UINT32_MAX);
		void ReuseBindlessTextureViewReplicas(VansVKBindlessTextureTable& next, const VansVKBindlessTextureTable& previous);
		void RefreshBindlessTextureView(VansVKBindlessTextureTable& view,
			const std::vector<VansMaterialTextureBinding>& bindings);
		bool BindlessTextureViewSamplesImage(const VansVKBindlessTextureTable& view, VkImageView image) const;

	private:
		using MaterialTables = std::array<std::shared_ptr<const std::vector<std::uint8_t>>, 7>;
		MaterialTables m_PublishedTables;
        std::vector<std::uint32_t> m_SurfaceFields;
        void WriteSurfaceParameters(VansMaterial& material);
        void PrepareSurfaceFields(const std::vector<VansAsset*>& materials, std::vector<VansTexture*>& textures);
		VansLightingFeatures m_LightingFeatures{};
		bool m_LeafPayloads = true;
		struct FrameMaterialBuffers
		{
			MaterialTables uploaded;
			VansVKBuffer pbr;
			VansVKBuffer cloth;
			VansVKBuffer hair;
			VansVKBuffer treeLeaf;
			VansVKBuffer skin;
			VansVKBuffer custom;
            VansVKBuffer surfaceFields;
		};
		std::array<FrameMaterialBuffers, VansCommandRecordingConfig::MaximumFramesInFlight> m_FrameMaterialBuffers;

	public:

		std::vector<VansBasePBRParam> m_GlobalPBRParamData;
		std::vector<VansClothGPUParam> m_GlobalClothParamData;
        std::vector<VansHairParamsGPU> m_GlobalHairParamData;
		std::vector<VansTreeLeafParamsGPU> m_GlobalTreeLeafParamData;
		std::vector<VansSkinGPUParam> m_GlobalSkinParamData;

		std::vector<VansCustomMaterialPayload> m_GlobalCustomMaterialParamData;

	private:
		// The texture table is scene-stable, but runtime material instances and
		// live texture edits may replace entries while RT publishes descriptors.
		// This narrow mutex protects that rare ownership handoff only; per-frame
		// material payloads continue through immutable frame snapshots.
		mutable std::mutex m_GlobalPBRTexturesMutex;
        std::shared_ptr<VansMaterialContentEvents> m_MaterialContentEvents;
        std::unordered_map<std::uint64_t,std::pair<std::shared_ptr<VansMaterialContentPublication>,std::uint64_t>> m_MaterialContentObservers;

        std::unique_ptr<VansTexture> m_BRDFIntegralLUT;
        std::unique_ptr<VansTexture> m_SkinBSDFLUT;
        std::unique_ptr<VansTexture> m_SkinProfileLUTArray;
        std::unique_ptr<VansTexture> m_ClothBRDFLUT;
        std::unique_ptr<VansTexture> m_ClothLightingLUT;
        std::unique_ptr<VansTexture> m_GrassEnergyLUT;

    public:
		VansMaterialManager();

		~VansMaterialManager() override;

	public:

	};

	// No texture or parameter data lives here.

	class VansMaterial final : public VansAsset

	{

		friend class VansScene;

	public:
		VansMaterial();
        VansMaterial(const VansMaterial& other) = delete;
        VansMaterial& operator=(const VansMaterial&)=delete;

		// 权威值来自同一份已解析的共享资产。下面的记录只供实际读取者使用。
        Vans::VansSceneMaterialConfig m_Config;
        std::shared_ptr<VansMaterialSession> m_Session;
        std::unordered_map<std::string, VansAnimatedMaterialField> m_Animated;
        std::unordered_map<std::string, std::vector<VansTexture*>> m_FieldTextures;
        std::array<VansTexture*, VANS_CUSTOM_MATERIAL_TEXTURE_COUNT> m_AuxTextures{};
        std::unique_ptr<VansLitInputs> m_Lit;
        std::unique_ptr<VansEmissionInputs> m_Emission;
        std::unique_ptr<VansSkinInputs> m_Skin;
        std::unique_ptr<VansClothInputs> m_Cloth;
        std::unique_ptr<VansHairInputs> m_Hair;
        bool IsSimpleColor() const;
        std::unique_ptr<VansGlassInputs> m_Glass;
        std::unique_ptr<VansSubsurfaceInputs> m_Subsurface;
        std::unique_ptr<VansGrassInputs> m_Grass;

    private:
        using PassBindingMap=std::unordered_map<std::string,const VansMaterialPassBinding*>;
        PassBindingMap m_PassShaders;
        const VansMaterialPassBinding* m_ShadowPassBinding=nullptr;
        const VansMaterialPassBinding* m_PunctualShadowPassBinding=nullptr;
        const VansMaterialPassBinding* m_GBufferPassBinding=nullptr;
        std::vector<VansRenderNode*> m_RenderNodeDependents;
        std::vector<VansGraphicsShader*> m_ShaderSubscriptions;
        void RefreshShaderSubscriptions();
        std::shared_ptr<VansMaterialContentPublication> m_ContentPublication;
        mutable std::array<std::vector<VansTexture*>,2> m_SampledTextureSources;
        mutable std::vector<std::pair<const VansTexture*,std::unique_ptr<VansTextureContentSubscription>>> m_TextureContentSubscriptions;
        void RefreshSampledTextureSubscriptions() const;
        std::uint32_t m_FieldBase = 0;
        std::uint32_t m_FieldCapacity = 0;
        std::vector<std::uint32_t> m_AdditionalBindings;
        bool m_FieldValuesDirty = true;
        friend class VansMaterialManager;
    public:
        void MarkFieldValuesDirty() { m_FieldValuesDirty = true; }
        void SetPassShader(const std::string& passName,VansGraphicsShader* shader);
        void SwapPassShaders(VansMaterial& other);
        const PassBindingMap& PassShaderBindings() const { return m_PassShaders; }
        const VansMaterialPassBinding* GetShadowPassBinding() const { return m_ShadowPassBinding; }
        const VansMaterialPassBinding* GetPunctualShadowPassBinding() const { return m_PunctualShadowPassBinding; }
        const VansMaterialPassBinding* GetGBufferPassBinding() const { return m_GBufferPassBinding; }
        void RegisterRenderNodeDependent(VansRenderNode& node);
        void UnregisterRenderNodeDependent(VansRenderNode& node);
        void NotifyRenderNodeResourcesChanged() const;
        void NotifyRenderNodeDrawStateChanged() const;
        void NotifyRenderNodeMaterialParametersChanged() const;
        std::uint64_t GetRenderResourceId() const;
        void NotifyMaterialContentChanged() const;
        void SetSampledTextureDependencies(VansMaterialTextureDomain domain,std::vector<VansTexture*> textures) const;
        void AddSampledTextureDependency(VansMaterialTextureDomain domain,VansTexture* texture) const;
        void OnShaderBindingPublished(VansGraphicsShader& shader,const VansMaterialPassBinding& binding);
        void OnShaderRetiring(VansGraphicsShader& shader);

		int m_MaterialIndex = -1;

		bool RequiresGlobalMaterialIndex() const;
		int GetGlobalMaterialIndex() const { return m_MaterialIndex; }
		void SetGlobalMaterialIndex(int index) { if(m_MaterialIndex!=index){m_MaterialIndex=index;NotifyRenderNodeDrawStateChanged();} }

		// Lookup shader for a specific pass. Returns nullptr if this material

		// does not participate in that pass.

		VansGraphicsShader* GetPassShader(const std::string& passName) const;

		bool                HasPass(const std::string& passName) const;

		VansCustomMaterialPayload m_CustomMaterialPayload;

		virtual ~VansMaterial();
		void RefreshOwnedTextureDescriptorsAtIdle();

	};

	struct VansLitInputs
    {
        explicit VansLitInputs(VansMaterial& material) : owner(material) {}
        VansMaterial& owner;

		VansTexture* m_BaseColorTexture  = nullptr;

		VansTexture* m_NormalTexture     = nullptr;

		VansTexture* m_MetalTexture      = nullptr;

		VansTexture* m_RoughnessTexture  = nullptr;

		VansTexture* m_AoTexture         = nullptr;

		VansBasePBRParam m_BasePBRParam;
		bool m_AlphaTestEnabled = false;
		bool m_EdgeRefraction = false;
		bool m_RefractionGlitch = false;
		float m_AlphaCutoff = 0.5f;
		VansTreeLeafParamsGPU m_TreeLeafParams;

	};

	struct VansEmissionInputs
    {
        explicit VansEmissionInputs(VansMaterial& material) : owner(material) {}
        VansMaterial& owner;

		VansBasePBRParam m_BasePBRParam;

        // 纯发光只读发光图。受光发光使用五个槽，最后一个留给发光遮罩，AO 恒为 1。
		VansTexture* m_BaseColorTexture = nullptr;
		VansTexture* m_NormalTexture = nullptr;
		VansTexture* m_MetalTexture = nullptr;
		VansTexture* m_RoughnessTexture = nullptr;
		VansTexture* m_EmissiveTexture = nullptr;

        // 空字符串表示该材质不使用视频纹理。
		std::string m_VideoName;
        bool lit = false;

	};

	struct VansGlassInputs
    {
        explicit VansGlassInputs(VansMaterial& material) : owner(material) {}
        VansMaterial& owner;

		VansTexture* m_BaseColorTexture = nullptr;

		VansTexture* m_NormalTexture = nullptr;

		VansTexture* m_RoughnessTexture = nullptr;

		VansTexture* m_ThicknessTexture = nullptr;

		VansTexture* m_ReflectionTexture = nullptr;

	};

	struct VansSkinInputs
    {
        explicit VansSkinInputs(VansMaterial& material) : owner(material) {}
        VansMaterial& owner;

		~VansSkinInputs();

		VansTexture* m_BaseColorTexture = nullptr;

		VansTexture* m_NormalTexture    = nullptr;
		VansTexture* m_RoughnessTexture = nullptr;
		VansTexture* m_CavityTexture    = nullptr;
		VansTexture* m_ScatterMaskTexture = nullptr;
		VansTexture* m_ThicknessTexture = nullptr;

		// 光追基础行与 Skin 专用行共用相同的材质索引。
		VansBasePBRParam m_BasePBRParam;
		VansSkinGPUParam m_SkinParams;
		std::string m_SkinProfileName = "neutral";


		bool m_UseExplicitSkinProfileLUTLayer = false;

		VkDescriptorSetLayout          m_SkinOwnedLayout  = VK_NULL_HANDLE;

		std::vector<VkDescriptorSet>   m_SkinOwnedDescSets;

		void BuildSkinTextureDescriptors();
		bool ApplySkinProfilePreset(const std::string& profileName);
		VansSkinGPUParam BuildGPUParam() const;

	};

    struct alignas(16) VansClothGPUParam
    {
        glm::vec4 sheenColorWeight{1.0f, 1.0f, 1.0f, 0.2f};
        glm::vec4 transmittanceRoughness{0.0f, 0.0f, 0.0f, 0.6f};
        glm::vec4 surface{0.25f, 0.0f, 0.0f, 0.5f}; // 表面反射、各向异性、旋转弧度、裁剪阈值
        glm::uvec4 flags{0u, 1u, 0u, 0u}; // Mask、双面、方向图存在、保留零值
    };
    static_assert(sizeof(VansClothGPUParam) == 64, "Cloth std430 payload ABI");

    struct VansClothInputs
    {
        explicit VansClothInputs(VansMaterial& material) : owner(material) {}
        VansMaterial& owner;
        ~VansClothInputs();
        Vans::VansClothMaterialParameters m_Params;
        VansTexture* m_BaseColorTexture = nullptr;
        VansTexture* m_NormalTexture = nullptr;
        VansTexture* m_RoughnessTexture = nullptr;
        VansTexture* m_AoTexture = nullptr;
        VansTexture* m_SheenMaskTexture = nullptr;
        VansTexture* m_FiberDirectionTexture = nullptr;
        VansTexture* m_OpacityTexture = nullptr;
        VkDescriptorSetLayout m_ClothOwnedLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_ClothOwnedDescSets;
        void BuildClothTextureDescriptors();
        bool RefreshClothTextureDescriptors();
        VansClothGPUParam BuildGPUParam() const;
        VansBasePBRParam BuildBasePBRParam() const;
    };

	// 发片纹理：basecolor、alpha、normal、roughness、AO、flow；参数经帧快照上传。

    struct alignas(16) VansHairParamsGPU
    {
        glm::vec4 scattering; // 纵向/方位粗糙度、毛鳞片倾角（弧度）、法线强度
        glm::vec4 coverage;   // 覆盖阈值、缩放、flow 强度、投影开关
        glm::vec4 occlusion;  // AO 强度；其余分量为 ABI 填充
    };
    static_assert(sizeof(VansHairParamsGPU) == 48, "Hair material GPU ABI");

	struct VansHairInputs
    {
        explicit VansHairInputs(VansMaterial& material) : owner(material) {}
        VansMaterial& owner;

		~VansHairInputs();

		VansTexture* m_AlbedoTexture      = nullptr;

		VansTexture* m_AlphaTexture       = nullptr;

		VansTexture* m_NormalTexture      = nullptr;

		VansTexture* m_RoughnessTexture   = nullptr;

		VansTexture* m_AOTexture          = nullptr;

		VansTexture* m_FlowTexture        = nullptr;

		Vans::VansHairMaterialParameters m_Params;
        VansHairParamsGPU BuildGPUParams() const;

		VkDescriptorSetLayout          m_HairOwnedLayout  = VK_NULL_HANDLE;

		std::vector<VkDescriptorSet>   m_HairOwnedDescSets;

		void BuildHairDescriptors(VansMaterialManager& materialManager);
        void BindFrameBuffers(const VansMaterialManager& materialManager);

	};

	// Textures: albedo, normal, thickness map

	// Parameters: subsurfacePower, subsurfaceColor

	struct VansSubsurfaceInputs
    {
        explicit VansSubsurfaceInputs(VansMaterial& material) : owner(material) {}
        VansMaterial& owner;

		VansTexture* m_BaseColorTexture  = nullptr;

		VansTexture* m_NormalTexture     = nullptr;

		VansTexture* m_ThicknessTexture  = nullptr;  // .r = normalized thickness [0,1]

		VansTexture* m_RoughnessTexture  = nullptr;  // .r = perceptual roughness

		// Burley 扩散距离上限，单位为毫米。
		float        m_ScatteringDistance   = 12.0f;

		float        m_Thickness         = 5.0f;      // thickness-map scale (mm)

		// RGB relative scattering distances.  The largest channel travels
		// m_ScatteringDistance millimetres; shorter channels are absorbed sooner.
		glm::vec3    m_SubsurfaceColor   = glm::vec3(1.0f, 0.35f, 0.2f);

		float        m_SubsurfaceAmount  = 1.0f;

		float        m_CurvatureInfluence = 0.35f;

		float        m_IOR = 1.4f;

		VansBasePBRParam m_BasePBRParam;
	};

	struct GrassParams
    {
        float aoStrength = 1.0f;           // 叶片微结构 AO；不承担草丛体遮蔽。
        float normalStrength = 1.0f;
        float transmissionStrength = 0.5f;
        float indirectDiffuseStrength = 1.0f; // 草专用环境漫反射/透射倍率，不改变直接光或镜面反射。
        float rootAoStrength = 0.0f; // 独立于贴图微结构 AO，旧材质默认关闭。
        float rootAoFalloff = 1.0f;
    };

	struct VansGrassInputs
    {
        explicit VansGrassInputs(VansMaterial& material) : owner(material) {}
        VansMaterial& owner;

		~VansGrassInputs();

		VansTexture* m_AlbedoTexture        = nullptr;

		VansTexture* m_NormalTexture        = nullptr;

		VansTexture* m_RoughnessTexture     = nullptr;

		VansTexture* m_TranslucencyTexture  = nullptr;

		VansTexture* m_AOTexture            = nullptr;

		GrassParams  m_GrassParams;

		VkDescriptorSetLayout          m_GrassOwnedLayout  = VK_NULL_HANDLE;

		std::vector<VkDescriptorSet>   m_GrassOwnedDescSets;

		void BuildGrassTextureDescriptors();
		void WriteGrassTextureDescriptors(VkDescriptorSet set) const;

	};

}

