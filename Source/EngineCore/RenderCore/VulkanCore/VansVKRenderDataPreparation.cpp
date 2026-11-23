#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
#include "../../../../EngineAssets/Shaders/Common/SSRResolution.h"
#include "../../../../EngineAssets/Shaders/TileLight/TileLightBuildShared.h"
#include "VansVKDescriptorManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansRenderPass.h"
#include "VansMesh.h"
#include "VansShader.h"
#include "../VansScene.h"
#include "../VansCamera.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../VansRenderBootstrapSettings.h"
#include "../../Util/VansLog.h"
#include "../LTC/LTCData.h"
#include "../BRDFData/VansClothLightingLUT.h"
#include "../VegetationCore/GrassEnergyLUT.h"
#include "../VansPostProcessProfile.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <vector>
#include <cstdint>
#include <unordered_set>
#include <stdexcept>

namespace VansGraphics
{
	void VansVKDevice::PreparePBRMaterialData()
	{
		const auto& allmaterials = m_Scene->GetMaterialAssets();
		auto materialManager = m_Scene->GetMaterialManager();
		int materialCount = static_cast<int>(allmaterials.size());
		int pbrMaterialIndex = 0;
		struct PendingCustomTexture
		{
			int payloadIndex = -1;
			int textureSlot = -1;
			VansTexture* texture = nullptr;
		};
		std::vector<PendingCustomTexture> pendingCustomTextures;
		std::vector<VansTexture*> textureBindings;
		std::vector<std::pair<int, VansSkinMaterial*>> skinMaterialPayloads;
		const VansClothGPUParam defaultClothPayload{};
		const VansTreeLeafParamsGPU defaultTreeLeafPayload{};
		const VansSkinGPUParam defaultSkinPayload{};
		std::unordered_set<VansTexture*> sceneTextures;
		sceneTextures.reserve(m_Scene->GetTextureAssets().size());
		for (auto* textureAsset : m_Scene->GetTextureAssets())
		{
			if (auto* texture = static_cast<VansTexture*>(textureAsset))
				sceneTextures.insert(texture);
		}
		auto isSceneTexture = [&](VansTexture* texture)
		{
			return texture && sceneTextures.find(texture) != sceneTextures.end();
		};
		auto isUsableTexture = [](VansTexture* texture)
		{
			return texture &&
				texture->GetImage().GetSampler() != VK_NULL_HANDLE &&
				texture->GetImage().GetImageView() != VK_NULL_HANDLE;
		};
		auto findFallbackTexture = [&](const char* fallbackName)
		{
			if (fallbackName && fallbackName[0] != '\0')
			{
				if (auto* fallback = static_cast<VansTexture*>(m_Scene->GetTextureAsset(fallbackName));
					isSceneTexture(fallback) && isUsableTexture(fallback))
				{
					return fallback;
				}
			}
			for (VansTexture* texture : sceneTextures)
			{
				if (isUsableTexture(texture))
					return texture;
			}
			return static_cast<VansTexture*>(nullptr);
		};
		auto appendTextureSlot = [&](VansMaterial* material, const char* slotName, VansTexture* texture, const char* fallbackName)
		{
			VansTexture* resolvedTexture = texture;
			if (!isSceneTexture(resolvedTexture) || !isUsableTexture(resolvedTexture))
			{
				resolvedTexture = findFallbackTexture(fallbackName);
				VANS_LOG_WARN("[PreparePBRMaterialData] Material '"
					<< (material ? material->m_AssetName : std::string("<null>"))
					<< "' slot '" << (slotName ? slotName : "<unnamed>")
					<< "' had no current GPU texture; using fallback '"
					<< (fallbackName ? fallbackName : "<none>") << "'.");
			}

			if (!resolvedTexture)
			{
				VANS_LOG_ERROR("[PreparePBRMaterialData] Material '"
					<< (material ? material->m_AssetName : std::string("<null>"))
					<< "' slot '" << (slotName ? slotName : "<unnamed>")
					<< "' could not resolve any bindless texture.");
				textureBindings.push_back(nullptr);
				return;
			}

			textureBindings.push_back(resolvedTexture);
		};
		auto appendCustomMaterialData = [&](VansMaterial* material)
		{
			const int payloadIndex = static_cast<int>(materialManager->m_GlobalCustomMaterialParamData.size());
			if (material->m_MaterialType == VansMaterialType::VAN_CUSTOM_SHADER ||
				material->m_MaterialType == VansMaterialType::VAN_PBR_TRANSMISSION ||
                material->m_MaterialType == VansMaterialType::VAN_DECAL)
				material->m_MaterialIndex = payloadIndex;
			VansCustomMaterialPayload payload = material->m_CustomMaterialPayload;
			payload.textureIndices = glm::ivec4(-1);
			for (const auto& [slotName, slotIndex] : material->m_CustomTextureSlots)
			{
				if (slotIndex < 0 || slotIndex >= VANS_CUSTOM_MATERIAL_TEXTURE_COUNT)
					continue;
				auto textureIt = material->m_CustomTextures.find(slotName);
				if (textureIt == material->m_CustomTextures.end() || !textureIt->second)
					continue;
				pendingCustomTextures.push_back({ payloadIndex, slotIndex, textureIt->second });
			}
			materialManager->m_GlobalCustomMaterialParamData.push_back(payload);
		};
		for (int materialIndex = 0; materialIndex < materialCount; ++materialIndex)
		{
			auto material = static_cast<VansMaterial*>(allmaterials[materialIndex]);
            if (material->m_MaterialType == VansMaterialType::VAN_HAIR)
            {
                material->m_MaterialIndex = static_cast<int>(materialManager->m_GlobalHairParamData.size());
                materialManager->m_GlobalHairParamData.push_back(static_cast<VansHairMaterial*>(material)->BuildGPUParams());
            }
            else if (material->m_MaterialType == VansMaterialType::VAN_PBR)
			{
				VansPBRMaterial* pbr = static_cast<VansPBRMaterial*>(material);
				int index = pbrMaterialIndex++;
				pbr->m_MaterialIndex = index;
				materialManager->m_GlobalPBRParamData.push_back(pbr->m_BasePBRParam);
				materialManager->m_GlobalClothParamData.push_back(defaultClothPayload);
				materialManager->m_GlobalTreeLeafParamData.push_back(pbr->m_TreeLeafParams);
				materialManager->m_GlobalSkinParamData.push_back(defaultSkinPayload);
				appendTextureSlot(material, "baseColor", pbr->m_BaseColorTexture, "defaultAlbedo");
				appendTextureSlot(material, "normal", pbr->m_NormalTexture, "defaultNormal");
				appendTextureSlot(material, "metal", pbr->m_MetalTexture, "defaultMetal");
				appendTextureSlot(material, "roughness", pbr->m_RoughnessTexture, "defaultRoughness");
				appendTextureSlot(material, "ao", pbr->m_AoTexture, "defaultAo");
			}
			else if (material->m_MaterialType == VansMaterialType::VAN_EMISSIVE)
			{
				VansEmissiveMaterial* emissive = static_cast<VansEmissiveMaterial*>(material);
				emissive->m_MaterialIndex = pbrMaterialIndex++;
				materialManager->m_GlobalPBRParamData.push_back(emissive->m_BasePBRParam);
				materialManager->m_GlobalClothParamData.push_back(defaultClothPayload);
				materialManager->m_GlobalTreeLeafParamData.push_back(defaultTreeLeafPayload);
				materialManager->m_GlobalSkinParamData.push_back(defaultSkinPayload);

				// Slots 1-4: not used by Emissive.frag but must be present to keep the 5-slot stride intact
				appendTextureSlot(material, "emissive", emissive->m_EmissiveTexture, "defaultAlbedo");
				appendTextureSlot(material, "emissive", emissive->m_EmissiveTexture, "defaultAlbedo");
				appendTextureSlot(material, "emissive", emissive->m_EmissiveTexture, "defaultAlbedo");
				appendTextureSlot(material, "emissive", emissive->m_EmissiveTexture, "defaultAlbedo");
				appendTextureSlot(material, "emissive", emissive->m_EmissiveTexture, "defaultAlbedo");
			}
			else if (material->m_MaterialType == VansMaterialType::VAN_PBR_EMISSIVE)
			{
				VansEmissiveMaterial* emissive = static_cast<VansEmissiveMaterial*>(material);
				emissive->m_MaterialIndex = pbrMaterialIndex++;
				materialManager->m_GlobalPBRParamData.push_back(emissive->m_BasePBRParam);
				materialManager->m_GlobalClothParamData.push_back(defaultClothPayload);
				materialManager->m_GlobalTreeLeafParamData.push_back(defaultTreeLeafPayload);
				materialManager->m_GlobalSkinParamData.push_back(defaultSkinPayload);
				appendTextureSlot(material, "baseColor", emissive->m_BaseColorTexture, "defaultAlbedo");
				appendTextureSlot(material, "normal", emissive->m_NormalTexture, "defaultNormal");
				appendTextureSlot(material, "metal", emissive->m_MetalTexture, "defaultMetal");
				appendTextureSlot(material, "roughness", emissive->m_RoughnessTexture, "defaultRoughness");
				appendTextureSlot(material, "emissive", emissive->m_EmissiveTexture, "defaultAlbedo");
			}
            else if (material->m_MaterialType == VansMaterialType::VAN_DECAL)
            {
                appendCustomMaterialData(material);
            }
			else if (material->m_MaterialType == VansMaterialType::VAN_SUBSURFACE)
			{
				VansSubsurfaceMaterial* sss = static_cast<VansSubsurfaceMaterial*>(material);
				sss->m_MaterialIndex = pbrMaterialIndex++;
				sss->m_BasePBRParam.m_albedo = sss->m_SubsurfaceColor;
				sss->m_BasePBRParam.m_roughness = sss->m_SubsurfacePower;
				sss->m_BasePBRParam.m_metallic = sss->m_Thickness;
				sss->m_BasePBRParam.m_ao = sss->m_SubsurfaceAmount;
				sss->m_BasePBRParam.padding = sss->m_IOR;

				materialManager->m_GlobalPBRParamData.push_back(sss->m_BasePBRParam);
				materialManager->m_GlobalClothParamData.push_back(defaultClothPayload);
				materialManager->m_GlobalTreeLeafParamData.push_back(defaultTreeLeafPayload);
				materialManager->m_GlobalSkinParamData.push_back(defaultSkinPayload);
				appendTextureSlot(material, "baseColor", sss->m_BaseColorTexture, "defaultAlbedo");
				appendTextureSlot(material, "normal", sss->m_NormalTexture, "defaultNormal");
				appendTextureSlot(material, "thickness", sss->m_ThicknessTexture, "defaultAo");
				appendTextureSlot(material, "roughness", sss->m_RoughnessTexture, "defaultRoughness");
				appendTextureSlot(material, "baseColor", sss->m_BaseColorTexture, "defaultAlbedo");
			}
			else if (material->m_MaterialType == VansMaterialType::VAN_CLOTH)
			{
				VansClothMaterial* cloth = static_cast<VansClothMaterial*>(material);
				// Binary16 represents every integer through 2048 exactly. Reject only
				// Cloth indices outside that continuous range, before publishing them.
				if (pbrMaterialIndex > 2048)
					throw std::runtime_error("Cloth material '" + cloth->m_AssetName +
						"' exceeds the exact GBuffer R16F material index range [0, 2048]");
				cloth->m_MaterialIndex = pbrMaterialIndex++;
				materialManager->m_GlobalPBRParamData.push_back(cloth->BuildBasePBRParam());
				materialManager->m_GlobalClothParamData.push_back(cloth->BuildGPUParam());
				materialManager->m_GlobalTreeLeafParamData.push_back(defaultTreeLeafPayload);
				materialManager->m_GlobalSkinParamData.push_back(defaultSkinPayload);
				appendTextureSlot(material, "baseColor", cloth->m_BaseColorTexture, "defaultAlbedo");
				appendTextureSlot(material, "normal", cloth->m_NormalTexture, "defaultNormal");
				appendTextureSlot(material, "baseColor", cloth->m_BaseColorTexture, "defaultAlbedo");
				appendTextureSlot(material, "roughness", cloth->m_RoughnessTexture, "defaultRoughness");
				appendTextureSlot(material, "ao", cloth->m_AoTexture, "defaultAo");
			}
			else if (material->m_MaterialType == VansMaterialType::VAN_SKIN)
			{
				VansSkinMaterial* skin = static_cast<VansSkinMaterial*>(material);
				skin->m_MaterialIndex = pbrMaterialIndex++;
				materialManager->m_GlobalPBRParamData.push_back(skin->m_BasePBRParam);
				materialManager->m_GlobalClothParamData.push_back(defaultClothPayload);
				materialManager->m_GlobalTreeLeafParamData.push_back(defaultTreeLeafPayload);
				materialManager->m_GlobalSkinParamData.push_back(skin->BuildGPUParam());
				skinMaterialPayloads.push_back({ skin->m_MaterialIndex, skin });

				// Skin samples its dedicated Set 4 textures, but still reserves the
				// standard 5 bindless slots so later materialIndex * 5 lookups stay aligned.
				appendTextureSlot(material, "baseColor", skin->m_BaseColorTexture, "defaultAlbedo");
				appendTextureSlot(material, "normal", skin->m_NormalTexture, "defaultNormal");
				appendTextureSlot(material, "cavity", skin->m_CavityTexture, "defaultSkinCavity");
				appendTextureSlot(material, "roughness", skin->m_RoughnessTexture, "defaultRoughness");
				appendTextureSlot(material, "scatterMask", skin->m_ScatterMaskTexture, "defaultSkinMask");
			}
			else if (material->m_MaterialType == VansMaterialType::VAN_CUSTOM_SHADER)
			{
				appendCustomMaterialData(material);
			}
			else if (material->m_MaterialType == VansMaterialType::VAN_PBR_TRANSMISSION)
			{
				appendCustomMaterialData(material);
			}
		}

		const std::size_t runtimeInstanceCapacity = m_Scene->CollectSSBOManagedRenderNodes().size();
		const std::size_t occupiedTextureDescriptors =
			textureBindings.size() + pendingCustomTextures.size();
		const std::size_t availableTextureDescriptors = occupiedTextureDescriptors < MAX_BINDLESS_TEXTURES
			? MAX_BINDLESS_TEXTURES - occupiedTextureDescriptors : 0;
		VansTexture* runtimeFallback = findFallbackTexture("defaultAlbedo");
		const std::size_t runtimePBRCapacity = runtimeFallback
			? std::min(runtimeInstanceCapacity, availableTextureDescriptors / 5u) : 0u;
		materialManager->InitializeRuntimeMaterialPools(
			runtimePBRCapacity,
			runtimeInstanceCapacity,
			runtimeFallback);
		textureBindings.resize(textureBindings.size() + runtimePBRCapacity * 5, runtimeFallback);

		for (const PendingCustomTexture& pendingTexture : pendingCustomTextures)
		{
			if (!pendingTexture.texture ||
				pendingTexture.payloadIndex < 0 ||
				pendingTexture.payloadIndex >= static_cast<int>(materialManager->m_GlobalCustomMaterialParamData.size()) ||
				pendingTexture.textureSlot < 0 ||
				pendingTexture.textureSlot >= VANS_CUSTOM_MATERIAL_TEXTURE_COUNT)
			{
				continue;
			}

			const int globalTextureIndex = static_cast<int>(textureBindings.size());
			auto& payload = materialManager->m_GlobalCustomMaterialParamData[pendingTexture.payloadIndex];
			if (pendingTexture.textureSlot < 4)
				payload.textureIndices[pendingTexture.textureSlot] = globalTextureIndex;
			else
				payload.values[5][pendingTexture.textureSlot - 4] = static_cast<float>(globalTextureIndex);
			appendTextureSlot(nullptr, "custom", pendingTexture.texture, "defaultAlbedo");
		}
		if (!IsBindlessTextureCountSupported(textureBindings.size()))
		{
			VANS_LOG_ERROR("[PreparePBRMaterialData] Bindless texture heap overflow: requested="
				<< textureBindings.size() << ", capacity="
				<< MAX_BINDLESS_TEXTURES << ". Excess descriptors will not be submitted.");
			textureBindings.resize(MAX_BINDLESS_TEXTURES);
		}

        for (auto* rawMaterial : allmaterials)
        {
            auto* material = static_cast<VansMaterial*>(rawMaterial);
            if (material->m_MaterialType == VAN_DECAL)
            {
                material->m_CustomMaterialPayload.textureIndices =
                    materialManager->m_GlobalCustomMaterialParamData[material->m_MaterialIndex].textureIndices;
            }
        }
		if (materialManager->m_GlobalClothParamData.size() != materialManager->m_GlobalPBRParamData.size())
		{
			VANS_LOG_ERROR("[PreparePBRMaterialData] GlobalClothData index alignment is broken: clothPayloads="
				<< materialManager->m_GlobalClothParamData.size() << ", pbrPayloads="
				<< materialManager->m_GlobalPBRParamData.size());
		}
		if (materialManager->m_GlobalTreeLeafParamData.size() != materialManager->m_GlobalPBRParamData.size())
		{
			VANS_LOG_ERROR("[PreparePBRMaterialData] GlobalTreeLeafData index alignment is broken: leafPayloads="
				<< materialManager->m_GlobalTreeLeafParamData.size() << ", pbrPayloads="
				<< materialManager->m_GlobalPBRParamData.size());
		}
		if (materialManager->m_GlobalSkinParamData.size() != materialManager->m_GlobalPBRParamData.size())
		{
			VANS_LOG_ERROR("[PreparePBRMaterialData] GlobalSkinData index alignment is broken: skinPayloads="
				<< materialManager->m_GlobalSkinParamData.size() << ", pbrPayloads="
				<< materialManager->m_GlobalPBRParamData.size());
		}
		materialManager->ResetSkinProfileLUTCache();
		if (materialManager->m_SkinProfileLUTArray)
		{
			for (const auto& [payloadIndex, skin] : skinMaterialPayloads)
			{
				if (payloadIndex < 0 ||
					payloadIndex >= static_cast<int>(materialManager->m_GlobalSkinParamData.size()) ||
					skin == nullptr)
				{
					continue;
				}

				VansSkinGPUParam& payload = materialManager->m_GlobalSkinParamData[payloadIndex];
				materialManager->ResolveSkinProfileLUTForMaterial(*skin, payload, &m_MaintenanceGraphicsCommandBuffer);
			}
		}
		VANS_LOG("[PreparePBRMaterialData] assets=" << materialCount
			<< ", pbrPayloads=" << materialManager->m_GlobalPBRParamData.size()
			<< ", skinPayloads=" << materialManager->m_GlobalSkinParamData.size()
			<< ", bindlessTextures=" << textureBindings.size()
			<< ", customPayloads=" << materialManager->m_GlobalCustomMaterialParamData.size());

		const VkDeviceSize materialDataSize = sizeof(VansBasePBRParam) * materialManager->m_GlobalPBRParamData.size();
		const VkDeviceSize clothMaterialDataSize =
			sizeof(VansClothGPUParam) * materialManager->m_GlobalClothParamData.size();
		const VkDeviceSize treeLeafMaterialDataSize =
			sizeof(VansTreeLeafParamsGPU) * materialManager->m_GlobalTreeLeafParamData.size();
		const VkDeviceSize skinMaterialDataSize =
			sizeof(VansSkinGPUParam) * materialManager->m_GlobalSkinParamData.size();
		const VkDeviceSize customMaterialDataSize =
			sizeof(VansCustomMaterialPayload) * materialManager->m_GlobalCustomMaterialParamData.size();
		const VkDeviceSize hairDataSize =
			sizeof(VansHairParamsGPU) * materialManager->m_GlobalHairParamData.size();
		const auto createAndSeed = [this](VansVKBuffer& buffer, VkDeviceSize size,
			VkBufferUsageFlags usage, const void* source, VkDeviceSize sourceSize)
		{
			if (!buffer.CreatVulkanBuffer(m_VansVKLogicDevice, size,
				VK_FORMAT_R32_SFLOAT, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
				return false;
			if (sourceSize > 0 && !buffer.SetBufferData(source, 0, sourceSize))
				return false;
			return buffer.PersistentMap();
		};
		const VkBufferUsageFlags materialUsage = VK_BUFFER_USAGE_TRANSFER_DST_BIT |
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT;
		const VkBufferUsageFlags extensionUsage = VK_BUFFER_USAGE_TRANSFER_DST_BIT |
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		for (auto& buffers : materialManager->m_FrameMaterialBuffers)
		{
			if (createAndSeed(buffers.pbr,
				std::max<VkDeviceSize>(materialDataSize, sizeof(VansBasePBRParam)),
				materialUsage, materialManager->m_GlobalPBRParamData.data(), materialDataSize) &&
				createAndSeed(buffers.cloth,
					std::max<VkDeviceSize>(clothMaterialDataSize, sizeof(VansClothGPUParam)),
					extensionUsage, materialManager->m_GlobalClothParamData.data(), clothMaterialDataSize) &&
				createAndSeed(buffers.hair,
					std::max<VkDeviceSize>(hairDataSize, sizeof(VansHairParamsGPU)),
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
					materialManager->m_GlobalHairParamData.data(), hairDataSize) &&
				createAndSeed(buffers.treeLeaf,
					std::max<VkDeviceSize>(treeLeafMaterialDataSize, sizeof(VansTreeLeafParamsGPU)),
					extensionUsage, materialManager->m_GlobalTreeLeafParamData.data(), treeLeafMaterialDataSize) &&
				createAndSeed(buffers.skin,
					std::max<VkDeviceSize>(skinMaterialDataSize, sizeof(VansSkinGPUParam)),
					extensionUsage, materialManager->m_GlobalSkinParamData.data(), skinMaterialDataSize) &&
				createAndSeed(buffers.custom,
					std::max<VkDeviceSize>(customMaterialDataSize, sizeof(VansCustomMaterialPayload)),
					materialUsage, materialManager->m_GlobalCustomMaterialParamData.data(), customMaterialDataSize))
				continue;
			for (auto& allocated : materialManager->m_FrameMaterialBuffers)
			{
				for (VansVKBuffer* buffer : { &allocated.pbr, &allocated.cloth, &allocated.hair,
					&allocated.treeLeaf, &allocated.skin, &allocated.custom })
					if (buffer->GetNativeBuffer() != VK_NULL_HANDLE)
						buffer->DestroyVulkanBuffer(m_VansVKLogicDevice);
			}
			throw std::runtime_error("Failed to create per-slot material frame buffers");
		}

		for (auto*& texture : textureBindings)
		{
			if (!isUsableTexture(texture))
				texture = findFallbackTexture("defaultAlbedo");
			if (!isUsableTexture(texture))
				throw std::runtime_error("Bindless material texture has no usable fallback");
		}
		materialManager->InitializeGlobalTextureBindings(std::move(textureBindings));
	}

	void VansVKDevice::PrepareInstanceTransformData()
	{
		std::vector<VansRenderNode*> allRenderNodes =
			m_Scene->CollectSSBOManagedRenderNodes();

		VkPhysicalDeviceProperties properties{};
		vkGetPhysicalDeviceProperties(m_VansVKPhysicalDevice, &properties);
		const VkDeviceSize limitBytes = (std::min)(
			static_cast<VkDeviceSize>(properties.limits.maxStorageBufferRange),
			static_cast<VkDeviceSize>(properties.limits.maxTexelBufferElements) * sizeof(float));
		const auto deviceSlotLimit = static_cast<uint32_t>(limitBytes / sizeof(ModelDataStruct));
		const auto requiredSlots = (std::max)(allRenderNodes.size(),
			static_cast<size_t>(TransformSlotAllocator::DEFAULT_CAPACITY));
		if (requiredSlots > deviceSlotLimit)
			throw std::runtime_error("Scene transform capacity exceeds the Vulkan device limit: required=" +
				std::to_string(requiredSlots) + ", limit=" + std::to_string(deviceSlotLimit));

		constexpr uint32_t slotBlockSize = 1024;
		const auto roundedSlots = (static_cast<uint32_t>(requiredSlots) + slotBlockSize - 1) / slotBlockSize * slotBlockSize;
		const auto maxCapacity = (std::min)(roundedSlots, deviceSlotLimit);
		const VkDeviceSize bufferSize = static_cast<VkDeviceSize>(maxCapacity) * sizeof(ModelDataStruct);

		if (!m_Scene->CreateInstanceTransformBuffer(
			m_VansVKLogicDevice,
			bufferSize,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
			throw std::runtime_error("Failed to create per-slot instance-transform buffers");

		for (auto* node : allRenderNodes)
		{
			uint32_t slot = m_Scene->AllocateTransformSlot();
			if (slot == TransformSlotAllocator::INVALID_SLOT)
				throw std::runtime_error("Initial scene transform slot allocation failed");

			node->BeforeDrawCall();
			node->m_TransfromIndex = static_cast<int>(slot);

			if (!m_Scene->SetInstanceTransformData(node->m_ModelData, slot))
				throw std::runtime_error("Failed to initialize per-slot instance-transform data");
		}

		// ── Step 2.5: m_InstanceTransformData CPU 镜像不再写入 ────────────────

		// ── Step 3: 持久映射 ─────────────────────────────────────────────────
		if (!m_Scene->PersistentlyMapInstanceTransformBuffer())
			throw std::runtime_error("Failed to map per-slot instance-transform buffers");

		VkDescriptorSetLayoutBinding instanceTransformBufferBinding =
		{
			PassBinding::BUFFER_0,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			1,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			nullptr
		};
		m_Scene->CreateGlobalTransformDescriptorSet(instanceTransformBufferBinding);
		VANS_LOG("[TransformSlots] loaded=" << allRenderNodes.size()
			<< " capacity=" << maxCapacity << " bytesPerFrame=" << bufferSize);
	}

	void VansVKDevice::PrepareSkyRenderData()
	{
		const std::string& projectRoot =
			Vans::VansProjectManager::Get().GetPathResolver().GetEngineRoot();
		VansMaterialManager* manager = m_Scene->GetMaterialManager();

		auto loadEngineTexture = [&](VansTexture* texture,
			const std::string& path,
			bool isSRGB,
			bool useCompress,
			bool needMip,
			TexturePrecision precision = LOW_PRES_8,
			int importChannel = 4,
			VkSamplerAddressMode addressMode = VK_SAMPLER_ADDRESS_MODE_REPEAT)
		{
			VansTexture::TextureLoadDesc desc{};
			desc.path = path;
			desc.isSRGB = isSRGB;
			desc.useCompress = useCompress;
			desc.needMip = needMip;
			desc.precision = precision;
			desc.importChannel = importChannel;
			desc.addressMode = addressMode;
			texture->LoadTexture(m_MaintenanceGraphicsCommandBuffer, desc);
		};

		manager->m_BRDFIntegralLUT = new VansTexture();
		loadEngineTexture(manager->m_BRDFIntegralLUT, projectRoot + "EngineAssets/Textures/BRDFIntegralLUT.png",
			false, false, false, LOW_PRES_8, 4, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

        manager->m_GrassEnergyLUT = new VansTexture();
        manager->m_GrassEnergyLUT->LoadFromMemory(m_MaintenanceGraphicsCommandBuffer,
            GrassEnergyLUT::Pixels, sizeof(GrassEnergyLUT::Pixels),
            GrassEnergyLUT::Size, GrassEnergyLUT::Size, VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

		const std::string skinLutPath = projectRoot + "EngineAssets/Textures/SkinBSDFLUT.png";
		manager->m_SkinBSDFLUT = new VansTexture();
		loadEngineTexture(manager->m_SkinBSDFLUT, skinLutPath, false, false, false, LOW_PRES_8, 4, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

		manager->m_SkinProfileLUTArray = new VansTexture();
		manager->m_SkinProfileLUTArray->InitTextureArray(
			m_MaintenanceGraphicsCommandBuffer,
			VANS_SKIN_PROFILE_LUT_SIZE,
			VANS_SKIN_PROFILE_LUT_SIZE,
			VANS_SKIN_PROFILE_LUT_LAYER_COUNT,
            VK_FORMAT_R8G8B8A8_UNORM,
			false,
			VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
		std::vector<uint8_t> generatedSkinProfileLUT;
		for (int layer = 0; layer < VANS_SKIN_PROFILE_LUT_LAYER_COUNT; ++layer)
		{
			const bool generated = GenerateBuiltInSkinProfileLUTLayer(
				layer,
				VANS_SKIN_PROFILE_LUT_SIZE,
				VANS_SKIN_PROFILE_LUT_SIZE,
				generatedSkinProfileLUT);
			const bool uploaded = generated && manager->m_SkinProfileLUTArray->UpdateArrayLayerFromPixels(
				m_MaintenanceGraphicsCommandBuffer,
				generatedSkinProfileLUT.data(),
				VANS_SKIN_PROFILE_LUT_SIZE,
				VANS_SKIN_PROFILE_LUT_SIZE,
				layer, Vans::VansColorEncoding::Linear, VK_FILTER_NEAREST);
			if (!uploaded && !manager->m_SkinProfileLUTArray->LoadTextureLayer(
				m_MaintenanceGraphicsCommandBuffer,
				skinLutPath,
				layer,
				false))
			{
				VANS_LOG_WARN("[PreparePBRMaterialData] Skin profile LUT layer upload failed: layer="
					<< layer << " path=" << skinLutPath);
			}
		}

		manager->m_ClothBRDFLUT = new VansTexture();
		loadEngineTexture(manager->m_ClothBRDFLUT, projectRoot + "EngineAssets/Textures/ClothBRDFLUT.png", false, false, false, LOW_PRES_8, 4, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
		manager->m_ClothLightingLUT = new VansTexture();
		manager->m_ClothLightingLUT->LoadFromMemory(m_MaintenanceGraphicsCommandBuffer,
			ClothLightingLUT::Pixels, sizeof(ClothLightingLUT::Pixels),
			ClothLightingLUT::Width, ClothLightingLUT::Height, VK_FORMAT_R32G32B32A32_SFLOAT,
			VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

		// ------------------------------------------------------------
		// LTC LUTs (area-light BRDF). 64x64 RGBA16F, uploaded from the
		// embedded float arrays in LTCData.h.  See AreaLightLTC plan §2.1.
		// ------------------------------------------------------------
		{
			auto FloatToHalf = [](float f) -> uint16_t
			{
				// IEEE 754 binary32 -> binary16 (round-to-nearest-even, no NaN handling needed for LUT data).
				union { float f; uint32_t u; } v{ f };
				uint32_t x = v.u;
				uint32_t sign = (x >> 16) & 0x8000u;
				int32_t  exp  = ((x >> 23) & 0xFFu) - 127 + 15;
				uint32_t mant = x & 0x7FFFFFu;
				uint16_t h;
				if (exp <= 0)
				{
					if (exp < -10) { h = (uint16_t)sign; }
					else
					{
						mant |= 0x800000u;
						uint32_t shift = 14u - (uint32_t)exp;
						uint32_t m = mant >> shift;
						if ((mant >> (shift - 1u)) & 1u) m += 1u; // round
						h = (uint16_t)(sign | m);
					}
				}
				else if (exp >= 31) { h = (uint16_t)(sign | 0x7C00u); } // inf / overflow
				else
				{
					uint32_t m = mant >> 13;
					if (mant & 0x1000u) m += 1u; // round
					if (m & 0x400u) { m = 0; ++exp; if (exp >= 31) { h = (uint16_t)(sign | 0x7C00u); m = 0; } }
					if (exp < 31) h = (uint16_t)(sign | ((uint32_t)exp << 10) | m);
				}
				return h;
			};

			constexpr int kSize = LTC::kLUTSize;
			constexpr size_t kCount = LTC::kLUTFloats;
			std::vector<uint16_t> half1(kCount), half2(kCount);
			for (size_t i = 0; i < kCount; ++i)
			{
				half1[i] = FloatToHalf(LTC::kLTC1[i]);
				half2[i] = FloatToHalf(LTC::kLTC2[i]);
			}

			manager->m_LTC1 = new VansTexture();
			manager->m_LTC1->LoadFromMemory(m_MaintenanceGraphicsCommandBuffer,
				half1.data(), half1.size() * sizeof(uint16_t),
				kSize, kSize, VK_FORMAT_R16G16B16A16_SFLOAT,
				VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

			manager->m_LTC2 = new VansTexture();
			manager->m_LTC2->LoadFromMemory(m_MaintenanceGraphicsCommandBuffer,
				half2.data(), half2.size() * sizeof(uint16_t),
				kSize, kSize, VK_FORMAT_R16G16B16A16_SFLOAT,
				VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

			manager->m_RectLightEmissiveArray = new VansTexture();
			manager->m_RectLightEmissiveArray->InitTextureArray(m_MaintenanceGraphicsCommandBuffer,
				256, 256, VANS_MAX_RECT_EMISSION_TEXTURES, VK_FORMAT_R8G8B8A8_SRGB, /*generateMip=*/true,
                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
			manager->RegisterRuntimeRenderTexture(
				VansMaterialManager::RT_RECT_LIGHT_EMISSIVE, manager->m_RectLightEmissiveArray);
		}


	}



	void VansVKDevice::PrepareSSGIRenderData()
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
        if(!manager->m_SSGI.shader)
        {
            manager->m_SSGI.Initialize(*this, m_MaintenanceGraphicsCommandBuffer,
                manager->m_RuntimeRenderTextureManager, m_Scene->GetGISettings(), m_RenderWidth, m_RenderHeight);
            // Initialize supplies mode-owned parameters; complete fixed-world bounds from the
            // published GI layout after a resolution rebuild as well as initial scene preparation.
            UploadSSGIParams(m_Scene->GetGISettings());
        }
		const uint32_t tileSize = VansSSGIParameters::ProbeCacheTileSize;
        if(!manager->m_GIReceiverVisibility.WriteBuffer().GetNativeBuffer())manager->m_GIReceiverVisibility.Initialize(*this, m_MaintenanceGraphicsCommandBuffer,
			(m_RenderWidth + tileSize - 1u) / tileSize, (m_RenderHeight + tileSize - 1u) / tileSize);
	}

	void VansVKDevice::PrepareHZBRenderData()
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();

	// HIZ stores positive linear view-space depth in meters.
		VansTexture* hzbResult = new VansTexture();
		hzbResult->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer, m_RenderWidth, m_RenderHeight, 1,
			VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, true, true);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_HZB_RESULT, hzbResult);

		VansTexture* occlusionHZBResult = new VansTexture();
		occlusionHZBResult->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer, m_RenderWidth, m_RenderHeight, 1,
			VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, true, true);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_HZB_OCCLUSION_RESULT, occlusionHZBResult);

		const std::string& projectRoot =
			Vans::VansProjectManager::Get().GetPathResolver().GetEngineRoot();

		manager->m_HZBShader = VansGraphics::VansShaderManager::Get().FindComputeShader("HIZ");
		manager->m_OcclusionHZBShader = VansGraphics::VansShaderManager::Get().FindComputeShader("OcclusionHIZ");

		// HIZ_SEED shader: GBuffer position.w -> HIZ mip 0.
		manager->m_HIZSeedShader = VansGraphics::VansShaderManager::Get().FindComputeShader("HIZSeed");
		manager->m_OcclusionHIZSeedShader = VansGraphics::VansShaderManager::Get().FindComputeShader("OcclusionHIZSeed");
		VansDescriptorSetLayoutFactory::CreateAndAllocate_HIZSeed(
			manager->m_HIZSeedSetLayout, manager->m_HIZSeedDescriptorSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);
		VansDescriptorSetLayoutFactory::CreateAndAllocate_HIZSeed(
			manager->m_OcclusionHIZSeedSetLayout, manager->m_OcclusionHIZSeedDescriptorSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);
		if (manager->m_HIZSeedDescriptorSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
			manager->m_OcclusionHIZSeedDescriptorSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight)
			throw std::runtime_error("HZB seed frame descriptor allocation failed");
		manager->m_MainCameraHiZCullShader = VansGraphics::VansShaderManager::Get().FindComputeShader("MainCameraHiZCull");
		VansDescriptorSetLayoutFactory::CreateAndAllocate_MainCameraHiZCull(
			manager->m_MainCameraHiZCullSetLayout,
			manager->m_MainCameraHiZCullDescriptorSets,
			VansMainCameraVisibilityState::kFrameSlotCount);

		manager->m_HIZMipCount = 1 + (int)std::floor(std::log2(std::min(m_RenderWidth, m_RenderHeight)));
		VansDescriptorSetLayoutFactory::CreateAndAllocate_HIZ(manager->m_HZBTexSetLayouts, manager->m_HZBDescriptorSets, manager->m_HIZMipCount - 1);
		VansDescriptorSetLayoutFactory::CreateAndAllocate_HIZ(
			manager->m_OcclusionHZBTexSetLayouts,
			manager->m_OcclusionHZBDescriptorSets,
			manager->m_HIZMipCount - 1);
	}

	void VansVKDevice::PrepareScreenSpaceShadowRenderData()
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();

		VansTexture* sssResult = new VansTexture();
		sssResult->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer,
			m_RenderWidth, m_RenderHeight,
			1, VK_FORMAT_R16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true,
			VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_SCREEN_SPACE_SHADOW_RESULT, sssResult);

		const uint32_t cascadeSize = kVansRenderBootstrapSettings.cascadeShadowMapSize;
		const uint32_t minMaxBaseSize = (std::max)(cascadeSize / 4u, 1u);
		const auto& cascadeRadii = kVansRenderBootstrapSettings.cascadeFilterRadiusTexels;
		const float queryDiameter = (*std::max_element(cascadeRadii.begin(), cascadeRadii.end()) + 1.0f) * 2.0f;
		manager->m_CascadeShadowMinMaxMipCount = (std::min)(
			1u + uint32_t(std::floor(std::log2(float(minMaxBaseSize)))),
			1u + uint32_t(std::ceil(std::log2((std::max)(queryDiameter * 0.25f, 1.0f)))));
		VansTexture* cascadeMinMax = new VansTexture();
		cascadeMinMax->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer,
			int(minMaxBaseSize * kVansRenderBootstrapSettings.cascadeCount), int(minMaxBaseSize),
			1, VK_FORMAT_R32G32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, true, true,
			VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_CASCADE_SHADOW_MIN_MAX, cascadeMinMax);

		manager->SetScreenSpaceShadowExtent(m_RenderWidth, m_RenderHeight);
		const ScreenSpaceShadowParamsGPU& data = manager->m_ScreenSpaceShadowParams;

		manager->m_ScreenSpaceShadowParamsCBBuffer.CreatVulkanBuffer(
			m_VansVKLogicDevice,
			sizeof(data),
			VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
		manager->m_ScreenSpaceShadowParamsCBBuffer.SetBufferData(&data, 0, sizeof(data));

		manager->m_ScreenSpaceShadowShader = VansGraphics::VansShaderManager::Get().FindComputeShader("ScreenSpaceShadow");
		manager->m_CascadeShadowMinMaxSeedShader = VansGraphics::VansShaderManager::Get().FindComputeShader("CascadeShadowMinMaxSeed");
		manager->m_CascadeShadowMinMaxReduceShader = VansGraphics::VansShaderManager::Get().FindComputeShader("CascadeShadowMinMaxReduce");
		VansDescriptorSetLayoutFactory::CreateAndAllocate_ScreenSpaceShadow(
			manager->m_ScreenSpaceShadowSetLayout,
			manager->m_ScreenSpaceShadowDescriptorSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);
		if (manager->m_ScreenSpaceShadowDescriptorSets.size() !=
			VansCommandRecordingConfig::MaximumFramesInFlight)
			throw std::runtime_error("Screen-space shadow frame descriptor allocation failed");
		VansDescriptorSetLayoutFactory::CreateAndAllocate_CascadeShadowMinMax(
			manager->m_CascadeShadowMinMaxSetLayout,
			manager->m_CascadeShadowMinMaxDescriptorSets,
			manager->m_CascadeShadowMinMaxMipCount);
	}

	void VansVKDevice::PreparePunctualShadowDebugRenderData()
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager == nullptr)
			return;

		// The diagnostic image is intentionally smaller than the 4096² runtime
		// Atlas. It is refreshed only on request/Atlas updates and is never used by
		// lighting, so debug visualization cannot expand the production footprint.
		constexpr int kPreviewAtlasResolution = 512;
		VansTexture* preview = new VansTexture();
		preview->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer,
			kPreviewAtlasResolution * static_cast<int>(VANS_PUNCTUAL_SHADOW_ATLAS_COUNT),
			kPreviewAtlasResolution,
			1,
			VK_FORMAT_R8G8B8A8_UNORM,
			VK_IMAGE_VIEW_TYPE_2D,
			false,
			true,
			VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
		manager->RegisterRuntimeRenderTexture(
			VansMaterialManager::RT_PUNCTUAL_SHADOW_DEBUG_PREVIEW,
			preview);

		manager->m_PunctualShadowDebugShader =
			VansGraphics::VansShaderManager::Get().FindComputeShader("PunctualShadowDebug");
		VansDescriptorSetLayoutFactory::CreateAndAllocate_PunctualShadowDebug(
			manager->m_PunctualShadowDebugSetLayout,
			manager->m_PunctualShadowDebugDescriptorSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);
		if (manager->m_PunctualShadowDebugDescriptorSets.size() !=
			VansCommandRecordingConfig::MaximumFramesInFlight)
			throw std::runtime_error("Punctual shadow debug frame descriptor allocation failed");
	}

	void VansVKDevice::PrepareSSRRenderData()
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		const auto traceWidth = VansSSRTraceExtent(m_RenderWidth);
		const auto traceHeight = VansSSRTraceExtent(m_RenderHeight);

		for (const auto& entry : {std::make_pair(VansMaterialManager::RT_SSR_RESULT, VK_FORMAT_R32G32B32A32_SFLOAT),
		                         std::make_pair(VansMaterialManager::RT_SSR_HIT_DISTANCE, VK_FORMAT_R32_SFLOAT)})
		{
			auto* texture = new VansTexture();
			if (!texture->InitTextureWithoutData(m_MaintenanceGraphicsCommandBuffer, traceWidth, traceHeight, 1,
				entry.second, VK_IMAGE_VIEW_TYPE_2D, false, true))
			{
				delete texture;
				VANS_LOG_ERROR("[SSR] Failed to create " << entry.first);
				return;
			}
			manager->RegisterRuntimeRenderTexture(entry.first, texture);
		}

		VansTexture* ssrAaResultA = new VansTexture();
		ssrAaResultA->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer, m_RenderWidth, m_RenderHeight, 1,
			VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_SSRAA_RESULT_A, ssrAaResultA);

		VansTexture* ssrAaResultB = new VansTexture();
		ssrAaResultB->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer, m_RenderWidth, m_RenderHeight, 1,
			VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_SSRAA_RESULT_B, ssrAaResultB);

		auto* ssrSurfaceA = new VansTexture();
		auto* ssrSurfaceB = new VansTexture();
		for (auto* surface : {ssrSurfaceA, ssrSurfaceB})
		{
			if (!surface->InitTextureWithoutData(m_MaintenanceGraphicsCommandBuffer, m_RenderWidth, m_RenderHeight, 1,
				VK_FORMAT_R32_UINT, VK_IMAGE_VIEW_TYPE_2D, false, true))
			{
				delete ssrSurfaceA;
				delete ssrSurfaceB;
				VANS_LOG_ERROR("[SSR] Failed to create temporal surface history.");
				return;
			}
		}
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_SSR_SURFACE_A, ssrSurfaceA);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_SSR_SURFACE_B, ssrSurfaceB);

		// 同分辨率切换场景也会重建这两张图。未写入过的表面历史必须为无效。
		auto& maintenance = m_MaintenanceGraphicsCommandBuffer;
		if (!maintenance.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			VANS_LOG_ERROR("[SSR] Failed to begin temporal surface initialization.");
			return;
		}
		maintenance.ClearColorImage(ssrSurfaceA->GetImage(), VK_IMAGE_LAYOUT_GENERAL, VkClearColorValue{});
		maintenance.ClearColorImage(ssrSurfaceB->GetImage(), VK_IMAGE_LAYOUT_GENERAL, VkClearColorValue{});
		VkMemoryBarrier surfaceClear = {};
		surfaceClear.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		surfaceClear.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		surfaceClear.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		maintenance.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { surfaceClear });
		if (!maintenance.EndCommandBufferRecord() ||
			!VansVKCommandBuffer::SubmitCommands(m_VansVKGraphicsQueue, m_VansVKLogicDevice,
				{ maintenance.GetVKCommandBuffer() }, {}, {}, maintenance.m_CommandBufferFinishSubmitFence) ||
			!maintenance.ResetCommandBuffer(false))
		{
			VANS_LOG_ERROR("[SSR] Failed to initialize temporal surface history.");
			return;
		}

		VansTexture* ssrAaResult = new VansTexture();
		ssrAaResult->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer, m_RenderWidth, m_RenderHeight, 1,
			VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_SSRAA_RESULT, ssrAaResult);

		// Each compact 8x8 tile stores its linear index and two 32-bit active-ray
		// masks. The trace shader skips classified-out lanes before GBuffer reads.
		constexpr VkDeviceSize ssrTileSize = 8;
		const VkDeviceSize tileGridWidth =
			(VkDeviceSize(traceWidth) + ssrTileSize - 1) / ssrTileSize;
		const VkDeviceSize tileGridHeight =
			(VkDeviceSize(traceHeight) + ssrTileSize - 1) / ssrTileSize;
		const VkDeviceSize tileCapacity = (std::max)(
			VkDeviceSize(1), tileGridWidth * tileGridHeight);
		constexpr VkDeviceSize ssrTileRecordWords = 3u;
		const bool rayListReady = manager->m_SSRRayListBuffer.CreatVulkanBuffer(
			m_VansVKLogicDevice,
			tileCapacity * ssrTileRecordWords * sizeof(uint32_t),
			VK_FORMAT_R32_UINT,
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		const bool controlReady = manager->m_SSRTraceControlBuffer.CreatVulkanBuffer(
			m_VansVKLogicDevice,
			4u * sizeof(uint32_t),
			VK_FORMAT_R32_UINT,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (!rayListReady || !controlReady)
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to create SSR ray-list resources.");
		}

		VANS_LOG("[SSR] Trace=" << traceWidth << "x" << traceHeight
			<< " temporal=" << m_RenderWidth << "x" << m_RenderHeight);

		manager->m_SSRClassifyShader = VansGraphics::VansShaderManager::Get().FindComputeShader("SSRClassify");
		manager->m_SSRPrepareIndirectShader = VansGraphics::VansShaderManager::Get().FindComputeShader("SSRPrepareIndirect");
		manager->m_SSRTraceShader = VansGraphics::VansShaderManager::Get().FindComputeShader("SSRTrace");


		manager->m_SSRTemporalAAShader = VansGraphics::VansShaderManager::Get().FindComputeShader("SSRTemporalAA");

		VansDescriptorSetLayoutFactory::CreateAndAllocate_SSR_Trace(manager->m_SSRTraceSetLayout,
			manager->m_SSRTraceDescriptorSets, VansCommandRecordingConfig::MaximumFramesInFlight);
		VansDescriptorSetLayoutFactory::CreateAndAllocate_SSR_TemporalAA(manager->m_SSRAASetLayout,
			manager->m_SSRAADescriptorSets, VansCommandRecordingConfig::MaximumFramesInFlight);
	}



	void VansVKDevice::PrepareResolutionDependentRenderingData()
	{
		PrepareGTAORenderData();
        // 场景尚未选择时不猜测 GI 模式；加载绑定后只初始化被选中的屏幕路径。
        if(m_Scene->IsSceneReady())PrepareSSGIRenderData();
		PrepareHZBRenderData();
		PrepareScreenSpaceShadowRenderData();
		PrepareSSRRenderData();
		PrepareTileLightData();
		PreparePostProcessRenderData();
	}

	void VansVKDevice::PrepareRenderingData()
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		manager->ClearRuntimeRenderTextures();

		PrepareSkyRenderData();
		PrepareResolutionDependentRenderingData();
		PreparePunctualShadowDebugRenderData();
