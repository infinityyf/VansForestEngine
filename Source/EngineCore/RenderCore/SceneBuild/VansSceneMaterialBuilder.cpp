#include "VansSceneShaderPrograms.h"
#include "../../AssetCore/VansSurfaceTemplate.h"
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
struct VansMaterialSession
{
    // 只保留被脚本覆盖的字段，轨道的基础值仍由时间轴仲裁。
    std::unordered_map<std::string, Vans::VansSerializedValue> originals;
    std::unordered_map<std::string, VansGpuHandle> textures;
};
namespace
{
using Config = Vans::VansSceneMaterialConfig;
using Value = Vans::VansSerializedValue;
const Vans::VansShaderField* TextureField(const Config& config, std::string_view semantic)
{
    for (const auto& field : config.definition->fields)
        if (field.IsTexture() && (field.semantic.empty() ? field.key : field.semantic) == semantic)
            return &field;
    return nullptr;
}

std::string TextureGuid(const Config& config, const std::string& semantic)
{
    const auto* field = TextureField(config, semantic);
    const auto* ref = field ? FindObjectField(config.values.textures, field->key) : nullptr;
    return ref ? ReadSerializedStringField(*ref, "guid") : std::string{};
}

VansMaterial* FindStandardPbrMaterial(VansScene& scene, const std::string& guid)
{
    auto* material = guid.empty() ? nullptr : dynamic_cast<VansMaterial*>(scene.FindMaterialAsset(guid));
    if (!material || !material->m_Lit || material->GetGlobalMaterialIndex() < 0 ||
        !scene.GetMaterialManager()->HasGlobalBindlessSlot(static_cast<std::size_t>(material->GetGlobalMaterialIndex()) * 5 + 4))
        return nullptr;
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
            std::string error;
            if (!VansSceneMaterialBuilder::ValidateRayUse(*node, target->m_Config, target->m_Config.values.parameters, error))
            { VANS_LOG_WARN("[MaterialLiveEdit] " << error); return false; }
            changes.emplace_back(node, target);
            overrides.emplace(node, target);
        }
        auto* device = dynamic_cast<VansVKDevice*>(&backend);
        if (!matched || !device || !device->ApplyRayTracingMaterialOverridesAtIdle(overrides))
            return false;
        // 普通 PBR 的节点描述符与材质无关，后续帧提取读取新的公共材质索引。
        for (const auto& [node, material] : changes)
        {
            node->SetMaterial(material);
            node->PublishMaterialDrawBindings();
        }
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
    const char* fallback;
    VansTexture* VansLitInputs::* member;
};

constexpr std::array<PbrTextureSlot, 5> PbrTextureSlots{{
    {"basecolor", "defaultAlbedo", &VansLitInputs::m_BaseColorTexture},
    {"normal", "defaultNormal", &VansLitInputs::m_NormalTexture},
    {"metallic", "defaultMetal", &VansLitInputs::m_MetalTexture},
    {"roughness", "defaultRoughness", &VansLitInputs::m_RoughnessTexture},
    {"ao", "defaultAo", &VansLitInputs::m_AoTexture}
}};

bool BindPrograms(VansMaterial& material, const Config& config, std::string& error)
{
    auto& manager = VansShaderManager::Get();
    if (!config.definition || config.definition->programs.empty())
    {
        error = "Missing Shader definition for " + config.guid.ToString();
        return false;
    }
    const auto* field = FindObjectField(config.values.parameters, "doubleSided");
    const bool twoSided = field && ReadSerializedBool(*field, false);
    const auto add = [&](const std::string& usage, const std::string& prototype) {
        if (!ShaderUsageEnabled(usage, manager.Target().features)) return true;
        auto key = Vans::ShaderProgramId(config.shaderGuid.ToString(), usage);
        if (twoSided && Vans::SurfaceHasCullVariant(prototype)) key += "/twoSided";
        auto* shader = manager.FindGraphicsShader(key);
        if (!shader || material.HasPass(usage))
        {
            error = "Missing or ambiguous graphics program " + key + " for " + config.guid.ToString();
            return false;
        }
        material.SetPassShader(usage, shader);
        return true;
    };
    for (const auto& program : config.definition->programs)
        if (!add(program.usage, program.prototype)) return false;
    if (config.definition->surface == "Hair")
        for (const auto& variant : Vans::HairViewVariants)
            if (!add(variant.usage, variant.prototype)) return false;
    return true;
}

float ParameterNumber(const Value& parameters, const char* key, float fallback)
{
    const auto* field = FindObjectField(parameters, key);
    return field ? static_cast<float>(ReadSerializedNumber(*field, fallback)) : fallback;
}

void ProjectCoverage(VansLitInputs& inputs, const Value& parameters)
{
    inputs.m_AlphaTestEnabled = ReadSerializedBoolField(parameters, "alphaTest", false);
    inputs.m_AlphaCutoff = std::clamp(ParameterNumber(parameters, "alphaCutoff", 0.5f), 0.0f, 1.0f);
    inputs.m_BasePBRParam.padding = inputs.m_AlphaTestEnabled ? inputs.m_AlphaCutoff : 0.0f;
}

