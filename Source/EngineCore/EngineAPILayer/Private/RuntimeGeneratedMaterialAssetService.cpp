#include "../../AssetCore/VansBuiltInAssetCatalog.h"
#include "RuntimeGeneratedMaterialAssetService.h"

#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AssetCore/VansAssetMeta.h"
#include "../../AssetCore/VansMaterialAuthoringAsset.h"
#include "../../AssetCore/Serialization/VansAssetMetaJsonCodec.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../RenderCore/VansMaterial.h"
#include "../../RenderCore/VansRenderNode.h"
#include "../../RenderCore/VulkanCore/VansMesh.h"
#include "../../RenderCore/VulkanCore/VansTexture.h"
#include "../../Util/VansLog.h"

#include <../../GLM/glm.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

namespace Vans::EditorAPI
{
namespace
{
std::string SafeRuntimeAssetName(std::string value)
{
	if (value.empty())
		value = "Unnamed";
	for (char& c : value)
	{
		const unsigned char uc = static_cast<unsigned char>(c);
		if (!std::isalnum(uc) && c != '_' && c != '-')
			c = '_';
	}
	while (!value.empty() && value.front() == '_') value.erase(value.begin());
	while (!value.empty() && value.back() == '_') value.pop_back();
	if (value.empty())
		value = "Unnamed";
	if (value.size() > 96)
		value.resize(96);
	return value;
}

Vans::VansSerializedValue TextureReferenceValue(const std::string& guid)
{
	return Vans::VansSerializedValue::Object({
		{ "guid", Vans::VansSerializedValue::String(guid) }
	});
}

bool IsGuidString(const std::string& value)
{
	Vans::VansAssetGuid parsed;
	return Vans::VansAssetGuid::TryParse(value, parsed);
}

std::string LowerAscii(std::string value)
{
	std::transform(value.begin(), value.end(), value.begin(),
		[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return value;
}

std::string ResolveRuntimeTextureGuid(
	const std::string& textureName,
	Vans::VansAssetDatabase* database,
	const std::string& rootName)
{
	if (textureName.empty())
		return {};
	if (IsGuidString(textureName))
		return textureName;
	if (database == nullptr)
		return {};

	const std::string wanted = LowerAscii(std::filesystem::path(textureName).stem().string());
	const std::string rootToken = LowerAscii(SafeRuntimeAssetName(rootName));
	std::string fallbackGuid;
	for (const Vans::VansAssetRecord& record : database->All())
	{
		if (record.type != Vans::VansAssetType::Texture || record.state == Vans::VansAssetState::Missing)
			continue;
		const std::string recordStem = LowerAscii(record.sourcePath.stem().string());
		const std::string recordFile = LowerAscii(record.sourcePath.filename().string());
		if (recordStem != wanted && recordFile != LowerAscii(textureName))
			continue;

		if (fallbackGuid.empty())
			fallbackGuid = record.guid.ToString();
		const std::string recordPath = LowerAscii(record.sourcePath.generic_string());
		if (!rootToken.empty() && recordPath.find(rootToken) != std::string::npos)
			return record.guid.ToString();
	}
	return fallbackGuid;
}

std::string ResolveRuntimeTextureGuid(
	VansGraphics::VansTexture* texture,
	Vans::VansAssetDatabase* database,
	const std::string& rootName)
{
	return texture ? ResolveRuntimeTextureGuid(texture->m_AssetName, database, rootName) : std::string{};
}

bool IsDefaultRuntimeTextureName(const std::string& textureName)
{
	const std::string lowered = LowerAscii(std::filesystem::path(textureName).stem().string());
	return lowered == "defaultalbedo" ||
		   lowered == "defaultnormal" ||
		   lowered == "defaultmetal" ||
		   lowered == "defaultroughness" ||
		   lowered == "defaultao";
}

void AddTextureRefFromPathIfResolvable(
	Vans::VansSerializedValue& textures,
	const char* slot,
	const std::string& texturePath,
	Vans::VansAssetDatabase* database,
	const std::string& rootName)
{
	const std::string textureGuid = ResolveRuntimeTextureGuid(texturePath, database, rootName);
	if (!textureGuid.empty())
		Vans::SetSerializedObjectField(textures, slot, TextureReferenceValue(textureGuid));
}

Vans::VansMaterialAuthoringAsset BuildFbxMaterialAsset(
	const VansGraphics::FBXSubmeshMaterialInfo& fbxInfo,
	Vans::VansAssetDatabase* database,
	const std::string& rootName)
{
	Vans::VansMaterialAuthoringAsset asset;

	if (fbxInfo.IsTransparent())
	{
        asset.SetShader(Vans::VansBuiltInAssetCatalog::SimpleColorShader);
        AddTextureRefFromPathIfResolvable(asset.textures, "Diffuse", fbxInfo.diffuseTexPath, database, rootName);
        AddTextureRefFromPathIfResolvable(asset.textures, "OpacityMap", fbxInfo.opacityTexPath, database, rootName);
		return asset;
	}

	asset.SetShader(Vans::VansBuiltInAssetCatalog::LitShader);
	asset.parameters = Vans::CreatePbrMaterialAuthoringParameters(
		fbxInfo.diffuseColor[0],
		fbxInfo.diffuseColor[1],
		fbxInfo.diffuseColor[2],
		fbxInfo.metallic,
		fbxInfo.roughness,
		1.0f);

	asset.textures = Vans::VansSerializedValue::Object({});
	AddTextureRefFromPathIfResolvable(asset.textures, "BaseMap", fbxInfo.diffuseTexPath, database, rootName);
	AddTextureRefFromPathIfResolvable(asset.textures, "NormalMap", fbxInfo.normalTexPath, database, rootName);
	AddTextureRefFromPathIfResolvable(asset.textures, "MetalMap", fbxInfo.metallicTexPath, database, rootName);
	AddTextureRefFromPathIfResolvable(asset.textures, "RoughnessMap", fbxInfo.roughnessTexPath, database, rootName);
	AddTextureRefFromPathIfResolvable(asset.textures, "AoMap", fbxInfo.aoTexPath, database, rootName);
	return asset;
}

// 使用已经解析的共享定义，导入的内存纹理按声明键补上稳定引用。
void ProjectRuntimeTextures(VansMaterialAuthoringAsset& asset, const VansGraphics::VansMaterial& material,
    VansAssetDatabase& database, const std::string& rootName)
{
    if (!material.m_Config.definition) return;
    for (const auto& field : material.m_Config.definition->fields)
    {
        if (!field.IsTexture() || FindObjectField(asset.textures, field.key)) continue;
        const auto it = material.m_FieldTextures.find(field.key);
        if (it == material.m_FieldTextures.end()) continue;
        std::vector<VansSerializedValue> refs;
        for (auto* texture : it->second)
        {
            if (!texture || IsDefaultRuntimeTextureName(texture->m_AssetName)) break;
            const auto guid = ResolveRuntimeTextureGuid(texture, &database, rootName);
            if (guid.empty()) break;
            refs.push_back(TextureReferenceValue(guid));
        }
        if (field.arraySize && refs.size() == field.arraySize)
            SetSerializedObjectField(asset.textures, field.key, VansSerializedValue::Array(std::move(refs)));
        else if (!field.arraySize && refs.size() == 1)
            SetSerializedObjectField(asset.textures, field.key, refs.front());
    }
}
}

std::string SanitizeRuntimeGeneratedMaterialText(std::string value)
{
	for (char& c : value)
	{
		const unsigned char uc = static_cast<unsigned char>(c);
		if (uc < 0x20 || uc >= 0x7f)
			c = '_';
	}
	return value;
}

RuntimeGeneratedMaterialDraft BuildRuntimeGeneratedMaterialDraft(
	const std::string& rootName,
	VansGraphics::VansRenderNode* node,
	Vans::VansAssetDatabase& database)
{
	RuntimeGeneratedMaterialDraft draft;
	if (node == nullptr || node->m_Material == nullptr)
		return draft;

	const std::string materialName = SafeRuntimeAssetName(
		rootName + "_" + node->m_Material->m_AssetName + "_" + std::to_string(node->m_SubmeshIndex));
	const std::filesystem::path materialDir = database.AssetsRoot() / "Generated" / "MultiMeshMaterials" / SafeRuntimeAssetName(rootName);
	const std::filesystem::path materialPath = materialDir / (materialName + ".mat");
	if (const auto existing = database.Find(materialPath);
		existing && existing->state != Vans::VansAssetState::Missing)
	{
		draft.guid = existing->guid.ToString();
		draft.sourcePath = existing->sourcePath.string();
		return draft;
	}
	const Vans::VansAssetGuid guid = Vans::VansAssetGuid::FromStableName(
		"ForestEngine.RuntimeGeneratedMaterial", materialPath.generic_string());

	Vans::VansMaterialAuthoringAsset materialAsset;
	if (node->m_SourceMesh != nullptr &&
		node->m_SubmeshIndex != UINT32_MAX &&
		!node->m_SourceMesh->m_SubmeshMaterialInfos.empty())
	{
		const auto& materialInfos = node->m_SourceMesh->m_SubmeshMaterialInfos;
		const VansGraphics::FBXSubmeshMaterialInfo& fbxInfo =
			node->m_SubmeshIndex < materialInfos.size() ? materialInfos[node->m_SubmeshIndex] : materialInfos[0];
		materialAsset = BuildFbxMaterialAsset(fbxInfo, &database, rootName);
	}
	else
	{
        const auto& config = node->m_Material->m_Config;
        if (!config.definition) return draft;
        materialAsset.SetShader(config.shaderGuid.ToString());
        for (const auto& field : config.definition->fields)
        {
            if (field.IsTexture()) continue;
            const auto* value = FindObjectField(config.values.parameters, field.key);
            if (value && !SerializedValuesEqual(field.defaultValue, *value))
                SetSerializedObjectField(materialAsset.parameters, field.key, *value);
        }
        materialAsset.textures = config.values.textures;
	}
    ProjectRuntimeTextures(materialAsset, *node->m_Material, database, rootName);
	materialAsset.guid = guid.ToString();
	materialAsset.importSource = Vans::VansSerializedValue::Object({
		{ "model", Vans::VansSerializedValue::String(rootName) },
		{ "sourceNode", Vans::VansSerializedValue::String(SanitizeRuntimeGeneratedMaterialText(
			node->m_Mesh ? node->m_Mesh->m_SourceNodeName : std::string{})) },
		{ "sourceMaterial", Vans::VansSerializedValue::String(SanitizeRuntimeGeneratedMaterialText(
			node->m_Material->m_AssetName)) },
		{ "submeshIndex", Vans::VansSerializedValue::Int(static_cast<std::int64_t>(node->m_SubmeshIndex)) },
		{ "generatedFor", Vans::VansSerializedValue::String("runtimeMultiMeshExpansion") }
	});

	Vans::VansAssetMeta meta;
	meta.guid = guid;
	meta.importer = "MaterialImporter";
	meta.version = 1u;
	meta.SetStringSetting("generatedFrom", rootName);
	meta.SetStringSetting("generatedFor", "runtimeMultiMeshExpansion");
	std::string encodeError;
	Vans::VansSerializedValue metaRoot;
	if (!Vans::VansAssetMetaJsonCodec::Encode(meta, metaRoot, encodeError))
	{
		VANS_LOG_ERROR("[MultiMeshMaterialGen] Failed encoding generated material meta: "
			<< encodeError);
		return draft;
	}
	draft.guid = guid.ToString();
	draft.sourcePath = materialPath.string();
	draft.sourceCanonicalJson = Vans::EncodeSerializedValueJson<nlohmann::ordered_json>(
		Vans::WriteMaterialAuthoringAssetRoot(materialAsset)).dump();
	draft.metaCanonicalJson = Vans::EncodeSerializedValueJson<nlohmann::ordered_json>(
		metaRoot).dump();
	draft.requiresSave = true;
	return draft;
}
}