#ifdef _DEBUG
		VkDebugUtilsObjectNameInfoEXT nameInfo = {};
		nameInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
		nameInfo.objectType = VK_OBJECT_TYPE_IMAGE;

		VansTexture* gtaoRaw = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_GTAO_RAW);
		VansTexture* ssgiResult = manager->GetRuntimeRenderTexture(VansVKSSGI::TextureResult);
		VansTexture* ssrResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_SSR_RESULT);

		if (gtaoRaw)
		{
			nameInfo.objectHandle = reinterpret_cast<uint64_t>(gtaoRaw->GetImage().GetImage());
			nameInfo.pObjectName = "GTAORaw";
			VansGraphics::vkSetDebugUtilsObjectNameEXT(m_VansVKLogicDevice, &nameInfo);
		}

		if (ssgiResult)
		{
			nameInfo.objectHandle = reinterpret_cast<uint64_t>(ssgiResult->GetImage().GetImage());
			nameInfo.pObjectName = "SSGIResult";
			VansGraphics::vkSetDebugUtilsObjectNameEXT(m_VansVKLogicDevice, &nameInfo);
		}

		if (ssrResult)
		{
			nameInfo.objectHandle = reinterpret_cast<uint64_t>(ssrResult->GetImage().GetImage());
			nameInfo.pObjectName = "SSRResult";
			VansGraphics::vkSetDebugUtilsObjectNameEXT(m_VansVKLogicDevice, &nameInfo);
		}