bool ProjectParameters(VansMaterial& material, const Value& parameters, std::string& error)
{
    const auto number = [&](const char* key, float fallback) {
        return ParameterNumber(parameters, key, fallback);
    };
    const auto flag = [&](const char* key, bool fallback) {
        const auto* field = FindObjectField(parameters, key);
        return field ? ReadSerializedBool(*field, fallback) : fallback;
    };
    const auto text = [&](const char* key, const char* fallback) {
        return ReadSerializedStringField(parameters, key, fallback);
    };
    const auto color = [&](const char* key, glm::vec3 fallback) {
        const auto* field = FindObjectField(parameters, key);
        if (!field || field->arrayItems.size() < 3) return fallback;
        for (int i = 0; i < 3; ++i)
            fallback[i] = static_cast<float>(ReadSerializedNumber(field->arrayItems[i], fallback[i]));
        return fallback;
    };

    if (auto* pbr = material.m_Lit.get())
    {
        pbr->m_BasePBRParam.m_albedo = color("albedo", glm::vec3(1.0f));
        const float specular = std::clamp(number("specular", 0.5f), 0.0f, 1.0f);
        pbr->m_BasePBRParam.m_specular = flag("metallicGreenIsSpecular", false)
            ? -1.0f - specular : specular;
        if (flag("subsurfaceTexture", false))
            pbr->m_BasePBRParam.m_specular = flag("metallicGreenIsSpecular", false)
                ? -6.0f - specular : -4.0f - specular;
        pbr->m_BasePBRParam.m_metallic = number("metallic", 0.0f);
        pbr->m_BasePBRParam.m_roughness = number("roughness", 0.5f);
        pbr->m_BasePBRParam.m_ao = number("ao", 1.0f);
        pbr->m_EdgeRefraction = flag("edgeRefraction", false);
        pbr->m_RefractionGlitch = flag("refractionGlitch", false);
        ProjectCoverage(*pbr, parameters);
        pbr->m_TreeLeafParams.subsurfaceColorAndStrength = glm::vec4(
            color("leafSubsurfaceColor", {0.70f, 1.00f, 0.32f}), number("leafTransmission", 0.75f));
        pbr->m_TreeLeafParams.scattering = glm::vec4(number("leafWrap", 0.50f),
            number("leafScatterRoughness", 0.60f), number("leafSpecularScale", 0.45f), number("leafAlphaClip", 0.50f));
        pbr->m_TreeLeafParams.reserved.x = pbr->m_AlphaTestEnabled ? 1.0f : 0.0f;
    }
    if (auto* cloth = material.m_Cloth.get())
    {
        Vans::VansClothMaterialParameters proposed;
        for (const auto& [key, unused] : Vans::WriteClothMaterialParameters(proposed).objectFields)
            if (const auto* value = FindObjectField(parameters, key))
                if (!Vans::ApplyClothMaterialParameter(proposed, key, *value, error)) return false;
        if (proposed.alphaMode == Vans::VansClothAlphaMode::Mask && !cloth->m_OpacityTexture)
        { error = "Masked Cloth requires an opacity map"; return false; }
        cloth->m_Params = proposed;
    }
    if (auto* hair = material.m_Hair.get())
    {
        Vans::VansHairMaterialParameters proposed;
        for (const auto& [key, unused] : Vans::WriteHairMaterialParameters(proposed).objectFields)
            if (const auto* value = FindObjectField(parameters, key))
                if (!Vans::ApplyHairMaterialParameter(proposed, key, *value, error)) return false;
        if (proposed.flowStrength > 0 && !hair->m_FlowTexture)
        { error = "Hair flowStrength requires a flow map"; return false; }
        hair->m_Params = proposed;
    }
    if (auto* skin = material.m_Skin.get())
    {
        const auto profile = text("skinProfilePreset", "neutral");
        if (!skin->ApplySkinProfilePreset(profile))
        { error = "Unknown skin profile " + profile; return false; }
        skin->m_BasePBRParam.m_albedo = color("scatterColor", skin->m_BasePBRParam.m_albedo);
        skin->m_BasePBRParam.m_roughness = number("roughness", skin->m_BasePBRParam.m_roughness);
        skin->m_BasePBRParam.m_metallic = number("normalStrength", skin->m_BasePBRParam.m_metallic);
        skin->m_BasePBRParam.m_ao = number("scatterAmount", skin->m_BasePBRParam.m_ao);
        skin->m_BasePBRParam.padding = number("specularScale", skin->m_BasePBRParam.padding);
        auto& row = skin->m_SkinParams;
        row.roughnessNormalSpecular.w = number("transmissionScale", row.roughnessNormalSpecular.w);
        row.lobeIOR = {number("primaryRoughnessScale", row.lobeIOR.x), number("secondaryRoughnessScale", row.lobeIOR.y),
            number("skinIor", row.lobeIOR.z), number("specularLobeMix", row.lobeIOR.w)};
        row.profileControls = {number("diffusionRadiusScale", row.profileControls.x),
            number("thinnessScale", row.profileControls.y), number("transmissionDepthScale", row.profileControls.z),
            number("ambientScatterScale", row.profileControls.w)};
        row.profileShape = glm::vec4(color("profileScatterRadius", glm::vec3(row.profileShape)),
            number("boundaryColorBleed", row.profileShape.w));
        row.profileLUT.x = number("skinProfileLutLayer", -1.0f);
        row.profileLUT.y = TextureGuid(material.m_Config, "thickness").empty() ? 0.0f : 1.0f;
        skin->m_UseExplicitSkinProfileLUTLayer = row.profileLUT.x >= 0.0f;
        if (kRenderDiagnostics) row.debugControls.x = number("skinDebugView", 0.0f);
    }
    if (auto* sss = material.m_Subsurface.get())
    {
        sss->m_ScatteringDistance = number("scatteringDistance", 12.0f);
        sss->m_Thickness = number("thickness", 5.0f);
        sss->m_SubsurfaceAmount = number("subsurfaceAmount", 1.0f);
        sss->m_CurvatureInfluence = number("curvatureInfluence", 0.35f);
        sss->m_IOR = number("ior", 1.4f);
        sss->m_SubsurfaceColor = color("subsurfaceColor", {1.0f, 0.35f, 0.2f});
        sss->m_BasePBRParam.m_albedo = sss->m_SubsurfaceColor;
        sss->m_BasePBRParam.m_roughness = sss->m_ScatteringDistance;
        sss->m_BasePBRParam.m_metallic = sss->m_Thickness;
        sss->m_BasePBRParam.m_ao = sss->m_SubsurfaceAmount;
        sss->m_BasePBRParam.padding = sss->m_IOR;
    }
    if (material.m_Glass)
    {
        const glm::vec3 baseColor = color("albedo", glm::vec3(1.0f));

        const float alphaCoverage = number("alphaCoverage", 1.0f);
        const float roughness = number("roughness", 0.02f);
        const float transmission = number("transmission", 1.0f);
        const float ior = number("ior", 1.5f);
        const float thickness = number("thickness", 0.01f);
        glm::vec3 attenuationColor = color("attenuationColor", glm::vec3(1.0f));
        const float attenuationDistance = number("attenuationDistance", 0.0f);
        const float normalScale = number("normalScale", 1.0f);
        const float refractionStrength = std::clamp(number("refractionStrength", 1.0f), 0.0f, 1.0f);
        const float reflectionStrength = std::clamp(number("reflectionStrength", 1.0f), 0.0f, 1.0f);
        const float refractionMode = std::clamp(number("refractionMode", 1.0f), 0.0f, 2.0f);
        const glm::vec3 scatteringColor = color("scatteringColor", glm::vec3(1.0f));
        const float scatteringStrength = std::max(number("scatteringStrength", 0.0f), 0.0f);

        material.m_CustomMaterialPayload = VansCustomMaterialPayload{};
        material.m_CustomMaterialPayload.values[0] = glm::vec4(baseColor, alphaCoverage);
        material.m_CustomMaterialPayload.values[1] = glm::vec4(roughness, transmission, ior, thickness);
        material.m_CustomMaterialPayload.values[2] = glm::vec4(attenuationColor, attenuationDistance);
        material.m_CustomMaterialPayload.values[3] = glm::vec4(normalScale, refractionStrength, reflectionStrength, refractionMode);
        material.m_CustomMaterialPayload.values[4] = glm::vec4(scatteringColor, scatteringStrength);
        // Slot 4 is encoded into the first unused scalar so the shared custom-material
        // SSBO keeps its existing ABI while glass gains a reflection-mask texture.
        material.m_CustomMaterialPayload.values[5].x = -1.0f;
        const std::string specularMode = text("specularMode", "ior");
        if (specularMode != "ior" && specularMode != "parameter")
        { error = "Transmission specularMode must be ior or parameter"; return false; }
        const float specular = std::clamp(number("specular", 0.5f), 0.0f, 1.0f);
        material.m_CustomMaterialPayload.values[5].y = flag("reflectionGreenIsSpecular", false)
            ? -1.0f - specular : specular;
        material.m_CustomMaterialPayload.values[5].z = specularMode == "parameter" ? 1.0f : 0.0f;
        material.m_CustomMaterialPayload.values[5].w = -1.0f;
        material.m_CustomMaterialPayload.values[7].x = flag("unlit",false) ? 1.0f : 0.0f;
        material.m_CustomMaterialPayload.values[6] = glm::vec4(
            color("emissiveColor", glm::vec3(1.0f)),
            std::max(number("emissive_intensity", 0.0f), 0.0f));
    }
    if (auto* grass = material.m_Grass.get())
    {
        grass->m_GrassParams.aoStrength = std::clamp(
            number("aoStrength", grass->m_GrassParams.aoStrength), 0.0f, 1.0f);
        grass->m_GrassParams.normalStrength = std::clamp(
            number("normalStrength", grass->m_GrassParams.normalStrength), 0.0f, 2.0f);
        grass->m_GrassParams.transmissionStrength = std::clamp(
            number("transmissionStrength", grass->m_GrassParams.transmissionStrength), 0.0f, 1.0f);
        grass->m_GrassParams.indirectDiffuseStrength = std::clamp(
            number("indirectDiffuseStrength", grass->m_GrassParams.indirectDiffuseStrength), 0.0f, 2.0f);
        grass->m_GrassParams.rootAoStrength = std::clamp(
            number("rootAoStrength", 0.0f), 0.0f, 1.0f);
        grass->m_GrassParams.rootAoFalloff = std::clamp(
            number("rootAoFalloff", 1.0f), 0.1f, 8.0f);
    }
    if (auto* emission = material.m_Emission.get())
    {
        auto& row = emission->m_BasePBRParam;
        const float intensity = std::max(0.0f, number("emissive_intensity", 1.0f));
        if (emission->lit)
        {
            row.m_albedo = color("albedo", glm::vec3(1.0f));
            const float specular = number("specular", 0.5f);
            row.m_specular = flag("metallicGreenIsSpecular", false) ? -1.0f - specular : specular;
            row.m_metallic = number("metallic", 1.0f);
            row.m_roughness = number("roughness", 1.0f);
            row.m_ao = number("ao", 1.0f);
            row.padding = intensity;
        }
        else
        {
            row.m_albedo = color("emissive_color", glm::vec3(1.0f));
            row.m_roughness = intensity;
            row.m_metallic = 0.0f;
            row.m_ao = 1.0f;
            row.padding = -1.0f - intensity;
        }
    }
    if (material.HasPass(VansPass::DECAL_MODIFIER))
    {
        auto unit = [&](const char* key, float fallback) {
            return std::clamp(number(key, fallback), 0.0f, 1.0f);
        };
        material.m_CustomMaterialPayload.values[0] = glm::vec4(
            color("albedo", glm::vec3(1.0f)), unit("opacity", 1.0f));
        material.m_CustomMaterialPayload.values[1] = glm::vec4(unit("roughness", 0.5f),
            unit("colorWeight", 1.0f), unit("normalWeight", 1.0f), unit("roughnessWeight", 1.0f));
        material.m_CustomMaterialPayload.values[2].x = std::round(std::clamp(
            number("sortPriority", 0.0f), -32768.0f, 32767.0f));
        // 横向铺开的路径贴图可在样条贴花上交换 UV 轴，普通贴花仍沿用原坐标。
        material.m_CustomMaterialPayload.values[2].y = unit("swapSplineUV", 0.0f) >= 0.5f ? 1.0f : 0.0f;
        // 样条贴花可把第四张纹理作为 AO；覆盖率保持独立且完整。
        material.m_CustomMaterialPayload.values[2].z = unit("splineCoverageAsAO", 0.0f) >= 0.5f ? 1.0f : 0.0f;
        material.m_CustomMaterialPayload.values[2].w = std::clamp(
            number("splineCrossScale", 1.0f), 0.01f, 16.0f);
        material.m_CustomMaterialPayload.values[3].x = std::clamp(
            number("splineCrossOffset", 0.0f), -16.0f, 16.0f);
        material.m_CustomMaterialPayload.values[3].y = std::clamp(
            number("splineSideFadeFraction", 0.0f), 0.0f, 0.5f);
        material.m_CustomMaterialPayload.values[3].z = std::clamp(
            number("splineEndFadeMeters", 0.0f), 0.0f, 1000.0f);
        material.m_CustomMaterialPayload.values[3].w = unit("splineEdgeNoiseStrength", 0.0f);
        material.m_CustomMaterialPayload.values[4].x = std::clamp(
            number("splineEdgeNoiseScale", 1.0f), 0.01f, 100.0f);
        material.m_CustomMaterialPayload.values[5].x = -1.0f;
    }
    return true;
}

