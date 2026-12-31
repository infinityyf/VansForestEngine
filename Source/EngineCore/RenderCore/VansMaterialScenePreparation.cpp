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
        std::vector<VansTexture*> textureBindings;
        std::vector<std::pair<int, VansSkinInputs*>> skinMaterialPayloads;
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
            material->SetGlobalMaterialIndex(payloadIndex);
            auto payload = material->m_CustomMaterialPayload;
            payload.textureIndices = glm::ivec4(-1);
            m_GlobalCustomMaterialParamData.push_back(payload);
        };
        for (int materialIndex = 0; materialIndex < materialCount; ++materialIndex)
        {
            auto material = static_cast<VansMaterial*>(materials[materialIndex]);
            material->SetSampledTextureDependencies(VansMaterialTextureDomain::Bindless,{});
            if (material->m_Hair)
            {
                material->m_MaterialIndex = static_cast<int>(m_GlobalHairParamData.size());
                m_GlobalHairParamData.push_back(material->m_Hair.get()->BuildGPUParams());
            }
            else if (material->m_Lit)
            {
                VansLitInputs* pbr = material->m_Lit.get();
                int index = pbrMaterialIndex++;
                material->m_MaterialIndex = index;
                appendMaterial(pbr->m_BasePBRParam, pbr->m_TreeLeafParams);
                appendTextureSlot(*material, "baseColor", pbr->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", pbr->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "metal", pbr->m_MetalTexture, metalFallback);
                appendTextureSlot(*material, "roughness", pbr->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "ao", pbr->m_AoTexture, aoFallback);
            }
            else if (material->m_Emission && !material->m_Emission->lit)
            {
                VansEmissionInputs* emissive = material->m_Emission.get();
                material->m_MaterialIndex = pbrMaterialIndex++;
                appendMaterial(emissive->m_BasePBRParam);

                // Slots 1-4: not used by Emissive.frag but must be present to keep the 5-slot stride intact
                appendTextureSlot(*material, "emissive", emissive->m_EmissiveTexture, albedoFallback, 5);
            }
            else if (material->m_Emission)
            {
                VansEmissionInputs* emissive = material->m_Emission.get();
                material->m_MaterialIndex = pbrMaterialIndex++;
                appendMaterial(emissive->m_BasePBRParam);
                appendTextureSlot(*material, "baseColor", emissive->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", emissive->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "metal", emissive->m_MetalTexture, metalFallback);
                appendTextureSlot(*material, "roughness", emissive->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "emissive", emissive->m_EmissiveTexture, albedoFallback);
            }
            else if (material->m_Glass || material->HasPass(VansPass::DECAL_MODIFIER))
            {
                appendCustomMaterialData(material);
            }
            else if (material->m_Subsurface)
            {
                VansSubsurfaceInputs* sss = material->m_Subsurface.get();
                material->m_MaterialIndex = pbrMaterialIndex++;
                appendMaterial(sss->m_BasePBRParam);
                appendTextureSlot(*material, "baseColor", sss->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", sss->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "thickness", sss->m_ThicknessTexture, aoFallback);
                appendTextureSlot(*material, "roughness", sss->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "baseColor", sss->m_BaseColorTexture, albedoFallback);
            }
            else if (material->m_Cloth)
            {
                VansClothInputs* cloth = material->m_Cloth.get();
                // Binary16 represents every integer through 2048 exactly. Reject only
                // Cloth indices outside that continuous range, before publishing them.
                if (pbrMaterialIndex > 2048)
                    throw std::runtime_error("Cloth material '" + material->m_AssetName +
                        "' exceeds the exact GBuffer R16F material index range [0, 2048]");
                material->m_MaterialIndex = pbrMaterialIndex++;
                appendMaterial(cloth->BuildBasePBRParam(), {}, cloth->BuildGPUParam());
                appendTextureSlot(*material, "baseColor", cloth->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", cloth->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "baseColor", cloth->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "roughness", cloth->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "ao", cloth->m_AoTexture, aoFallback);
            }
            else if (material->m_Skin)
            {
                VansSkinInputs* skin = material->m_Skin.get();
                // 没有持久节点的共享材质也可在脚本帧提交。纹理集只在资源准备期创建。
                if (!skin->m_SkinOwnedLayout) skin->BuildSkinTextureDescriptors();
                if (!skin->m_SkinOwnedLayout || skin->m_SkinOwnedDescSets.empty())
                    throw std::runtime_error("Skin texture descriptors unavailable: " + material->m_AssetName);
                material->m_MaterialIndex = pbrMaterialIndex++;
                appendMaterial(skin->m_BasePBRParam, {}, {}, skin->BuildGPUParam());
                skinMaterialPayloads.push_back({ material->m_MaterialIndex, skin });

                // Skin samples its dedicated Set 4 textures, but still reserves the
                // standard 5 bindless slots so later materialIndex * 5 lookups stay aligned.
                appendTextureSlot(*material, "baseColor", skin->m_BaseColorTexture, albedoFallback);
                appendTextureSlot(*material, "normal", skin->m_NormalTexture, normalFallback);
                appendTextureSlot(*material, "cavity", skin->m_CavityTexture, cavityFallback);
                appendTextureSlot(*material, "roughness", skin->m_RoughnessTexture, roughnessFallback);
                appendTextureSlot(*material, "scatterMask", skin->m_ScatterMaskTexture, scatterFallback);
            }
        }

        const std::size_t occupied = textureBindings.size() + AdditionalSurfaceSlots(materials);
        if (occupied > MAX_BINDLESS_TEXTURES)
            throw std::runtime_error("Material texture heap overflow: " + std::to_string(occupied));
        VansTexture* runtimeFallback = albedoFallback.texture;
        const auto runtimePBRCapacity = runtimeFallback
            ? std::min(runtimeInstanceCapacity, (MAX_BINDLESS_TEXTURES - occupied) / 5u) : 0u;
        ReserveGeneratedPbrRows(runtimePBRCapacity, runtimeFallback);
        textureBindings.resize(textureBindings.size() + runtimePBRCapacity * 5, runtimeFallback);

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
        if (std::find(textureBindings.begin(), textureBindings.end(), nullptr) != textureBindings.end())
            throw std::runtime_error("Bindless material texture has no usable fallback");
        InitializeGlobalTextureBindings(materials, std::move(textureBindings));
        VANS_LOG("[PreparePBRMaterialData] assets=" << materialCount
            << ", pbrPayloads=" << m_GlobalPBRParamData.size()
            << ", skinPayloads=" << m_GlobalSkinParamData.size()
            << ", bindlessTextures=" << m_GlobalBindlessTable.Textures().size()
            << ", generatedReserve=" << runtimePBRCapacity
            << ", surfaceBytes=" << m_SurfaceFields.size() * sizeof(std::uint32_t)
            << ", customPayloads=" << m_GlobalCustomMaterialParamData.size());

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
                return buffer.CreatVulkanBuffer(device, std::max<VkDeviceSize>(
                        !extending && field == &FrameMaterialBuffers::surfaceFields ?
                            std::min<VkDeviceSize>(128ull << 20, bytes + 65536) : bytes, sizeof(source.front())),
                    VK_FORMAT_R32_SFLOAT, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
                    buffer.PersistentMap() && (!bytes || buffer.SetBufferData(data, 0, bytes));
            };
            if (seed(&FrameMaterialBuffers::pbr, m_GlobalPBRParamData, material) &&
                (!m_LightingFeatures.cloth || seed(&FrameMaterialBuffers::cloth, m_GlobalClothParamData, extension)) &&
                ((!extending && m_GlobalHairParamData.empty()) || seed(&FrameMaterialBuffers::hair, m_GlobalHairParamData, storage)) &&
                (!m_LeafPayloads || seed(&FrameMaterialBuffers::treeLeaf, m_GlobalTreeLeafParamData, extension)) &&
                (!m_LightingFeatures.skin || seed(&FrameMaterialBuffers::skin, m_GlobalSkinParamData, extension)) &&
                seed(&FrameMaterialBuffers::custom, m_GlobalCustomMaterialParamData, material) &&
                seed(&FrameMaterialBuffers::surfaceFields, m_SurfaceFields, storage)) continue;
            TrimFramesAtIdle(device, extending ? i : 0);
            return false;
        }
        if (extending && first.hair.GetNativeBuffer())
            for (auto* asset : assets.GetMaterials())
                if (auto* hair = static_cast<VansMaterial*>(asset)->m_Hair.get()) hair->BindFrameBuffers(*this);
        return true;
    }

    void VansMaterialManager::TrimFramesAtIdle(VkDevice device, uint32_t count)
    {
        for (auto i = count; i < m_FrameMaterialBuffers.size(); ++i)
        {
            auto& frame = m_FrameMaterialBuffers[i];
            frame.uploaded = {};
            for (auto* buffer : { &frame.pbr, &frame.cloth, &frame.hair, &frame.treeLeaf, &frame.skin, &frame.custom, &frame.surfaceFields })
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
        writeBuffer(GLOBAL_BINDING_SURFACE_FIELDS, frame.surfaceFields);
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
