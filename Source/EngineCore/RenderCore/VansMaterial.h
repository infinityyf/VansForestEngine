#pragma once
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
    struct VansMaterialContentPublication;
    struct VansMaterialContentEvents;
    enum class VansMaterialTextureDomain : std::size_t { Bindless=0,Owned=1 };



	class VansPBRMaterial;

	class VansTransparentMaterial;

	class VansSkinMaterial;

	class VansClothMaterial;
	struct VansClothGPUParam;
    struct VansHairParamsGPU;

	class VansHairMaterial;

	class VansSubsurfaceMaterial;

	class VansPostProcessMaterial;

	class VansDeferredMaterial;


	class VansEmissiveMaterial;

	class VansDecalMaterial;

	class VansMaterial;
	struct VansRenderMaterialFrameData;



	enum VansMaterialType

	{

		VAN_PBR = 0,

		VAN_COAT = 1,

		VAN_TRANSPARENT = 2,

		VAN_POST_PROCESS = 3,

		VAN_DEFERRED = 5,


		VAN_SKIN = 9,

		VAN_CLOTH = 10,

		VAN_HAIR = 11,

		VAN_SUBSURFACE = 12,

		VAN_GRASS    = 13,

		VAN_EMISSIVE = 14,

		VAN_DECAL    = 15,

		VAN_WATER    = 16,

		VAN_CUSTOM_SHADER = 17,

		VAN_PBR_TRANSMISSION = 18,

		// Opaque PBR surface with a texture-masked emissive region.  This is
		// distinct from VAN_EMISSIVE: non-emitting texels still receive normal
		// PBR lighting, shadows, GI and reflection-probe specular.
		VAN_PBR_EMISSIVE = 19,

	};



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

	class VansMaterialManager : public IVansTextureViewChangeSink

	{

		friend class VansMaterial;

		friend class VansRenderNode;
        friend class VansScene;




	private:
        // Scene's stable-ID reference owner publishes a unique active roster.
        // External arbitrary input continues through the checked public capture.
        VansRenderMaterialFrameData CaptureUniqueOwnerRenderMaterialFrameData(
            const std::vector<VansMaterial*>& activeMaterials);
		struct RuntimeMaterialInstance
		{
			std::unique_ptr<VansMaterial> material;
			int poolIndex = -1;
			bool customPayload = false;
		};

		std::unordered_map<std::string, RuntimeMaterialInstance> m_RuntimeMaterialInstances;
		std::vector<int> m_FreeRuntimePBRIndices;
		std::vector<int> m_FreeRuntimeCustomIndices;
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
        void RegisterGIVoxelMaterial(const VansPBRMaterial& material);
        void UnregisterGIVoxelMaterial(const VansPBRMaterial& material);
        // 只在 Main 或 Main 已暂停的场景/维护事务中取作者快照；普通 RT 帧使用发布的 frame data。
        std::shared_ptr<const VansGIVoxelMaterialInputs> GetGIVoxelMaterialInputs() const {return m_GIVoxelMaterials;}
		VansRenderMaterialFrameData CaptureRenderMaterialFrameData(
			const std::vector<VansMaterial*>& activeMaterials);
		bool UploadRenderMaterialFrameData(
			const VansRenderMaterialFrameData& frameData,
			std::uint32_t slot);
		void ResetSkinProfileLUTCache();
		bool ResolveSkinProfileLUTForMaterial(
			VansSkinMaterial& skin,
			VansSkinGPUParam& payload,
			VansVKCommandBuffer* immediateCommandBuffer = nullptr);
		bool RecordPendingSkinProfileLUTUploads(VansVKCommandBuffer& commandBuffer);

		bool ApplyMaterialParameter(

			VansMaterial& material,

			const std::string& parameterPath,

			const VansMaterialParameterValue& value);

		void InitializeRuntimeMaterialPools(
			std::size_t pbrInstanceCount,
			std::size_t customInstanceCount,
			VansTexture* fallbackTexture);
		VansMaterial* AcquireRuntimeMaterialInstance(
			const std::string& instanceKey,
			const VansMaterial& source);
		bool ReleaseRuntimeMaterialInstance(const std::string& instanceKey);
		void ClearRuntimeMaterialInstances();
		std::size_t RuntimeMaterialInstanceCount() const { return m_RuntimeMaterialInstances.size(); }
		bool AcquirePbrMaterialSlot(VansPBRMaterial& material);
		void ReleasePbrMaterialSlot(VansPBRMaterial& material);

		bool ReplaceGlobalBindlessTexture(std::size_t textureIndex, VansTexture* texture);
		bool HasGlobalBindlessSlot(std::size_t index) const;
		std::optional<std::size_t> GetPreparedClothTextureBase(const VansClothMaterial& cloth) const;
		int FindCustomTextureBindingIndex(const VansMaterial& material, int slot) const;
		bool UsesBindlessTexture(const VansTexture& texture) const;
		bool ReplacePbrTextureBindings(const VansPBRMaterial& material,
			const std::array<VansTexture*, 5>& before, const std::array<VansTexture*, 5>& after);
		void OnTextureViewChanged(VansTexture& texture, bool contentChanged) override;
		void InitializeGlobalTextureBindings(std::vector<VansTexture*> textures);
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
		using MaterialTables = std::array<std::shared_ptr<const std::vector<std::uint8_t>>, 6>;
		MaterialTables m_PublishedTables;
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



	// ============================================================


	// No texture or parameter data lives here.

	// ============================================================

	class VansMaterial : public VansAsset

	{

		friend class VansScene;



	public:
		VansMaterial();
        VansMaterial(const VansMaterial& other);
        VansMaterial& operator=(const VansMaterial&)=delete;

		VansMaterialType    m_MaterialType;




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
        friend class VansMaterialManager;
    public:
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

		std::unordered_map<std::string, std::string> m_PassShaderOverrides;

		// Custom materials are scheduled from the graphics shader state instead of
		// the serialized render-node type. Depth-writing shaders join the forward
		// opaque queue; non-depth-writing shaders join the transparent queue.
		bool m_CustomShaderDepthWrite = true;

		int m_MaterialIndex = -1;

		bool RequiresGlobalMaterialIndex() const;
		int GetGlobalMaterialIndex() const { return m_MaterialIndex; }
		void SetGlobalMaterialIndex(int index) { if(m_MaterialIndex!=index){m_MaterialIndex=index;NotifyRenderNodeDrawStateChanged();} }



		// Lookup shader for a specific pass. Returns nullptr if this material

		// does not participate in that pass.

		VansGraphicsShader* GetPassShader(const std::string& passName) const;

		bool                HasPass(const std::string& passName) const;



		VansCustomMaterialPayload m_CustomMaterialPayload;

		std::unordered_map<std::string, int> m_CustomParameterSlots;

		std::unordered_map<std::string, int> m_CustomTextureSlots;

		std::unordered_map<std::string, VansTexture*> m_CustomTextures;



		virtual ~VansMaterial();
		void RefreshOwnedTextureDescriptorsAtIdle();

	};



	// ============================================================

	// VansPBRMaterial - opaque PBR surface (type 0)

	// ============================================================

	class VansPBRMaterial : public VansMaterial

	{

	public:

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



	// ============================================================









	// ============================================================

	class VansEmissiveMaterial : public VansMaterial

	{

	public:



		VansBasePBRParam m_BasePBRParam;







		// VAN_EMISSIVE uses only m_EmissiveTexture.  VAN_PBR_EMISSIVE uses the
		// complete five-slot payload below (AO is implicitly one because the
		// fifth bindless slot is occupied by the emission mask).
		VansTexture* m_BaseColorTexture = nullptr;
		VansTexture* m_NormalTexture = nullptr;
		VansTexture* m_MetalTexture = nullptr;
		VansTexture* m_RoughnessTexture = nullptr;
		VansTexture* m_EmissiveTexture = nullptr;





        // 空字符串表示该材质不使用视频纹理。




		std::string m_VideoName;

	};



	// ============================================================

	// VansDecalMaterial ??? VansMaterial (type 15)









	// ============================================================

    // 通用材质 payload：values[0]=albedo/opacity，values[1]=roughness/三种属性权重，
    // values[2].x=sortPriority；textureIndices=颜色/法线/粗糙度/三通道覆盖遮罩。
    // 样条贴花还使用 values[3].yzw 设置两侧、首尾渐隐与 Noise 强度，
    // values[4].x 设置 Noise 世界频率；可选第 5 纹理槽写入 values[5].x。
    class VansDecalMaterial : public VansMaterial
    {
    public:
        VansDecalMaterial()
        {
            m_MaterialType = VAN_DECAL;
            m_CustomMaterialPayload.values[0] = glm::vec4(1.0f);
            m_CustomMaterialPayload.values[1] = glm::vec4(0.5f, 1.0f, 1.0f, 1.0f);
        }
    };

	class VansTransparentMaterial : public VansMaterial

	{

	public:

		~VansTransparentMaterial() override;



		// Flat ordered texture list; binding index == position in vector

		std::vector<VansTexture*>                          m_TransparentTextures;

		// (slot label, asset name) - for debugging / tooling

		std::vector<std::pair<std::string, std::string>>   m_TransparentTextureMap;



		// Owned descriptor set layout / set for this transparent material

		VkDescriptorSetLayout          m_TransparentOwnedLayout  = VK_NULL_HANDLE;

		std::vector<VkDescriptorSet>   m_TransparentOwnedDescSets;



		void BuildTransparentTextureDescriptors();

		void CreateTransparentDescriptorLayout(const std::vector<VkDescriptorSetLayoutBinding>& bindings = {});

	};



	class VansTransmissionMaterial : public VansMaterial

	{

	public:

		VansTexture* m_BaseColorTexture = nullptr;

		VansTexture* m_NormalTexture = nullptr;

		VansTexture* m_RoughnessTexture = nullptr;

		VansTexture* m_ThicknessTexture = nullptr;

		VansTexture* m_ReflectionTexture = nullptr;

	};



	// ============================================================

	// VansSkinMaterial - dedicated Skin shading (type 9)

	// ============================================================

	class VansSkinMaterial : public VansMaterial

	{

	public:

		~VansSkinMaterial() override;



		VansTexture* m_BaseColorTexture = nullptr;

		VansTexture* m_NormalTexture    = nullptr;
		VansTexture* m_RoughnessTexture = nullptr;
		VansTexture* m_CavityTexture    = nullptr;
		VansTexture* m_ScatterMaskTexture = nullptr;
		VansTexture* m_ThicknessTexture = nullptr;

		// Legacy fields are still filled for compatibility with existing assets.
		// BuildGPUParam translates them into the typed Skin payload consumed by shaders.
		VansBasePBRParam m_BasePBRParam;
		VansSkinGPUParam m_SkinParams;
		std::string m_SkinProfileName = "neutral";
		std::string m_SkinProfileAssetGuid;
		std::vector<std::string> m_SkinProfileInheritedFields;
		bool m_UseExplicitSkinProfileLUTLayer = false;



		VkDescriptorSetLayout          m_SkinOwnedLayout  = VK_NULL_HANDLE;

		std::vector<VkDescriptorSet>   m_SkinOwnedDescSets;



		void BuildSkinTextureDescriptors();
		bool ApplySkinProfilePreset(const std::string& profileName);
		VansSkinGPUParam BuildGPUParam() const;

	};

	// ============================================================


	// ============================================================

    struct alignas(16) VansClothGPUParam
    {
        glm::vec4 sheenColorWeight{1.0f, 1.0f, 1.0f, 0.2f};
        glm::vec4 transmittanceRoughness{0.0f, 0.0f, 0.0f, 0.6f};
        glm::vec4 surface{0.25f, 0.0f, 0.0f, 0.5f}; // 表面反射、各向异性、旋转弧度、裁剪阈值
        glm::uvec4 flags{0u, 1u, 0u, 0u}; // Mask、双面、方向图存在、保留零值
    };
    static_assert(sizeof(VansClothGPUParam) == 64, "Cloth std430 payload ABI");

    class VansClothMaterial : public VansMaterial
    {
    public:
        ~VansClothMaterial() override;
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

	// ============================================================


	// 发片纹理：basecolor、alpha、normal、roughness、AO、flow；参数经帧快照上传。

	// ============================================================

    struct alignas(16) VansHairParamsGPU
    {
        glm::vec4 scattering; // 纵向/方位粗糙度、毛鳞片倾角（弧度）、法线强度
        glm::vec4 coverage;   // 覆盖阈值、缩放、flow 强度、投影开关
        glm::vec4 occlusion;  // AO 强度；其余分量为 ABI 填充
    };
    static_assert(sizeof(VansHairParamsGPU) == 48, "Hair material GPU ABI");

	class VansHairMaterial : public VansMaterial

	{

	public:

		~VansHairMaterial() override;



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

	// ============================================================


	// Textures: albedo, normal, thickness map

	// Parameters: subsurfacePower, subsurfaceColor

	// ============================================================

	class VansSubsurfaceMaterial : public VansMaterial

	{

	public:

		~VansSubsurfaceMaterial() override;



		VansTexture* m_BaseColorTexture  = nullptr;

		VansTexture* m_NormalTexture     = nullptr;

		VansTexture* m_ThicknessTexture  = nullptr;  // .r = normalized thickness [0,1]

		VansTexture* m_RoughnessTexture  = nullptr;  // .r = perceptual roughness



		// Legacy asset key: "subsurfacePower".  The value is now the maximum
		// Burley diffusion distance in millimetres; keeping the member/key avoids
		// invalidating existing material assets.
		float        m_SubsurfacePower   = 12.0f;

		float        m_Thickness         = 5.0f;      // thickness-map scale (mm)

		// RGB relative scattering distances.  The largest channel travels
		// m_SubsurfacePower millimetres; shorter channels are absorbed sooner.
		glm::vec3    m_SubsurfaceColor   = glm::vec3(1.0f, 0.35f, 0.2f);

		float        m_SubsurfaceAmount  = 1.0f;

		float        m_CurvatureInfluence = 0.35f;

		float        m_IOR = 1.4f;



		VansBasePBRParam m_BasePBRParam;



		VkDescriptorSetLayout          m_SubsurfaceOwnedLayout  = VK_NULL_HANDLE;

		std::vector<VkDescriptorSet>   m_SubsurfaceOwnedDescSets;



		void BuildSubsurfaceTextureDescriptors();

	};



	// ============================================================


	// ============================================================

	class VansPostProcessMaterial : public VansMaterial {};

	class VansDeferredMaterial    : public VansMaterial {};




	// ============================================================


	// Textures: albedo, normal, roughness, translucency, AO

	// Grass 材质参数通过绘制常量上传。

	// Masked GBuffer 与可选的级联阴影共享几何。

	// ============================================================

	struct GrassParams
    {
        float aoStrength = 1.0f;           // 叶片微结构 AO；不承担草丛体遮蔽。
        float normalStrength = 1.0f;
        float transmissionStrength = 0.5f;
        float indirectDiffuseStrength = 1.0f; // 草专用环境漫反射/透射倍率，不改变直接光或镜面反射。
        float rootAoStrength = 0.0f; // 独立于贴图微结构 AO，旧材质默认关闭。
        float rootAoFalloff = 1.0f;
    };



	class VansGrassMaterial : public VansMaterial

	{

	public:

		~VansGrassMaterial() override;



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