VansTexture* ResolveMaterialTextureOrDefault(VansScene& scene, const Vans::VansShaderField& field,
    const Value* reference, bool streamed)
{
    if (reference)
    {
        const auto guid = ReadSerializedStringField(*reference, "guid");
        auto* texture = dynamic_cast<VansTexture*>(streamed ?
            scene.FindPlannedTextureAssetByGuid(guid) : scene.FindTextureAssetByGuid(guid));
        return texture && texture->m_TextureType == TEXTURE_2D ? texture : nullptr;
    }
    if (field.fallback == "none" || field.fallback == "required") return nullptr;
    const char* fallback = field.fallback == "flatNormal" ? "defaultNormal" :
        field.fallback == "black" ? "defaultMetal" :
        field.sampling == "color" ? "defaultAlbedo" : "defaultAo";
    if (field.semantic == "roughness" && field.fallback == "white") fallback = "defaultRoughness";
    if (field.semantic == "cavity") fallback = "defaultSkinCavity";
    if (field.semantic == "scatter_mask") fallback = "defaultSkinMask";
    return scene.ResolveTextureAssetOrDefault(nullptr, fallback);
}

bool ProjectTextures(VansScene& scene, VansMaterial& material, std::string& error)
{
    const auto& config = material.m_Config;
    const auto& surface = config.definition->surface;
    for (const auto& field : config.definition->fields)
    {
        if (!field.IsTexture()) continue;
        const auto* value = FindObjectField(config.values.textures, field.key);
        auto& elements = material.m_FieldTextures[field.key];
        for (std::uint32_t i = 0; i < std::max(1u, field.arraySize); ++i)
        {
            const auto* ref = field.arraySize && value ? &value->arrayItems.at(i) : value;
            auto* texture = ResolveMaterialTextureOrDefault(scene, field, ref, surface == "PBR");
            if (!texture && (ref || field.fallback != "none"))
            {
                error = "Shader " + config.shaderGuid.ToString() + ", line " + std::to_string(field.line) +
                    " cannot resolve texture " + field.key + "[" + std::to_string(i) + "]";
                return false;
            }
            elements.push_back(texture);
        }
    }
    return true;
}

