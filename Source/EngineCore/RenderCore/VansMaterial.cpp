#include "VansMaterial.h"
#include "VansRenderDiagnostics.h"
#include "VansRenderSceneSnapshot.h"
#include "VansShaderManager.h"
#include "VansRenderNode.h"
#include "../RuntimeCore/VansThreadContract.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include <algorithm>
#include <utility>
#include <cctype>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_set>
#include <type_traits>
#include <atomic>
using namespace VansGraphics;

namespace VansGraphics
{
struct VansMaterialContentPublication final
{
    std::uint64_t identity=0,nextObserver=1;
    bool alive=true;
    std::mutex mutex;
    std::unordered_map<std::uint64_t,std::function<void(std::uint64_t)>> observers;
    void Publish()
    {
        std::vector<std::function<void(std::uint64_t)>> callbacks;
        {
            std::lock_guard<std::mutex> lock(mutex);if(!alive)return;
            callbacks.reserve(observers.size());
            for(const auto& entry:observers)callbacks.push_back(entry.second);
        }
        for(const auto& callback:callbacks)callback(identity);
    }
};
struct VansMaterialContentEvents final
{
    std::mutex mutex;
    std::unordered_set<std::uint64_t> changed;
};
}

VansGraphics::VansMaterial::VansMaterial() : m_ContentPublication(std::make_shared<VansMaterialContentPublication>())
{
    static std::atomic<std::uint64_t> next{1};
    m_ContentPublication->identity=next.fetch_add(1,std::memory_order_relaxed);
}

std::uint64_t VansGraphics::VansMaterial::GetRenderResourceId() const
{ return m_ContentPublication->identity; }
void VansGraphics::VansMaterial::NotifyMaterialContentChanged() const
{ m_ContentPublication->Publish(); }

void VansGraphics::VansMaterial::SetSampledTextureDependencies(VansMaterialTextureDomain domain,std::vector<VansTexture*> textures) const
{
    textures.erase(std::remove(textures.begin(),textures.end(),nullptr),textures.end());
    auto& previous=m_SampledTextureSources[static_cast<std::size_t>(domain)];
    if(previous==textures)return;
    previous=std::move(textures);RefreshSampledTextureSubscriptions();
    NotifyRenderNodeResourcesChanged();
}

void VansGraphics::VansMaterial::AddSampledTextureDependency(VansMaterialTextureDomain domain,VansTexture* texture) const
{
    if(!texture)return;auto next=m_SampledTextureSources[static_cast<std::size_t>(domain)];
    if(std::find(next.begin(),next.end(),texture)!=next.end())return;
    next.push_back(texture);SetSampledTextureDependencies(domain,std::move(next));
}

void VansGraphics::VansMaterial::RefreshSampledTextureSubscriptions() const
{
    std::vector<VansTexture*> textures;
    for(const auto& domain:m_SampledTextureSources)for(auto* texture:domain)
        if(std::find(textures.begin(),textures.end(),texture)==textures.end())textures.push_back(texture);
    for(auto it=m_TextureContentSubscriptions.begin();it!=m_TextureContentSubscriptions.end();)
        if(std::find(textures.begin(),textures.end(),it->first)==textures.end())it=m_TextureContentSubscriptions.erase(it);else ++it;
    const std::weak_ptr<VansMaterialContentPublication> publication=m_ContentPublication;
    for(auto* texture:textures)
        if(std::none_of(m_TextureContentSubscriptions.begin(),m_TextureContentSubscriptions.end(),
            [texture](const auto& source){return source.first==texture;}))
            m_TextureContentSubscriptions.emplace_back(texture,texture->ObserveSampledContent([publication]
                {if(const auto state=publication.lock())state->Publish();}));
}

namespace
{
std::string NormalizeSkinProfileName(std::string value)
{
	std::string normalized;
	normalized.reserve(value.size());
	for (char c : value)
	{
		const unsigned char uc = static_cast<unsigned char>(c);
		if (std::isalnum(uc))
			normalized.push_back(static_cast<char>(std::tolower(uc)));
	}

	if (normalized.empty() || normalized == "default" || normalized == "standard")
		return "neutral";
	if (normalized == "light" || normalized == "pale")
		return "fair";
	if (normalized == "brown" || normalized == "deep")
		return "dark";
	if (normalized == "ear" || normalized == "lip" || normalized == "thinarea")
		return "thin";
	if (normalized == "closeup" || normalized == "hero")
		return "cinematic";
	return normalized;
}

void AssignSkinProfile(
	VansBasePBRParam& legacy,
	VansSkinGPUParam& params,
	const glm::vec3& scatterColor,
	float scatterAmount,
	float roughness,
	float normalStrength,
	float specularScale,
	float transmissionScale,
	const glm::vec4& lobeIOR,
	const glm::vec4& profileControls,
	const glm::vec4& profileShape,
	const glm::vec4& profileLUT)
{
	legacy.m_albedo = scatterColor;
	legacy.m_roughness = roughness;
	legacy.m_metallic = normalStrength;
	legacy.m_ao = scatterAmount;
	legacy.padding = specularScale;
	params.scatterColorAmount = glm::vec4(scatterColor, scatterAmount);
	params.roughnessNormalSpecular = glm::vec4(roughness, normalStrength, specularScale, transmissionScale);
	params.lobeIOR = lobeIOR;
	params.profileControls = profileControls;
	params.profileShape = profileShape;
	params.profileLUT = profileLUT;
}

bool BuildSkinProfilePresetPayload(
	const std::string& normalizedProfile,
	VansBasePBRParam& legacy,
	VansSkinGPUParam& params)
{
	if (normalizedProfile == "custom")
		return true;

	if (normalizedProfile == "neutral")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(1.0f, 0.34f, 0.22f), 0.65f,
			0.62f, 0.35f, 1.0f, 1.0f,
			glm::vec4(0.75f, 1.75f, 1.4f, 0.72f),
			glm::vec4(1.0f, 1.0f, 1.0f, 0.35f),
			glm::vec4(1.0f, 1.0f, 1.0f, 1.0f),
			glm::vec4(0.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "fair")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(1.0f, 0.42f, 0.30f), 0.72f,
			0.58f, 0.38f, 1.05f, 1.15f,
			glm::vec4(0.70f, 1.85f, 1.4f, 0.74f),
			glm::vec4(1.20f, 1.12f, 0.90f, 0.42f),
			glm::vec4(1.15f, 1.05f, 0.90f, 1.10f),
			glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "medium")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(0.92f, 0.30f, 0.20f), 0.62f,
			0.64f, 0.35f, 0.95f, 0.95f,
			glm::vec4(0.78f, 1.75f, 1.4f, 0.70f),
			glm::vec4(1.00f, 0.95f, 1.05f, 0.32f),
			glm::vec4(1.00f, 0.90f, 0.75f, 1.00f),
			glm::vec4(2.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "dark")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(0.72f, 0.24f, 0.18f), 0.52f,
			0.68f, 0.32f, 0.90f, 0.75f,
			glm::vec4(0.82f, 1.90f, 1.4f, 0.68f),
			glm::vec4(0.85f, 0.85f, 1.20f, 0.24f),
			glm::vec4(0.85f, 0.75f, 0.62f, 0.80f),
			glm::vec4(3.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "thin")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(1.0f, 0.30f, 0.18f), 0.85f,
			0.54f, 0.42f, 1.10f, 1.60f,
			glm::vec4(0.66f, 1.65f, 1.4f, 0.76f),
			glm::vec4(1.45f, 1.65f, 0.65f, 0.50f),
			glm::vec4(1.35f, 1.15f, 0.90f, 1.25f),
			glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	if (normalizedProfile == "cinematic")
	{
		AssignSkinProfile(
			legacy, params,
			glm::vec3(1.0f, 0.36f, 0.24f), 0.72f,
			0.58f, 0.45f, 1.15f, 1.20f,
			glm::vec4(0.68f, 1.95f, 1.42f, 0.78f),
			glm::vec4(1.30f, 1.15f, 0.90f, 0.45f),
			glm::vec4(1.20f, 1.00f, 0.82f, 1.20f),
			glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
		return true;
	}

	return false;
}

float Saturate(float value)
{
	return std::clamp(value, 0.0f, 1.0f);
}

uint8_t FloatToUNorm8(float value)
{
	return static_cast<uint8_t>(std::lround(Saturate(value) * 255.0f));
}

float LerpFloat(float a, float b, float t)
{
	return a + (b - a) * t;
}

float SkinLUTChannelResponse(
	float ndotl,
	float curvature,
	float scatterAmount,
	float scatterTint,
	float scatterRadius,
	float boundaryColorBleed,
	float transmissionDepthScale)
{
	const float profileCurvature = Saturate(curvature);
	const float channelRadius = std::clamp(scatterRadius, 0.05f, 4.0f);
	const float radiusResponse = 1.0f - std::exp(-channelRadius * 0.65f);
	const float thinness = profileCurvature * profileCurvature;
	const float wrap = std::clamp(0.08f + radiusResponse * (0.22f + 0.48f * thinness), 0.05f, 0.92f);
	const float wrappedDiffuse = Saturate((ndotl + wrap) / (1.0f + wrap));
	const float lambert = Saturate(ndotl);
	const float terminator = std::exp(-std::max(ndotl, 0.0f) * (2.0f + channelRadius)) *
		Saturate(-ndotl + wrap) * thinness;
	const float backScatter = terminator *
		std::exp(-std::max(-ndotl, 0.0f) * std::clamp(transmissionDepthScale, 0.05f, 4.0f) /
			(0.20f + channelRadius * 0.18f));
	const float scatterWeight = Saturate(scatterAmount) * Saturate(0.35f + 0.65f * profileCurvature);
	const float boundaryTint = std::clamp(boundaryColorBleed, 0.0f, 2.0f) * scatterWeight * thinness;
	const float tinted = wrappedDiffuse * LerpFloat(1.0f, std::max(scatterTint, 0.0f), Saturate(boundaryTint));
	const float scattered = Saturate(tinted + backScatter * std::max(scatterTint, 0.0f) * 0.42f);
	return LerpFloat(lambert, scattered, scatterWeight);
}
}

