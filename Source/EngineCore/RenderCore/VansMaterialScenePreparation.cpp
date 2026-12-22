#include "VansMaterial.h"

#include "VansSceneAssetRegistry.h"
#include "BRDFData/VansClothLightingLUT.h"
#include "VegetationCore/GrassEnergyLUT.h"
#include "../ProjectSystem/VansProjectManager.h"
#include "../Util/VansLog.h"

#include <algorithm>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace VansGraphics
{
    void VansMaterialManager::PrepareLightingLookupTextures(VansVKCommandBuffer& maintenance, const VansLightingFeatures& lighting, bool vegetation)
    {
        const std::string& projectRoot =
            Vans::VansProjectManager::Get().GetPathResolver().GetEngineRoot();

        const auto loadEngineTexture = [&](const std::string& path)
        {
            auto texture = std::make_unique<VansTexture>();
            VansTexture::TextureLoadDesc desc{};
            desc.path = path;
            desc.isSRGB = false;
            desc.useCompress = false;
            desc.needMip = false;
            desc.precision = LOW_PRES_8;
            desc.importChannel = 4;
            desc.addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            texture->LoadTexture(maintenance, desc);
            return texture;
        };
        m_BRDFIntegralLUT = loadEngineTexture(projectRoot + "EngineAssets/Textures/BRDFIntegralLUT.png");

        m_LightingFeatures = lighting;
        m_LeafPayloads = vegetation || lighting.foliageTransmission;
        if (vegetation && lighting.foliageTransmission)
        {
            m_GrassEnergyLUT = std::make_unique<VansTexture>();
            m_GrassEnergyLUT->LoadFromMemory(maintenance,
                GrassEnergyLUT::Pixels, sizeof(GrassEnergyLUT::Pixels),
                GrassEnergyLUT::Size, GrassEnergyLUT::Size, VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        }
        if (lighting.cloth)
        {
            m_ClothBRDFLUT = loadEngineTexture(projectRoot + "EngineAssets/Textures/ClothBRDFLUT.png");
            m_ClothLightingLUT = std::make_unique<VansTexture>();
            m_ClothLightingLUT->LoadFromMemory(maintenance,
                ClothLightingLUT::Pixels, sizeof(ClothLightingLUT::Pixels),
                ClothLightingLUT::Width, ClothLightingLUT::Height, VK_FORMAT_R32G32B32A32_SFLOAT,
                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        }

        if (!lighting.skin) return;
        const std::string skinLutPath = projectRoot + "EngineAssets/Textures/SkinBSDFLUT.png";
        m_SkinBSDFLUT = loadEngineTexture(skinLutPath);

        m_SkinProfileLUTArray = std::make_unique<VansTexture>();
        m_SkinProfileLUTArray->InitTextureArray(
            maintenance,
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
            const bool uploaded = generated && m_SkinProfileLUTArray->UpdateArrayLayerFromPixels(
                maintenance,
                generatedSkinProfileLUT.data(),
                VANS_SKIN_PROFILE_LUT_SIZE,
                VANS_SKIN_PROFILE_LUT_SIZE,
                layer, Vans::VansColorEncoding::Linear, VK_FILTER_NEAREST);
            if (!uploaded && !m_SkinProfileLUTArray->LoadTextureLayer(
                maintenance,
                skinLutPath,
                layer,
                false))
            {
                VANS_LOG_WARN("[PreparePBRMaterialData] Skin profile LUT layer upload failed: layer="
                    << layer << " path=" << skinLutPath);
            }
        }

    }

    void VansMaterialManager::PrepareSceneMaterials(VansSceneAssetRegistry& assets,
        std::size_t runtimeInstanceCapacity, VkDevice device, VansVKCommandBuffer& maintenance, uint32_t framesInFlight)
    {
        const auto& materials = assets.GetMaterials();
        int materialCount = static_cast<int>(materials.size());
        int pbrMaterialIndex = 0;
        struct PendingCustomTexture
        {
            int payloadIndex = -1;
            int textureSlot = -1;
            VansTexture* texture = nullptr;
            VansMaterial* material = nullptr;
        };
        std::vector<PendingCustomTexture> pendingCustomTextures;
        std::vector<VansTexture*> textureBindings;
        std::vector<std::pair<int, VansSkinMaterial*>> skinMaterialPayloads;
        const auto appendMaterial = [&](const VansBasePBRParam& base, const VansTreeLeafParamsGPU& leaf = {},
            const VansClothGPUParam& cloth = {}, const VansSkinGPUParam& skin = {}) {
            m_GlobalPBRParamData.push_back(base);
            if (m_LeafPayloads) m_GlobalTreeLeafParamData.push_back(leaf);
            if (m_LightingFeatures.cloth) m_GlobalClothParamData.push_back(cloth);
            if (m_LightingFeatures.skin) m_GlobalSkinParamData.push_back(skin);
        };
        std::unordered_set<VansTexture*> sceneTextures;
        sceneTextures.reserve(assets.GetTextures().size());
        for (auto* textureAsset : assets.GetTextures())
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
        const auto usableTexture = std::find_if(sceneTextures.begin(), sceneTextures.end(), isUsableTexture);
        VansTexture* const firstUsableTexture = usableTexture != sceneTextures.end() ? *usableTexture : nullptr;
        struct FallbackTexture
        {
            const char* name;
            VansTexture* texture;
        };
        const auto lookupFallback = [&](const char* name) -> FallbackTexture
        {
            auto* texture = static_cast<VansTexture*>(assets.FindTexture(name));
            return {name, isSceneTexture(texture) && isUsableTexture(texture) ? texture : firstUsableTexture};
        };
        const auto albedoFallback = lookupFallback("defaultAlbedo");
        const auto normalFallback = lookupFallback("defaultNormal");
        const auto metalFallback = lookupFallback("defaultMetal");
        const auto roughnessFallback = lookupFallback("defaultRoughness");
        const auto aoFallback = lookupFallback("defaultAo");
        const auto cavityFallback = lookupFallback("defaultSkinCavity");
        const auto scatterFallback = lookupFallback("defaultSkinMask");

        const auto appendTextureSlot = [&](VansMaterial& material, const char* slotName,
            VansTexture* texture, const FallbackTexture& fallback, std::size_t slotCount = 1)
        {
            if (!isSceneTexture(texture) || !isUsableTexture(texture))
            {
                texture = fallback.texture;
                VANS_LOG_WARN("[PreparePBRMaterialData] Material '"
                    << material.m_AssetName << "' slot '" << slotName
                    << "' had no current GPU texture; using fallback '" << fallback.name << "'.");
            }
            textureBindings.insert(textureBindings.end(), slotCount, texture);
            if (texture)
                material.AddSampledTextureDependency(VansMaterialTextureDomain::Bindless, texture);
        };
        auto appendCustomMaterialData = [&](VansMaterial* material)
        {
            const int payloadIndex = static_cast<int>(m_GlobalCustomMaterialParamData.size());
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
                pendingCustomTextures.push_back({ payloadIndex, slotIndex, textureIt->second,material });
            }
            m_GlobalCustomMaterialParamData.push_back(payload);
        };
        for (int materialIndex = 0; materialIndex < materialCount; ++materialIndex)
        {
            auto material = static_cast<VansMaterial*>(materials[materialIndex]);
            material->SetSampledTextureDependencies(VansMaterialTextureDomain::Bindless,{});
            if (material->m_MaterialType == VansMaterialType::VAN_HAIR)
            {
                material->m_MaterialIndex = static_cast<int>(m_GlobalHairParamData.size());
                m_GlobalHairParamData.push_back(static_cast<VansHairMaterial*>(material)->BuildGPUParams());
            }
            else if (material->m_MaterialType == VansMaterialType::VAN_PBR)
            {
                VansPBRMaterial* pbr = static_cast<VansPBRMaterial*>(material);
                int index = pbrMaterialIndex++;
                pbr->m_MaterialIndex = index;
                appendMaterial(pbr->m_BasePBRParam, pbr->m_TreeLeafParams);
                appendTextureSlot(*material, "baseColor", pbr->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", pbr->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "metal", pbr->m_MetalTexture, metalFallback);
                appendTextureSlot(*material, "roughness", pbr->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "ao", pbr->m_AoTexture, aoFallback);
            }
            else if (material->m_MaterialType == VansMaterialType::VAN_EMISSIVE)
            {
                VansEmissiveMaterial* emissive = static_cast<VansEmissiveMaterial*>(material);
                emissive->m_MaterialIndex = pbrMaterialIndex++;
                appendMaterial(emissive->m_BasePBRParam);

                // Slots 1-4: not used by Emissive.frag but must be present to keep the 5-slot stride intact
                appendTextureSlot(*material, "emissive", emissive->m_EmissiveTexture, albedoFallback, 5);
            }
            else if (material->m_MaterialType == VansMaterialType::VAN_PBR_EMISSIVE)
            {
                VansEmissiveMaterial* emissive = static_cast<VansEmissiveMaterial*>(material);
                emissive->m_MaterialIndex = pbrMaterialIndex++;
                appendMaterial(emissive->m_BasePBRParam);
                appendTextureSlot(*material, "baseColor", emissive->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", emissive->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "metal", emissive->m_MetalTexture, metalFallback);
                appendTextureSlot(*material, "roughness", emissive->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "emissive", emissive->m_EmissiveTexture, albedoFallback);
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

                appendMaterial(sss->m_BasePBRParam);
                appendTextureSlot(*material, "baseColor", sss->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", sss->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "thickness", sss->m_ThicknessTexture, aoFallback);
                appendTextureSlot(*material, "roughness", sss->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "baseColor", sss->m_BaseColorTexture, albedoFallback);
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
                appendMaterial(cloth->BuildBasePBRParam(), {}, cloth->BuildGPUParam());
                appendTextureSlot(*material, "baseColor", cloth->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", cloth->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "baseColor", cloth->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "roughness", cloth->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "ao", cloth->m_AoTexture, aoFallback);
            }
            else if (material->m_MaterialType == VansMaterialType::VAN_SKIN)
            {
                VansSkinMaterial* skin = static_cast<VansSkinMaterial*>(material);
                skin->m_MaterialIndex = pbrMaterialIndex++;
                appendMaterial(skin->m_BasePBRParam, {}, {}, skin->BuildGPUParam());
                skinMaterialPayloads.push_back({ skin->m_MaterialIndex, skin });

                // Skin samples its dedicated Set 4 textures, but still reserves the
                // standard 5 bindless slots so later materialIndex * 5 lookups stay aligned.
                appendTextureSlot(*material, "baseColor", skin->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", skin->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "cavity", skin->m_CavityTexture, cavityFallback);
                appendTextureSlot(*material, "roughness", skin->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "scatterMask", skin->m_ScatterMaskTexture, scatterFallback);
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

        const std::size_t occupiedTextureDescriptors =
            textureBindings.size() + pendingCustomTextures.size();
        const std::size_t availableTextureDescriptors = occupiedTextureDescriptors < MAX_BINDLESS_TEXTURES
            ? MAX_BINDLESS_TEXTURES - occupiedTextureDescriptors : 0;
        VansTexture* runtimeFallback = albedoFallback.texture;
        const std::size_t runtimePBRCapacity = runtimeFallback
            ? std::min(runtimeInstanceCapacity, availableTextureDescriptors / 5u) : 0u;
        InitializeRuntimeMaterialPools(
            runtimePBRCapacity,
            runtimeInstanceCapacity,
            runtimeFallback);
        textureBindings.resize(textureBindings.size() + runtimePBRCapacity * 5, runtimeFallback);

        for (const PendingCustomTexture& pendingTexture : pendingCustomTextures)
        {
            const int globalTextureIndex = static_cast<int>(textureBindings.size());
            auto& payload = m_GlobalCustomMaterialParamData[pendingTexture.payloadIndex];
            if (pendingTexture.textureSlot < 4)
                payload.textureIndices[pendingTexture.textureSlot] = globalTextureIndex;
            else
                payload.values[5][pendingTexture.textureSlot - 4] = static_cast<float>(globalTextureIndex);
            appendTextureSlot(*pendingTexture.material, "custom", pendingTexture.texture, albedoFallback);
        }
        if (!IsBindlessTextureCountSupported(textureBindings.size()))
        {
            VANS_LOG_ERROR("[PreparePBRMaterialData] Bindless texture heap overflow: requested="
                << textureBindings.size() << ", capacity="
                << MAX_BINDLESS_TEXTURES << ". Excess descriptors will not be submitted.");
            textureBindings.resize(MAX_BINDLESS_TEXTURES);
        }

        for (auto* rawMaterial : materials)
        {
            auto* material = static_cast<VansMaterial*>(rawMaterial);
            if (material->m_MaterialType == VAN_DECAL)
            {
                material->m_CustomMaterialPayload.textureIndices =
                    m_GlobalCustomMaterialParamData[material->m_MaterialIndex].textureIndices;
            }
        }
        const auto aligned = [&](bool enabled, const auto& data) {
            return data.size() == (enabled ? m_GlobalPBRParamData.size() : 0u);
        };
        if (!aligned(m_LightingFeatures.cloth, m_GlobalClothParamData) ||
            !aligned(m_LeafPayloads, m_GlobalTreeLeafParamData) || !aligned(m_LightingFeatures.skin, m_GlobalSkinParamData))
            throw std::runtime_error("Material extension table lost PBR index alignment");
        ResetSkinProfileLUTCache();
        if (m_SkinProfileLUTArray)
        {
            for (const auto& [payloadIndex, skin] : skinMaterialPayloads)
            {
                if (payloadIndex < 0 ||
                    payloadIndex >= static_cast<int>(m_GlobalSkinParamData.size()) ||
                    skin == nullptr)
                {
                    continue;
                }

                VansSkinGPUParam& payload = m_GlobalSkinParamData[payloadIndex];
                ResolveSkinProfileLUTForMaterial(*skin, payload, &maintenance);
            }
        }
        VANS_LOG("[PreparePBRMaterialData] assets=" << materialCount
            << ", pbrPayloads=" << m_GlobalPBRParamData.size()
            << ", skinPayloads=" << m_GlobalSkinParamData.size()
            << ", bindlessTextures=" << textureBindings.size()
            << ", customPayloads=" << m_GlobalCustomMaterialParamData.size());

        if (std::find(textureBindings.begin(), textureBindings.end(), nullptr) != textureBindings.end())
            throw std::runtime_error("Bindless material texture has no usable fallback");
        InitializeGlobalTextureBindings(std::move(textureBindings));
        if (!GrowFramesAtIdle(device, framesInFlight, assets))
            throw std::runtime_error("Failed to create material frame buffers");
    }

    bool VansMaterialManager::GrowFramesAtIdle(VkDevice device, uint32_t count, VansSceneAssetRegistry& assets)
    {
        const auto& first = m_FrameMaterialBuffers.front();
        const bool extending = first.pbr.GetNativeBuffer() != VK_NULL_HANDLE;
        const VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        const VkBufferUsageFlags extension = storage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        const VkBufferUsageFlags material = extension | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT;
        for (uint32_t i = 0; i < count; ++i)
        {
            auto& frame = m_FrameMaterialBuffers.at(i);
            if (frame.pbr.GetNativeBuffer()) continue;
            // During a live resize only the published buffers belong to this thread.
            const auto seed = [&](VansVKBuffer FrameMaterialBuffers::*field, const auto& source, VkBufferUsageFlags usage) {
                const auto& old = first.*field;
                if (extending && !old.GetNativeBuffer()) return true;
                auto& buffer = frame.*field;
                const VkDeviceSize bytes = extending ? old.GetBufferSize() : source.size() * sizeof(source.front());
                const void* data = extending ? old.GetMappedPtr() : static_cast<const void*>(source.data());
                return buffer.CreatVulkanBuffer(device, std::max<VkDeviceSize>(bytes, sizeof(source.front())),
                    VK_FORMAT_R32_SFLOAT, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
                    buffer.PersistentMap() && (!bytes || buffer.SetBufferData(data, 0, bytes));
            };
            if (seed(&FrameMaterialBuffers::pbr, m_GlobalPBRParamData, material) &&
                (!m_LightingFeatures.cloth || seed(&FrameMaterialBuffers::cloth, m_GlobalClothParamData, extension)) &&
                ((!extending && m_GlobalHairParamData.empty()) || seed(&FrameMaterialBuffers::hair, m_GlobalHairParamData, storage)) &&
                (!m_LeafPayloads || seed(&FrameMaterialBuffers::treeLeaf, m_GlobalTreeLeafParamData, extension)) &&
                (!m_LightingFeatures.skin || seed(&FrameMaterialBuffers::skin, m_GlobalSkinParamData, extension)) &&
                seed(&FrameMaterialBuffers::custom, m_GlobalCustomMaterialParamData, material)) continue;
            TrimFramesAtIdle(device, extending ? i : 0);
            return false;
        }
        if (extending && first.hair.GetNativeBuffer())
            for (auto* asset : assets.GetMaterials())
                if (auto* hair = dynamic_cast<VansHairMaterial*>(asset)) hair->BindFrameBuffers(*this);
        return true;
    }

    void VansMaterialManager::TrimFramesAtIdle(VkDevice device, uint32_t count)
    {
        for (auto i = count; i < m_FrameMaterialBuffers.size(); ++i)
        {
            auto& frame = m_FrameMaterialBuffers[i];
            frame.uploaded = {};
            for (auto* buffer : { &frame.pbr, &frame.cloth, &frame.hair, &frame.treeLeaf, &frame.skin, &frame.custom })
                if (buffer->GetNativeBuffer()) buffer->DestroyVulkanBuffer(device);
        }
    }

    void VansMaterialManager::WriteGlobalDescriptorBindings(VansVKDescriptorManager& descriptors,
        VkDescriptorSet globalSet, std::uint32_t slot) const
    {
        const auto& frame = m_FrameMaterialBuffers.at(slot);
        const auto writeBuffer = [&](std::uint32_t binding, const VansVKBuffer& buffer)
        {
            descriptors.WriteBufferDescriptor(globalSet, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()}});
        };
        writeBuffer(GLOBAL_BINDING_MATERIAL_SSBO, frame.pbr);
        writeBuffer(GLOBAL_BINDING_CUSTOM_MATERIAL_SSBO, frame.custom);
        if (m_LightingFeatures.cloth) writeBuffer(GLOBAL_BINDING_CLOTH_MATERIAL_SSBO, frame.cloth);
        if (m_LeafPayloads) writeBuffer(GLOBAL_BINDING_TREE_LEAF_MATERIAL_SSBO, frame.treeLeaf);
        if (m_LightingFeatures.skin) writeBuffer(GLOBAL_BINDING_SKIN_MATERIAL_SSBO, frame.skin);

        const auto writeLookup = [&](std::uint32_t binding, VansVKImage& image)
        {
            descriptors.WriteImageDescriptor(globalSet, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        };
        writeLookup(GLOBAL_BINDING_BRDF_LUT, m_BRDFIntegralLUT->GetImage());
        if (m_SkinProfileLUTArray)
        {
            writeLookup(GLOBAL_BINDING_SKIN_BSDF_LUT, m_SkinBSDFLUT->GetImage());
            writeLookup(GLOBAL_BINDING_SKIN_PROFILE_LUT_ARRAY, m_SkinProfileLUTArray->GetImage());
        }
        if (m_LightingFeatures.cloth)
        {
            writeLookup(GLOBAL_BINDING_CLOTH_BRDF_LUT, m_ClothBRDFLUT->GetImage());
            writeLookup(GLOBAL_BINDING_CLOTH_LIGHTING_LUT, m_ClothLightingLUT->GetImage());
        }
        if (m_GrassEnergyLUT) writeLookup(GLOBAL_BINDING_GRASS_ENERGY_LUT, m_GrassEnergyLUT->GetImage());
    }

    VkDescriptorBufferInfo VansMaterialManager::HairMaterialBinding(std::uint32_t slot) const
    {
        const auto& hair = m_FrameMaterialBuffers.at(slot).hair;
        return {hair.GetNativeBuffer(), 0, hair.GetBufferSize()};
    }

}