void BindTextureInputs(VansScene& scene, VansMaterial& material)
{
    const auto& config = material.m_Config;
    const auto& surface = config.definition->surface;
    const auto get = [&](const char* semantic) -> VansTexture* {
        const auto* field = TextureField(config, semantic);
        return field ? material.m_FieldTextures.at(field->key).front() : nullptr;
    };
    if (surface == "PBR")
    {
        if (!material.m_Lit) material.m_Lit = std::make_unique<VansLitInputs>(material);
        for (const auto& slot : PbrTextureSlots)
            material.m_Lit.get()->*slot.member = scene.ResolveTextureAssetOrDefault(get(slot.field), slot.fallback);
    }
    if (surface == "Emissive" || surface == "PBREmissive")
    {
        if (!material.m_Emission) material.m_Emission = std::make_unique<VansEmissionInputs>(material);
        auto& emission = *material.m_Emission;
        emission.lit = surface == "PBREmissive";
        emission.m_BaseColorTexture = get("basecolor");
        emission.m_NormalTexture = get("normal");
        emission.m_MetalTexture = get("metallic");
        emission.m_RoughnessTexture = get("roughness");
        emission.m_EmissiveTexture = get("emissive");
    }
    if (surface == "Skin")
    {
        if (!material.m_Skin) material.m_Skin = std::make_unique<VansSkinInputs>(material);
        auto& skin = *material.m_Skin;
        skin.m_BaseColorTexture = get("basecolor");
        skin.m_NormalTexture = get("normal");
        skin.m_RoughnessTexture = get("roughness");
        skin.m_CavityTexture = get("cavity");
        skin.m_ScatterMaskTexture = get("scatter_mask");
        skin.m_ThicknessTexture = get("thickness");
    }
    if (surface == "Cloth")
    {
        if (!material.m_Cloth) material.m_Cloth = std::make_unique<VansClothInputs>(material);
        auto& cloth = *material.m_Cloth;
        cloth.m_BaseColorTexture = get("basecolor");
        cloth.m_NormalTexture = get("normal");
        cloth.m_RoughnessTexture = get("roughness");
        cloth.m_AoTexture = get("ao");
        cloth.m_SheenMaskTexture = get("sheenMask");
        cloth.m_FiberDirectionTexture = get("fiberDirection");
        cloth.m_OpacityTexture = get("opacity");
    }
    if (surface == "Hair")
    {
        if (!material.m_Hair) material.m_Hair = std::make_unique<VansHairInputs>(material);
        auto& hair = *material.m_Hair;
        hair.m_AlbedoTexture = get("basecolor");
        hair.m_NormalTexture = get("normal");
        hair.m_RoughnessTexture = get("roughness");
        hair.m_AOTexture = get("ao");
        hair.m_AlphaTexture = get("alpha");
        hair.m_FlowTexture = get("flow");
    }
    if (surface == "Grass")
    {
        if (!material.m_Grass) material.m_Grass = std::make_unique<VansGrassInputs>(material);
        auto& grass = *material.m_Grass;
        grass.m_AlbedoTexture = get("basecolor");
        grass.m_NormalTexture = get("normal");
        grass.m_RoughnessTexture = get("roughness");
        grass.m_AOTexture = get("ao");
        grass.m_TranslucencyTexture = get("translucency");
    }
    if (surface == "Subsurface")
    {
        if (!material.m_Subsurface) material.m_Subsurface = std::make_unique<VansSubsurfaceInputs>(material);
        auto& subsurface = *material.m_Subsurface;
        subsurface.m_BaseColorTexture = get("basecolor");
        subsurface.m_NormalTexture = get("normal");
        subsurface.m_ThicknessTexture = get("thickness");
        subsurface.m_RoughnessTexture = get("roughness");
    }
    if (surface == "Glass")
    {
        if (!material.m_Glass) material.m_Glass = std::make_unique<VansGlassInputs>(material);
        auto& glass = *material.m_Glass;
        glass.m_BaseColorTexture = get("basecolor");
        glass.m_NormalTexture = get("normal");
        glass.m_RoughnessTexture = get("roughness");
        glass.m_ThicknessTexture = get("thickness");
        glass.m_ReflectionTexture = get("reflection");
        material.m_AuxTextures = {glass.m_BaseColorTexture, glass.m_NormalTexture, glass.m_RoughnessTexture,
            glass.m_ThicknessTexture, glass.m_ReflectionTexture, nullptr, nullptr, get("emissive")};
    }
    if (surface == "Decal")
        material.m_AuxTextures = {get("basecolor"), get("normal"), get("roughness"), get("coverage"), get("noise")};
}