// ============================================================
// VansMaterial pass shader accessors.
// ============================================================
bool VansGraphics::IsDynamicSkinProfileLUTLayer(int layer)
{
	return layer >= VANS_FIRST_DYNAMIC_SKIN_PROFILE_LUT_LAYER &&
		layer < VANS_SKIN_PROFILE_LUT_LAYER_COUNT;
}

VansGraphics::VansSkinProfileLUTFingerprint VansGraphics::BuildSkinProfileLUTFingerprint(
	const VansSkinGPUParam& profile)
{
	auto quantize = [](float value)
	{
		if (!std::isfinite(value))
			value = 0.0f;
		return static_cast<int32_t>(std::lround(std::clamp(value, -8.0f, 8.0f) * 2048.0f));
	};

	return {
		quantize(profile.scatterColorAmount.r),
		quantize(profile.scatterColorAmount.g),
		quantize(profile.scatterColorAmount.b),
		quantize(profile.scatterColorAmount.w),
		quantize(profile.profileControls.x),
		quantize(profile.profileControls.z),
		quantize(profile.profileShape.r),
		quantize(profile.profileShape.g),
		quantize(profile.profileShape.b),
		quantize(profile.profileShape.w)
	};
}

std::string VansGraphics::NormalizeSkinProfilePresetName(std::string profileName)
{
	return NormalizeSkinProfileName(std::move(profileName));
}

bool VansGraphics::ResolveSkinProfilePresetPayload(
	const std::string& profileName,
	VansBasePBRParam& legacy,
	VansSkinGPUParam& params)
{
	return BuildSkinProfilePresetPayload(NormalizeSkinProfileName(profileName), legacy, params);
}

const char* VansGraphics::GetBuiltInSkinProfileLUTLayerName(int layer)
{
	switch (layer)
	{
	case 0: return "neutral";
	case 1: return "fair";
	case 2: return "medium";
	case 3: return "dark";
	default: return nullptr;
	}
}

bool VansGraphics::GenerateSkinProfileLUTPixels(
	const VansSkinGPUParam& profile,
	int width,
	int height,
	std::vector<uint8_t>& outPixels)
{
	if (width <= 0 || height <= 0)
		return false;

	outPixels.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 255u);

	const glm::vec3 scatterTint = glm::max(glm::vec3(profile.scatterColorAmount), glm::vec3(0.0f));
	const float scatterAmount = std::clamp(profile.scatterColorAmount.w, 0.0f, 1.0f);
	const float diffusionRadius = std::clamp(profile.profileControls.x, 0.05f, 4.0f);
	const float transmissionDepthScale = std::clamp(profile.profileControls.z, 0.05f, 4.0f);
	const glm::vec3 scatterRadius = glm::clamp(
		glm::vec3(profile.profileShape) * diffusionRadius,
		glm::vec3(0.05f),
		glm::vec3(4.0f));
	const float boundaryColorBleed = std::clamp(profile.profileShape.w, 0.0f, 2.0f);

	for (int y = 0; y < height; ++y)
	{
		const float curvature = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
		for (int x = 0; x < width; ++x)
		{
			const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
			const float ndotl = u * 2.0f - 1.0f;
			const size_t offset = (static_cast<size_t>(y) * static_cast<size_t>(width) +
				static_cast<size_t>(x)) * 4u;

			outPixels[offset + 0u] = FloatToUNorm8(SkinLUTChannelResponse(
				ndotl, curvature, scatterAmount, scatterTint.r, scatterRadius.r,
				boundaryColorBleed, transmissionDepthScale));
			outPixels[offset + 1u] = FloatToUNorm8(SkinLUTChannelResponse(
				ndotl, curvature, scatterAmount, scatterTint.g, scatterRadius.g,
				boundaryColorBleed, transmissionDepthScale));
			outPixels[offset + 2u] = FloatToUNorm8(SkinLUTChannelResponse(
				ndotl, curvature, scatterAmount, scatterTint.b, scatterRadius.b,
				boundaryColorBleed, transmissionDepthScale));
			outPixels[offset + 3u] = 255u;
		}
	}

	return true;
}

bool VansGraphics::GenerateBuiltInSkinProfileLUTLayer(
	int layer,
	int width,
	int height,
	std::vector<uint8_t>& outPixels)
{
	const char* profileName = GetBuiltInSkinProfileLUTLayerName(layer);
	if (!profileName)
		return false;

	VansBasePBRParam legacy;
	VansSkinGPUParam params;
	if (!ResolveSkinProfilePresetPayload(profileName, legacy, params))
		return false;

	return GenerateSkinProfileLUTPixels(params, width, height, outPixels);
}

bool VansGraphics::VansMaterial::RequiresGlobalMaterialIndex() const
{
    return IsSimpleColor() || m_Grass || m_Lit || m_Emission || m_Skin || m_Cloth || m_Subsurface || m_Hair || m_Glass ||
        HasPass(VansPass::DECAL_MODIFIER);
}

void VansGraphics::VansMaterial::SetPassShader(const std::string& passName,VansGraphicsShader* shader)
{
    if(!shader)
    {
        m_PassShaders.erase(passName);
        if(passName==VansPass::SHADOW)m_ShadowPassBinding=nullptr;
        if(passName==VansPass::PUNCTUAL_SHADOW)m_PunctualShadowPassBinding=nullptr;
        if(passName==VansPass::GBUFFER)m_GBufferPassBinding=nullptr;
        RefreshShaderSubscriptions();
        NotifyRenderNodeResourcesChanged();
        return;
    }
    // 阴影 producer 只发布 descriptor-backed instanced ABI；非法新资源不改变旧关系。
    if((passName==VansPass::SHADOW || passName==VansPass::PUNCTUAL_SHADOW) && shader->GetPushConstantSize()!=0)
        throw std::invalid_argument("Shadow pass binding requires descriptor-backed instance data and zero push constants");
    const auto* binding=&shader->PublishMaterialPassBinding();
    if(passName==VansPass::GBUFFER && !binding->instancedDrawEligible &&
        std::any_of(m_RenderNodeDependents.begin(),m_RenderNodeDependents.end(),
            [](const auto* node){return node->GetNodeType()==OPAQUE_NODE;}))
        throw std::invalid_argument("Opaque GBuffer material binding requires descriptor-backed zero-push instance ABI");
    const auto found=m_PassShaders.find(passName);
    if(found!=m_PassShaders.end() && found->second==binding)return;
    m_PassShaders.insert_or_assign(passName,binding);
    if(passName==VansPass::SHADOW)m_ShadowPassBinding=binding;
    if(passName==VansPass::PUNCTUAL_SHADOW)m_PunctualShadowPassBinding=binding;
    if(passName==VansPass::GBUFFER)m_GBufferPassBinding=binding;
    RefreshShaderSubscriptions();
    NotifyRenderNodeResourcesChanged();
}

