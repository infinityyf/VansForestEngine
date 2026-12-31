#include "VansSceneMaterialBuilder.h"
#include "../VansRenderDiagnostics.h"
#include "../VansRenderNode.h"
#include "../VansRenderThreadTransaction.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../../SceneCore/VansSceneRenderNodeConfig.h"
#include "../../RuntimeCore/VansThreadContract.h"

#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../SceneCore/VansSceneProjectContext.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <array>
#include <vector>

namespace VansGraphics
{
	namespace
	{
		const Vans::VansSerializedValue& UnwrapMaterialValue(const Vans::VansSerializedValue& value)
		{
			if (value.kind == Vans::VansSerializedValue::Kind::Object)
			{
				if (const auto* valueField = Vans::FindObjectField(value, "value"))
					return *valueField;

				if (const auto* defaultField = Vans::FindObjectField(value, "default"))
					return *defaultField;
			}
			return value;
		}

		const Vans::VansSerializedValue* FindMaterialField(const Vans::VansSceneMaterialConfig& material, const char* key)
		{
			if (material.root.kind != Vans::VansSerializedValue::Kind::Object)
				return nullptr;

			if (const auto* direct = Vans::FindObjectField(material.root, key))
				return direct;

			if (const auto* params = Vans::FindObjectField(material.root, "parameters"))
			{
				if (const auto* parameter = Vans::FindObjectField(*params, key))
					return parameter;
			}

			return nullptr;
		}

		const Vans::VansSerializedValue* FindDirectMaterialField(const Vans::VansSceneMaterialConfig& material, const char* key)
		{
			return Vans::FindObjectField(material.root, key);
		}

		bool HasMaterialField(const Vans::VansSceneMaterialConfig& material, const char* key)
		{
			return FindMaterialField(material, key) != nullptr;
		}

		float ReadMaterialFloatField(const Vans::VansSceneMaterialConfig& material, const char* key, float fallback)
		{
			const Vans::VansSerializedValue* found = FindMaterialField(material, key);
			if (!found)
				return fallback;
			const Vans::VansSerializedValue& raw = UnwrapMaterialValue(*found);
			return static_cast<float>(Vans::ReadSerializedNumber(raw, fallback));
		}

		bool ReadMaterialBoolField(const Vans::VansSceneMaterialConfig& material, const char* key, bool fallback)
		{
			const Vans::VansSerializedValue* found = FindMaterialField(material, key);
			if (!found)
				return fallback;
			return Vans::ReadSerializedBool(UnwrapMaterialValue(*found), fallback);
		}

		std::string ReadMaterialStringField(const Vans::VansSceneMaterialConfig& material, const char* key, const std::string& fallback)
		{
			const Vans::VansSerializedValue* found = FindMaterialField(material, key);
			if (!found)
				return fallback;
			const Vans::VansSerializedValue& raw = UnwrapMaterialValue(*found);
			return Vans::ReadSerializedString(raw, fallback);
		}

		std::vector<std::string> ReadMaterialStringArrayField(
			const Vans::VansSceneMaterialConfig& material,
			const char* key)
		{
			const Vans::VansSerializedValue* found = FindMaterialField(material, key);
			if (!found)
				return {};
			const Vans::VansSerializedValue& raw = UnwrapMaterialValue(*found);
			if (raw.kind != Vans::VansSerializedValue::Kind::Array)
				return {};

			std::vector<std::string> result;
			result.reserve(raw.arrayItems.size());
			for (const Vans::VansSerializedValue& item : raw.arrayItems)
			{
				const std::string value = Vans::ReadSerializedString(item);
				if (!value.empty())
					result.push_back(value);
			}
			return result;
		}

		std::string ReadDirectStringField(const Vans::VansSceneMaterialConfig& material, const char* key, const std::string& fallback = {})
		{
			const Vans::VansSerializedValue* found = FindDirectMaterialField(material, key);
			return found ? Vans::ReadSerializedString(*found, fallback) : fallback;
		}

		glm::vec3 ReadMaterialVec3Field(const Vans::VansSceneMaterialConfig& material, const char* key, const glm::vec3& fallback)
		{
			const Vans::VansSerializedValue* found = FindMaterialField(material, key);
			if (!found)
				return fallback;
			const Vans::VansSerializedValue& raw = UnwrapMaterialValue(*found);
			if (raw.kind != Vans::VansSerializedValue::Kind::Array || raw.arrayItems.size() < 3)
				return fallback;
			return glm::vec3(
				static_cast<float>(Vans::ReadSerializedNumber(raw.arrayItems[0], fallback.x)),
				static_cast<float>(Vans::ReadSerializedNumber(raw.arrayItems[1], fallback.y)),
				static_cast<float>(Vans::ReadSerializedNumber(raw.arrayItems[2], fallback.z)));
		}

	}

	VansMaterialType VansSceneMaterialBuilder::ParseMaterialType(
		const std::string& type,
		const std::string& materialName)
	{
		if (type == "pbr") return VansMaterialType::VAN_PBR;
		if (type == "tree") return VansMaterialType::VAN_PBR;
		if (type == "coat") return VansMaterialType::VAN_COAT;
		if (type == "transparent") return VansMaterialType::VAN_TRANSPARENT;
		if (type == "glass" || type == "transmission" || type == "pbr_transmission") return VansMaterialType::VAN_PBR_TRANSMISSION;
		if (type == "post_process") return VansMaterialType::VAN_POST_PROCESS;
		if (type == "deferred") return VansMaterialType::VAN_DEFERRED;
		if (type == "skin") return VansMaterialType::VAN_SKIN;
		if (type == "cloth") return VansMaterialType::VAN_CLOTH;
		if (type == "hair") return VansMaterialType::VAN_HAIR;
		if (type == "subsurface") return VansMaterialType::VAN_SUBSURFACE;
		if (type == "grass") return VansMaterialType::VAN_GRASS;
		if (type == "emissive") return VansMaterialType::VAN_EMISSIVE;
		if (type == "pbr_emissive" || type == "pbrEmissive") return VansMaterialType::VAN_PBR_EMISSIVE;
		if (type == "decal") return VansMaterialType::VAN_DECAL;
		if (type == "customShader" || type == "custom") return VansMaterialType::VAN_CUSTOM_SHADER;
		if (!type.empty())
			VANS_LOG_WARN("[ParseMaterialType] Material '" << materialName
				<< "': unknown type string '" << type << "', defaulting to pbr.");
		return VansMaterialType::VAN_PBR;
	}

	VansMaterial* VansSceneMaterialBuilder::CreateMaterialForType(VansMaterialType materialType)
	{
		switch (materialType)
		{
		case VansMaterialType::VAN_PBR:
		case VansMaterialType::VAN_COAT: return new VansPBRMaterial();
		case VansMaterialType::VAN_TRANSPARENT: return new VansTransparentMaterial();
		case VansMaterialType::VAN_PBR_TRANSMISSION: return new VansTransmissionMaterial();
		case VansMaterialType::VAN_POST_PROCESS: return new VansPostProcessMaterial();
		case VansMaterialType::VAN_DEFERRED: return new VansDeferredMaterial();
		case VansMaterialType::VAN_SKIN: return new VansSkinMaterial();
		case VansMaterialType::VAN_CLOTH: return new VansClothMaterial();
		case VansMaterialType::VAN_HAIR: return new VansHairMaterial();
		case VansMaterialType::VAN_SUBSURFACE: return new VansSubsurfaceMaterial();
		case VansMaterialType::VAN_GRASS: return new VansGrassMaterial();
		case VansMaterialType::VAN_EMISSIVE:
		case VansMaterialType::VAN_PBR_EMISSIVE: return new VansEmissiveMaterial();
		case VansMaterialType::VAN_DECAL: return new VansDecalMaterial();
		case VansMaterialType::VAN_CUSTOM_SHADER: return new VansMaterial();
		default: return new VansMaterial();
		}
	}

