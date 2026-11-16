#include "VansMaterialLiveEditService.h"

#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansAssetMeta.h"
#include "../../AssetCore/VansAssetReference.h"
#include "../../AssetCore/VansMaterialAuthoringAsset.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../RenderCore/VansMaterial.h"
#include "../../RenderCore/VansGraphicsDevice.h"
#include "../../RenderCore/VansRenderThreadTransaction.h"
#include "../../RenderCore/VansScene.h"
#include "../../RenderCore/SceneBuild/VansSceneProjectResourceBuilder.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <cctype>
#include <type_traits>
#include <unordered_map>
#include <variant>

namespace VansGraphics
{
namespace
{
using FixedTextureAccess = VansSceneProjectResourceBuilder::FixedTextureAccess;

VansMaterialParameterValue ToMaterialParameterValue(const Vans::EditorAPI::PropertyValue& value)
{
	return std::visit([](const auto& typedValue) -> VansMaterialParameterValue
		{
			using T = std::decay_t<decltype(typedValue)>;
			if constexpr (std::is_same_v<T, std::monostate>)
				return std::monostate{};
			else if constexpr (std::is_same_v<T, Vans::EditorAPI::Vec2>)
				return glm::vec2(typedValue.x, typedValue.y);
			else if constexpr (std::is_same_v<T, Vans::EditorAPI::Vec3>)
				return glm::vec3(typedValue.x, typedValue.y, typedValue.z);
			else if constexpr (std::is_same_v<T, Vans::EditorAPI::Vec4>)
				return glm::vec4(typedValue.x, typedValue.y, typedValue.z, typedValue.w);
			else
				return typedValue;
		}, value);
}

std::string NormalizeSlotName(std::string value)
{
	std::transform(value.begin(), value.end(), value.begin(),
		[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	const std::string suffix = "_texture";
	if (value.size() > suffix.size() &&
		value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0)
		value.resize(value.size() - suffix.size());
	return value;
}

const char* DefaultTextureForSlot(const std::string& slot)
{
	if (slot == "normal")
		return "defaultNormal";
	if (slot == "metal" || slot == "metallic")
		return "defaultMetal";
	if (slot == "roughness")
		return "defaultRoughness";
	if (slot == "cavity" || slot == "specular")
		return "defaultSkinCavity";
	if (slot == "sss_mask" || slot == "sssmask" ||
		slot == "subsurface_mask" || slot == "scatter_mask" ||
		slot == "thickness" || slot == "transmission" || slot == "thinness")
		return "defaultSkinMask";
	if (slot == "ao" || slot == "occlusion" ||
		slot == "ambient_occlusion")
		return "defaultAo";
	return "defaultAlbedo";
}

VansMaterial* FindRuntimeMaterial(VansScene& scene, const std::string& materialName)
{
	if (materialName.empty())
		return nullptr;
	return static_cast<VansMaterial*>(scene.FindMaterialAsset(materialName));
}

std::unordered_map<std::string, int>::iterator FindCustomTextureSlot(
	VansMaterial& material,
	const std::string& normalizedSlot)
{
	for (auto it = material.m_CustomTextureSlots.begin();
		it != material.m_CustomTextureSlots.end();
		++it)
	{
		if (NormalizeSlotName(it->first) == normalizedSlot)
			return it;
	}
	return material.m_CustomTextureSlots.end();
}

int MaterialGlobalTextureBaseIndex(VansMaterial& material)
{
	if (auto* pbr = dynamic_cast<VansPBRMaterial*>(&material))
		return pbr->m_MaterialIndex * 5;
	if (auto* emissive = dynamic_cast<VansEmissiveMaterial*>(&material))
		return emissive->m_MaterialIndex * 5;

	if (auto* sss = dynamic_cast<VansSubsurfaceMaterial*>(&material))
		return sss->m_MaterialIndex * 5;
	if (auto* skin = dynamic_cast<VansSkinMaterial*>(&material))
		return skin->m_MaterialIndex * 5;
	return -1;
}

int StandardBindlessSlotIndexForMaterial(VansMaterial& material, const std::string& slot)
{
	if (material.m_MaterialType == VansMaterialType::VAN_SKIN)
	{
		if (slot == "basecolor" || slot == "base_color" || slot == "albedo" ||
			slot == "diffuse" || slot == "color")
			return 0;
		if (slot == "normal")
			return 1;
		if (slot == "cavity" || slot == "specular" || slot == "ao" || slot == "occlusion")
			return 2;
		if (slot == "roughness")
			return 3;
		if (slot == "sss_mask" || slot == "sssmask" || slot == "subsurface_mask" || slot == "scatter_mask")
			return 4;
		return -1;
	}
	if (slot == "basecolor" || slot == "base_color" || slot == "albedo" ||
		slot == "diffuse" || slot == "color")
		return 0;
	if (slot == "normal")
		return 1;
	if (slot == "metal" || slot == "metallic" || slot == "thickness")
		return 2;
	if (slot == "roughness")
		return 3;
	if (slot == "ao" || slot == "occlusion" || slot == "emissive" || slot == "mask")
		return 4;

	return -1;
}

struct TextureBindingWrites
{
    std::vector<std::pair<VansTexture**, VansTexture*>> pointers;
    std::vector<std::pair<std::string*, std::string>> names;
    std::vector<std::pair<std::size_t, VansTexture*>> bindless;

    void Set(VansTexture*& target, VansTexture* texture) { pointers.emplace_back(&target, texture); }
};

bool StageMaterialTexturePointer(VansMaterial& material, const std::string& slot, VansTexture* texture,
    TextureBindingWrites& writes)
{
	if (auto* pbr = dynamic_cast<VansPBRMaterial*>(&material))
	{
		if (slot == "basecolor" || slot == "base_color" || slot == "albedo" || slot == "diffuse" || slot == "color")
			writes.Set(pbr->m_BaseColorTexture, texture);
		else if (slot == "normal")
			writes.Set(pbr->m_NormalTexture, texture);
		else if (slot == "metal" || slot == "metallic")
			writes.Set(pbr->m_MetalTexture, texture);
		else if (slot == "roughness")
			writes.Set(pbr->m_RoughnessTexture, texture);
		else if (slot == "ao" || slot == "occlusion")
			writes.Set(pbr->m_AoTexture, texture);
		else
			return false;
		return true;
	}
	if (auto* emissive = dynamic_cast<VansEmissiveMaterial*>(&material))
	{
		if (material.m_MaterialType == VansMaterialType::VAN_EMISSIVE)
		{
			if (slot == "emissive" || slot == "basecolor" || slot == "albedo" || slot == "diffuse" || slot == "color")
				writes.Set(emissive->m_EmissiveTexture, texture);
			else
				return false;
		}
		else if (slot == "basecolor" || slot == "albedo" || slot == "diffuse" || slot == "color")
			writes.Set(emissive->m_BaseColorTexture, texture);
		else if (slot == "normal")
			writes.Set(emissive->m_NormalTexture, texture);
		else if (slot == "metal" || slot == "metallic")
			writes.Set(emissive->m_MetalTexture, texture);
		else if (slot == "roughness")
			writes.Set(emissive->m_RoughnessTexture, texture);
		else if (slot == "emissive" || slot == "mask")
			writes.Set(emissive->m_EmissiveTexture, texture);
		else
			return false;
		return true;
	}
	if (auto* skin = dynamic_cast<VansSkinMaterial*>(&material))
	{
		if (slot == "basecolor" || slot == "albedo" || slot == "diffuse")
			writes.Set(skin->m_BaseColorTexture, texture);
		else if (slot == "normal")
			writes.Set(skin->m_NormalTexture, texture);
		else if (slot == "roughness")
			writes.Set(skin->m_RoughnessTexture, texture);
		else if (slot == "cavity" || slot == "specular" || slot == "ao" || slot == "occlusion")
			writes.Set(skin->m_CavityTexture, texture);
		else if (slot == "scatter_mask" || slot == "scattermask" || slot == "sss_mask" || slot == "sssmask" || slot == "subsurface_mask")
			writes.Set(skin->m_ScatterMaskTexture, texture);
		else if (slot == "thickness" || slot == "transmission" || slot == "thinness")
			writes.Set(skin->m_ThicknessTexture, texture);
		else
			return false;
		return true;
	}
	if (auto* hair = dynamic_cast<VansHairMaterial*>(&material))
	{
		if (slot == "basecolor")
			writes.Set(hair->m_AlbedoTexture, texture);
		else if (slot == "alpha")
			writes.Set(hair->m_AlphaTexture, texture);
		else if (slot == "normal")
			writes.Set(hair->m_NormalTexture, texture);
		else if (slot == "roughness")
			writes.Set(hair->m_RoughnessTexture, texture);
		else if (slot == "ao")
			writes.Set(hair->m_AOTexture, texture);
		else if (slot == "flow")
			writes.Set(hair->m_FlowTexture, texture);
		else
			return false;
		return true;
	}
	if (auto* sss = dynamic_cast<VansSubsurfaceMaterial*>(&material))
	{
		if (slot == "basecolor" || slot == "albedo" || slot == "diffuse")
			writes.Set(sss->m_BaseColorTexture, texture);
		else if (slot == "normal")
			writes.Set(sss->m_NormalTexture, texture);
		else if (slot == "thickness")
			writes.Set(sss->m_ThicknessTexture, texture);
		else if (slot == "roughness")
			writes.Set(sss->m_RoughnessTexture, texture);
		else
			return false;
		return true;
	}
	if (auto* grass = dynamic_cast<VansGrassMaterial*>(&material))
	{
		if (slot == "basecolor" || slot == "albedo" || slot == "diffuse")
			writes.Set(grass->m_AlbedoTexture, texture);
		else if (slot == "normal")
			writes.Set(grass->m_NormalTexture, texture);
		else if (slot == "roughness")
			writes.Set(grass->m_RoughnessTexture, texture);
		else if (slot == "translucency")
			writes.Set(grass->m_TranslucencyTexture, texture);
		else if (slot == "ao" || slot == "occlusion")
			writes.Set(grass->m_AOTexture, texture);
		else
			return false;
		return true;
	}
	if (auto* glass = dynamic_cast<VansTransmissionMaterial*>(&material))
	{
		if (slot == "basecolor" || slot == "albedo" || slot == "diffuse")
		{
			writes.Set(glass->m_BaseColorTexture, texture);
			writes.Set(glass->m_CustomTextures.at("baseColor"), texture);
		}
		else if (slot == "normal")
		{
			writes.Set(glass->m_NormalTexture, texture);
			writes.Set(glass->m_CustomTextures.at("normal"), texture);
		}
		else if (slot == "roughness")
		{
			writes.Set(glass->m_RoughnessTexture, texture);
			writes.Set(glass->m_CustomTextures.at("roughness"), texture);
		}
		else if (slot == "thickness")
		{
			writes.Set(glass->m_ThicknessTexture, texture);
			writes.Set(glass->m_CustomTextures.at("thickness"), texture);
		}
		else if (slot == "reflection")
		{
			writes.Set(glass->m_ReflectionTexture, texture);
			writes.Set(glass->m_CustomTextures.at("reflection"), texture);
		}
		else
			return false;
		return true;
	}
    if (auto* trans = dynamic_cast<VansTransparentMaterial*>(&material))
    {
        for (std::size_t i = 0; i < trans->m_TransparentTextureMap.size(); ++i)
        {
            auto& [name, textureName] = trans->m_TransparentTextureMap[i];
            if (NormalizeSlotName(name) != slot)
                continue;
            if (!texture || i >= trans->m_TransparentTextures.size())
                return false;
            writes.Set(trans->m_TransparentTextures[i], texture);
            writes.names.emplace_back(&textureName, texture->m_AssetName);
            return true;
        }
        return false;
    }

	auto slotIt = FindCustomTextureSlot(material, slot);
    if (slotIt == material.m_CustomTextureSlots.end())
        return false;
    auto target = material.m_CustomTextures.find(slotIt->first);
    if (target == material.m_CustomTextures.end())
        return false;
    writes.Set(target->second, texture);
    return true;
}

struct FixedTextureEdit
{
    std::string slot;
    std::string guid;
    bool custom = false;
};

bool StageBindlessBindings(VansMaterial& material, const std::string& slot, bool custom,
    VansTexture* texture, VansMaterialManager& manager, TextureBindingWrites& writes)
{
    const auto stage = [&](int index)
    {
        if (index < 0)
            return true;
        if (!manager.HasGlobalBindlessSlot(static_cast<std::size_t>(index)))
            return false;
        writes.bindless.emplace_back(index, texture);
        return true;
    };
    if (custom || material.m_MaterialType == VAN_PBR_TRANSMISSION || material.m_MaterialType == VAN_DECAL ||
        material.m_MaterialType == VAN_CUSTOM_SHADER)
    {
        const auto found = FindCustomTextureSlot(material, slot);
        if (found == material.m_CustomTextureSlots.end())
            return false;
        const int index = manager.FindCustomTextureBindingIndex(material, found->second);
        return index >= 0 && stage(index);
    }
    const int first = MaterialGlobalTextureBaseIndex(material);
    if (first < 0)
        return true;
    if (material.m_MaterialType == VAN_EMISSIVE)
    {
        for (int i = 0; i < 5; ++i)
            if (!stage(first + i))
                return false;
        return true;
    }
    const auto index = StandardBindlessSlotIndexForMaterial(material, slot);
    if (index < 0)
        return true;
    if (material.m_MaterialType == VAN_SUBSURFACE && index == 0 && !stage(first + 4))
        return false;
    return stage(first + index);
}

bool ApplyTextureBatch(VansScene& scene, VansMaterial& material, const std::vector<FixedTextureEdit>& edits,
    FixedTextureAccess access)
{
    auto* manager = scene.GetMaterialManager();
    if (!manager || edits.empty())
        return false;
    TextureBindingWrites writes;
    for (const auto& edit : edits)
    {
        const auto slot = NormalizeSlotName(edit.slot);
        const auto* fallback = DefaultTextureForSlot(slot);
        if ((material.m_MaterialType == VAN_PBR_TRANSMISSION || material.m_MaterialType == VAN_SUBSURFACE) &&
            (slot == "thickness" || slot == "reflection"))
            fallback = "defaultAo";
        if (material.m_MaterialType == VAN_SKIN && (slot == "ao" || slot == "occlusion"))
            fallback = "defaultSkinCavity";
        const bool optionalHairFlow = material.m_MaterialType == VAN_HAIR && slot == "flow" && edit.guid.empty();
        if (material.m_MaterialType == VAN_HAIR && slot == "alpha" && edit.guid.empty())
            return false;
        auto* texture = optionalHairFlow ? nullptr : edit.guid.empty() ?
            scene.ResolveTextureAssetOrDefault(nullptr, fallback) :
            VansSceneProjectResourceBuilder::ResolveFixedTextureForBinding(scene, edit.guid, access);
        if (!texture && !optionalHairFlow)
            return false;
        if (edit.custom)
        {
            const auto found = FindCustomTextureSlot(material, slot);
            if (found == material.m_CustomTextureSlots.end())
                return false;
            const auto target = material.m_CustomTextures.find(found->first);
            if (target == material.m_CustomTextures.end())
                return false;
            writes.Set(target->second, texture);
        }
        else if (!StageMaterialTexturePointer(material, slot, texture, writes))
            return false;
        if (!StageBindlessBindings(material, slot, edit.custom, texture, *manager, writes))
            return false;
    }

    for (const auto& [target, texture] : writes.pointers)
        *target = texture;
    for (auto& [target, name] : writes.names)
        *target = std::move(name);
    for (const auto& [index, texture] : writes.bindless)
        manager->ReplaceGlobalBindlessTexture(index, texture);
    if (auto* skin = dynamic_cast<VansSkinMaterial*>(&material))
        for (const auto& edit : edits)
        {
            const auto slot = NormalizeSlotName(edit.slot);
            if (slot == "thickness" || slot == "transmission" || slot == "thinness")
                skin->m_SkinParams.profileLUT.y = edit.guid.empty() ? 0.0f : 1.0f;
        }
    material.RefreshOwnedTextureDescriptorsAtIdle();
    if (material.m_MaterialType == VAN_SKIN || material.m_MaterialType == VAN_PBR)
        manager->FlushMaterialPayload(material);
    // 现有专用材质与外部预览可借用纹理指针，沿用项目驻留保护。
    for (const auto& edit : edits)
        if (!edit.guid.empty())
            scene.FindTextureAssetByGuid(edit.guid);
    return true;
}

bool ApplyClothTextureEdits(VansScene& scene, VansClothMaterial& cloth,
    const std::vector<Vans::EditorAPI::RuntimeMaterialTextureEdit>& edits,
    Vans::VansClothAlphaMode targetAlphaMode, FixedTextureAccess access)
{
    static constexpr std::array<VansTexture* VansClothMaterial::*, 7> members{
        &VansClothMaterial::m_BaseColorTexture, &VansClothMaterial::m_NormalTexture,
        &VansClothMaterial::m_RoughnessTexture, &VansClothMaterial::m_AoTexture,
        &VansClothMaterial::m_SheenMaskTexture, &VansClothMaterial::m_FiberDirectionTexture,
        &VansClothMaterial::m_OpacityTexture};
    static_assert(members.size() == Vans::VansClothTextureSlots.size());
    auto* manager = scene.GetMaterialManager();
    const int index = cloth.GetGlobalMaterialIndex();
    if (!manager || index < 0 || index >= static_cast<int>(manager->m_GlobalClothParamData.size()) ||
        index >= static_cast<int>(manager->m_GlobalPBRParamData.size()) ||
        !manager->HasGlobalBindlessSlot(static_cast<size_t>(index) * 5 + 4)) return false;
    std::array<VansTexture*, members.size()> previous{}, replacements{};
    std::array<bool, members.size()> selected{};
    for (size_t i = 0; i < members.size(); ++i) previous[i] = replacements[i] = cloth.*members[i];
    // Resolve and validate the complete edit before publishing any pointer.
    for (const auto& edit : edits)
    {
        const auto found = std::find(Vans::VansClothTextureSlots.begin(), Vans::VansClothTextureSlots.end(), edit.slot);
        if (found == Vans::VansClothTextureSlots.end()) return false;
        const size_t slotIndex = static_cast<size_t>(found - Vans::VansClothTextureSlots.begin());
        if (selected[slotIndex]) return false;
        selected[slotIndex] = true;
        VansTexture* replacement = nullptr;
        if (edit.textureGuid.empty())
        {
            if (edit.slot != "opacity" && edit.slot != "fiberDirection")
                replacement = scene.ResolveTextureAssetOrDefault(nullptr,
                    edit.slot == "sheenMask" ? "defaultAo" : DefaultTextureForSlot(edit.slot));
        }
        else
        {
            Vans::VansAssetGuid guid;
            if (!Vans::VansAssetGuid::TryParse(edit.textureGuid, guid)) return false;
            auto* database = Vans::VansProjectManager::Get().GetAssetDatabase();
            const auto record = database ? database->Find(guid) : std::nullopt;
            if (!record || record->type != Vans::VansAssetType::Texture || record->state == Vans::VansAssetState::Missing)
                return false;
            const auto meta = Vans::VansProjectManager::Get().GetAssetObjectRepository()
                .ResolveLatest<Vans::VansAssetMeta>(guid);
            std::string error;
            if (!meta || !Vans::ValidateClothTextureImport(edit.slot, *meta, error))
            {
                VANS_LOG_ERROR("[Cloth] Texture edit rejected for " << edit.slot << " (" << edit.textureGuid << "): " <<
                    (meta ? error : "texture import metadata is not published"));
                return false;
            }
            replacement = VansSceneProjectResourceBuilder::ResolveFixedTextureForBinding(scene, edit.textureGuid, access);
            if (!replacement)
                return false;
        }
        if (!replacement && edit.slot != "opacity" && edit.slot != "fiberDirection") return false;
        replacements[slotIndex] = replacement;
    }
    if (targetAlphaMode == Vans::VansClothAlphaMode::Mask && !replacements.back()) return false;
    if (replacements == previous) return true;
    VANS_ASSERT_RENDER_THREAD();
    // The owning RenderThread maintenance transaction has already retired GPU
    // work. Repeating WaitForIdle here would stall the same batch twice.
    for (size_t i = 0; i < members.size(); ++i) cloth.*members[i] = replacements[i];
    if ((!cloth.m_ClothOwnedDescSets.empty() && !cloth.RefreshClothTextureDescriptors()) ||
        !manager->FlushMaterialPayload(cloth))
    {
        for (size_t i = 0; i < members.size(); ++i) cloth.*members[i] = previous[i];
        return false;
    }
    for (size_t i = 0; i < members.size(); ++i)
    {
        if (replacements[i] == previous[i]) continue;
        const std::string slot = Vans::VansClothTextureSlots[i];
        const int bindless = StandardBindlessSlotIndexForMaterial(cloth, slot);
        if (bindless >= 0)
            manager->ReplaceGlobalBindlessTexture(static_cast<size_t>(index * 5 + bindless),
                replacements[i]);
        if (slot == "basecolor")
            manager->ReplaceGlobalBindlessTexture(static_cast<size_t>(index * 5 + 2),
                replacements[i]);
    }
    scene.RefreshClothLightingTextures(cloth);
    for (const auto& edit : edits)
        if (!edit.textureGuid.empty())
            scene.FindTextureAssetByGuid(edit.textureGuid);
    return true;
}

using TextureSlots = std::vector<std::pair<std::string, std::string>>;

bool ReadTextureSlots(const Vans::VansSerializedValue& group, TextureSlots& slots)
{
    std::unordered_set<std::string> names;
    const auto append = [&](const std::string& slot, const Vans::VansSerializedValue& reference)
    {
        Vans::VansAssetGuid guid;
        if (slot.empty() || !names.insert(NormalizeSlotName(slot)).second ||
            !Vans::TryReadAssetGuidReference(reference, guid))
            return false;
        slots.emplace_back(slot, guid.ToString());
        return true;
    };
    if (group.kind == Vans::VansSerializedValue::Kind::Object)
    {
        for (const auto& [slot, reference] : group.objectFields)
            if (!append(slot, reference))
                return false;
    }
    else if (group.kind == Vans::VansSerializedValue::Kind::Array)
    {
        for (const auto& entry : group.arrayItems)
        {
            const auto* reference = Vans::FindObjectField(entry, "texture");
            if (!reference || !append(Vans::ReadSerializedStringField(entry, "slot"), *reference))
                return false;
        }
    }
    return true;
}

bool AppendFixedTextureEdits(const Vans::VansSerializedValue& before, const Vans::VansSerializedValue& after,
    bool custom, bool ordered, std::vector<FixedTextureEdit>& edits, std::string& error)
{
    if (Vans::SerializedValuesEqual(before, after))
        return true;
    TextureSlots oldSlots, newSlots;
    if (!ReadTextureSlots(before, oldSlots) || !ReadTextureSlots(after, newSlots))
    {
        error = "Material texture slots must identify unique valid assets";
        return false;
    }
    if (ordered && (oldSlots.size() != newSlots.size() ||
        !std::equal(oldSlots.begin(), oldSlots.end(), newSlots.begin(),
            [](const auto& first, const auto& second) { return first.first == second.first; })))
    {
        error = "Changing the ordered texture layout requires rebuilding the material's render nodes";
        return false;
    }
    for (const auto& [slot, guid] : newSlots)
    {
        const auto found = std::find_if(oldSlots.begin(), oldSlots.end(),
            [&](const auto& current) { return NormalizeSlotName(current.first) == NormalizeSlotName(slot); });
        if (found == oldSlots.end() || found->second != guid)
            edits.push_back({slot, guid, custom});
    }
    for (const auto& [slot, guid] : oldSlots)
        if (std::none_of(newSlots.begin(), newSlots.end(),
            [&](const auto& next) { return NormalizeSlotName(next.first) == NormalizeSlotName(slot); }))
            edits.push_back({slot, {}, custom});
    return true;
}

class FixedMaterialTextureCommit final : public IVansRenderThreadTransaction
{
public:
    FixedMaterialTextureCommit(VansScene& scene, std::string materialGuid, VansMaterial& expected,
        std::vector<FixedTextureEdit> edits)
        : m_Scene(scene), m_MaterialGuid(std::move(materialGuid)), m_Expected(expected), m_Edits(std::move(edits))
    {
    }

    bool Execute(VansGraphicsDevice&) override
    {
        VANS_ASSERT_RENDER_THREAD();
        if (FindRuntimeMaterial(m_Scene, m_MaterialGuid) != &m_Expected)
            return false;
        if (auto* cloth = dynamic_cast<VansClothMaterial*>(&m_Expected))
        {
            std::vector<Vans::EditorAPI::RuntimeMaterialTextureEdit> edits;
            edits.reserve(m_Edits.size());
            for (const auto& edit : m_Edits)
            {
                if (edit.custom)
                    return false;
                edits.push_back({edit.slot, edit.guid});
            }
            if (!ApplyClothTextureEdits(m_Scene, *cloth, edits, cloth->m_Params.alphaMode, FixedTextureAccess::Prepared))
                return false;
        }
        else if (!ApplyTextureBatch(m_Scene, m_Expected, m_Edits, FixedTextureAccess::Prepared))
            return false;
        VANS_LOG("[MaterialLiveEdit] Applied fixed texture bindings material=" << m_MaterialGuid
            << " slots=" << m_Edits.size());
        return true;
    }

private:
    VansScene& m_Scene;
    std::string m_MaterialGuid;
    VansMaterial& m_Expected;
    std::vector<FixedTextureEdit> m_Edits;
};
}

std::unique_ptr<IVansRenderThreadTransaction> VansMaterialLiveEditService::PrepareFixedTextureBindings(
    VansScene& scene, const std::string& materialGuid, const Vans::VansMaterialAuthoringAsset& before,
    const Vans::VansMaterialAuthoringAsset& after, std::unordered_set<std::string>& textureGuids, std::string& error)
{
    auto* material = FindRuntimeMaterial(scene, materialGuid);
    if (!material)
        return {};
    if (before.materialType != after.materialType || !Vans::SerializedValuesEqual(before.shader, after.shader) ||
        !Vans::SerializedValuesEqual(before.shaderPasses, after.shaderPasses))
    {
        error = "Changing a material's shader layout requires rebuilding its render nodes";
        return {};
    }
    const bool ordered = material->m_MaterialType == VAN_TRANSPARENT;
    std::vector<FixedTextureEdit> edits;
    if (!AppendFixedTextureEdits(before.textures, after.textures, false, ordered, edits, error) ||
        !AppendFixedTextureEdits(before.customTextures, after.customTextures, true, false, edits, error) ||
        edits.empty())
        return {};
    for (const auto& edit : edits)
        if (!edit.guid.empty())
            textureGuids.insert(edit.guid);
    return std::make_unique<FixedMaterialTextureCommit>(scene, materialGuid, *material, std::move(edits));
}

bool VansMaterialLiveEditService::ApplyMaterialPreviewChange(
	VansScene* scene,
	const std::filesystem::path& assetPath,
	const std::vector<Vans::EditorAPI::RuntimeMaterialParameterEdit>& parameterEdits,
	const std::vector<Vans::EditorAPI::RuntimeMaterialTextureEdit>& textureEdits,
	std::optional<Vans::VansClothAlphaMode> pendingClothAlphaMode)
{
	if (!scene || (parameterEdits.empty() && textureEdits.empty())) return false;
	auto* database = Vans::VansProjectManager::Get().GetAssetDatabase();
	if (!database) return false;

	const auto record = database->Find(assetPath);
	if (!record) return false;
	const std::string materialName = record->guid.ToString();

	bool changed = false;
	for (const Vans::EditorAPI::RuntimeMaterialParameterEdit& edit : parameterEdits)
		changed |= ApplyMaterialParameter(scene, materialName, edit.parameterPath, edit.value);
	if (!textureEdits.empty())
		if (auto* cloth = dynamic_cast<VansClothMaterial*>(FindRuntimeMaterial(*scene, materialName)))
			return ApplyClothTextureEdits(*scene, *cloth, textureEdits,
                pendingClothAlphaMode.value_or(cloth->m_Params.alphaMode), FixedTextureAccess::AllowColdLoad);
    if (textureEdits.empty())
        return changed;
    auto* material = FindRuntimeMaterial(*scene, materialName);
    if (!material)
        return false;
    std::vector<FixedTextureEdit> edits;
    edits.reserve(textureEdits.size());
    for (const auto& edit : textureEdits)
        edits.push_back({edit.slot, edit.textureGuid});
    return ApplyTextureBatch(*scene, *material, edits, FixedTextureAccess::AllowColdLoad);
}

bool VansMaterialLiveEditService::ApplyMaterialParameter(
	VansScene* scene,
	const std::string& materialName,
	const std::string& parameterPath,
	const Vans::EditorAPI::PropertyValue& value)
{
	if (!scene || materialName.empty()) return false;

	VansMaterial* material = nullptr;
	for (VansAsset* asset : scene->GetMaterialAssets())
	{
		if (asset && asset->m_AssetName == materialName)
		{
			material = dynamic_cast<VansMaterial*>(asset);
			break;
		}
	}
	if (!material) return false;
	VansMaterialManager* materialManager = scene->GetMaterialManager();
	return materialManager && materialManager->ApplyMaterialParameter(
		*material,
		parameterPath,
		ToMaterialParameterValue(value));
}

}