void VansGraphics::VansMaterial::SwapPassShaders(VansMaterial& other)
{
    const auto validate=[](const auto& dependents,const auto* binding)
    {
        if(binding && !binding->instancedDrawEligible && std::any_of(dependents.begin(),dependents.end(),
            [](const auto* node){return node->GetNodeType()==OPAQUE_NODE;}))
            throw std::invalid_argument("Opaque GBuffer material swap requires descriptor-backed zero-push instance ABI");
    };
    validate(m_RenderNodeDependents,other.m_GBufferPassBinding);
    validate(other.m_RenderNodeDependents,m_GBufferPassBinding);
    m_PassShaders.swap(other.m_PassShaders);
    std::swap(m_ShadowPassBinding,other.m_ShadowPassBinding);
    std::swap(m_PunctualShadowPassBinding,other.m_PunctualShadowPassBinding);
    std::swap(m_GBufferPassBinding,other.m_GBufferPassBinding);
    RefreshShaderSubscriptions();other.RefreshShaderSubscriptions();
    NotifyRenderNodeResourcesChanged();
    other.NotifyRenderNodeResourcesChanged();
}

void VansGraphics::VansMaterial::RegisterRenderNodeDependent(VansRenderNode& node)
{
    if(std::find(m_RenderNodeDependents.begin(),m_RenderNodeDependents.end(),&node)==m_RenderNodeDependents.end())
        m_RenderNodeDependents.push_back(&node);
}

void VansGraphics::VansMaterial::UnregisterRenderNodeDependent(VansRenderNode& node)
{
    m_RenderNodeDependents.erase(std::remove(m_RenderNodeDependents.begin(),m_RenderNodeDependents.end(),&node),m_RenderNodeDependents.end());
}

void VansGraphics::VansMaterial::NotifyRenderNodeResourcesChanged() const
{
    for(auto* node:m_RenderNodeDependents)
    {
        node->PublishMaterialDrawBindings();
        node->NotifySourceChanged(VansRenderNodeChange::Resources);
    }
    NotifyMaterialContentChanged();
}

void VansGraphics::VansMaterial::NotifyRenderNodeDrawStateChanged() const
{
    for(auto* node:m_RenderNodeDependents)node->NotifySourceChanged(VansRenderNodeChange::DrawState);
}

void VansGraphics::VansMaterial::NotifyRenderNodeMaterialParametersChanged() const
{
    for(auto* node:m_RenderNodeDependents)node->NotifySourceChanged(VansRenderNodeChange::MaterialParameters);
}

void VansGraphics::VansMaterial::RefreshShaderSubscriptions()
{
    std::vector<VansGraphicsShader*> shaders;
    for(const auto& pass:m_PassShaders)
        if(std::find(shaders.begin(),shaders.end(),pass.second->shader)==shaders.end())shaders.push_back(pass.second->shader);
    for(auto* shader:m_ShaderSubscriptions)
        if(std::find(shaders.begin(),shaders.end(),shader)==shaders.end())shader->UnregisterMaterialDependent(*this);
    for(auto* shader:shaders)
        if(std::find(m_ShaderSubscriptions.begin(),m_ShaderSubscriptions.end(),shader)==m_ShaderSubscriptions.end())
            shader->RegisterMaterialDependent(*this);
    m_ShaderSubscriptions.swap(shaders);
}

void VansGraphics::VansMaterial::OnShaderBindingPublished(VansGraphicsShader& shader,const VansMaterialPassBinding& binding)
{
    for(auto& pass:m_PassShaders)if(pass.second->shader==&shader)pass.second=&binding;
    if(m_ShadowPassBinding && m_ShadowPassBinding->shader==&shader)m_ShadowPassBinding=&binding;
    if(m_PunctualShadowPassBinding && m_PunctualShadowPassBinding->shader==&shader)m_PunctualShadowPassBinding=&binding;
    if(m_GBufferPassBinding && m_GBufferPassBinding->shader==&shader)m_GBufferPassBinding=&binding;
    NotifyRenderNodeResourcesChanged();
}

void VansGraphics::VansMaterial::OnShaderRetiring(VansGraphicsShader& shader)
{
    for(auto it=m_PassShaders.begin();it!=m_PassShaders.end();)
        if(it->second->shader==&shader)it=m_PassShaders.erase(it);else ++it;
    if(m_ShadowPassBinding && m_ShadowPassBinding->shader==&shader)m_ShadowPassBinding=nullptr;
    if(m_PunctualShadowPassBinding && m_PunctualShadowPassBinding->shader==&shader)m_PunctualShadowPassBinding=nullptr;
    if(m_GBufferPassBinding && m_GBufferPassBinding->shader==&shader)m_GBufferPassBinding=nullptr;
    shader.UnregisterMaterialDependent(*this);
    m_ShaderSubscriptions.erase(std::remove(m_ShaderSubscriptions.begin(),m_ShaderSubscriptions.end(),&shader),m_ShaderSubscriptions.end());
    NotifyRenderNodeResourcesChanged();
}

VansGraphics::VansMaterial::~VansMaterial()
{
    {
        std::lock_guard<std::mutex> lock(m_ContentPublication->mutex);
        m_ContentPublication->alive=false;m_ContentPublication->observers.clear();
    }
    m_TextureContentSubscriptions.clear();
    for(auto* shader:m_ShaderSubscriptions)shader->UnregisterMaterialDependent(*this);
    const auto nodes=m_RenderNodeDependents;
    for(auto* node:nodes)node->SetMaterial(nullptr);
}

VansGraphicsShader* VansGraphics::VansMaterial::GetPassShader(const std::string& passName) const
{
    const auto it=m_PassShaders.find(passName);
    return it!=m_PassShaders.end() ? it->second->shader : nullptr;
}

bool VansGraphics::VansMaterial::HasPass(const std::string& passName) const
{
	return m_PassShaders.count(passName) > 0;
}

// ============================================================
// 各输入记录释放自己持有的描述符资源。
// ============================================================

VansGraphics::VansSkinInputs::~VansSkinInputs()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_SkinOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_SkinOwnedLayout);
}

bool VansGraphics::VansSkinInputs::ApplySkinProfilePreset(const std::string& profileName)
{
	const std::string normalizedProfile = NormalizeSkinProfileName(profileName);
	VansBasePBRParam legacy = m_BasePBRParam;
	VansSkinGPUParam params = m_SkinParams;
	if (!BuildSkinProfilePresetPayload(normalizedProfile, legacy, params))
		return false;

	m_SkinProfileName = normalizedProfile;
	m_BasePBRParam = legacy;
	m_SkinParams = params;
	m_UseExplicitSkinProfileLUTLayer = false;
	return true;
}

VansGraphics::VansSkinGPUParam VansGraphics::VansSkinInputs::BuildGPUParam() const
{
	VansSkinGPUParam payload = m_SkinParams;
	payload.scatterColorAmount = glm::vec4(
		glm::max(m_BasePBRParam.m_albedo, glm::vec3(0.0f)),
		std::clamp(m_BasePBRParam.m_ao, 0.0f, 1.0f));
	payload.roughnessNormalSpecular = glm::vec4(
		std::clamp(m_BasePBRParam.m_roughness, 0.045f, 1.0f),
		std::clamp(m_BasePBRParam.m_metallic, 0.0f, 2.0f),
		std::clamp(m_BasePBRParam.padding, 0.0f, 4.0f),
		std::clamp(m_SkinParams.roughnessNormalSpecular.w, 0.0f, 4.0f));
	payload.lobeIOR = glm::vec4(
		std::clamp(m_SkinParams.lobeIOR.x, 0.1f, 4.0f),
		std::clamp(m_SkinParams.lobeIOR.y, 0.1f, 4.0f),
		std::clamp(m_SkinParams.lobeIOR.z, 1.0f, 2.5f),
		std::clamp(m_SkinParams.lobeIOR.w, 0.0f, 1.0f));
	payload.profileControls = glm::vec4(
		std::clamp(m_SkinParams.profileControls.x, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileControls.y, 0.10f, 4.0f),
		std::clamp(m_SkinParams.profileControls.z, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileControls.w, 0.0f, 1.0f));
	payload.profileShape = glm::vec4(
		std::clamp(m_SkinParams.profileShape.x, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileShape.y, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileShape.z, 0.05f, 4.0f),
		std::clamp(m_SkinParams.profileShape.w, 0.0f, 2.0f));
	payload.profileLUT = glm::vec4(
		std::clamp(
			m_SkinParams.profileLUT.x,
			-1.0f,
			static_cast<float>(VANS_SKIN_PROFILE_LUT_LAYER_COUNT - 1)),
		std::clamp(m_SkinParams.profileLUT.y, 0.0f, 1.0f),
		0.0f,
		0.0f);
	payload.debugControls = glm::vec4(
		std::clamp(m_SkinParams.debugControls.x, 0.0f, 16.0f),
		0.0f,
		0.0f,
		0.0f);
	return payload;
}

VansGraphics::VansClothInputs::~VansClothInputs()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_ClothOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_ClothOwnedLayout);
}