	const std::unordered_map<std::string, std::string>& VansSceneMaterialBuilder::GetDefaultMaterialPasses(
		VansMaterialType materialType)
	{
		using PassMap = std::unordered_map<std::string, std::string>;
		static const PassMap noPasses;
		static const std::unordered_map<VansMaterialType, PassMap> routes{
			{ VAN_PBR, {
				{ VansPass::GBUFFER, "Unlit" },
				{ VansPass::SHADOW, "Shadow" },
				{ VansPass::PUNCTUAL_SHADOW, "PunctualShadow" },
				{ VansPass::ROAD_DECAL_MODIFIER, "RoadDecal" },
			} },
			{ VAN_COAT, {
				{ VansPass::GBUFFER, "Unlit" },
				{ VansPass::SHADOW, "Shadow" },
				{ VansPass::PUNCTUAL_SHADOW, "PunctualShadow" },
			} },
			{ VAN_SKIN, {
				{ VansPass::GBUFFER, "Skin" },
				{ VansPass::SHADOW, "Shadow" },
				{ VansPass::PUNCTUAL_SHADOW, "PunctualShadow" },
			} },
			{ VAN_CLOTH, {
				{ VansPass::GBUFFER, "Cloth" },
				{ VansPass::SHADOW, "ClothShadow" },
				{ VansPass::PUNCTUAL_SHADOW, "ClothPunctualShadow" },
			} },
			{ VAN_HAIR, {
				{ VansPass::TRANSPARENCY_CAPTURE, "HairCapture" },
				{ VansPass::HAIR_QUERY_CAPTURE, "HairQueryCapture" },
				{ VansPass::HAIR_QUERY_CAPTURE_SKY, "HairQueryCaptureSky" },
				{ VansPass::HAIR_VISIBILITY, "HairVisibility" },
				{ VansPass::HAIR_LIGHTING, "HairLighting" },
				{ VansPass::HAIR_LIGHTING_SKY, "HairLightingSky" },
				{ VansPass::HAIR_LIGHTING_MEDIA, "HairLightingMedia" },
				{ VansPass::HAIR_LIGHTING_MEDIA_SKY, "HairLightingMediaSky" },
				{ VansPass::SHADOW, "HairShadow" },
				{ VansPass::PUNCTUAL_SHADOW, "HairPunctualShadow" },
			} },
			{ VAN_SUBSURFACE, {
				{ VansPass::GBUFFER, "Subsurface" },
				{ VansPass::SHADOW, "Shadow" },
				{ VansPass::PUNCTUAL_SHADOW, "PunctualShadow" },
			} },
			{ VAN_GRASS, {
				{ VansPass::GBUFFER, "GrassGBuffer" },
			} },
			{ VAN_TRANSPARENT, {
				{ VansPass::FORWARD_TRANSPARENT, "TransparentSimpleColor" },
				{ VansPass::TRANSPARENCY_CAPTURE, "SimpleColorCapture" },
			} },
			{ VAN_PBR_TRANSMISSION, {
				{ VansPass::FORWARD_TRANSPARENT, "TransmissionGlass" },
				{ VansPass::TRANSPARENCY_CAPTURE, "TransmissionGlassCapture" },
			} },
			{ VAN_DEFERRED, {
				{ VansPass::DEFERRED, "Deferred" },
				{ VansPass::THIN, "DeferredThin" },
#ifndef FOREST_SHIPPING
				{ VansPass::PROBE_VIEW, "DeferredProbe" },
#endif
			} },
			{ VAN_POST_PROCESS, {
				{ VansPass::POST_PROCESS, "Postprocess" },
			} },
			{ VAN_EMISSIVE, {
				{ VansPass::GBUFFER, "Emissive" },
			} },
			{ VAN_PBR_EMISSIVE, {
				{ VansPass::GBUFFER, "PBREmissive" },
				{ VansPass::SHADOW, "Shadow" },
				{ VansPass::PUNCTUAL_SHADOW, "PunctualShadow" },
			} },
			{ VAN_DECAL, {
				{ VansPass::DECAL_MODIFIER, "Decal" },
				{ VansPass::SPLINE_DECAL_MODIFIER, "SplineDecal" },
			} },
		};
		const auto found = routes.find(materialType);
		return found != routes.end() ? found->second : noPasses;
	}

	void VansSceneMaterialBuilder::PopulateMaterialPassShaders(
		VansMaterial* material,
		VansMaterialType materialType)
	{
		if (!material)
			return;

		const auto& programs = VansShaderManager::Get();
		for (const auto& [passName, shaderName] : GetDefaultMaterialPasses(materialType))
		{
			if (auto* shader = programs.FindGraphicsShader(shaderName))
				material->SetPassShader(passName, shader);
		}
	}

	static void ApplyMaterialShaderOverrides(VansMaterial* material)
	{
		if (!material)
			return;
		const auto& programs = VansShaderManager::Get();
		const auto bindAutomaticCustomPass = [&](const std::string& shaderName,
			VansGraphicsShader* shader)
		{
			if (material->m_MaterialType != VansMaterialType::VAN_CUSTOM_SHADER || !shader)
				return;

			const VansShaderEntry* entry = programs.FindShaderEntry(shaderName);
			material->m_CustomShaderDepthWrite = entry == nullptr || entry->depthWrite == VK_TRUE;
			const bool declaresGBuffer = entry &&
				std::find(entry->materialPasses.begin(), entry->materialPasses.end(), VansPass::GBUFFER) !=
				entry->materialPasses.end();
			if (declaresGBuffer)
			{
				material->SetPassShader(VansPass::GBUFFER, shader);
				VANS_LOG("[LoadMaterials] Custom material '" << material->m_AssetName
					<< "' routed to '" << VansPass::GBUFFER << "' from declared shader pass");
				return;
			}
			const char* automaticPass = material->m_CustomShaderDepthWrite
				? VansPass::FORWARD_OPAQUE_PRE_ATMOSPHERE
				: VansPass::FORWARD_TRANSPARENT;
			material->SetPassShader(automaticPass, shader);

			VANS_LOG("[LoadMaterials] Custom material '" << material->m_AssetName
				<< "' automatically routed to '" << automaticPass
				<< "' from shader depthWrite=" << (material->m_CustomShaderDepthWrite ? "true" : "false"));
		};

		for (const auto& [passName, shaderName] : material->m_PassShaderOverrides)
		{
			if (passName.empty() || shaderName.empty())
				continue;

			if (passName == "*")
			{
				if (material->m_MaterialType != VansMaterialType::VAN_CUSTOM_SHADER)
				{
					VANS_LOG_WARN("[LoadMaterials] Material '" << material->m_AssetName
						<< "' ignored wildcard shader override on non-custom material.");
					continue;
				}

				const VansShaderEntry* entry = programs.FindShaderEntry(shaderName);
				auto* declaredPassShader = programs.FindGraphicsShader(shaderName);
				const std::vector<std::string> passes = entry && !entry->materialPasses.empty()
					? entry->materialPasses
					: std::vector<std::string>{ VansPass::GBUFFER };
				for (const std::string& declaredPass : passes)
				{
					if (declaredPassShader)
						material->SetPassShader(declaredPass, declaredPassShader);
					else
					{
						VANS_LOG_WARN("[LoadMaterials] Material '" << material->m_AssetName
							<< "' shader for pass '" << declaredPass
							<< "' not found: " << shaderName << ". Keeping default shader.");
					}
				}
				bindAutomaticCustomPass(shaderName, declaredPassShader);
				continue;
			}

			auto* passShader = programs.FindGraphicsShader(shaderName);
			if (!passShader)
			{
				VANS_LOG_WARN("[LoadMaterials] Material '" << material->m_AssetName
					<< "' shader override for pass '" << passName
					<< "' not found: " << shaderName << ". Keeping default shader.");
				continue;
			}
			material->SetPassShader(passName, passShader);
			// 辅助 pass 只绑定自己的出口，不能由 capture/shadow 覆盖主表面路由。
			if (passName == VansPass::GBUFFER || passName == VansPass::FORWARD_OPAQUE_PRE_ATMOSPHERE ||
				passName == VansPass::FORWARD_TRANSPARENT)
				bindAutomaticCustomPass(shaderName, passShader);
		}

	}

static VansTexture* ResolveMaterialTexture(
	VansScene& scene,
	const Vans::VansSceneMaterialConfig& sceneMaterial,
	const Vans::VansSceneProjectContext& project,
	const char* key, bool coveredByMaterialTable)
{
	const Vans::VansSerializedValue* textureField = FindDirectMaterialField(sceneMaterial, key);
    if (textureField && textureField->kind == Vans::VansSerializedValue::Kind::String)
    {
        const std::string textureName = textureField->stringValue;
        VansTexture* texture = static_cast<VansTexture*>(coveredByMaterialTable ?
            scene.GetPlannedTextureAsset(textureName) : scene.GetTextureAsset(textureName));
        if (!texture)
        {
            Vans::VansAssetGuid textureGuid;
            if (Vans::VansAssetGuid::TryParse(textureName, textureGuid))
            {
                const auto record = project.findAssetRecord(textureGuid);
                if (record && record->type == Vans::VansAssetType::Texture &&
                    record->state != Vans::VansAssetState::Missing)
                {
                    const std::string keyName = key ? std::string(key) : std::string{};
                    const bool isSRGB = keyName == "basecolor_texture" ||
                        keyName == "diffuse_texture" ||
                        keyName == "albedo_texture" ||
						keyName == "emissive_texture";
					std::filesystem::path runtimePath = !record->artifactPath.empty()
						? record->artifactPath
						: record->sourcePath;
					if (!runtimePath.empty() && runtimePath.is_relative())
						runtimePath = (std::filesystem::path(project.root) / runtimePath).lexically_normal();
					texture = scene.FindOrLoadTexture(runtimePath.string(), isSRGB);
                }
            }
        }
        if (std::string(key) == "basecolor_texture" ||
            ReadDirectStringField(sceneMaterial, "generatedFor") == "runtimeMultiMeshExpansion")
        {
            VANS_LOG("[LoadMaterials] Resolve texture material="
                << ReadDirectStringField(sceneMaterial, "name", "<unnamed>")
                << " key=" << key
                << " request=" << textureName
                << " result=" << (texture ? texture->m_AssetName : std::string{"<missing>"}));
        }
        return texture;
    }
    return nullptr;
}

namespace
{
constexpr std::array<std::pair<const char*, const char*>, 3> PbrAlphaPassShaders{{
    {VansPass::GBUFFER, "UnlitAlphaTest"},
    {VansPass::SHADOW, "ShadowAlphaTest"},
    {VansPass::PUNCTUAL_SHADOW, "PunctualShadowAlphaTest"}
}};

VansPBRMaterial* FindStandardPbrMaterial(VansScene& scene, const std::string& guid)
{
    auto* material = guid.empty() ? nullptr : dynamic_cast<VansPBRMaterial*>(scene.FindMaterialAsset(guid));
    if (!material || material->m_MaterialType != VAN_PBR || material->m_MaterialIndex < 0 ||
        !material->m_CustomTextures.empty() ||
        !scene.GetMaterialManager()->HasGlobalBindlessSlot(static_cast<std::size_t>(material->m_MaterialIndex) * 5 + 4))
        return nullptr;
    for (const auto& [pass, shader] : material->m_PassShaderOverrides)
    {
        if (!material->m_AlphaTestEnabled || std::none_of(PbrAlphaPassShaders.begin(), PbrAlphaPassShaders.end(),
            [&](const auto& builtin) { return pass == builtin.first && shader == builtin.second; }))
            return nullptr;
    }
    return material;
}

class BindlessRendererMaterialCommit final : public IVansRenderThreadTransaction
{
public:
    BindlessRendererMaterialCommit(VansScene& scene, std::string entityGuid,
        Vans::VansSceneModelMaterialBindings before, Vans::VansSceneModelMaterialBindings after)
        : m_Scene(scene), m_EntityGuid(std::move(entityGuid)), m_Before(std::move(before)), m_After(std::move(after))
    {
    }