Value SerializedParameter(const VansMaterialParameterValue& value)
{
    return std::visit([](const auto& input) -> Value {
        using T = std::decay_t<decltype(input)>;
        if constexpr (std::is_same_v<T, std::monostate>) return {};
        else if constexpr (std::is_same_v<T, bool>) return Value::Bool(input);
        else if constexpr (std::is_integral_v<T>) return Value::Int(input);
        else if constexpr (std::is_same_v<T, float>) return Value::Float(input);
        else if constexpr (std::is_same_v<T, std::string>) return Value::String(input);
        else
        {
            std::vector<Value> items;
            for (int i = 0; i < input.length(); ++i) items.push_back(Value::Float(input[i]));
            return Value::Array(std::move(items));
        }
    }, value);
}
}

namespace
{
bool Blendable(const Vans::VansShaderField& field)
{
    using Type = Vans::VansShaderFieldType;
    return field.type != Type::Int && field.type != Type::Bool && field.type != Type::Enum;
}

Value Compose(const Value& base, const VansMaterialContribution& contribution)
{
    using Mode = Vans::VansTimelineBlendMode;
    const auto combine = [&](const Value& a, const Value& b)
    {
        if (contribution.discrete) return b;
        const double left = ReadSerializedNumber(a);
        const double right = ReadSerializedNumber(b);
        double result = right;
        if (contribution.mode == Mode::Multiply) result = left * right;
        if (contribution.mode == Mode::Additive || contribution.mode == Mode::Relative) result = left + right;
        return Value::Float(left + (result - left) * contribution.weight);
    };
    if (base.kind != Value::Kind::Array) return combine(base, contribution.sample);
    auto result = base;
    for (std::size_t i = 0; i < base.arrayItems.size(); ++i)
        result.arrayItems[i] = combine(base.arrayItems[i], contribution.sample.arrayItems.at(i));
    return result;
}

Value Evaluate(const VansAnimatedMaterialField& field)
{
    auto result = field.base;
    for (const auto& contribution : field.contributions) result = Compose(result, contribution);
    return result;
}

bool PublishSharedValues(VansMaterialManager& manager, VansMaterial& material, Value next, std::string& error)
{
    auto& previous = material.m_Config.values.parameters;
    if (SerializedValuesEqual(next, previous)) return true;
    const auto* sided = FindObjectField(next, "doubleSided");
    const bool rebind = sided && ReadSerializedBool(*sided, false) != ReadSerializedBoolField(previous, "doubleSided", false);
    VansMaterial bindings;
    if (rebind)
    {
        auto config = material.m_Config;
        config.values.parameters = next;
        if (!BindPrograms(bindings, config, error)) return false;
    }
    if (!manager.PrepareSharedBindings(material, next, error) ||
        !ProjectParameters(material, next, error)) return false;
    if (rebind) material.SwapPassShaders(bindings);
    previous = std::move(next);
    material.MarkFieldValuesDirty();
    if (material.RequiresGlobalMaterialIndex()) manager.FlushMaterialPayload(material);
    material.NotifyRenderNodeMaterialParametersChanged();
    material.NotifyMaterialContentChanged();
    return true;
}

bool PublishContribution(VansMaterialManager& manager, VansMaterial& material, const std::string& key,
    const Vans::VansShaderField& field, VansAnimatedMaterialField proposed, std::string& error)
{
    auto result = Evaluate(proposed);
    if (!field.Validate(result, error)) return false;
    auto next = material.m_Config.values.parameters;
    SetSerializedObjectField(next, key, result);
    if (!PublishSharedValues(manager, material, std::move(next), error)) return false;
    if (proposed.contributions.empty()) material.m_Animated.erase(key);
    else material.m_Animated.insert_or_assign(key, std::move(proposed));
    return true;
}
}

namespace
{
// 仅当结构变化时进入维护事务。共享前缀继续使用原有的 GI 投影和 TLAS 发布边界。
class RayMaterialChange final : public IVansRenderThreadTransaction
{
public:
    RayMaterialChange(VansScene& owner, const std::vector<VansRenderNode*>& nodes,
        const VansLitInputs* coverage, const VansEmissionInputs* light, bool structure)
        : scene(owner), users(nodes), lit(coverage), emission(light), layoutChanged(structure) {}

    bool Execute(VansGraphicsDevice& backend) override
    {
        VANS_ASSERT_RENDER_THREAD();
        if (emission && !scene.RefreshRayEmissionAtIdle(*emission)) return false;
        if (!lit)
        {
            if (layoutChanged) scene.NotifyRayMaterialStructureChanged();
            return true;
        }
        VansMaterial proposed;
        proposed.m_Lit = std::make_unique<VansLitInputs>(*lit);
        VansRayTracingMaterialOverrides overrides;
        for (auto* node : users)
            overrides.emplace(node, &proposed);
        auto* device = dynamic_cast<VansVKDevice*>(&backend);
        return device && device->ApplyRayTracingMaterialOverridesAtIdle(overrides);
    }
private:
    VansScene& scene;
    const std::vector<VansRenderNode*>& users;
    const VansLitInputs* lit;
    const VansEmissionInputs* emission;
    bool layoutChanged;
};

bool RayTextureLayoutChanged(VansScene& scene, const VansMaterial& before, const VansMaterial& after)
{
    if (before.m_Config.shaderGuid != after.m_Config.shaderGuid) return true;
    // 固定槽通过资源表跟随换图。直接引用的附加图和法线使用标志在配置时确定。
    if (before.m_Hair || before.m_Grass || before.IsSimpleColor())
        return before.m_FieldTextures != after.m_FieldTextures;
    if (before.m_Skin && before.m_Skin->m_ThicknessTexture != after.m_Skin->m_ThicknessTexture) return true;
    const auto mapped = [&](const VansMaterial& value) {
        const auto* field = TextureField(value.m_Config, "normal");
        if (!field) return false;
        auto* texture = value.m_FieldTextures.at(field->key).front();
        return texture && texture != scene.GetTextureAsset("defaultNormal");
    };
    return mapped(before) != mapped(after);
}
}