VansGraphics::VansClothGPUParam VansGraphics::VansClothInputs::BuildGPUParam() const
{
    auto rgb = [](const std::array<float, 3>& v) { return glm::vec3(v[0], v[1], v[2]); };
    return {glm::vec4(rgb(m_Params.sheenColor), m_Params.sheenWeight),
        glm::vec4(rgb(m_Params.diffuseTransmittance), m_Params.sheenRoughness),
        glm::vec4(m_Params.specularWeight, m_Params.anisotropy,
            m_Params.fiberRotationRadians, m_Params.alphaCutoff),
        glm::uvec4(m_Params.alphaMode == Vans::VansClothAlphaMode::Mask ? 1u : 0u,
            m_Params.doubleSided ? 1u : 0u, m_FiberDirectionTexture ? 1u : 0u, 0u)};
}

VansGraphics::VansBasePBRParam VansGraphics::VansClothInputs::BuildBasePBRParam() const
{
    return {glm::vec3(m_Params.albedo[0], m_Params.albedo[1], m_Params.albedo[2]),
        0.5f, m_Params.roughness, 0.0f, m_Params.ao, 0.0f};
}

VansGraphics::VansHairInputs::~VansHairInputs()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_HairOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_HairOwnedLayout);
}

VansGraphics::VansGrassInputs::~VansGrassInputs()
{
	auto* descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_GrassOwnedDescSets);
	descMgr->ReleaseDescriptorSetLayout(m_GrassOwnedLayout);
}

VansGraphics::VansMaterialManager::VansMaterialManager()
{
    m_MaterialContentEvents=std::make_shared<VansMaterialContentEvents>();
}

VansGraphics::VansMaterialManager::~VansMaterialManager()
{
    ResetMaterialContentObservers();

}

void VansGraphics::VansMaterialManager::RegisterMaterialContentObserver(VansMaterial& material)
{
    const auto identity=material.GetRenderResourceId();
    if(m_MaterialContentObservers.count(identity))return;
    const auto state=material.m_ContentPublication;
    const std::weak_ptr<VansMaterialContentEvents> events=m_MaterialContentEvents;
    std::lock_guard<std::mutex> lock(state->mutex);if(!state->alive)return;
    const auto token=state->nextObserver++;
    state->observers.emplace(token,[events](std::uint64_t changed)
    {if(const auto queue=events.lock()){std::lock_guard<std::mutex> lock(queue->mutex);queue->changed.insert(changed);}});
    m_MaterialContentObservers.emplace(identity,std::make_pair(state,token));
}

void VansGraphics::VansMaterialManager::UnregisterMaterialContentObserver(std::uint64_t identity)
{
    const auto found=m_MaterialContentObservers.find(identity);if(found==m_MaterialContentObservers.end())return;
    const auto state=found->second.first;
    {std::lock_guard<std::mutex> lock(state->mutex);state->observers.erase(found->second.second);}
    m_MaterialContentObservers.erase(found);
}

void VansGraphics::VansMaterialManager::ResetMaterialContentObservers()
{
    while(!m_MaterialContentObservers.empty())UnregisterMaterialContentObserver(m_MaterialContentObservers.begin()->first);
    if(m_MaterialContentEvents){std::lock_guard<std::mutex> lock(m_MaterialContentEvents->mutex);m_MaterialContentEvents->changed.clear();}
}

std::vector<std::uint64_t> VansGraphics::VansMaterialManager::ConsumeChangedMaterialContents()
{
    std::lock_guard<std::mutex> lock(m_MaterialContentEvents->mutex);
    std::vector<std::uint64_t> changed(m_MaterialContentEvents->changed.begin(),m_MaterialContentEvents->changed.end());
    m_MaterialContentEvents->changed.clear();std::sort(changed.begin(),changed.end());return changed;
}

void VansGraphics::VansMaterialManager::ReserveGeneratedPbrRows(
    std::size_t count, VansTexture* fallbackTexture)
{
    m_FreeRuntimePBRIndices.clear();
	m_RuntimePbrFallback = fallbackTexture;
	for (std::size_t i = 0; i < count; ++i)
	{
		const int index = static_cast<int>(m_GlobalPBRParamData.size());
		m_GlobalPBRParamData.emplace_back();
		if (m_LightingFeatures.cloth) m_GlobalClothParamData.emplace_back();
		if (m_LeafPayloads) m_GlobalTreeLeafParamData.emplace_back();
		if (m_LightingFeatures.skin) m_GlobalSkinParamData.emplace_back();
		m_FreeRuntimePBRIndices.push_back(index);
	}
	std::reverse(m_FreeRuntimePBRIndices.begin(), m_FreeRuntimePBRIndices.end());

	m_MaterialTextureBindingsChanged = true;
}

bool VansGraphics::VansMaterialManager::AcquirePbrMaterialSlot(VansLitInputs& material)
{
	const std::array<VansTexture*, 5> bindings{material.m_BaseColorTexture, material.m_NormalTexture,
		material.m_MetalTexture, material.m_RoughnessTexture, material.m_AoTexture};
	if (material.owner.GetGlobalMaterialIndex() >= 0 || m_FreeRuntimePBRIndices.empty() ||
		std::find(bindings.begin(), bindings.end(), nullptr) != bindings.end())
		return false;

	const int index = m_FreeRuntimePBRIndices.back();
    if (!material.owner.m_Config.definition || !m_SurfaceFields.at(index * 4u)) return false;
    material.owner.m_FieldBase = m_SurfaceFields.at(index * 4u);
    WriteSurfaceParameters(material.owner);
	const auto first = static_cast<std::size_t>(index) * bindings.size();
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	if (first + bindings.size() > m_GlobalBindlessTable.Textures().size())
		return false;
	for (std::size_t slot = 0; slot < bindings.size(); ++slot)
		SetGlobalBindlessTextureLocked(first + slot, bindings[slot]);
	m_GlobalPBRParamData[index] = material.m_BasePBRParam;
	if (m_LightingFeatures.cloth) m_GlobalClothParamData[index] = {};
	if (m_LeafPayloads) m_GlobalTreeLeafParamData[index] = material.m_TreeLeafParams;
	if (m_LightingFeatures.skin) m_GlobalSkinParamData[index] = {};
	m_FreeRuntimePBRIndices.pop_back();
	material.owner.SetGlobalMaterialIndex(index);
    material.owner.SetSampledTextureDependencies(VansMaterialTextureDomain::Bindless,{bindings.begin(),bindings.end()});
	return true;
}

void VansGraphics::VansMaterialManager::ReleasePbrMaterialSlot(VansLitInputs& material)
{
	const int index = material.owner.GetGlobalMaterialIndex();
	material.owner.SetGlobalMaterialIndex(-1);
	if (index >= 0)
		RecyclePbrMaterialSlot(index);
}

void VansGraphics::VansMaterialManager::RecyclePbrMaterialSlot(int index)
{
	const auto first = static_cast<std::size_t>(index) * 5;
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	if (!m_RuntimePbrFallback || first + 5 > m_GlobalBindlessTable.Textures().size())
		return;
	for (std::size_t slot = 0; slot < 5; ++slot)
		SetGlobalBindlessTextureLocked(first + slot, m_RuntimePbrFallback);
	m_FreeRuntimePBRIndices.push_back(index);
}

void VansGraphics::VansMaterialManager::ReleaseSkinProfileLUTLayerForMaterial(int materialIndex)
{
	const auto found = m_SkinMaterialDynamicLUTLayers.find(materialIndex);
	if (found == m_SkinMaterialDynamicLUTLayers.end())
		return;

	const int layer = found->second;
	m_SkinMaterialDynamicLUTLayers.erase(found);
	for (auto& entry : m_SkinProfileDynamicLUTCache)
	{
		if (entry.layer == layer && entry.refCount > 0)
		{
			--entry.refCount;
			break;
		}
	}
}

void VansGraphics::VansMaterialManager::ResetSkinProfileLUTCache()
{
	m_SkinProfileDynamicLUTCache.clear();
	m_PendingSkinProfileLUTUploads.clear();
	m_SkinMaterialDynamicLUTLayers.clear();
}