    bool Execute(VansGraphicsDevice& backend) override
    {
        VANS_ASSERT_RENDER_THREAD();
        std::vector<std::pair<VansRenderNode*, VansMaterial*>> changes;
        VansRayTracingMaterialOverrides overrides;
        bool matched = false;
        for (auto* node : m_Scene.CollectSSBOManagedRenderNodes())
        {
            if (!node)
                continue;
            const bool expanded = node->m_EntityGuid.empty() && node->m_ParentEntityGuid == m_EntityGuid;
            if (!expanded && node->m_EntityGuid != m_EntityGuid)
                continue;
            matched = true;
            const auto& before = m_Before.Resolve(node->m_SubmeshIndex, expanded);
            const auto& after = m_After.Resolve(node->m_SubmeshIndex, expanded);
            if (before == after)
                continue;
            auto* source = FindStandardPbrMaterial(m_Scene, before);
            auto* target = FindStandardPbrMaterial(m_Scene, after);
            if (!source || !target || node->m_Material != source || node->GetNodeType() != OPAQUE_NODE)
                return false;
            changes.emplace_back(node, target);
            overrides.emplace(node, target);
        }
        auto* device = dynamic_cast<VansVKDevice*>(&backend);
        if (!matched || !device || !device->ApplyRayTracingMaterialOverridesAtIdle(overrides))
            return false;
        // 普通 PBR 的节点描述符与材质无关，后续帧提取读取新的公共材质索引。
        for (const auto& [node, material] : changes)
            node->SetMaterial(material);
        VANS_LOG("[MaterialLiveEdit] Committed bindless renderer materials entity=" << m_EntityGuid
            << " nodes=" << changes.size() << " default=" << m_After.material);
        return true;
    }

private:
    VansScene& m_Scene;
    std::string m_EntityGuid;
    Vans::VansSceneModelMaterialBindings m_Before;
    Vans::VansSceneModelMaterialBindings m_After;
};

struct PbrTextureSlot
{
    const char* field;
    const char* alternateField;
    const char* fallback;
    VansTexture* VansPBRMaterial::* member;
};

constexpr std::array<PbrTextureSlot, 5> PbrTextureSlots{{
    {"basecolor_texture", nullptr, "defaultAlbedo", &VansPBRMaterial::m_BaseColorTexture},
    {"normal_texture", nullptr, "defaultNormal", &VansPBRMaterial::m_NormalTexture},
    {"metallic_texture", "metal_texture", "defaultMetal", &VansPBRMaterial::m_MetalTexture},
    {"roughness_texture", nullptr, "defaultRoughness", &VansPBRMaterial::m_RoughnessTexture},
    {"ao_texture", nullptr, "defaultAo", &VansPBRMaterial::m_AoTexture}
}};

using PbrTextureGuids = std::array<std::string, PbrTextureSlots.size()>;

PbrTextureGuids ReadPbrTextureGuids(const Vans::VansSceneMaterialConfig& config)
{
    PbrTextureGuids guids;
    for (std::size_t i = 0; i < PbrTextureSlots.size(); ++i)
    {
        const auto& slot = PbrTextureSlots[i];
        guids[i] = ReadDirectStringField(config, slot.field);
        if (guids[i].empty() && slot.alternateField)
            guids[i] = ReadDirectStringField(config, slot.alternateField);
    }
    return guids;
}

class PbrTextureBindingCommit final : public IVansRenderThreadTransaction
{
public:
    PbrTextureBindingCommit(VansScene& scene, std::string materialGuid,
        PbrTextureGuids before, PbrTextureGuids after)
        : m_Scene(scene), m_MaterialGuid(std::move(materialGuid)),
          m_Before(std::move(before)), m_After(std::move(after)) {}