#endif
	}

	// =============================================================================
	// =============================================================================
	void VansVKDevice::PrepareIESProfileData()
	{
		VansIESProfileManager& iesMgr = *m_Scene->GetIESProfileManager();
		iesMgr.CreateGPUResources(m_VansVKLogicDevice);
		iesMgr.UploadAllProfiles(this, m_MaintenanceGraphicsCommandBuffer);
	}

	// ============================================================
	// ============================================================
	void VansVKDevice::PreparePostProcessRenderData()
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		const std::string& projectRoot =
			Vans::VansProjectManager::Get().GetPathResolver().GetEngineRoot();

		VansTexture* exposureLum = new VansTexture();
		exposureLum->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer, 64, 64, 1,
			VK_FORMAT_R16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true,
			VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_EXPOSURE_LUMINANCE, exposureLum);

		VansTexture* exposureCurrent = new VansTexture();
		exposureCurrent->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer, 1, 1, 1,
			VK_FORMAT_R16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true,
			VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
		manager->RegisterRuntimeRenderTexture(VansMaterialManager::RT_EXPOSURE_CURRENT, exposureCurrent);
		VansTexture* upscalerExposure = new VansTexture();
		upscalerExposure->InitTextureWithoutData(
			m_MaintenanceGraphicsCommandBuffer, 1, 1, 1,
			VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true,
			VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
		manager->RegisterRuntimeRenderTexture(
			VansMaterialManager::RT_UPSCALER_EXPOSURE,
			upscalerExposure);
		if (m_MaintenanceGraphicsCommandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			VkClearColorValue initialExposure{};
			m_MaintenanceGraphicsCommandBuffer.ClearColorImage(
				exposureCurrent->GetImage(), VK_IMAGE_LAYOUT_GENERAL, initialExposure);
			VkClearColorValue initialUpscalerExposure{};
			initialUpscalerExposure.float32[0] = 1.0f;
			m_MaintenanceGraphicsCommandBuffer.ClearColorImage(
				upscalerExposure->GetImage(), VK_IMAGE_LAYOUT_GENERAL, initialUpscalerExposure);
			VkMemoryBarrier clearToExposure{};
			clearToExposure.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
			clearToExposure.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			clearToExposure.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			m_MaintenanceGraphicsCommandBuffer.PipelineBarrier(
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				{ clearToExposure });
			const bool initialized = m_MaintenanceGraphicsCommandBuffer.EndCommandBufferRecord()
				&& VansVKCommandBuffer::SubmitCommands(
					m_VansVKGraphicsQueue,
					m_VansVKLogicDevice,
					{ m_MaintenanceGraphicsCommandBuffer.GetVKCommandBuffer() },
					{}, {}, m_MaintenanceGraphicsCommandBuffer.m_CommandBufferFinishSubmitFence)
				&& m_MaintenanceGraphicsCommandBuffer.ResetCommandBuffer(false);
			if (!initialized)
				VANS_LOG_ERROR("[PostProcess] Failed to initialize auto-exposure state texture.");
		}
		else
		{
			VANS_LOG_ERROR("[PostProcess] Failed to record auto-exposure state initialization.");
		}

		auto scaledExtent = [](uint32_t value, uint32_t divisor)
		{
			return std::max(value / divisor, 1u);
		};

		auto createPostProcessTexture =
			[&](const char* name, uint32_t width, uint32_t height) -> VansTexture*
		{
			VansTexture* texture = new VansTexture();
			texture->InitTextureWithoutData(
				m_MaintenanceGraphicsCommandBuffer, width, height, 1,
				VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true,
				VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
			manager->RegisterRuntimeRenderTexture(name, texture);
			return texture;
		};

		createPostProcessTexture(
			VansMaterialManager::RT_DOF_RESULT,
			scaledExtent(m_RenderWidth, 1), scaledExtent(m_RenderHeight, 1));

		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_PREFILTER,
			scaledExtent(m_RenderWidth, 2), scaledExtent(m_RenderHeight, 2));
		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_MIP0,
			scaledExtent(m_RenderWidth, 2), scaledExtent(m_RenderHeight, 2));
		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_MIP1,
			scaledExtent(m_RenderWidth, 4), scaledExtent(m_RenderHeight, 4));
		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_MIP2,
			scaledExtent(m_RenderWidth, 8), scaledExtent(m_RenderHeight, 8));
		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_MIP3,
			scaledExtent(m_RenderWidth, 16), scaledExtent(m_RenderHeight, 16));
		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_UP_MIP2,
			scaledExtent(m_RenderWidth, 8), scaledExtent(m_RenderHeight, 8));
		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_UP_MIP1,
			scaledExtent(m_RenderWidth, 4), scaledExtent(m_RenderHeight, 4));
		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_UP_MIP0,
			scaledExtent(m_RenderWidth, 2), scaledExtent(m_RenderHeight, 2));
		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_BASE,
			scaledExtent(m_RenderWidth, 2), scaledExtent(m_RenderHeight, 2));
		createPostProcessTexture(
			VansMaterialManager::RT_BLOOM_RESULT,
			scaledExtent(m_RenderWidth, 2), scaledExtent(m_RenderHeight, 2));

		// ---- Shader 创建 ----
		manager->m_ExposureLuminanceShader = VansGraphics::VansShaderManager::Get().FindComputeShader("ExposureLuminance");
		manager->m_ExposureAdaptShader = VansGraphics::VansShaderManager::Get().FindComputeShader("ExposureAdapt");
		manager->m_BloomPrefilterShader = VansGraphics::VansShaderManager::Get().FindComputeShader("BloomPrefilter");

		manager->m_BloomDownsampleShader = VansGraphics::VansShaderManager::Get().FindComputeShader("BloomDownsample");

		manager->m_BloomUpsampleShader = VansGraphics::VansShaderManager::Get().FindComputeShader("BloomUpsample");
		manager->m_BloomShapeShader = VansGraphics::VansShaderManager::Get().FindComputeShader("BloomShape");
		manager->m_DepthOfFieldShader = VansGraphics::VansShaderManager::Get().FindComputeShader("DepthOfField");

		// ---- Descriptor Set Layouts + Allocation ----
		VansDescriptorSetLayoutFactory::CreateAndAllocate_ExposureLuminance(
			manager->m_ExposureLuminanceSetLayout, manager->m_ExposureLuminanceDescriptorSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);
		VansDescriptorSetLayoutFactory::CreateAndAllocate_ExposureAdapt(
			manager->m_ExposureAdaptSetLayout, manager->m_ExposureAdaptDescriptorSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);
		VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomPrefilter(
			manager->m_BloomPrefilterSetLayout, manager->m_BloomPrefilterDescriptorSets);
		VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomDownsample(
			manager->m_BloomDownsampleSetLayout, manager->m_BloomDownsampleDescriptorSets, 4);
		VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomUpsample(
			manager->m_BloomUpsampleSetLayout, manager->m_BloomUpsampleDescriptorSets, 4);
		VansDescriptorSetLayoutFactory::CreateAndAllocate_BloomShape(
			manager->m_BloomShapeSetLayout, manager->m_BloomShapeDescriptorSets);
		VansDescriptorSetLayoutFactory::CreateAndAllocate_DepthOfField(
			manager->m_DepthOfFieldSetLayout, manager->m_DepthOfFieldDescriptorSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);
		m_PPDepthOfFieldDescSetGeneration.fill(0u);
		m_DepthOfFieldGBufferViews.fill(VK_NULL_HANDLE);

		// ---- UBO 创建与初始化 ----
		VansPostProcessProfile& defaultProfile = manager->m_PostProcessProfile;
		VansPostProcessParamsGPU ppParams  = defaultProfile.ToGPUParams();
		const auto reflectionDebugView = m_Scene->GetReflectionProbeSystem()->GetEditorState().debugView;
		ppParams.m_DebugPassthrough = IsReflectionProbeIsolatedDebugView(reflectionDebugView) ?
			ReflectionProbeDebugDisplayMode(reflectionDebugView) : (m_Scene->GetGISettings().probeOnlyDeferredOutput ? 1.0f : 0.0f);
		VansExposureAdaptParamsGPU exposureParams = defaultProfile.ToExposureAdaptParams(0.0f);
		VansBloomParamsGPU bloomParams     = defaultProfile.ToBloomParams();
		VansBloomShapeParamsGPU bloomShapeParams = defaultProfile.ToBloomShapeParams();
		VansDepthOfFieldParamsGPU dofParams = defaultProfile.ToDepthOfFieldParams(m_RenderWidth, m_RenderHeight);

		for (VansVKBuffer& buffer : manager->m_PostProcessParamsCBBuffer)
		{
			buffer.CreatVulkanBuffer(
				m_VansVKLogicDevice, sizeof(VansPostProcessParamsGPU), VK_FORMAT_R32_SFLOAT,
				VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
			buffer.SetBufferData(&ppParams, 0, sizeof(VansPostProcessParamsGPU));
		}

		for (VansVKBuffer& buffer : manager->m_ExposureAdaptParamsCBBuffer)
		{
			buffer.CreatVulkanBuffer(
				m_VansVKLogicDevice, sizeof(VansExposureAdaptParamsGPU), VK_FORMAT_R32_SFLOAT,
				VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
			buffer.SetBufferData(&exposureParams, 0, sizeof(VansExposureAdaptParamsGPU));
		}

		manager->m_BloomParamsCBBuffer.CreatVulkanBuffer(
			m_VansVKLogicDevice, sizeof(VansBloomParamsGPU), VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
		manager->m_BloomParamsCBBuffer.SetBufferData(&bloomParams, 0, sizeof(VansBloomParamsGPU));

		manager->m_BloomShapeParamsCBBuffer.CreatVulkanBuffer(
			m_VansVKLogicDevice, sizeof(VansBloomShapeParamsGPU), VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
		manager->m_BloomShapeParamsCBBuffer.SetBufferData(&bloomShapeParams, 0, sizeof(VansBloomShapeParamsGPU));

		for (VansVKBuffer& buffer : manager->m_DepthOfFieldParamsCBBuffer)
		{
			buffer.CreatVulkanBuffer(
				m_VansVKLogicDevice, sizeof(VansDepthOfFieldParamsGPU), VK_FORMAT_R32_SFLOAT,
				VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
			buffer.SetBufferData(&dofParams, 0, sizeof(VansDepthOfFieldParamsGPU));
		}
	}

    void VansVKDevice::RebuildRayTracingGeometry(const VansRayTracingGeometryEdits& edits)
    {
        // The maintenance transaction has retired all submitted work. Keep the
        // active AS and GI owner intact until every candidate allocation succeeds.
        std::unique_ptr<VansRayTracingGeometry> candidate;
        try
        {
            if(!m_MaintenanceGraphicsCommandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
                throw std::runtime_error("Failed to begin candidate AS command buffer");
            candidate=m_Scene->PrepareRayTracingGeometry(this,&m_MaintenanceGraphicsCommandBuffer,edits);
            if(!m_MaintenanceGraphicsCommandBuffer.EndCommandBufferRecord() ||
                !VansVKCommandBuffer::SubmitCommands(m_VansVKGraphicsQueue,m_VansVKLogicDevice,
                    {m_MaintenanceGraphicsCommandBuffer.GetVKCommandBuffer()},{},{},m_MaintenanceGraphicsCommandBuffer.m_CommandBufferFinishSubmitFence) ||
                !m_MaintenanceGraphicsCommandBuffer.ResetCommandBuffer(false))
                throw std::runtime_error("Candidate AS command submission failed");
            m_Scene->ReleaseASTempBuffer(this);
            if(!PrepareGIResourceCandidate(m_Scene->GetGISettings(),*candidate,
                    m_Scene->GetMaterialManager()->GetGIVoxelMaterialInputs()))
                throw std::runtime_error(rayTracingContext.GetResourceError());
            m_Scene->PublishRayTracingGeometry(std::move(candidate));
            UpdateHairGILightingDescriptors(VansRenderPassManager::GetInstance());
            m_Scene->GetReflectionProbeSystem()->ReleaseGILightingBindings();
            auto* materials=m_Scene->GetMaterialManager();
            materials->m_SSGI.history.Reset();
            materials->m_AmbientSkyCache.initialized=false;
            materials->m_AmbientSkyCache.frameOffset=0;
            ResetFeatureDescriptorSets();
            m_Scene->MarkRenderNodeDescriptorSetsDirty();
        }
        catch(...)
        {
            WaitForIdle();
            m_MaintenanceGraphicsCommandBuffer.ResetCommandBuffer(false);
            m_Scene->ReleaseASTempBuffer(this);
            throw;
        }
    }

    bool VansVKDevice::ApplyRayTracingMaterialOverridesAtIdle(const VansRayTracingMaterialOverrides& overrides)
    {
        const auto& geometry = m_Scene->GetRayTracingGeometry();
        const auto affected = std::count_if(overrides.begin(), overrides.end(), [&](const auto& item)
            { return geometry.meshIndices.count(item.first) != 0; });
        if (!affected)
            return true;
        try
        {
            auto candidate = geometry.ProjectMaterialOverrides(overrides);
            const bool changesInstanceFlags = candidate.requiresTopLevelRebuild;
            if (changesInstanceFlags)
            {
                VansRayTracingGeometryEdits edits;
                edits.materialOverrides = overrides;
                RebuildRayTracingGeometry(edits);
            }
            else
            {
                if (!rayTracingContext.ApplyInstanceMaterialsAtIdle(*m_Scene->GetMaterialManager(), geometry, candidate))
                    return false;
                m_Scene->PublishRayTracingMaterialBindings(std::move(candidate));
            }
            VANS_LOG("[RayTracing] Applied renderer materials instances=" << affected
                << " instanceFlagsChanged=" << changesInstanceFlags);
            return true;
        }
        catch (const std::exception& error)
        {
            VANS_LOG_WARN("[RayTracing] Material override preparation failed: " << error.what());
            return false;
        }
    }

    void VansVKDevice::PrepareRayTracingData()
    {
        RebuildRayTracingGeometry();
        PrepareSSGIRenderData();
        PrepareAmbientSkyCacheRenderData();
        SetupHairLightingDescriptors(VansRenderPassManager::GetInstance());
        UploadSSGIParams(m_Scene->GetGISettings());
        m_Scene->ClearGIProbeResourcesDirty();
        m_Scene->ClearGIParametersDirty();
    }

	void VansVKDevice::PrepareAmbientSkyCacheRenderData()
	{
		VansMaterialManager* manager = m_Scene ? m_Scene->GetMaterialManager() : nullptr;
		if (manager == nullptr)
			return;
		const glm::vec3 cameraPosition = m_Scene->GetCamera()
			? glm::vec3(m_Scene->GetCamera()->GetPosition()) : glm::vec3(0.0f);
		manager->m_AmbientSkyCache.Initialize(*this, m_MaintenanceGraphicsCommandBuffer,
			manager->m_RuntimeRenderTextureManager, m_Scene->GetGISettings().ambientSkyCache,
			cameraPosition, rayTracingContext.GetGIWorld() != nullptr);
	}

	// ================================================================
	// ================================================================
	void VansVKDevice::PrepareTileLightData()
	{
		VansMaterialManager* manager = m_Scene->GetMaterialManager();

		const uint32_t TILE_SIZE = TILE_LIGHT_TILE_SIZE;
		uint32_t gridX     = (m_RenderWidth  + TILE_SIZE - 1) / TILE_SIZE;
		uint32_t gridY     = (m_RenderHeight + TILE_SIZE - 1) / TILE_SIZE;
		uint32_t totalTiles = gridX * gridY;

		manager->m_TileLightGridX = gridX;
		manager->m_TileLightGridY = gridY;

		// Offsets/counts plus Point Top-2, Spot Top-1 and Rect Top-1
		// atlasless screen-space fallback selections.
		const uint32_t kHeaderStride = TILE_LIGHT_HEADER_WORD_COUNT * sizeof(uint32_t);
		for (auto& frame : manager->m_TileLightFrames)
			frame.header.CreatVulkanBuffer(
				m_VansVKLogicDevice,
				static_cast<uint32_t>(totalTiles * kHeaderStride),
				VK_FORMAT_R32_SFLOAT,
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
				VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

		// Complete light membership: one bit per uploaded light, no overflow fallback.
		const uint32_t indexBufSize = totalTiles * TILE_LIGHT_WORDS_PER_TILE * sizeof(uint32_t);
		for (auto& frame : manager->m_TileLightFrames)
			frame.indices.CreatVulkanBuffer(
				m_VansVKLogicDevice,
				indexBufSize,
				VK_FORMAT_R32_SFLOAT,
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
				VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

		// Per-frame projection data shared by all tiles in the build dispatch.
		constexpr uint32_t projectedBytes = (LIGHT_MAX_POINT_COUNT + LIGHT_MAX_SPOT_COUNT + LIGHT_MAX_RECT_COUNT)
			* TILE_LIGHT_PROJECTED_WORD_COUNT * sizeof(uint32_t);
		for (auto& frame : manager->m_TileLightFrames)
			frame.projectedLights.CreatVulkanBuffer(
				m_VansVKLogicDevice,
				projectedBytes,
				VK_FORMAT_R32_SFLOAT,
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
				VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

		// --- TileLightBuildParams UBO (host-visible, written once) ---
		struct TileLightBuildParams { uint32_t gridX; uint32_t gridY; uint32_t totalTiles; uint32_t _pad; };
		TileLightBuildParams params = { gridX, gridY, totalTiles, 0u };
		manager->m_TileLightBuildParamsCBBuffer.CreatVulkanBuffer(
			m_VansVKLogicDevice,
			static_cast<uint32_t>(sizeof(TileLightBuildParams)),
			VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
		);
		manager->m_TileLightBuildParamsCBBuffer.SetBufferData(&params, 0, sizeof(TileLightBuildParams));

		// --- Build shader ---
		manager->m_TileLightBuildShader = VansGraphics::VansShaderManager::Get().FindComputeShader("TileLightBuild");

		// --- Descriptor set layout + allocation for Set 1 (write access) ---
		VansDescriptorSetLayoutFactory::CreateAndAllocate_TileLightBuild(
			manager->m_TileLightBuildSetLayout,
			manager->m_TileLightBuildDescriptorSets,
			VansCommandRecordingConfig::MaximumFramesInFlight
		);

		// 初次加载时 global set 尚未创建，Scene preparation 会完成绑定；若资源
		// 因内部渲染分辨率重建，则必须在此把 global set 原子切换到新 buffer。
		if (m_Scene->GetGlobalDescriptorSet() != VK_NULL_HANDLE)
			m_Scene->UpdateGlobalTileLightDescriptors();
	}

} // namespace VansGraphics