bool VansGraphics::VansMaterialManager::ResolveSkinProfileLUTForMaterial(
	VansSkinInputs& skin,
	VansSkinGPUParam& payload,
	VansVKCommandBuffer* immediateCommandBuffer)
{
	const int materialIndex = skin.owner.m_MaterialIndex;
	if (materialIndex < 0)
		return false;

	const int requestedLayer = static_cast<int>(std::lround(payload.profileLUT.x));
	if (skin.m_UseExplicitSkinProfileLUTLayer && requestedLayer >= 0)
	{
		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
		payload.profileLUT.x = static_cast<float>(std::clamp(requestedLayer, 0, VANS_SKIN_PROFILE_LUT_LAYER_COUNT - 1));
		skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
		return true;
	}

	if (requestedLayer >= 0 && !IsDynamicSkinProfileLUTLayer(requestedLayer))
	{
		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
		payload.profileLUT.x = static_cast<float>(std::clamp(requestedLayer, 0, VANS_SKIN_PROFILE_LUT_LAYER_COUNT - 1));
		skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
		return true;
	}

	if (!m_SkinProfileLUTArray)
	{
		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
		payload.profileLUT.x = -1.0f;
		skin.m_SkinParams.profileLUT.x = -1.0f;
		return false;
	}

	auto findEntryByLayer = [&](int layer) -> SkinProfileLUTCacheEntry*
	{
		for (auto& entry : m_SkinProfileDynamicLUTCache)
		{
			if (entry.layer == layer)
				return &entry;
		}
		return nullptr;
	};
	auto findEntryByFingerprint = [&](const VansSkinProfileLUTFingerprint& fingerprint) -> SkinProfileLUTCacheEntry*
	{
		for (auto& entry : m_SkinProfileDynamicLUTCache)
		{
			if (entry.layer >= 0 && entry.fingerprint == fingerprint)
				return &entry;
		}
		return nullptr;
	};
	auto allocateEntry = [&](const VansSkinProfileLUTFingerprint& fingerprint) -> SkinProfileLUTCacheEntry*
	{
		for (auto& entry : m_SkinProfileDynamicLUTCache)
		{
			if (entry.refCount <= 0)
			{
				entry.fingerprint = fingerprint;
				entry.refCount = 0;
				return &entry;
			}
		}

		for (int layer = VANS_FIRST_DYNAMIC_SKIN_PROFILE_LUT_LAYER;
			layer < VANS_SKIN_PROFILE_LUT_LAYER_COUNT;
			++layer)
		{
			if (!findEntryByLayer(layer))
			{
				m_SkinProfileDynamicLUTCache.push_back({ fingerprint, layer, 0 });
				return &m_SkinProfileDynamicLUTCache.back();
			}
		}
		return nullptr;
	};
	auto uploadLayer = [&](int layer) -> bool
	{
		std::vector<uint8_t> pixels;
		if (!GenerateSkinProfileLUTPixels(
				payload,
				VANS_SKIN_PROFILE_LUT_SIZE,
				VANS_SKIN_PROFILE_LUT_SIZE,
				pixels))
		{
			return false;
		}

		if (immediateCommandBuffer)
		{
			return m_SkinProfileLUTArray->UpdateArrayLayerFromPixels(
				*immediateCommandBuffer,
				pixels.data(),
				VANS_SKIN_PROFILE_LUT_SIZE,
				VANS_SKIN_PROFILE_LUT_SIZE,
				layer, Vans::VansColorEncoding::Linear, VK_FILTER_NEAREST);
		}

		for (auto& pending : m_PendingSkinProfileLUTUploads)
		{
			if (pending.layer == layer)
			{
				pending.fingerprint = BuildSkinProfileLUTFingerprint(payload);
				pending.pixels = std::move(pixels);
				return true;
			}
		}
		m_PendingSkinProfileLUTUploads.push_back({
			BuildSkinProfileLUTFingerprint(payload),
			layer,
			std::move(pixels)
		});
		return true;
	};
	auto assignLayer = [&](SkinProfileLUTCacheEntry& entry)
	{
		++entry.refCount;
		m_SkinMaterialDynamicLUTLayers[materialIndex] = entry.layer;
		payload.profileLUT.x = static_cast<float>(entry.layer);
		skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
		return true;
	};
	auto fallbackToLegacyLUT = [&]()
	{
		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
		payload.profileLUT.x = -1.0f;
		skin.m_SkinParams.profileLUT.x = -1.0f;
		return false;
	};

	const VansSkinProfileLUTFingerprint fingerprint = BuildSkinProfileLUTFingerprint(payload);
	if (const auto current = m_SkinMaterialDynamicLUTLayers.find(materialIndex);
		current != m_SkinMaterialDynamicLUTLayers.end())
	{
		if (SkinProfileLUTCacheEntry* entry = findEntryByLayer(current->second))
		{
			if (entry->fingerprint == fingerprint)
			{
				payload.profileLUT.x = static_cast<float>(entry->layer);
				skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
				return true;
			}

			if (entry->refCount <= 1)
			{
				if (!uploadLayer(entry->layer))
					return fallbackToLegacyLUT();
				entry->fingerprint = fingerprint;
				entry->refCount = 1;
				payload.profileLUT.x = static_cast<float>(entry->layer);
				skin.m_SkinParams.profileLUT.x = payload.profileLUT.x;
				return true;
			}
		}

		ReleaseSkinProfileLUTLayerForMaterial(materialIndex);
	}

	if (requestedLayer >= 0 && IsDynamicSkinProfileLUTLayer(requestedLayer))
	{
		SkinProfileLUTCacheEntry* inheritedEntry = findEntryByLayer(requestedLayer);
		if (!inheritedEntry)
		{
			m_SkinProfileDynamicLUTCache.push_back({ fingerprint, requestedLayer, 0 });
			inheritedEntry = &m_SkinProfileDynamicLUTCache.back();
		}
		else if (inheritedEntry->refCount <= 0)
		{
			inheritedEntry->fingerprint = fingerprint;
		}
		return assignLayer(*inheritedEntry);
	}

	if (SkinProfileLUTCacheEntry* entry = findEntryByFingerprint(fingerprint))
		return assignLayer(*entry);

	SkinProfileLUTCacheEntry* entry = allocateEntry(fingerprint);
	if (!entry)
	{
		if (immediateCommandBuffer)
		{
			VANS_LOG_WARN("[SkinProfileLUT] Dynamic Skin profile LUT cache is full; material '"
				<< skin.owner.m_AssetName << "' keeps legacy 2D LUT fallback.");
		}
		return fallbackToLegacyLUT();
	}

	if (!uploadLayer(entry->layer))
	{
		if (immediateCommandBuffer)
		{
			VANS_LOG_WARN("[SkinProfileLUT] Dynamic Skin profile LUT generation failed; material '"
				<< skin.owner.m_AssetName << "' keeps legacy 2D LUT fallback.");
		}
		return fallbackToLegacyLUT();
	}

	return assignLayer(*entry);
}

bool VansGraphics::VansMaterialManager::RecordPendingSkinProfileLUTUploads(
	VansVKCommandBuffer& commandBuffer)
{
	if (m_PendingSkinProfileLUTUploads.empty())
		return true;
	if (!m_SkinProfileLUTArray)
	{
		m_PendingSkinProfileLUTUploads.clear();
		return false;
	}

	bool uploadedAll = true;
	for (const auto& pending : m_PendingSkinProfileLUTUploads)
	{
		uploadedAll &= m_SkinProfileLUTArray->RecordArrayLayerUploadFromPixels(
			commandBuffer,
			pending.pixels.data(),
			VANS_SKIN_PROFILE_LUT_SIZE,
			VANS_SKIN_PROFILE_LUT_SIZE,
			pending.layer, Vans::VansColorEncoding::Linear, VK_FILTER_NEAREST);
	}
	m_PendingSkinProfileLUTUploads.clear();
	return uploadedAll;
}

void VansGraphics::VansMaterialManager::SetGlobalBindlessTextureLocked(std::size_t index, VansTexture* texture)
{
	if (m_GlobalBindlessTable.Textures()[index] == texture)
		return;

	m_GlobalBindlessTable.ReplaceAlias(static_cast<std::uint32_t>(index), texture);
	for (const auto& weak : m_OtherBindlessTables)
		if (const auto table = weak.lock())
			table->UpdateLinkedSlot(static_cast<std::uint32_t>(index), texture);
	m_MaterialTextureBindingsChanged = true;
}

void VansGraphics::VansMaterialManager::OnTextureViewChanged(VansTexture& texture, bool contentChanged)
{
    {
        std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
        m_GlobalBindlessTable.MarkImageChanged(texture,contentChanged);
        m_MaterialTextureBindingsChanged |= contentChanged;
        for (const auto& weak : m_OtherBindlessTables)
            if (const auto table = weak.lock())
                table->MarkImageChanged(texture,contentChanged);
    }
    if (contentChanged)
        texture.NotifySampledContentChanged();
}