    bool Execute(VansGraphicsDevice&) override
    {
        VANS_ASSERT_RENDER_THREAD();
        auto* material = dynamic_cast<VansPBRMaterial*>(m_Scene.FindMaterialAsset(m_MaterialGuid));
        auto* manager = m_Scene.GetMaterialManager();
        if (!material || material->m_MaterialType != VAN_PBR || !manager)
            return false;

        std::array<VansTexture*, PbrTextureSlots.size()> before{}, after{};
        for (std::size_t i = 0; i < PbrTextureSlots.size(); ++i)
        {
            const auto& slot = PbrTextureSlots[i];
            before[i] = after[i] = material->*slot.member;
            if (m_Before[i] == m_After[i])
                continue;
            const auto resolve = [&](const std::string& guid)
            {
                return guid.empty() ? m_Scene.ResolveTextureAssetOrDefault(nullptr, slot.fallback) :
                    dynamic_cast<VansTexture*>(m_Scene.FindPlannedTextureAssetByGuid(guid));
            };
            if (before[i] != resolve(m_Before[i]) || !(after[i] = resolve(m_After[i])) ||
                after[i]->m_TextureType != TEXTURE_2D || !after[i]->GetImage().GetImageView())
                return false;
        }

        if (!manager->ReplacePbrTextureBindings(*material, before, after))
            return false;
        for (std::size_t i = 0; i < PbrTextureSlots.size(); ++i)
            material->*PbrTextureSlots[i].member = after[i];
        manager->FlushMaterialPayload(*material);
        VANS_LOG("[MaterialLiveEdit] Committed PBR texture bindings material=" << m_MaterialGuid);
        return true;
    }

private:
    VansScene& m_Scene;
    std::string m_MaterialGuid;
    PbrTextureGuids m_Before, m_After;
};

glm::vec4 ReadCustomMaterialVec4(const Vans::VansSerializedValue& value)
{
    if (value.kind == Vans::VansSerializedValue::Kind::Float ||
		value.kind == Vans::VansSerializedValue::Kind::Int)
        return glm::vec4(static_cast<float>(Vans::ReadSerializedNumber(value)), 0.0f, 0.0f, 0.0f);
    if (value.kind == Vans::VansSerializedValue::Kind::Array)
    {
        glm::vec4 result(0.0f);
        const std::size_t count = std::min<std::size_t>(value.arrayItems.size(), 4);
        for (std::size_t i = 0; i < count; ++i)
            result[static_cast<int>(i)] = static_cast<float>(Vans::ReadSerializedNumber(value.arrayItems[i], result[static_cast<int>(i)]));
        return result;
    }
    if (value.kind == Vans::VansSerializedValue::Kind::Object)
    {
        if (const auto* unwrapped = Vans::FindObjectField(value, "value"))
            return ReadCustomMaterialVec4(*unwrapped);
        if (const auto* unwrapped = Vans::FindObjectField(value, "default"))
            return ReadCustomMaterialVec4(*unwrapped);
    }
    return glm::vec4(0.0f);
}

void PopulateCustomMaterialData(
	VansGraphics::VansScene& scene,
	VansGraphics::VansMaterial* material,
	const Vans::VansSceneMaterialConfig& sceneMaterial)
{
    if (!material)
    return;

    material->m_CustomParameterSlots.clear();
    material->m_CustomTextureSlots.clear();
    material->m_CustomTextures.clear();
    material->m_CustomMaterialPayload = VansGraphics::VansCustomMaterialPayload{};

    const Vans::VansSerializedValue* customParameters = FindDirectMaterialField(sceneMaterial, "customParameters");
    if (customParameters && customParameters->kind == Vans::VansSerializedValue::Kind::Object)
    {
        int nextSlot = 0;
        for (const auto& [name, parameter] : customParameters->objectFields)
        {
            int slot = nextSlot;
            if (const auto* slotValue = Vans::FindObjectField(parameter, "slot"))
                slot = static_cast<int>(Vans::ReadSerializedInt(*slotValue, slot));
            if (slot >= VansGraphics::VANS_CUSTOM_MATERIAL_VEC4_COUNT)
            {
                VANS_LOG_WARN("[LoadMaterials] Custom material parameter limit reached; skipping '" << name << "'");
                continue;
            }
            if (slot < 0)
                continue;
            material->m_CustomParameterSlots[name] = slot;
            material->m_CustomMaterialPayload.values[slot] = ReadCustomMaterialVec4(parameter);
            nextSlot = std::max(nextSlot, slot + 1);
        }
    }

    const Vans::VansSerializedValue* customTextures = FindDirectMaterialField(sceneMaterial, "customTextures");
    if (customTextures && customTextures->kind == Vans::VansSerializedValue::Kind::Object)
    {
        int nextSlot = 0;
        for (const auto& [name, textureNameValue] : customTextures->objectFields)
        {
            int slot = nextSlot;
            const Vans::VansSerializedValue* textureReference = &textureNameValue;
            if (textureNameValue.kind == Vans::VansSerializedValue::Kind::Object)
            {
                if (const auto* slotValue = Vans::FindObjectField(textureNameValue, "slot"))
                    slot = static_cast<int>(Vans::ReadSerializedInt(*slotValue, slot));
                if (const auto* value = Vans::FindObjectField(textureNameValue, "value"))
                    textureReference = value;
            }
            if (slot >= VansGraphics::VANS_CUSTOM_MATERIAL_TEXTURE_COUNT)
            {
                VANS_LOG_WARN("[LoadMaterials] Custom material texture limit reached; skipping '" << name << "'");
                continue;
            }
            if (slot < 0 || textureReference->kind != Vans::VansSerializedValue::Kind::String)
                continue;
            const std::string textureName = textureReference->stringValue;
            VansGraphics::VansTexture* texture = static_cast<VansGraphics::VansTexture*>(scene.GetTextureAsset(textureName));
            if (!texture)
            {
                VANS_LOG_WARN("[LoadMaterials] Custom texture '" << name << "' not found: " << textureName);
                continue;
            }
            material->m_CustomTextureSlots[name] = slot;
            material->m_CustomTextures[name] = texture;
            nextSlot = std::max(nextSlot, slot + 1);
        }
    }
}
}

std::unique_ptr<IVansRenderThreadTransaction> VansSceneMaterialBuilder::PrepareRendererMaterialBindings(
    VansScene& scene, std::string entityGuid,
    Vans::VansSceneModelMaterialBindings before, Vans::VansSceneModelMaterialBindings after)
{
    const auto supported = [&](const auto& materials)
    {
        return FindStandardPbrMaterial(scene, materials.material) &&
            std::all_of(materials.submeshMaterialOverrides.begin(), materials.submeshMaterialOverrides.end(),
                [&](const auto& slot) { return FindStandardPbrMaterial(scene, slot.second); });
    };
    if (!supported(before) || !supported(after))
        return {};
    return std::make_unique<BindlessRendererMaterialCommit>(scene, std::move(entityGuid),
        std::move(before), std::move(after));
}

std::unique_ptr<IVansRenderThreadTransaction> VansSceneMaterialBuilder::PreparePbrTextureBindings(
    VansScene& scene, const std::string& materialGuid,
    const Vans::VansSceneMaterialConfig& before, const Vans::VansSceneMaterialConfig& after,
    std::unordered_set<std::string>& textureGuids)
{
    auto oldGuids = ReadPbrTextureGuids(before);
    auto newGuids = ReadPbrTextureGuids(after);
    if (oldGuids == newGuids)
        return {};
    for (std::size_t i = 0; i < newGuids.size(); ++i)
        if (newGuids[i] != oldGuids[i] && !newGuids[i].empty())
            textureGuids.insert(newGuids[i]);
    return std::make_unique<PbrTextureBindingCommit>(scene, materialGuid,
        std::move(oldGuids), std::move(newGuids));
}

namespace
{
void ReadMaterialShaderOverrides(VansMaterial& material, const Vans::VansSceneMaterialConfig& sceneMaterial)
{
    if (const Vans::VansSerializedValue* shaderOverride = FindDirectMaterialField(sceneMaterial, "shader"))
    {
        if (shaderOverride->kind == Vans::VansSerializedValue::Kind::String)
        {
            if (material.m_MaterialType == VansMaterialType::VAN_CUSTOM_SHADER)
            {
                material.m_PassShaderOverrides["*"] = shaderOverride->stringValue;
            }
            else
            {
                VANS_LOG_WARN("[LoadMaterials] Material '" << material.m_AssetName
                    << "' ignored string shader override on non-custom material. Use shaderPasses for explicit pass overrides.");
            }
        }
        else if (shaderOverride->kind == Vans::VansSerializedValue::Kind::Object)
        {
            for (const auto& [passName, shaderName] : shaderOverride->objectFields)
            {
                if (shaderName.kind == Vans::VansSerializedValue::Kind::String)
                    material.m_PassShaderOverrides[passName] = shaderName.stringValue;
            }
        }
    }

    if (const Vans::VansSerializedValue* shaderPasses = FindDirectMaterialField(sceneMaterial, "shaderPasses");
		shaderPasses && shaderPasses->kind == Vans::VansSerializedValue::Kind::Object)
    {
        for (const auto& [passName, shaderName] : shaderPasses->objectFields)
        {
            if (shaderName.kind == Vans::VansSerializedValue::Kind::String)
                material.m_PassShaderOverrides[passName] = shaderName.stringValue;
        }
    }
}

void PopulatePbrAlphaShaderOverrides(VansMaterial& material)
{
    for (const auto& [pass, shader] : PbrAlphaPassShaders)
        if (material.HasPass(pass))
            material.m_PassShaderOverrides.try_emplace(pass, shader);
}
}

bool VansSceneMaterialBuilder::ApplyShaderBindings(VansScene& scene, const std::string& guid,
    const Vans::VansSceneMaterialConfig& before, const Vans::VansSceneMaterialConfig& after, std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    auto* material = static_cast<VansMaterial*>(scene.FindMaterialAsset(guid));
    if (!material || material->m_MaterialType != ParseMaterialType(ReadDirectStringField(after, "type"), guid))
    {
        error = "Runtime material layout changed: " + guid;
        return false;
    }
    for (const char* field : {"customParameters", "customTextures"})
    {
        const auto* oldValue = FindDirectMaterialField(before, field);
        const auto* newValue = FindDirectMaterialField(after, field);
        if (bool(oldValue) != bool(newValue) || (oldValue && !Vans::SerializedValuesEqual(*oldValue, *newValue)))
        {
            error = "Shader change requires rebuilding material slots: " + guid;
            return false;
        }
    }
    if (material->m_MaterialType != VAN_CUSTOM_SHADER && FindDirectMaterialField(after, "shader"))
    {
        error = "Non-custom materials require explicit shaderPasses bindings";
        return false;
    }
    VansMaterial candidate;
    candidate.SetName(guid);
    candidate.m_MaterialType = material->m_MaterialType;
    PopulateMaterialPassShaders(&candidate, candidate.m_MaterialType);
    ReadMaterialShaderOverrides(candidate, after);
    if (const auto* pbr = dynamic_cast<const VansPBRMaterial*>(material); pbr && pbr->m_AlphaTestEnabled)
        PopulatePbrAlphaShaderOverrides(candidate);
    for (const auto& [pass, shader] : candidate.m_PassShaderOverrides)
    {
        if (!VansShaderManager::Get().FindGraphicsShader(shader))
        {
            error = "Material shader is not available: " + shader;
            return false;
        }
    }
    ApplyMaterialShaderOverrides(&candidate);
    if (candidate.PassShaderBindings().size() != material->PassShaderBindings().size() ||
        candidate.m_CustomShaderDepthWrite != material->m_CustomShaderDepthWrite)
    {
        error = "Shader change requires rebuilding material render routes: " + guid;
        return false;
    }
    for (const auto& [pass, binding] : candidate.PassShaderBindings())
    {
        auto* shader=binding->shader;
        auto* current = material->GetPassShader(pass);
        if (!current || !shader)
        {
            error = "Shader change requires rebuilding material pass '" + pass + "'";
            return false;
        }
        if (current != shader && !shader->CanReplaceMaterialPass(*current, error))
        {
            error = "Material pass '" + pass + "': " + error;
            return false;
        }
    }
    material->SwapPassShaders(candidate);
    material->m_PassShaderOverrides.swap(candidate.m_PassShaderOverrides);
    VANS_LOG("[MaterialLiveEdit] Committed material shader bindings material=" << guid);
    return true;
}

bool VansSceneMaterialBuilder::PopulateMaterial(
    VansScene& scene,
    VansMaterial* material,
    VansMaterialType matType,
    const Vans::VansSceneMaterialConfig& sceneMaterial,
    const Vans::VansSceneProjectContext& project, std::string& error)
{
    const auto resolveTexture = [&](const char* key, bool coveredByMaterialTable = false)
    {
        return ResolveMaterialTexture(scene, sceneMaterial, project, key, coveredByMaterialTable);
    };
    const auto resolveOrDefault = [&](const char* key, const char* fallback)
    {
        return scene.ResolveTextureAssetOrDefault(resolveTexture(key), fallback);
    };

    if (!material)
    { error = "Material allocation failed"; return false; }

    if (matType == VansMaterialType::VAN_CUSTOM_SHADER)
        PopulateCustomMaterialData(scene, material, sceneMaterial);

    ReadMaterialShaderOverrides(*material, sceneMaterial);

    switch (matType)
    {
    case VansMaterialType::VAN_PBR:
    {
        auto* pbr = static_cast<VansPBRMaterial*>(material);
        for (const auto& slot : PbrTextureSlots)
        {
            auto* texture = resolveTexture(slot.field, true);
            if (!texture && slot.alternateField)
                texture = resolveTexture(slot.alternateField, true);
            pbr->*slot.member = scene.ResolveTextureAssetOrDefault(texture, slot.fallback);
        }
        glm::vec3 pbrColor = ReadMaterialVec3Field(sceneMaterial, "color", glm::vec3(1.0f));
        pbrColor = ReadMaterialVec3Field(sceneMaterial, "basecolor", pbrColor);
        pbrColor = ReadMaterialVec3Field(sceneMaterial, "baseColor", pbrColor);
        pbr->m_BasePBRParam.m_albedo = ReadMaterialVec3Field(sceneMaterial, "albedo", pbrColor);
        const float specular = std::clamp(ReadMaterialFloatField(sceneMaterial, "specular", 0.5f), 0.0f, 1.0f);
        pbr->m_BasePBRParam.m_specular = ReadMaterialBoolField(sceneMaterial, "metallicGreenIsSpecular", false)
            ? -1.0f - specular : specular;
        if (ReadMaterialBoolField(sceneMaterial, "subsurfaceTexture", false))
            pbr->m_BasePBRParam.m_specular = ReadMaterialBoolField(sceneMaterial, "metallicGreenIsSpecular", false)
                ? -6.0f - specular : -4.0f - specular;
        pbr->m_BasePBRParam.m_metallic = ReadMaterialFloatField(sceneMaterial, "metallic", 0.0f);
        pbr->m_BasePBRParam.m_roughness = ReadMaterialFloatField(sceneMaterial, "roughness", 0.5f);
        pbr->m_BasePBRParam.m_ao = ReadMaterialFloatField(sceneMaterial, "ao", 1.0f);
        pbr->m_EdgeRefraction = ReadMaterialBoolField(sceneMaterial, "edgeRefraction", false);
        pbr->m_RefractionGlitch = ReadMaterialBoolField(sceneMaterial, "refractionGlitch", false);
        pbr->m_AlphaTestEnabled = ReadMaterialBoolField(sceneMaterial, "alphaTest", false);
        pbr->m_AlphaCutoff = std::clamp(ReadMaterialFloatField(sceneMaterial, "alphaCutoff", 0.5f), 0.0f, 1.0f);
        pbr->m_BasePBRParam.padding = pbr->m_AlphaTestEnabled ? pbr->m_AlphaCutoff : 0.0f;
        if (pbr->m_AlphaTestEnabled)
            PopulatePbrAlphaShaderOverrides(*pbr);
        if (const Vans::VansSerializedValue* leaf = FindDirectMaterialField(sceneMaterial, "leaf");
            leaf)
        {
            Vans::VansTreeLeafMaterialParameters parameters;
            if (!Vans::ReadTreeLeafMaterialParameters(*leaf, parameters, error)) return false;
            pbr->m_TreeLeafParams = VansTreeLeafParamsGPU(parameters);
        }
        break;
    }
    case VansMaterialType::VAN_CLOTH:
    {
        auto* cloth = static_cast<VansClothMaterial*>(material);
        for (const char* slot : Vans::VansClothTextureSlots)
        {
            const std::string field = std::string(slot) + "_texture";
            if (Vans::FindObjectField(sceneMaterial.root, field) &&
                !resolveTexture(field.c_str()))
            {
                error = "Cloth texture slot '" + std::string(slot) + "' references an unavailable texture";
                return false;
            }
        }
        cloth->m_BaseColorTexture = resolveOrDefault("basecolor_texture", "defaultAlbedo");
        cloth->m_NormalTexture = resolveOrDefault("normal_texture", "defaultNormal");
        cloth->m_RoughnessTexture = resolveOrDefault("roughness_texture", "defaultRoughness");
        cloth->m_AoTexture = resolveOrDefault("ao_texture", "defaultAo");
        const auto* parameters = Vans::FindObjectField(sceneMaterial.root, "parameters");
        if (!parameters || !Vans::ReadClothMaterialParameters(*parameters, cloth->m_Params, error))
        {
            if (!parameters) error = "Cloth runtime configuration has no parameter object";
            return false;
        }
        cloth->m_SheenMaskTexture = resolveOrDefault("sheenMask_texture", "defaultAo");
        cloth->m_FiberDirectionTexture = resolveTexture("fiberDirection_texture");
        cloth->m_OpacityTexture = resolveTexture("opacity_texture");
        if (cloth->m_Params.alphaMode == Vans::VansClothAlphaMode::Mask &&
            !cloth->m_OpacityTexture)
        { error = "Cloth opacity texture could not be resolved"; return false; }
        break;
    }
    case VansMaterialType::VAN_SKIN:
    {
        auto* skin = static_cast<VansSkinMaterial*>(material);
        skin->m_SkinProfileAssetGuid = ReadMaterialStringField(sceneMaterial, "skinProfileAssetGuid", "");
        skin->m_SkinProfileInheritedFields =
            ReadMaterialStringArrayField(sceneMaterial, "skinProfileInheritedFields");
        std::string skinProfile = ReadMaterialStringField(sceneMaterial, "skinProfile", "");
        if (skinProfile.empty())
            skinProfile = ReadMaterialStringField(sceneMaterial, "skinProfileName", "");
        if (skinProfile.empty())
            skinProfile = ReadMaterialStringField(sceneMaterial, "profile", "");
        if (!skinProfile.empty() && !skin->ApplySkinProfilePreset(skinProfile))
        {
            VANS_LOG_WARN("[LoadMaterials] Skin material '" << material->m_AssetName
                << "': unknown skinProfile '" << skinProfile << "', keeping neutral profile.");
        }

        skin->m_BaseColorTexture = resolveOrDefault("basecolor_texture", "defaultAlbedo");
        skin->m_NormalTexture = resolveOrDefault("normal_texture", "defaultNormal");
        skin->m_RoughnessTexture = resolveOrDefault("roughness_texture", "defaultRoughness");
        skin->m_CavityTexture = resolveTexture("cavity_texture");
        if (!skin->m_CavityTexture)
            skin->m_CavityTexture = resolveTexture("ao_texture");
        skin->m_CavityTexture = scene.ResolveTextureAssetOrDefault(skin->m_CavityTexture, "defaultSkinCavity");
        skin->m_ScatterMaskTexture = resolveTexture("scatter_mask_texture");
        if (!skin->m_ScatterMaskTexture)
            skin->m_ScatterMaskTexture = resolveTexture("sss_mask_texture");
        if (!skin->m_ScatterMaskTexture)
            skin->m_ScatterMaskTexture = resolveTexture("subsurface_mask_texture");
        skin->m_ScatterMaskTexture = scene.ResolveTextureAssetOrDefault(skin->m_ScatterMaskTexture, "defaultSkinMask");
        const bool hasExplicitThinnessTexture =
            FindDirectMaterialField(sceneMaterial, "thickness_texture") != nullptr ||
            FindDirectMaterialField(sceneMaterial, "transmission_texture") != nullptr ||
            FindDirectMaterialField(sceneMaterial, "thinness_texture") != nullptr;
        skin->m_ThicknessTexture = resolveTexture("thickness_texture");
        if (!skin->m_ThicknessTexture)
            skin->m_ThicknessTexture = resolveTexture("transmission_texture");
        if (!skin->m_ThicknessTexture)
            skin->m_ThicknessTexture = resolveTexture("thinness_texture");
        skin->m_ThicknessTexture = scene.ResolveTextureAssetOrDefault(skin->m_ThicknessTexture, "defaultSkinMask");
        skin->m_SkinParams.profileLUT.y = hasExplicitThinnessTexture ? 1.0f : 0.0f;
        glm::vec3 scatterColor = ReadMaterialVec3Field(sceneMaterial, "subsurfaceColor", skin->m_BasePBRParam.m_albedo);
        scatterColor = ReadMaterialVec3Field(sceneMaterial, "sssColor", scatterColor);
        scatterColor = ReadMaterialVec3Field(sceneMaterial, "scatterColor", scatterColor);
        skin->m_BasePBRParam.m_albedo = glm::max(scatterColor, glm::vec3(0.0f));
        skin->m_BasePBRParam.m_roughness = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "roughness", skin->m_BasePBRParam.m_roughness), 0.045f, 1.0f);
        skin->m_BasePBRParam.m_metallic = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "normalStrength", skin->m_BasePBRParam.m_metallic), 0.0f, 2.0f);
        skin->m_BasePBRParam.m_ao = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "scatterAmount",
                ReadMaterialFloatField(sceneMaterial, "subsurfaceAmount",
                    ReadMaterialFloatField(sceneMaterial, "sssAmount", skin->m_BasePBRParam.m_ao))), 0.0f, 1.0f);
        skin->m_BasePBRParam.padding = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "specularScale", skin->m_BasePBRParam.padding), 0.0f, 4.0f);
        skin->m_SkinParams.roughnessNormalSpecular.w = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "transmissionScale",
                ReadMaterialFloatField(sceneMaterial, "backTransmissionScale", skin->m_SkinParams.roughnessNormalSpecular.w)), 0.0f, 4.0f);
        skin->m_SkinParams.lobeIOR.x = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "primaryRoughnessScale", skin->m_SkinParams.lobeIOR.x), 0.1f, 4.0f);
        skin->m_SkinParams.lobeIOR.y = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "secondaryRoughnessScale", skin->m_SkinParams.lobeIOR.y), 0.1f, 4.0f);
        skin->m_SkinParams.lobeIOR.z = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "skinIor",
                ReadMaterialFloatField(sceneMaterial, "ior", skin->m_SkinParams.lobeIOR.z)), 1.0f, 2.5f);
        skin->m_SkinParams.lobeIOR.w = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "specularLobeMix",
                ReadMaterialFloatField(sceneMaterial, "primaryLobeWeight", skin->m_SkinParams.lobeIOR.w)), 0.0f, 1.0f);
        skin->m_SkinParams.profileControls.x = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "diffusionRadiusScale",
                ReadMaterialFloatField(sceneMaterial, "scatterRadiusScale",
                    ReadMaterialFloatField(sceneMaterial, "skinScatterRadius", skin->m_SkinParams.profileControls.x))), 0.05f, 4.0f);
        skin->m_SkinParams.profileControls.y = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "thinnessScale",
                ReadMaterialFloatField(sceneMaterial, "skinThinnessScale", skin->m_SkinParams.profileControls.y)), 0.10f, 4.0f);
        skin->m_SkinParams.profileControls.z = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "transmissionDepthScale",
                ReadMaterialFloatField(sceneMaterial, "opticalDepthScale",
                    ReadMaterialFloatField(sceneMaterial, "skinOpticalDepthScale", skin->m_SkinParams.profileControls.z))), 0.05f, 4.0f);
        skin->m_SkinParams.profileControls.w = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "ambientScatterScale",
                ReadMaterialFloatField(sceneMaterial, "skinAmbientScatterScale", skin->m_SkinParams.profileControls.w)), 0.0f, 1.0f);
        glm::vec3 scatterRadiusScale = ReadMaterialVec3Field(sceneMaterial, "profileScatterRadius", glm::vec3(skin->m_SkinParams.profileShape));
        scatterRadiusScale = ReadMaterialVec3Field(sceneMaterial, "scatterRadiusRGB", scatterRadiusScale);
        skin->m_SkinParams.profileShape.x = std::clamp(scatterRadiusScale.x, 0.05f, 4.0f);
        skin->m_SkinParams.profileShape.y = std::clamp(scatterRadiusScale.y, 0.05f, 4.0f);
        skin->m_SkinParams.profileShape.z = std::clamp(scatterRadiusScale.z, 0.05f, 4.0f);
        skin->m_SkinParams.profileShape.w = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "boundaryColorBleed",
                ReadMaterialFloatField(sceneMaterial, "skinBoundaryBleed", skin->m_SkinParams.profileShape.w)), 0.0f, 2.0f);
        const bool hasSkinProfileLUTLayer =
            HasMaterialField(sceneMaterial, "skinProfileLutLayer") ||
            HasMaterialField(sceneMaterial, "profileLutLayer") ||
            HasMaterialField(sceneMaterial, "skinLutLayer");
        skin->m_SkinParams.profileLUT.x = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "skinProfileLutLayer",
                ReadMaterialFloatField(sceneMaterial, "profileLutLayer",
                    ReadMaterialFloatField(sceneMaterial, "skinLutLayer", skin->m_SkinParams.profileLUT.x))),
            -1.0f,
            static_cast<float>(VANS_SKIN_PROFILE_LUT_LAYER_COUNT - 1));
        skin->m_UseExplicitSkinProfileLUTLayer =
            hasSkinProfileLUTLayer && skin->m_SkinParams.profileLUT.x >= 0.0f;
        const bool hasDynamicSkinLUTOverride =
            HasMaterialField(sceneMaterial, "scatterColor") ||
            HasMaterialField(sceneMaterial, "subsurfaceColor") ||
            HasMaterialField(sceneMaterial, "sssColor") ||
            HasMaterialField(sceneMaterial, "scatterAmount") ||
            HasMaterialField(sceneMaterial, "subsurfaceAmount") ||
            HasMaterialField(sceneMaterial, "sssAmount") ||
            HasMaterialField(sceneMaterial, "diffusionRadiusScale") ||
            HasMaterialField(sceneMaterial, "scatterRadiusScale") ||
            HasMaterialField(sceneMaterial, "skinScatterRadius") ||
            HasMaterialField(sceneMaterial, "transmissionDepthScale") ||
            HasMaterialField(sceneMaterial, "opticalDepthScale") ||
            HasMaterialField(sceneMaterial, "skinOpticalDepthScale") ||
            HasMaterialField(sceneMaterial, "profileScatterRadius") ||
            HasMaterialField(sceneMaterial, "scatterRadiusRGB") ||
            HasMaterialField(sceneMaterial, "boundaryColorBleed") ||
            HasMaterialField(sceneMaterial, "skinBoundaryBleed");
        if (hasDynamicSkinLUTOverride && !skin->m_UseExplicitSkinProfileLUTLayer)
            skin->m_SkinParams.profileLUT.x = -1.0f;
        if (VansGraphics::kRenderDiagnostics) skin->m_SkinParams.debugControls.x = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "skinDebugView",
                ReadMaterialFloatField(sceneMaterial, "debugView", skin->m_SkinParams.debugControls.x)), 0.0f, 16.0f);
        break;
    }
    case VansMaterialType::VAN_HAIR:
    {
        auto* hair = static_cast<VansHairMaterial*>(material);
        hair->m_AlbedoTexture = resolveTexture("basecolor_texture");
		hair->m_AlbedoTexture = scene.ResolveTextureAssetOrDefault(hair->m_AlbedoTexture, "defaultAlbedo");
        hair->m_AlphaTexture = resolveTexture("alpha_texture");
        if (!hair->m_AlphaTexture) { error = "Hair alpha texture could not be resolved"; return false; }
        hair->m_NormalTexture = resolveOrDefault("normal_texture", "defaultNormal");
        hair->m_RoughnessTexture = resolveOrDefault("roughness_texture", "defaultAo");
        hair->m_AOTexture = resolveOrDefault("ao_texture", "defaultAo");
        hair->m_FlowTexture = resolveTexture("flow_texture");
        auto parameters = sceneMaterial.root;
        // Runtime projection adds only identity and texture bindings to the typed parameters.
        for (auto it = parameters.objectFields.begin(); it != parameters.objectFields.end(); )
        {
            const auto& key = it->first;
            if (key == "name" || key == "type" || key == "shader" || key == "shaderPasses" ||
                (key.size() > 8 && key.compare(key.size() - 8, 8, "_texture") == 0))
                it = parameters.objectFields.erase(it);
            else ++it;
        }
        std::string hairError;
        if (!Vans::ReadHairMaterialParameters(parameters, hair->m_Params, hairError))
            { error = hairError; return false; }
        if (hair->m_Params.flowStrength > 0.0f && !hair->m_FlowTexture)
            { error = "Hair flow texture could not be resolved"; return false; }
        break;
    }
    case VansMaterialType::VAN_SUBSURFACE:
    {
        auto* sss = static_cast<VansSubsurfaceMaterial*>(material);
        sss->m_BaseColorTexture = resolveOrDefault("basecolor_texture", "defaultAlbedo");
        sss->m_NormalTexture = resolveOrDefault("normal_texture", "defaultNormal");
        sss->m_ThicknessTexture = resolveOrDefault("thickness_texture", "defaultAo");
        sss->m_RoughnessTexture = resolveOrDefault("roughness_texture", "defaultRoughness");
        sss->m_SubsurfacePower = std::max(
            ReadMaterialFloatField(sceneMaterial, "scatteringDistance",
                ReadMaterialFloatField(sceneMaterial, "subsurfacePower", 12.0f)), 0.01f);
        sss->m_Thickness = std::max(ReadMaterialFloatField(sceneMaterial, "thickness", 5.0f), 0.0f);
        sss->m_SubsurfaceAmount = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "subsurfaceAmount", 1.0f), 0.0f, 1.0f);
        sss->m_CurvatureInfluence = ReadMaterialFloatField(sceneMaterial, "curvatureInfluence", 0.35f);
        sss->m_IOR = std::clamp(ReadMaterialFloatField(sceneMaterial, "ior", 1.4f), 1.0f, 2.5f);
        glm::vec3 sssColor = ReadMaterialVec3Field(sceneMaterial, "albedo", sss->m_SubsurfaceColor);
        sssColor = ReadMaterialVec3Field(sceneMaterial, "basecolor", sssColor);
        sssColor = ReadMaterialVec3Field(sceneMaterial, "baseColor", sssColor);
        sssColor = ReadMaterialVec3Field(sceneMaterial, "color", sssColor);
        sss->m_SubsurfaceColor = ReadMaterialVec3Field(sceneMaterial, "subsurfaceColor", sssColor);
        sss->m_BasePBRParam.m_albedo = sss->m_SubsurfaceColor;
        sss->m_BasePBRParam.m_roughness = sss->m_SubsurfacePower;
        sss->m_BasePBRParam.m_metallic = sss->m_Thickness;
        sss->m_BasePBRParam.m_ao = sss->m_SubsurfaceAmount;
        sss->m_BasePBRParam.padding = sss->m_IOR;
        break;
    }
    case VansMaterialType::VAN_TRANSPARENT:
    {
        auto* trans = static_cast<VansTransparentMaterial*>(material);
        if (const Vans::VansSerializedValue* textures = FindDirectMaterialField(sceneMaterial, "textures");
			textures && textures->kind == Vans::VansSerializedValue::Kind::Array)
        {
            for (const auto& entry : textures->arrayItems)
            {
                std::string slotName = Vans::ReadSerializedStringField(entry, "slot", "");
                std::string textureName = Vans::ReadSerializedStringField(entry, "texture", "");
                VansTexture* tex = nullptr;
                if (!textureName.empty())
                {
                    tex = static_cast<VansTexture*>(scene.GetTextureAsset(textureName));
                    if (!tex)
                    {
                        Vans::VansAssetGuid textureGuid;
                        if (Vans::VansAssetGuid::TryParse(textureName, textureGuid))
                        {
                            const auto record = project.findAssetRecord(textureGuid);
                            if (record && record->type == Vans::VansAssetType::Texture &&
                                record->state != Vans::VansAssetState::Missing)
                            {
                                const bool isSRGB = slotName == "diffuse" || slotName == "basecolor" || slotName == "baseColor";
								std::filesystem::path runtimePath = !record->artifactPath.empty()
									? record->artifactPath
									: record->sourcePath;
								if (!runtimePath.empty() && runtimePath.is_relative())
									runtimePath = (std::filesystem::path(project.root) / runtimePath).lexically_normal();
								tex = scene.FindOrLoadTexture(runtimePath.string(), isSRGB);
                            }
                        }
                    }
                }
                if (tex == nullptr)
                    VANS_LOG_WARN("[LoadMaterials] Transparent material '" << ReadDirectStringField(sceneMaterial, "name", "<unnamed>") << "': could not resolve texture for slot '" << slotName << "'");
                trans->m_TransparentTextureMap.push_back({ slotName, textureName });
                trans->m_TransparentTextures.push_back(tex);
            }
        }
        break;
    }
    case VansMaterialType::VAN_PBR_TRANSMISSION:
    {
        auto* glass = static_cast<VansTransmissionMaterial*>(material);
        glass->m_BaseColorTexture = resolveOrDefault("basecolor_texture", "defaultAlbedo");
        glass->m_NormalTexture = resolveOrDefault("normal_texture", "defaultNormal");
        glass->m_RoughnessTexture = resolveOrDefault("roughness_texture", "defaultRoughness");
        glass->m_ThicknessTexture = resolveOrDefault("thickness_texture", "defaultAo");
        glass->m_ReflectionTexture = resolveTexture("reflection_texture");
        if (glass->m_ReflectionTexture == nullptr)
            glass->m_ReflectionTexture = resolveTexture("reflectionTexture");
        glass->m_ReflectionTexture = scene.ResolveTextureAssetOrDefault(glass->m_ReflectionTexture, "defaultAo");

        glm::vec3 baseColor = ReadMaterialVec3Field(sceneMaterial, "color", glm::vec3(1.0f));
        baseColor = ReadMaterialVec3Field(sceneMaterial, "basecolor", baseColor);
        baseColor = ReadMaterialVec3Field(sceneMaterial, "baseColor", baseColor);
        baseColor = ReadMaterialVec3Field(sceneMaterial, "albedo", baseColor);

        const float alphaCoverage = ReadMaterialFloatField(sceneMaterial, "alphaCoverage", 1.0f);
        const float roughness = ReadMaterialFloatField(sceneMaterial, "roughness", 0.02f);
        const float transmission = ReadMaterialFloatField(sceneMaterial, "transmission", 1.0f);
        const float ior = ReadMaterialFloatField(sceneMaterial, "ior", 1.5f);
        const float thickness = ReadMaterialFloatField(sceneMaterial, "thickness", 0.01f);
        glm::vec3 attenuationColor = ReadMaterialVec3Field(sceneMaterial, "attenuationColor", glm::vec3(1.0f));
        const float attenuationDistance = ReadMaterialFloatField(sceneMaterial, "attenuationDistance", 0.0f);
        const float normalScale = ReadMaterialFloatField(sceneMaterial, "normalScale", 1.0f);
        const float refractionStrength = std::clamp(ReadMaterialFloatField(sceneMaterial, "refractionStrength", 1.0f), 0.0f, 1.0f);
        const float reflectionStrength = std::clamp(ReadMaterialFloatField(sceneMaterial, "reflectionStrength", 1.0f), 0.0f, 1.0f);
        const float refractionMode = std::clamp(ReadMaterialFloatField(sceneMaterial, "refractionMode", 1.0f), 0.0f, 2.0f);
        const glm::vec3 scatteringColor = ReadMaterialVec3Field(sceneMaterial, "scatteringColor", glm::vec3(1.0f));
        const float scatteringStrength = std::max(ReadMaterialFloatField(sceneMaterial, "scatteringStrength", 0.0f), 0.0f);

        glass->m_CustomMaterialPayload = VansCustomMaterialPayload{};
        glass->m_CustomMaterialPayload.values[0] = glm::vec4(baseColor, alphaCoverage);
        glass->m_CustomMaterialPayload.values[1] = glm::vec4(roughness, transmission, ior, thickness);
        glass->m_CustomMaterialPayload.values[2] = glm::vec4(attenuationColor, attenuationDistance);
        glass->m_CustomMaterialPayload.values[3] = glm::vec4(normalScale, refractionStrength, reflectionStrength, refractionMode);
        glass->m_CustomMaterialPayload.values[4] = glm::vec4(scatteringColor, scatteringStrength);
        // Slot 4 is encoded into the first unused scalar so the shared custom-material
        // SSBO keeps its existing ABI while glass gains a reflection-mask texture.
        glass->m_CustomMaterialPayload.values[5].x = -1.0f;
        const std::string specularMode = ReadMaterialStringField(sceneMaterial, "specularMode", "ior");
        if (specularMode != "ior" && specularMode != "parameter")
        { error = "Transmission specularMode must be ior or parameter"; return false; }
        const float specular = std::clamp(ReadMaterialFloatField(sceneMaterial, "specular", 0.5f), 0.0f, 1.0f);
        glass->m_CustomMaterialPayload.values[5].y = ReadMaterialBoolField(sceneMaterial, "reflectionGreenIsSpecular", false)
            ? -1.0f - specular : specular;
        glass->m_CustomMaterialPayload.values[5].z = specularMode == "parameter" ? 1.0f : 0.0f;
        glass->m_CustomMaterialPayload.values[5].w = -1.0f;
        glass->m_CustomMaterialPayload.values[7].x = ReadMaterialBoolField(sceneMaterial,"unlit",false) ? 1.0f : 0.0f;
        glass->m_CustomMaterialPayload.values[6] = glm::vec4(
            ReadMaterialVec3Field(sceneMaterial, "emissiveColor", glm::vec3(1.0f)),
            std::max(ReadMaterialFloatField(sceneMaterial, "emissive_intensity", 0.0f), 0.0f));

        glass->m_CustomTextureSlots["baseColor"] = 0;
        glass->m_CustomTextureSlots["normal"] = 1;
        glass->m_CustomTextureSlots["roughness"] = 2;
        glass->m_CustomTextureSlots["thickness"] = 3;
        glass->m_CustomTextureSlots["reflection"] = 4;
        glass->m_CustomTextureSlots["emissive"] = 7;
        glass->m_CustomTextures["baseColor"] = glass->m_BaseColorTexture;
        glass->m_CustomTextures["normal"] = glass->m_NormalTexture;
        glass->m_CustomTextures["roughness"] = glass->m_RoughnessTexture;
        glass->m_CustomTextures["thickness"] = glass->m_ThicknessTexture;
        glass->m_CustomTextures["reflection"] = glass->m_ReflectionTexture;
        glass->m_CustomTextures["emissive"] = resolveTexture("emissive_texture");
        glass->m_CustomTextureSlots["emissive"] = 7;
        glass->m_CustomTextures["emissive"] = resolveTexture("emissive_texture");
        break;
    }
    case VansMaterialType::VAN_GRASS:
    {
        auto* grass = static_cast<VansGrassMaterial*>(material);
        grass->m_AlbedoTexture = resolveOrDefault("basecolor_texture", "defaultAlbedo");
        grass->m_NormalTexture = resolveOrDefault("normal_texture", "defaultNormal");
        grass->m_RoughnessTexture = resolveOrDefault("roughness_texture", "defaultRoughness");
        grass->m_TranslucencyTexture = resolveOrDefault("translucency_texture", "defaultAo");
        grass->m_AOTexture = resolveOrDefault("ao_texture", "defaultAo");
        grass->m_GrassParams.aoStrength = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "aoStrength", grass->m_GrassParams.aoStrength), 0.0f, 1.0f);
        grass->m_GrassParams.normalStrength = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "normalStrength", grass->m_GrassParams.normalStrength), 0.0f, 2.0f);
        grass->m_GrassParams.transmissionStrength = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "transmissionStrength", grass->m_GrassParams.transmissionStrength), 0.0f, 1.0f);
        grass->m_GrassParams.indirectDiffuseStrength = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "indirectDiffuseStrength", grass->m_GrassParams.indirectDiffuseStrength), 0.0f, 2.0f);
        grass->m_GrassParams.rootAoStrength = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "rootAoStrength", 0.0f), 0.0f, 1.0f);
        grass->m_GrassParams.rootAoFalloff = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "rootAoFalloff", 1.0f), 0.1f, 8.0f);
        break;
    }
    case VansMaterialType::VAN_EMISSIVE:
    {
        auto* emissive = static_cast<VansEmissiveMaterial*>(material);
        glm::vec3 emissiveColor = ReadMaterialVec3Field(sceneMaterial, "albedo", glm::vec3(1.0f));
        emissiveColor = ReadMaterialVec3Field(sceneMaterial, "color", emissiveColor);
        emissiveColor = ReadMaterialVec3Field(sceneMaterial, "emissive", emissiveColor);
        emissive->m_BasePBRParam.m_albedo = ReadMaterialVec3Field(sceneMaterial, "emissive_color", emissiveColor);
        const float emissiveIntensity = ReadMaterialFloatField(sceneMaterial, "intensity", 1.0f);
        emissive->m_BasePBRParam.m_roughness = ReadMaterialFloatField(sceneMaterial, "emissive_intensity", emissiveIntensity);
        emissive->m_BasePBRParam.m_metallic = 0.0f;
        emissive->m_BasePBRParam.m_ao = 1.0f;
        emissive->m_BasePBRParam.padding = -1.0f - std::max(emissive->m_BasePBRParam.m_roughness, 0.0f);
        emissive->m_EmissiveTexture = resolveOrDefault("emissive_texture", "defaultAlbedo");

        const std::string videoName = ReadDirectStringField(sceneMaterial, "emissive_video");
        if (!videoName.empty())
        {
            VansVideoTexture* videoTex = scene.GetVideoManager()->Get(videoName);
            if (videoTex && videoTex->IsReady())
            {
                emissive->m_EmissiveTexture = videoTex->GetTexture();
                emissive->m_VideoName = videoName;
                VANS_LOG("[VansScene] Emissive 材质绑定视频纹理: " << videoName);
            }
            else
            {
                VANS_LOG_WARN("[VansScene] emissive_video 未找到或未就绪: " << videoName);
            }
        }
        break;
    }
    case VansMaterialType::VAN_PBR_EMISSIVE:
    {
        auto* emissive = static_cast<VansEmissiveMaterial*>(material);
        emissive->m_BaseColorTexture = resolveOrDefault("basecolor_texture", "defaultAlbedo");
        emissive->m_NormalTexture = resolveOrDefault("normal_texture", "defaultNormal");
        emissive->m_MetalTexture = resolveTexture("metallic_texture");
        if (emissive->m_MetalTexture == nullptr)
            emissive->m_MetalTexture = resolveTexture("metal_texture");
        emissive->m_MetalTexture = scene.ResolveTextureAssetOrDefault(emissive->m_MetalTexture, "defaultMetal");
        emissive->m_RoughnessTexture = resolveOrDefault("roughness_texture", "defaultRoughness");
        emissive->m_EmissiveTexture = resolveOrDefault("emissive_texture", "defaultMetal");

        glm::vec3 pbrColor = ReadMaterialVec3Field(sceneMaterial, "color", glm::vec3(1.0f));
        pbrColor = ReadMaterialVec3Field(sceneMaterial, "basecolor", pbrColor);
        pbrColor = ReadMaterialVec3Field(sceneMaterial, "baseColor", pbrColor);
        emissive->m_BasePBRParam.m_albedo = ReadMaterialVec3Field(sceneMaterial, "albedo", pbrColor);
        const float specular = std::clamp(ReadMaterialFloatField(sceneMaterial, "specular", 0.5f), 0.0f, 1.0f);
        emissive->m_BasePBRParam.m_specular = ReadMaterialBoolField(sceneMaterial, "metallicGreenIsSpecular", false)
            ? -1.0f - specular : specular;
        emissive->m_BasePBRParam.m_metallic = ReadMaterialFloatField(sceneMaterial, "metallic", 1.0f);
        emissive->m_BasePBRParam.m_roughness = ReadMaterialFloatField(sceneMaterial, "roughness", 1.0f);
        emissive->m_BasePBRParam.m_ao = ReadMaterialFloatField(sceneMaterial, "ao", 1.0f);
        emissive->m_BasePBRParam.padding = std::max(
            ReadMaterialFloatField(sceneMaterial, "emissive_intensity", 1.0f), 0.0f);
        break;
    }
    case VansMaterialType::VAN_DECAL:
    {
        auto* decal = static_cast<VansDecalMaterial*>(material);
        auto unit = [&](const char* key, float fallback) {
            return std::clamp(ReadMaterialFloatField(sceneMaterial, key, fallback), 0.0f, 1.0f);
        };
        decal->m_CustomMaterialPayload.values[0] = glm::vec4(
            ReadMaterialVec3Field(sceneMaterial, "albedo", glm::vec3(1.0f)), unit("opacity", 1.0f));
        decal->m_CustomMaterialPayload.values[1] = glm::vec4(unit("roughness", 0.5f),
            unit("colorWeight", 1.0f), unit("normalWeight", 1.0f), unit("roughnessWeight", 1.0f));
        decal->m_CustomMaterialPayload.values[2].x = std::round(std::clamp(
            ReadMaterialFloatField(sceneMaterial, "sortPriority", 0.0f), -32768.0f, 32767.0f));
        // 横向铺开的路径贴图可在样条贴花上交换 UV 轴，普通贴花仍沿用原坐标。
        decal->m_CustomMaterialPayload.values[2].y = unit("swapSplineUV", 0.0f) >= 0.5f ? 1.0f : 0.0f;
        // 样条贴花可把第四张纹理作为 AO；覆盖率保持独立且完整。
        decal->m_CustomMaterialPayload.values[2].z = unit("splineCoverageAsAO", 0.0f) >= 0.5f ? 1.0f : 0.0f;
        decal->m_CustomMaterialPayload.values[2].w = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "splineCrossScale", 1.0f), 0.01f, 16.0f);
        decal->m_CustomMaterialPayload.values[3].x = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "splineCrossOffset", 0.0f), -16.0f, 16.0f);
        decal->m_CustomMaterialPayload.values[3].y = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "splineSideFadeFraction", 0.0f), 0.0f, 0.5f);
        decal->m_CustomMaterialPayload.values[3].z = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "splineEndFadeMeters", 0.0f), 0.0f, 1000.0f);
        decal->m_CustomMaterialPayload.values[3].w = unit("splineEdgeNoiseStrength", 0.0f);
        decal->m_CustomMaterialPayload.values[4].x = std::clamp(
            ReadMaterialFloatField(sceneMaterial, "splineEdgeNoiseScale", 1.0f), 0.01f, 100.0f);
        decal->m_CustomMaterialPayload.values[5].x = -1.0f;
        decal->m_CustomTextureSlots = {{"basecolor", 0}, {"normal", 1}, {"roughness", 2}, {"coverage", 3}};
        decal->m_CustomTextures["basecolor"] = resolveOrDefault("basecolor_texture", "defaultAlbedo");
        decal->m_CustomTextures["normal"] = resolveOrDefault("normal_texture", "defaultNormal");
        decal->m_CustomTextures["roughness"] = resolveOrDefault("roughness_texture", "defaultRoughness");
        decal->m_CustomTextures["coverage"] = resolveOrDefault("coverage_texture", "defaultAo");
        if (auto* noise=resolveTexture("noise_texture"))
        {
            decal->m_CustomTextureSlots["noise"] = 4;
            decal->m_CustomTextures["noise"] = noise;
        }
        break;
    }
    default:
        break;
    }
    return true;
}

	bool VansSceneMaterialBuilder::LoadMaterials(VansScene& scene, const Vans::VansSceneMaterialConfigs& materialData,
		const Vans::VansSceneProjectContext& project, std::string& error)
	{
		for (const Vans::VansSceneMaterialConfig& sceneMaterial : materialData)
		{
			const std::string materialName = ReadDirectStringField(sceneMaterial, "name", "<unnamed>");
			VansMaterialType materialType = ParseMaterialType(
				ReadDirectStringField(sceneMaterial, "type"),
				materialName);
			VansMaterial* material = CreateMaterialForType(materialType);
			material->m_MaterialType = materialType;
			PopulateMaterialPassShaders(material, materialType);
			if (!PopulateMaterial(scene, material, materialType, sceneMaterial, project, error))
            {
                delete material;
                error = materialName + ": " + error;
                return false;
            }
			material->SetName(materialName);
			ApplyMaterialShaderOverrides(material);
			scene.AddMaterialAsset(material);
		}
        return true;
	}

}