bool VansSceneMaterialBuilder::ValidateRayUse(const VansRenderNode& node, const Config& config,
    const Value& parameters, std::string& error)
{
    auto* device = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (!device || !device->NeedsPathTracingScene() || !node.IsEnabled() || !node.m_Mesh) return true;
    const auto* shader = config.definition.get();
    const auto reject = [&](const char* key, const char* reason) {
        const auto* field = shader ? shader->FindField(key) : nullptr;
        error = "PT material " + config.guid.ToString() + ", shader " + config.shaderGuid.ToString() +
            (field ? ", line " + std::to_string(field->line) : "") + ", entity " + node.m_EntityGuid +
            ", submesh " + std::to_string(node.m_SubmeshIndex) + ", " + key + ": " + reason;
        return false;
    };
    if (!shader || !shader->fixedSurface) return reject("Surface", "unsupported scattering expression");
    if (shader->surface != "Glass") return true;
    if (ReadSerializedBoolField(parameters, "unlit", false)) return reject("unlit", "unsupported transmission");
    if (ParameterNumber(parameters, "scatteringStrength", 0.f) > 0.f &&
        ParameterNumber(parameters, "refractionMode", 1.f) < .5f)
        return reject("scatteringStrength", "participating glass requires a solid dielectric");
    return true;
}

bool VansMaterialManager::PrepareSharedBindings(VansMaterial& material, const Value& parameters,
    std::string& error, VansGraphicsDevice* backend, const VansMaterial* candidate)
{
    if (material.m_Glass || (candidate && candidate->m_Config.shaderGuid != material.m_Config.shaderGuid))
        for (const auto* node : material.m_RenderNodeDependents)
            if ((node->GetNodeType() == OPAQUE_NODE || node->GetNodeType() == TRANSPARENT_NODE || node->GetNodeType() == HAIR_NODE) &&
                !VansSceneMaterialBuilder::ValidateRayUse(*node, candidate ? candidate->m_Config : material.m_Config,
                    parameters, error)) return false;
    if (candidate && !candidate->m_Config.definition->surface.empty() &&
        !BindSurfaceTextures(material, *candidate, error)) return false;
    if (!m_OwnerScene || (material.m_RenderNodeDependents.empty() && !material.m_Grass)) return true;
    VansLitInputs projected(material);
    bool coverage = false;
    if (const auto* old = material.m_Lit.get())
    {
        ProjectCoverage(projected, parameters);
        coverage = old->m_AlphaTestEnabled != projected.m_AlphaTestEnabled ||
            (projected.m_AlphaTestEnabled && old->m_AlphaCutoff != projected.m_AlphaCutoff);
    }
    const auto& previous = material.m_Config.values.parameters;
    const bool glassMembership = material.m_Glass && (ParameterNumber(previous, "emissive_intensity", 0.f) > 0.f) !=
        (ParameterNumber(parameters, "emissive_intensity", 0.f) > 0.f);
    const bool structure = glassMembership || (candidate && !material.m_Cloth &&
        RayTextureLayoutChanged(*m_OwnerScene, material, *candidate));
    std::unique_ptr<VansMaterial> light;
    if (const auto* source = material.m_Emission.get())
    {
        const auto* next = candidate ? candidate->m_Emission.get() : source;
        const auto changed = [&](const char* key) {
            const auto* a = FindObjectField(previous, key);
            const auto* b = FindObjectField(parameters, key);
            return a && b && !SerializedValuesEqual(*a, *b);
        };
        if (source->m_EmissiveTexture != next->m_EmissiveTexture || changed("emissive_intensity") ||
            (!source->lit && changed("emissive_color")))
        {
            light = std::make_unique<VansMaterial>();
            light->m_Emission = std::make_unique<VansEmissionInputs>(*source);
            light->m_Emission->m_EmissiveTexture = next->m_EmissiveTexture;
            if (!ProjectParameters(*light, parameters, error)) return false;
        }
    }
    if (!coverage && !structure && !light) return true;
    auto update = std::make_unique<RayMaterialChange>(*m_OwnerScene, material.m_RenderNodeDependents,
        coverage ? &projected : nullptr, light ? light->m_Emission.get() : nullptr, structure);
    if (backend ? update->Execute(*backend) : m_OwnerScene->ExecuteRenderThreadTransaction(std::move(update)))
        return true;
    error = "Cannot publish ray material bindings: " + material.m_AssetName;
    if (candidate)
    {
        std::string restoreError;
        if (!BindSurfaceTextures(material, material, restoreError)) error += " / " + restoreError;
    }
    return false;
}

bool VansMaterialManager::SetMaterialContribution(VansMaterial& material, const std::string& key,
    VansMaterialContribution contribution, const VansMaterialParameterValue& sample, std::string& error)
{
    const auto& config = material.m_Config;
    const auto* field = config.definition ? config.definition->FindField(key) : nullptr;
    const auto* current = FindObjectField(config.values.parameters, key);
    if (!field || !current || field->arraySize || field->IsTexture() ||
        field->type == Vans::VansShaderFieldType::SkinProfile || !std::isfinite(contribution.weight))
    { error = "Timeline requires a declared parameter: " + key; return false; }
    contribution.sample = SerializedParameter(sample);
    if (!field->Validate(contribution.sample, error)) return false;
    const auto active = material.m_Animated.find(key);
    VansAnimatedMaterialField proposed = active == material.m_Animated.end() ?
        VansAnimatedMaterialField{*current, {}} : active->second;
    auto& inputs = proposed.contributions;
    contribution.discrete = !Blendable(*field);
    if (contribution.discrete)
    {
        if (contribution.mode != Vans::VansTimelineBlendMode::Override ||
            std::any_of(inputs.begin(), inputs.end(), [&](const auto& existing) {
                return existing.writer != contribution.writer && existing.bias == contribution.bias &&
                    existing.priority == contribution.priority;
            }))
        { error = "Conflicting discrete material animation " + key; return false; }
    }
    auto existing = std::find_if(inputs.begin(), inputs.end(),
        [&](const auto& x) { return x.writer == contribution.writer; });
    if (existing == inputs.end()) inputs.push_back(std::move(contribution));
    else *existing = std::move(contribution);
    std::sort(inputs.begin(), inputs.end(), [](const auto& a, const auto& b) {
        return std::tie(a.bias, a.priority, a.order, a.writer) < std::tie(b.bias, b.priority, b.order, b.writer);
    });
    return PublishContribution(*this, material, key, *field, std::move(proposed), error);
}