std::shared_ptr<VansGraphics::VansVKBindlessTextureTable>
VansGraphics::VansMaterialManager::CreateBindlessTextureTable(const std::vector<VansMaterialTextureBinding>& bindings)
{
	auto table = std::make_shared<VansVKBindlessTextureTable>();
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	table->Link(bindings, m_GlobalBindlessTable);
	m_OtherBindlessTables.erase(std::remove_if(m_OtherBindlessTables.begin(), m_OtherBindlessTables.end(),
		[](const auto& entry) { return entry.expired(); }), m_OtherBindlessTables.end());
	m_OtherBindlessTables.push_back(table);
	return table;
}

bool VansGraphics::VansMaterialManager::ApplyBindlessTextureView(VansVKBindlessTextureTable& view,
	VkDevice device, VkDescriptorSet set, std::shared_ptr<VansVKBindlessTextureTable::Replica>& replica,
    std::uint32_t imageBinding, std::uint32_t samplerBinding)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	return view.Apply(device, set, replica, imageBinding, samplerBinding);
}

void VansGraphics::VansMaterialManager::ReuseBindlessTextureViewReplicas(
	VansVKBindlessTextureTable& next, const VansVKBindlessTextureTable& previous)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	next.ReuseReplicas(previous);
}

void VansGraphics::VansMaterialManager::RefreshBindlessTextureView(VansVKBindlessTextureTable& view,
	const std::vector<VansMaterialTextureBinding>& bindings)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	view.RefreshDirectBindings(bindings);
}

bool VansGraphics::VansMaterialManager::BindlessTextureViewSamplesImage(
	const VansVKBindlessTextureTable& view, VkImageView image) const
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	return std::any_of(view.Textures().begin(), view.Textures().end(), [image](VansTexture* texture)
	{
		return texture && texture->GetImage().GetImageView() == image;
	});
}

bool VansGraphics::VansMaterialManager::HasGlobalBindlessSlot(std::size_t index) const
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	return index < m_GlobalBindlessTable.Textures().size() && index < MAX_BINDLESS_TEXTURES;
}

int VansGraphics::VansMaterialManager::FindCustomTextureBindingIndex(const VansMaterial& material, int slot) const
{
    const int materialIndex = material.GetGlobalMaterialIndex();
    if (materialIndex < 0 || static_cast<std::size_t>(materialIndex) >= m_GlobalCustomMaterialParamData.size() ||
        slot < 0 || slot >= VANS_CUSTOM_MATERIAL_TEXTURE_COUNT ||
        (!material.m_Glass && !material.HasPass(VansPass::DECAL_MODIFIER)))
        return -1;
    const auto& payload = m_GlobalCustomMaterialParamData[materialIndex];
    return slot < 4 ? payload.textureIndices[slot] : static_cast<int>(payload.values[5][slot - 4]);
}

bool VansGraphics::VansMaterialManager::UsesBindlessTexture(const VansTexture& texture) const
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	if (m_GlobalBindlessTable.UsesTexture(texture))
		return true;
	for (const auto& weak : m_OtherBindlessTables)
		if (const auto table = weak.lock(); table && table->UsesTexture(texture))
			return true;
	return false;
}

bool VansGraphics::VansMaterialManager::ReplaceGlobalBindlessTexture(std::size_t index, VansTexture* texture)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	if (!texture || index >= m_GlobalBindlessTable.Textures().size() || index >= MAX_BINDLESS_TEXTURES)
		return false;

	SetGlobalBindlessTextureLocked(index, texture);
	return true;
}

std::optional<std::size_t> VansGraphics::VansMaterialManager::GetPreparedClothTextureBase(
    const VansClothInputs& cloth) const
{
    const int index = cloth.owner.GetGlobalMaterialIndex();
    if (index < 0 || static_cast<std::size_t>(index) >= m_GlobalClothParamData.size() ||
        static_cast<std::size_t>(index) >= m_GlobalPBRParamData.size())
        return std::nullopt;
    const auto first = static_cast<std::size_t>(index) * 5;
    if (!HasGlobalBindlessSlot(first + 4))
        return std::nullopt;
    return first;
}

void VansGraphics::VansMaterialManager::InitializeGlobalTextureBindings(
    const std::vector<VansAsset*>& materials, std::vector<VansTexture*> textures)
{
    if (!m_RuntimePbrFallback && !textures.empty()) m_RuntimePbrFallback = textures.front();
    PrepareSurfaceFields(materials, textures);
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	m_GlobalBindlessTable.Reset(std::move(textures));
}

void VansGraphics::VansMaterialManager::InvalidateGlobalBindlessReplicas()
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	m_GlobalBindlessTable.InvalidateReplicas();
}

bool VansGraphics::VansMaterialManager::ApplyGlobalBindlessBindings(
	VkDevice device, VkDescriptorSet set, std::uint32_t slot)
{
	return slot < m_GlobalBindlessReplicas.size() &&
		ApplyGlobalBindlessReplica(device, set, m_GlobalBindlessReplicas[slot]);
}

bool VansGraphics::VansMaterialManager::ApplyGlobalBindlessReplica(
	VkDevice device, VkDescriptorSet set, std::shared_ptr<VansVKBindlessTextureTable::Replica>& replica)
{
	std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
	return IsBindlessTextureCountSupported(m_GlobalBindlessTable.Textures().size()) &&
		m_GlobalBindlessTable.Apply(device, set, replica);
}

void VansGraphics::VansMaterialManager::ClearScenePBRData(VkDevice device)
{

	ResetSkinProfileLUTCache();
	m_FreeRuntimePBRIndices.clear();


	// Clear CPU PBR arrays. Material objects are owned by VansScene.
    m_GIVoxelMaterials.reset();
	m_PublishedTables = {};
	m_GlobalPBRParamData.clear();
	m_GlobalClothParamData.clear();
    m_GlobalHairParamData.clear();
	m_GlobalTreeLeafParamData.clear();
	m_GlobalSkinParamData.clear();
	m_GlobalCustomMaterialParamData.clear();
    m_SurfaceFields.clear();
	m_MaterialTextureBindingsChanged = false;
	m_RuntimePbrFallback = nullptr;
	m_GlobalBindlessTable = {};
	m_GlobalBindlessReplicas = {};
	m_OtherBindlessTables.clear();
	m_BRDFIntegralLUT.reset();
	m_SkinBSDFLUT.reset();
	m_SkinProfileLUTArray.reset();
	m_ClothBRDFLUT.reset();
	m_ClothLightingLUT.reset();
    m_GrassEnergyLUT.reset();

    TrimFramesAtIdle(device, 0);
}

void VansGraphics::VansMaterialManager::RegisterGIVoxelMaterial(const VansLitInputs& material)
{
    const auto& p=material.m_BasePBRParam;
    const VansGIVoxelMaterial next{p.m_albedo,p.m_metallic,p.m_roughness,
        material.m_AlphaTestEnabled,material.m_AlphaCutoff,
        material.m_BaseColorTexture ? material.m_BaseColorTexture->GetSampledReference() : nullptr,
        std::clamp(material.m_TreeLeafParams.scattering.w,0.f,1.f),
        material.owner.m_Config.definition && material.owner.m_Config.definition->standardVoxelInputs};
    if(m_GIVoxelMaterials)
    {
        const auto found=m_GIVoxelMaterials->find(&material.owner);
        if(found!=m_GIVoxelMaterials->end() && found->second==next)return;
        if(!m_GIVoxelMaterials.unique())
            m_GIVoxelMaterials=std::make_shared<VansGIVoxelMaterialInputs>(*m_GIVoxelMaterials);
    }
    else m_GIVoxelMaterials=std::make_shared<VansGIVoxelMaterialInputs>();
    (*m_GIVoxelMaterials)[&material.owner]=next;
}

void VansGraphics::VansMaterialManager::UnregisterGIVoxelMaterial(const VansLitInputs& material)
{
    if(!m_GIVoxelMaterials || !m_GIVoxelMaterials->count(&material.owner))return;
    if(!m_GIVoxelMaterials.unique())
        m_GIVoxelMaterials=std::make_shared<VansGIVoxelMaterialInputs>(*m_GIVoxelMaterials);
    m_GIVoxelMaterials->erase(&material.owner);
}

bool VansGraphics::VansMaterialManager::FlushMaterialPayload(VansMaterial& material)
{
    if (material.m_FieldValuesDirty && material.m_FieldBase) WriteSurfaceParameters(material);
    const auto stageValue=[&](auto& destination,const auto& value)
    {
        if(std::memcmp(&destination,&value,sizeof(value))!=0)
        { destination=value;material.NotifyRenderNodeMaterialParametersChanged();material.NotifyMaterialContentChanged(); }
    };
    // 仅跟踪已注册到 GI 的记录。
    auto* pbr=material.m_Lit.get();
    if(pbr)
        if(m_GIVoxelMaterials && m_GIVoxelMaterials->count(&material))RegisterGIVoxelMaterial(*pbr);
	const int index = material.GetGlobalMaterialIndex();
	if (index < 0)
		return false;

    if (material.m_Grass || material.IsSimpleColor()) return true;
    if (auto* hair = material.m_Hair.get())
    {
        if (index >= static_cast<int>(m_GlobalHairParamData.size())) return false;
        stageValue(m_GlobalHairParamData[index],hair->BuildGPUParams());
        return true;
    }

	auto stagePbrPayload = [&](const VansBasePBRParam& payload) -> bool
	{
		if (index >= static_cast<int>(m_GlobalPBRParamData.size()))
			return false;
		stageValue(m_GlobalPBRParamData[index],payload);
		return true;
	};

	if (pbr)
	{
		if (index < static_cast<int>(m_GlobalTreeLeafParamData.size()))
			stageValue(m_GlobalTreeLeafParamData[index],pbr->m_TreeLeafParams);
		return stagePbrPayload(pbr->m_BasePBRParam);
	}
	if (auto* emissive = material.m_Emission.get())
		return stagePbrPayload(emissive->m_BasePBRParam);

	if (auto* sss = material.m_Subsurface.get())
		return stagePbrPayload(sss->m_BasePBRParam);
	if (auto* skin = material.m_Skin.get())
	{
		const bool pbrUpdated = stagePbrPayload(skin->m_BasePBRParam);
		VansSkinGPUParam skinPayload = skin->BuildGPUParam();
		ResolveSkinProfileLUTForMaterial(*skin, skinPayload, nullptr);
		if (index >= static_cast<int>(m_GlobalSkinParamData.size()))
			return false;
		stageValue(m_GlobalSkinParamData[index],skinPayload);
		return pbrUpdated;
	}
	if (auto* cloth = material.m_Cloth.get())
	{
		if (index >= static_cast<int>(m_GlobalClothParamData.size()) ||
			index >= static_cast<int>(m_GlobalPBRParamData.size()))
			return false;
		const VansClothGPUParam clothPayload = cloth->BuildGPUParam();
		const VansBasePBRParam pbrPayload = cloth->BuildBasePBRParam();
		const auto& previousPbr = m_GlobalPBRParamData[index];
		if (std::memcmp(&m_GlobalClothParamData[index], &clothPayload, sizeof(clothPayload)) != 0 ||
			previousPbr.m_albedo != pbrPayload.m_albedo || previousPbr.m_roughness != pbrPayload.m_roughness ||
			previousPbr.m_ao != pbrPayload.m_ao)
			++m_ClothLightingRevision;
		stagePbrPayload(pbrPayload);
		stageValue(m_GlobalClothParamData[index],clothPayload);
		return true;
	}

	if (index >= static_cast<int>(m_GlobalCustomMaterialParamData.size()))
		return false;
	auto& payload = m_GlobalCustomMaterialParamData[index];
    auto stagedPayload = material.m_CustomMaterialPayload;
    stagedPayload.textureIndices = payload.textureIndices;
    for (std::size_t i = 4; i < material.m_AuxTextures.size(); ++i)
        if (material.m_AuxTextures[i]) stagedPayload.values[5][i - 4] = payload.values[5][i - 4];
    stageValue(payload,stagedPayload);
	return true;
}

VansGraphics::VansRenderMaterialFrameData
VansGraphics::VansMaterialManager::CaptureRenderMaterialFrameData(
    const std::vector<VansMaterial*>& activeMaterials)
{
    VANS_ASSERT_MAIN_THREAD();
    std::unordered_set<VansMaterial*> seen;
    seen.reserve(activeMaterials.size());
    std::vector<VansMaterial*> uniqueMaterials;
    uniqueMaterials.reserve(activeMaterials.size());
    for (auto* material : activeMaterials)
        if (material && seen.insert(material).second) uniqueMaterials.push_back(material);
    return CaptureUniqueOwnerRenderMaterialFrameData(uniqueMaterials);
}

VansGraphics::VansRenderMaterialFrameData
VansGraphics::VansMaterialManager::CaptureUniqueOwnerRenderMaterialFrameData(
    const std::vector<VansMaterial*>& activeMaterials)
{
    VANS_ASSERT_MAIN_THREAD();
    {
        VANS_PROFILE_SCOPE("Material::FlushActivePayloads", Vans::ProfileCategory::RenderPrepare);
        for (auto* material : activeMaterials) FlushMaterialPayload(*material);
    }

	// Tables have independent writers, including editor and runtime property updates.
	// Compare actual bytes so a skipped frame or direct edit cannot lose a change.
	std::size_t table = 0;
	const auto publish = [&](const auto& source, VansRenderMaterialBufferSnapshot& target)
	{
		auto& current = m_PublishedTables.at(table++);
		target.elementStride = sizeof(source.front());
		const auto size = source.size() * sizeof(source.front());
		const auto* begin = reinterpret_cast<const std::uint8_t*>(source.data());
		if (!size) current.reset();
		else if (!current || current->size() != size || std::memcmp(current->data(), begin, size) != 0)
			current = std::make_shared<const std::vector<std::uint8_t>>(begin, begin + size);
		target.bytes = current;
	};

	VansRenderMaterialFrameData frameData;
    {
        VANS_PROFILE_SCOPE("Material::CopyFrameBuffers", Vans::ProfileCategory::RenderPrepare);
        publish(m_GlobalPBRParamData, frameData.pbr);
        publish(m_GlobalClothParamData, frameData.cloth);
        publish(m_GlobalHairParamData, frameData.hair);
        publish(m_GlobalTreeLeafParamData, frameData.treeLeaf);
        publish(m_GlobalSkinParamData, frameData.skin);
        publish(m_GlobalCustomMaterialParamData, frameData.custom);
        publish(m_SurfaceFields, frameData.surfaceFields);
    }
	{
		std::lock_guard<std::mutex> lock(m_GlobalPBRTexturesMutex);
		frameData.materialTextureBindingsChanged = m_MaterialTextureBindingsChanged;
		m_MaterialTextureBindingsChanged = false;
	}
	// 累积修订号随快照发布；跳过中间帧也不会丢失布料光照失效事件。
	frameData.clothLightingRevision = m_ClothLightingRevision;
    frameData.voxelMaterials = m_GIVoxelMaterials;
	frameData.prepared = true;
	return frameData;
}

bool VansGraphics::VansMaterialManager::UploadRenderMaterialFrameData(
	const VansRenderMaterialFrameData& frameData,
	std::uint32_t slot)
{
	VANS_ASSERT_NOT_MAIN_THREAD();
	if (!frameData.prepared || slot >= m_FrameMaterialBuffers.size())
		return false;
	FrameMaterialBuffers& target = m_FrameMaterialBuffers[slot];

	// A slot owns the immutable versions that were actually copied into its buffers.
	std::size_t table = 0;
	const auto upload = [&](const VansRenderMaterialBufferSnapshot& source,
		VansVKBuffer& buffer, std::uint32_t stride)
	{
		auto& uploaded = target.uploaded.at(table++);
		const auto& bytes = source.bytes;
		if (source.elementStride != stride || (bytes && (bytes->size() > buffer.GetBufferSize() ||
			!buffer.IsMapped() || buffer.GetNativeBuffer() == VK_NULL_HANDLE))) return false;
		if (uploaded != bytes)
		{
			if (bytes) buffer.UpdateMapped(bytes->data(), 0, bytes->size());
			uploaded = bytes;
		}
		return true;
	};
	return upload(frameData.pbr, target.pbr, sizeof(VansBasePBRParam)) &&
		upload(frameData.cloth, target.cloth, sizeof(VansClothGPUParam)) &&
		upload(frameData.hair, target.hair, sizeof(VansHairParamsGPU)) &&
		upload(frameData.treeLeaf, target.treeLeaf, sizeof(VansTreeLeafParamsGPU)) &&
		upload(frameData.skin, target.skin, sizeof(VansSkinGPUParam)) &&
		upload(frameData.custom, target.custom, sizeof(VansCustomMaterialPayload)) &&
        upload(frameData.surfaceFields, target.surfaceFields, sizeof(std::uint32_t));
}

void VansGraphics::VansClothInputs::BuildClothTextureDescriptors()
{
    static_assert(CLOTH_TEXTURE_BINDING_COUNT == Vans::VansClothTextureSlots.size());
    VansDescriptorSetLayoutFactory::CreateAndAllocate_ClothTexture(m_ClothOwnedLayout, m_ClothOwnedDescSets);
    if (!RefreshClothTextureDescriptors())
        throw std::runtime_error("Cloth texture descriptor initialization failed");
}