bool VansMaterialManager::EndMaterialContribution(VansMaterial& material, const std::string& key,
    std::uint64_t writer, bool keep)
{
    const auto active = material.m_Animated.find(key);
    if (active == material.m_Animated.end()) return true;
    auto proposed = active->second;
    auto& inputs = proposed.contributions;
    const auto existing = std::find_if(inputs.begin(), inputs.end(), [&](const auto& x) { return x.writer == writer; });
    if (existing == inputs.end()) return true;
    if (keep) proposed.base = Compose(proposed.base, *existing);
    inputs.erase(existing);
    std::string error;
    const auto* field = material.m_Config.definition->FindField(key);
    return field && PublishContribution(*this, material, key, *field, std::move(proposed), error);
}

bool VansMaterialManager::ApplyMaterialParameter(VansMaterial& material, const std::string& key,
    const VansMaterialParameterValue& value)
{
    std::string error;
    return ApplyMaterialParameters(material, Value::Object({{key, SerializedParameter(value)}}), error);
}

bool VansMaterialManager::ApplyMaterialParameters(VansMaterial& material, const Value& changes, std::string& error)
{
    auto& config = material.m_Config;
    if (!config.definition || changes.kind != Value::Kind::Object)
    { error = "Missing material definition or parameter object"; return false; }
    auto next = config.values.parameters;
    std::unordered_set<std::string_view> seen;
    for (const auto& [key, value] : changes.objectFields)
    {
        const auto* field = config.definition->FindField(key);
        if (!field || field->IsTexture() || !seen.insert(key).second || field->type == Vans::VansShaderFieldType::SkinProfile)
        { error = "Invalid material parameter " + key; return false; }
        if (!field->Validate(value, error)) return false;
        const auto animated = material.m_Animated.find(key);
        if (animated == material.m_Animated.end())
            SetSerializedObjectField(next, key, value);
        else
        {
            auto proposed = animated->second;
            proposed.base = value;
            const auto result = Evaluate(proposed);
            if (!field->Validate(result, error)) return false;
            SetSerializedObjectField(next, key, result);
        }
    }
    if (!PublishSharedValues(*this, material, std::move(next), error)) return false;
    for (const auto& [key, value] : changes.objectFields)
        if (auto it = material.m_Animated.find(key); it != material.m_Animated.end()) it->second.base = value;
    return true;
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

namespace
{
bool PrepareValues(const VansMaterial& material, const Config& before, Config& after,
    std::unordered_map<std::string, VansAnimatedMaterialField>& animated, std::string& error)
{
    if (material.m_Config.shaderGuid != before.shaderGuid || !after.definition ||
        material.m_Config.definition->surface != after.definition->surface)
    { error = "Incompatible or obsolete material route: " + before.guid.ToString(); return false; }
    animated = material.m_Animated;
    for (auto& [key, state] : animated)
    {
        const auto* from = material.m_Config.definition->FindField(key);
        const auto* to = after.definition->FindField(key);
        const auto* current = FindObjectField(after.values.parameters, key);
        if (!from || !to || !from->CanTransferTo(*to) || !current ||
            (before.shaderGuid != after.shaderGuid && from->semantic.empty()))
        { error = "Shader change conflicts with active Timeline field " + key; return false; }
        const auto* old = FindObjectField(before.values.parameters, key);
        if (!old || !SerializedValuesEqual(*old, *current)) state.base = *current;
        const auto value = Evaluate(state);
        if (!to->Validate(value, error)) return false;
        SetSerializedObjectField(after.values.parameters, key, value);
    }
    return true;
}

class SharedBindingCommit final : public IVansRenderThreadTransaction
{
    VansScene& scene;
    Config before, after;
    std::shared_ptr<VansMaterialSession> session;
    std::string* rejection = nullptr;

    bool Publish(VansGraphicsDevice& backend, std::string& error)
    {
        auto* material = static_cast<VansMaterial*>(scene.FindMaterialAsset(before.guid.ToString()));
        auto* manager = scene.GetMaterialManager();
        std::unordered_map<std::string, VansAnimatedMaterialField> animated;
        if (!material || !manager || !PrepareValues(*material, before, after, animated, error)) return false;
        if (!session && !SerializedValuesEqual(material->m_Config.values.textures, before.values.textures))
        { error = "Material texture bindings changed before publication: " + before.guid.ToString(); return false; }
        if (scene.HasFrameDraws(*material) && before.shaderGuid != after.shaderGuid)
        {
            for (const auto& entry : before.definition->programs)
            {
                const auto* next = after.definition->FindProgram(entry.usage);
                if (!next || next->instanceLayout != entry.instanceLayout)
                { error = "Shader change invalidates accepted draw " + entry.usage; return false; }
            }
        }
        const bool rebind = before.shaderGuid != after.shaderGuid ||
            ReadSerializedBoolField(material->m_Config.values.parameters, "doubleSided", false) !=
            ReadSerializedBoolField(after.values.parameters, "doubleSided", false);
        VansMaterial candidate;
        candidate.m_Config = after;
        if (rebind || after.definition->surface == "Decal")
        {
            if (!BindPrograms(candidate, after, error)) return false;
            if (candidate.PassShaderBindings().size() != material->PassShaderBindings().size())
            { error = "Shader change requires different render routes"; return false; }
            for (const auto& [pass, binding] : candidate.PassShaderBindings())
            {
                auto* current = material->GetPassShader(pass);
                auto* shader = binding->shader;
                if (!current || !shader || (current != shader && !shader->CanReplaceMaterialPass(*current, error)))
                { error = "Incompatible material pass " + pass + ": " + error; return false; }
            }
        }
        if (!ProjectTextures(scene, candidate, error)) return false;
        const auto& bindings = session ? session : material->m_Session;
        if (bindings)
            for (const auto& [key, handle] : bindings->textures)
            {
                const auto* field = after.definition->FindField(key);
                auto* view = field && field->IsTexture() && !field->arraySize ?
                    scene.GpuCommands().SampledTexture(handle, field->sampling) : nullptr;
                if (!view)
                { error = "Incompatible, uninitialized or stale runtime texture " + key; return false; }
                candidate.m_FieldTextures.at(key).front() = view;
            }
        BindTextureInputs(scene, candidate);
        if (!ProjectParameters(candidate, after.values.parameters, error)) return false;
        if (!manager->PrepareSharedBindings(*material, after.values.parameters, error, &backend, &candidate))
            return false;
        if (rebind) material->SwapPassShaders(candidate);
        material->m_Config = std::move(candidate.m_Config);
        if (session) material->m_Session = std::move(session);
        material->m_Animated = std::move(animated);
        material->m_FieldTextures = std::move(candidate.m_FieldTextures);
        // 沿用原有描述符、节点订阅和索引。候选值已完整通过相同的投影。
        BindTextureInputs(scene, *material);
        ProjectParameters(*material, material->m_Config.values.parameters, error);
        material->MarkFieldValuesDirty();
        material->RefreshOwnedTextureDescriptorsAtIdle();
        if (auto* cloth = material->m_Cloth.get())
        {
            if (!cloth->m_ClothOwnedDescSets.empty()) cloth->RefreshClothTextureDescriptors();
            scene.RefreshClothLightingTextures(*cloth);
        }
        manager->FlushMaterialPayload(*material);
        material->NotifyRenderNodeResourcesChanged();
        material->NotifyMaterialContentChanged();
        return true;
    }

public:
    SharedBindingCommit(VansScene& owner, const Config& source, const Config& target)
        : scene(owner), before(source), after(target) {}
    SharedBindingCommit(VansScene& owner, const Config& source, const Config& target,
        std::shared_ptr<VansMaterialSession> next, std::string& error)
        : scene(owner), before(source), after(target), session(std::move(next)), rejection(&error) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        VANS_ASSERT_RENDER_THREAD();
        std::string error;
        if (Publish(backend, error)) return true;
        if (rejection) *rejection = error;
        VANS_LOG_WARN("[Material] Rejected " << before.guid.ToString() << ": " << error);
        return false;
    }
};
}