bool VansGraphics::VansClothInputs::RefreshClothTextureDescriptors()
{
    if (m_ClothOwnedLayout == VK_NULL_HANDLE || m_ClothOwnedDescSets.empty()) return false;
    // 无方向图仍绑定有效资源，是否采样由扩展参数的存在标记决定。
    const std::array<VansTexture*, CLOTH_TEXTURE_BINDING_COUNT> textures{
        m_BaseColorTexture, m_NormalTexture, m_RoughnessTexture, m_AoTexture,
        m_SheenMaskTexture, m_FiberDirectionTexture ? m_FiberDirectionTexture : m_NormalTexture,
        m_OpacityTexture ? m_OpacityTexture : m_AoTexture};
    if (std::any_of(textures.begin(), textures.end(), [](const auto* texture) { return texture == nullptr; }))
        return false;
    auto* manager = VansVKDescriptorManager::GetInstance();
    manager->BeginDescriptorUpdate();
    for (uint32_t binding = 0; binding < textures.size(); ++binding)
    {
        auto& image = textures[binding]->GetImage();
        manager->WriteImageDescriptor(m_ClothOwnedDescSets[0], binding,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    }
    manager->CommitDescriptorUpdates();
    owner.SetSampledTextureDependencies(VansMaterialTextureDomain::Owned,{textures.begin(),textures.end()});
    return true;
}

namespace
{
using MaterialImageBinding = std::pair<uint32_t, VansGraphics::VansTexture*>;

void QueueMaterialImage(VansGraphics::VansVKDescriptorManager& manager, VkDescriptorSet set,
    uint32_t binding, VansGraphics::VansTexture* texture)
{
    if (!texture)
        return;
    auto& image = texture->GetImage();
    manager.WriteImageDescriptor(set, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
}

void WriteMaterialImages(const VansGraphics::VansMaterial& material,const std::vector<VkDescriptorSet>& sets,
    std::initializer_list<MaterialImageBinding> bindings)
{
    if (sets.empty())
        return;
    auto& manager = *VansGraphics::VansVKDescriptorManager::GetInstance();
    manager.BeginDescriptorUpdate();
    for (const auto set : sets)
        for (const auto& [binding, texture] : bindings)
            QueueMaterialImage(manager, set, binding, texture);
    manager.CommitDescriptorUpdates();
    std::vector<VansGraphics::VansTexture*> textures;for(const auto& binding:bindings)textures.push_back(binding.second);
    material.SetSampledTextureDependencies(VansGraphics::VansMaterialTextureDomain::Owned,std::move(textures));
}

void WriteSkinTextures(const VansGraphics::VansSkinInputs& material)
{
    using namespace VansGraphics;
    WriteMaterialImages(material.owner,material.m_SkinOwnedDescSets, {
        {SKIN_TEXTURE_BINDING_ALBEDO, material.m_BaseColorTexture},
        {SKIN_TEXTURE_BINDING_NORMAL, material.m_NormalTexture},
        {SKIN_TEXTURE_BINDING_ROUGHNESS, material.m_RoughnessTexture},
        {SKIN_TEXTURE_BINDING_CAVITY, material.m_CavityTexture},
        {SKIN_TEXTURE_BINDING_SCATTER_MASK, material.m_ScatterMaskTexture},
        {SKIN_TEXTURE_BINDING_THICKNESS, material.m_ThicknessTexture}});
}

void WriteHairTextures(const VansGraphics::VansHairInputs& material)
{
    using namespace VansGraphics;
    // 没有 flow 时复用已绑定法线图，提供有效的采样描述符。
    WriteMaterialImages(material.owner,material.m_HairOwnedDescSets, {
        {HAIR_TEXTURE_BINDING_ALBEDO, material.m_AlbedoTexture},
        {HAIR_TEXTURE_BINDING_ALPHA, material.m_AlphaTexture},
        {HAIR_TEXTURE_BINDING_NORMAL, material.m_NormalTexture},
        {HAIR_TEXTURE_BINDING_ROUGHNESS, material.m_RoughnessTexture},
        {HAIR_TEXTURE_BINDING_AO, material.m_AOTexture},
        {HAIR_TEXTURE_BINDING_FLOW, material.m_FlowTexture ? material.m_FlowTexture : material.m_NormalTexture}});
}
}

void VansGraphics::VansMaterial::RefreshOwnedTextureDescriptorsAtIdle()
{
    if (auto* skin = m_Skin.get())
        WriteSkinTextures(*skin);
    else if (auto* hair = m_Hair.get())
        WriteHairTextures(*hair);
    else if (auto* grass = m_Grass.get())
        for (const auto set : grass->m_GrassOwnedDescSets)
            grass->WriteGrassTextureDescriptors(set);
}

void VansGraphics::VansSkinInputs::BuildSkinTextureDescriptors()
{
    VansDescriptorSetLayoutFactory::CreateAndAllocate_SkinTexture(m_SkinOwnedLayout, m_SkinOwnedDescSets);
    WriteSkinTextures(*this);
}

VansGraphics::VansHairParamsGPU VansGraphics::VansHairInputs::BuildGPUParams() const
{
    return { glm::vec4(m_Params.longitudinalRoughness, m_Params.azimuthalRoughness,
        glm::radians(m_Params.cuticleTiltDegrees), m_Params.normalScale),
        glm::vec4(m_Params.coverageCutoff, m_Params.coverageScale, m_Params.flowStrength,
            m_Params.castShadows ? 1.0f : 0.0f),
        glm::vec4(m_Params.aoStrength, 0.0f, 0.0f, 0.0f) };
}

void VansGraphics::VansHairInputs::BuildHairDescriptors(VansMaterialManager& materialManager)
{
    VansDescriptorSetLayoutFactory::CreateAndAllocate_HairTexture(
        m_HairOwnedLayout, m_HairOwnedDescSets, VansCommandRecordingConfig::MaximumFramesInFlight);
    if (m_HairOwnedDescSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
        std::any_of(m_HairOwnedDescSets.begin(), m_HairOwnedDescSets.end(),
            [](VkDescriptorSet set) { return set == VK_NULL_HANDLE; }))
        throw std::runtime_error("Failed to allocate per-slot Hair material descriptors");

    WriteHairTextures(*this);
    BindFrameBuffers(materialManager);
}

void VansGraphics::VansHairInputs::BindFrameBuffers(const VansMaterialManager& materialManager)
{
    if (m_HairOwnedDescSets.empty()) return;
    auto& manager = *VansVKDescriptorManager::GetInstance();
    manager.BeginDescriptorUpdate();
    for (std::size_t slot = 0; slot < m_HairOwnedDescSets.size(); ++slot)
    {
        const auto binding = materialManager.HairMaterialBinding(static_cast<std::uint32_t>(slot));
        if (binding.buffer) manager.WriteBufferDescriptor(m_HairOwnedDescSets[slot], HAIR_TEXTURE_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {binding});
    }
    manager.CommitDescriptorUpdates();
}

void VansGraphics::VansGrassInputs::BuildGrassTextureDescriptors()
{
	VansDescriptorSetLayoutFactory::CreateAndAllocate_GrassTexture(m_GrassOwnedLayout, m_GrassOwnedDescSets);
	WriteGrassTextureDescriptors(m_GrassOwnedDescSets[0]);
}

void VansGraphics::VansGrassInputs::WriteGrassTextureDescriptors(VkDescriptorSet set) const
{
	auto* descManager = VansVKDescriptorManager::GetInstance();
	descManager->BeginDescriptorUpdate();

	if (m_AlbedoTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_ALBEDO,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_AlbedoTexture->GetImage().GetSampler(),
				m_AlbedoTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	if (m_NormalTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_NORMAL,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_NormalTexture->GetImage().GetSampler(),
				m_NormalTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	if (m_RoughnessTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_ROUGHNESS,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_RoughnessTexture->GetImage().GetSampler(),
				m_RoughnessTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	if (m_TranslucencyTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_TRANSLUCENCY,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_TranslucencyTexture->GetImage().GetSampler(),
				m_TranslucencyTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	if (m_AOTexture)
	{
		descManager->WriteImageDescriptor(
			set,
			GRASS_TEXTURE_BINDING_AO,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				m_AOTexture->GetImage().GetSampler(),
				m_AOTexture->GetImage().GetImageView(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			}});
	}

	descManager->CommitDescriptorUpdates();
    owner.SetSampledTextureDependencies(VansMaterialTextureDomain::Owned,{m_AlbedoTexture,m_NormalTexture,m_RoughnessTexture,m_TranslucencyTexture,m_AOTexture});
}

bool VansGraphics::VansMaterial::IsSimpleColor() const
{
    return m_Config.definition && m_Config.definition->surface == "SimpleColor";
}