bool VansSceneMaterialBuilder::EditSession(VansScene& scene, VansMaterial& material,
    const Value& changes, const std::unordered_map<std::string, VansGpuHandle>& textures, std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    const auto& config = material.m_Config;
    if (!config.definition || changes.kind != Value::Kind::Object ||
        scene.FindMaterialAsset(config.guid.ToString()) != &material)
    { error = "Invalid shared material or world"; return false; }
    auto session = material.m_Session ? std::make_shared<VansMaterialSession>(*material.m_Session) :
        std::make_shared<VansMaterialSession>();
    auto values = Value::Object({});
    std::unordered_set<std::string> seen;
    for (const auto& [key, change] : changes.objectFields)
    {
        const auto* field = config.definition->FindField(key);
        if (!seen.insert(key).second || !field || field->IsTexture() || field->type == Vans::VansShaderFieldType::SkinProfile)
        { error = "Invalid material parameter " + key; return false; }
        if (change.IsNull())
        {
            const auto original = session->originals.find(key);
            if (original == session->originals.end()) continue;
            values.objectFields.emplace_back(key, original->second);
            session->originals.erase(original);
        }
        else
        {
            if (!field->Validate(change, error)) return false;
            const auto animated = material.m_Animated.find(key);
            const auto* base = animated != material.m_Animated.end() ? &animated->second.base :
                FindObjectField(config.values.parameters, key);
            if (!base) { error = "Missing author value " + key; return false; }
            session->originals.emplace(key, *base);
            values.objectFields.emplace_back(key, change);
        }
    }
    for (const auto& [key, resource] : textures)
    {
        const auto* field = config.definition->FindField(key);
        if (!field || !field->IsTexture() || field->arraySize ||
            (resource && !scene.GpuCommands().SampledTexture(resource, field->sampling)))
        { error = "Expected initialized, compatible sampled texture for " + key; return false; }
        if (resource) session->textures[key] = resource;
        else session->textures.erase(key);
    }
    if (!textures.empty())
    {
        auto after = config;
        for (const auto& [key, value] : values.objectFields)
            SetSerializedObjectField(after.values.parameters, key, value);
        if (scene.ExecuteRenderThreadTransaction(std::make_unique<SharedBindingCommit>(
            scene, config, after, std::move(session), error))) return true;
        if (error.empty()) error = "Material binding transaction was rejected";
        return false;
    }
    if (!scene.GetMaterialManager()->ApplyMaterialParameters(material, values, error)) return false;
    material.m_Session = std::move(session);
    return true;
}

bool VansSceneMaterialBuilder::ApplySharedParameters(VansScene& scene, const Config& before,
    const Config& after, std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    auto* material = static_cast<VansMaterial*>(scene.FindMaterialAsset(before.guid.ToString()));
    auto next = after;
    std::unordered_map<std::string, VansAnimatedMaterialField> animated;
    if (!material || !PrepareValues(*material, before, next, animated, error) ||
        !PublishSharedValues(*scene.GetMaterialManager(), *material, std::move(next.values.parameters), error))
        return false;
    material->m_Animated = std::move(animated);
    return true;
}

std::unique_ptr<IVansRenderThreadTransaction> VansSceneMaterialBuilder::PrepareTextureBindings(
    VansScene& scene, const Config& before, const Config& after, std::unordered_set<std::string>& textureGuids,
    std::string& error)
{
    if (!before.definition || !after.definition || before.definition->surface != after.definition->surface)
    { error = "Incompatible surface for current render nodes " + before.guid.ToString(); return {}; }
    for (const auto& [key, value] : after.values.textures.objectFields)
    {
        const auto* old = FindObjectField(before.values.textures, key);
        if (old && SerializedValuesEqual(value, *old)) continue;
        const auto add = [&](const Value& ref) { textureGuids.insert(ReadSerializedStringField(ref, "guid")); };
        if (value.kind == Value::Kind::Array)
            for (const auto& item : value.arrayItems) add(item);
        else add(value);
    }
    return std::make_unique<SharedBindingCommit>(scene, before, after);
}

bool VansSceneMaterialBuilder::PopulateMaterial(VansScene& scene, VansMaterial& material, const Config& config,
    std::string& error)
{
    material.SetName(config.guid.ToString());
    material.m_Config = config;
    if (!BindPrograms(material, config, error) || !ProjectTextures(scene, material, error)) return false;
    BindTextureInputs(scene, material);
    return ProjectParameters(material, config.values.parameters, error);
}

bool VansSceneMaterialBuilder::LoadMaterials(VansScene& scene, const Vans::VansSceneMaterialConfigs& materials,
    const Vans::VansSceneProjectContext&, std::string& error)
{
    for (const auto& config : materials)
    {
        if (scene.FindMaterialAsset(config.guid.ToString()))
        { error = "Duplicate shared material " + config.guid.ToString(); return false; }
        auto material = std::make_unique<VansMaterial>();
        if (!PopulateMaterial(scene, *material, config, error))
        { error = config.guid.ToString() + ": " + error; return false; }
        scene.AddMaterialAsset(material.release());
    }
    return true;
}
}
