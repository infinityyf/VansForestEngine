#include "VansRenderFrame.h"
#include "../RuntimeUI/Public/VansUISystem.h"
#include "VansMaterial.h"
#include "VulkanCore/VansShader.h"
#include "../Util/VansProfiler.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <vector>

namespace
{
	bool HasLightPayload(const VansGraphics::VansRenderLightFrameData& light)
	{
		return light.prepared || light.punctualShadowMapWidth != 0 || light.frameSequence != 0.0f ||
			!light.directionalLights.empty() || !light.pointLights.empty() ||
			!light.spotLights.empty() || !light.rectLights.empty();
	}

	bool HasPunctualShadowInput(
		const VansGraphics::VansRenderPunctualShadowFrameInput& input)
	{
		return input.prepared || !input.lights.empty();
	}


}


// 校验关系仅绑定私有不可变页，不接受 caller 提供的 trusted 标志。
// 同一页再次发布复用已证明的值；写口先 COW 并失效该页证明。
class VansGraphics::VansRenderFrameAdmission final
{
    struct TransformKey
    {
        VansRenderProxyHandle proxy;
        std::uint32_t slot;
        bool operator==(const TransformKey& other) const { return proxy == other.proxy && slot == other.slot; }
    };
    struct CasterKey
    {
        VansRenderProxyHandle proxy;
        bool dynamic, hasBounds;
        bool operator==(const CasterKey& other) const
        { return proxy == other.proxy && dynamic == other.dynamic && hasBounds == other.hasBounds; }
    };
    template<class Key> struct PageProof { std::shared_ptr<const std::vector<Key>> topology; };
    template<class Key> struct CollectionProof
    {
        std::size_t size = 0;
        std::vector<std::shared_ptr<const std::vector<Key>>> pages;
    };
    using TransformProof = CollectionProof<TransformKey>;
    using CasterProof = CollectionProof<CasterKey>;
    struct DrawPageProof
    {
        std::shared_ptr<const TransformProof> transforms;
        std::shared_ptr<const CasterProof> casters;
        std::uint64_t sourceCount = 0, firstOrder = 0, lastOrder = 0;
    };

    template<class Array> static void EnsureProofCell(const Array& array)
    {
        if (!array.m_Validation) array.m_Validation = std::make_shared<typename Array::ValidationCell>();
    }
    template<class Key, class Array, class ValidateValue, class UniqueKey>
    static std::shared_ptr<const CollectionProof<Key>> ValidateCollection(
        const Array& array, ValidateValue&& validate, UniqueKey&& uniqueKey)
    {
        EnsureProofCell(array);
        const auto previous = std::static_pointer_cast<const CollectionProof<Key>>(array.m_Validation->proof);
        if (array.m_Validation->current && previous) return previous;
        bool unchanged = previous && previous->size == array.size() && previous->pages.size() == array.m_Pages.size();
        for (const auto pageIndex : array.m_Validation->dirtyPages)
        {
            if (pageIndex >= array.m_Pages.size()) continue;
            const auto& page = array.m_Pages[pageIndex];
            auto proof = std::static_pointer_cast<const PageProof<Key>>(page->validation);
            if (!page->validationCurrent)
            {
                auto keys = std::make_shared<std::vector<Key>>();
                keys->reserve(page->values.size());
                for (const auto& value : page->values)
                {
                    Key key{};
                    if (!validate(value, key)) return {};
                    keys->push_back(key);
                }
                // 模型/包围盒值变化不改变引用拓扑，不使所有 draw 的证明失效。
                auto topology = proof && *proof->topology == *keys ? proof->topology : keys;
                proof = std::make_shared<PageProof<Key>>(PageProof<Key>{std::move(topology)});
                page->validation = proof;
                page->validationCurrent = true;
            }
            if (unchanged && previous->pages[pageIndex] != proof->topology) unchanged = false;
        }
        if (unchanged)
        {
            array.m_Validation->current = true; array.m_Validation->dirtyPages.clear(); return previous;
        }

        auto proof = std::make_shared<CollectionProof<Key>>();
        proof->size = array.size(); proof->pages.reserve(array.m_Pages.size());
        using Unique = decltype(uniqueKey(std::declval<Key>()));
        std::vector<Unique> unique;
        unique.reserve(array.size());
        for (const auto& page : array.m_Pages)
        {
            const auto validated = std::static_pointer_cast<const PageProof<Key>>(page->validation);
            proof->pages.push_back(validated->topology);
            for (const auto& key : *validated->topology) unique.push_back(uniqueKey(key));
        }
        std::sort(unique.begin(), unique.end());
        if (std::adjacent_find(unique.begin(), unique.end()) != unique.end()) return {};
        array.m_Validation->proof = proof;
        array.m_Validation->current = true; array.m_Validation->dirtyPages.clear();
        return proof;
    }
    static std::shared_ptr<const TransformProof> ValidateTransforms(const VansRenderSceneFrameSnapshot& scene)
    {
        VANS_PROFILE_SCOPE("FrameAdmission::ValidateTransformInput", Vans::ProfileCategory::RenderPrepare);
        return ValidateCollection<TransformKey>(scene.transforms, [](const auto& transform, TransformKey& key) {
            if (!transform.proxy.IsValid() || transform.transformSlot > std::uint32_t((std::numeric_limits<std::int32_t>::max)())) return false;
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                    if (!std::isfinite(transform.modelMatrix[column][row])) return false;
            key = {transform.proxy, transform.transformSlot}; return true;
        }, [](const TransformKey& key) { return key.slot; });
    }
    static std::shared_ptr<const CasterProof> ValidateCasters(const VansRenderSceneFrameSnapshot& scene)
    {
        return ValidateCollection<CasterKey>(scene.shadowCasters, [](const auto& caster, CasterKey& key) {
            if (!caster.proxy.IsValid()) return false;
            key = {caster.proxy, caster.dynamic, caster.hasBounds}; return true;
        }, [](const CasterKey& key) { return MakeRenderProxyStableId(key.proxy); });
    }
    static bool ValidateDraws(const VansRenderSceneFrameSnapshot& scene,
        const std::shared_ptr<const TransformProof>& transforms, const std::shared_ptr<const CasterProof>& casters)
    {
        const auto sourceCount = std::uint64_t(scene.shadowOpaqueNodeCount) + scene.shadowHairNodeCount;
        if (sourceCount > UINT32_MAX) return false;
        const auto& draws = scene.shadowDraws;
        EnsureProofCell(draws);
        const auto previous = std::static_pointer_cast<const DrawPageProof>(draws.m_Validation->proof);
        if (draws.m_Validation->current && previous && previous->transforms == transforms &&
            previous->casters == casters && previous->sourceCount == sourceCount) return true;
        bool first = true; std::uint64_t previousOrder = 0;
        for (const auto& page : draws.m_Pages)
        {
            auto proof = std::static_pointer_cast<const DrawPageProof>(page->validation);
            if (!page->validationCurrent || proof->transforms != transforms || proof->casters != casters || proof->sourceCount != sourceCount)
            {
                auto checked = std::make_shared<DrawPageProof>();
                checked->transforms = transforms; checked->casters = casters; checked->sourceCount = sourceCount;
                bool firstInPage = true; std::uint64_t previousInPage = 0;
                for (const auto& draw : page->values)
                {
                    const auto validBinding = [](const auto* binding)
                    { return !binding || (binding->shader && binding->instancedDrawEligible); };
                    const auto validResource=[](const auto* pass,const auto* resource)
                    { return pass ? resource && resource->passBinding==pass : resource==nullptr; };
                    if (!draw.proxy.IsValid() || draw.stableOrder >= sourceCount || (!firstInPage && draw.stableOrder <= previousInPage) ||
                        draw.casterIndex >= scene.shadowCasters.size() || scene.shadowCasters[draw.casterIndex].proxy != draw.proxy ||
                        draw.transformIndex >= scene.transforms.size() || scene.transforms[draw.transformIndex].proxy != draw.proxy ||
                        !draw.mesh || (!draw.passBinding && !draw.punctualPassBinding) ||
                        !validBinding(draw.passBinding) || !validBinding(draw.punctualPassBinding) ||
                        !validResource(draw.passBinding,draw.resourceBinding) ||
                        !validResource(draw.punctualPassBinding,draw.punctualResourceBinding) ||
                        !draw.geometry.vertexBuffer || !draw.geometry.indexBuffer || !draw.geometry.indexCount ||
                        draw.instanceData.transformIndex < 0 || std::uint32_t(draw.instanceData.transformIndex) != scene.transforms[draw.transformIndex].transformSlot ||
                        (draw.requiresGlobalMaterialIndex && draw.instanceData.materialIndex < 0)) return false;
                    const auto& caster = scene.shadowCasters[draw.casterIndex];
                    if (draw.worldStaticEligible && (!draw.passBinding || !draw.passBinding->builtinStaticShadow ||
                        draw.instanceData.vertexFeatureMask != 0 || caster.dynamic || !caster.hasBounds)) return false;
                    if (draw.cascadeStaticEligible && (!draw.passBinding || !draw.passBinding->builtinStaticShadow ||
                        draw.instanceData.vertexFeatureMask != 0)) return false;
                    if (firstInPage) checked->firstOrder = draw.stableOrder;
                    previousInPage = draw.stableOrder; firstInPage = false;
                }
                checked->lastOrder = previousInPage;
                proof = std::move(checked); page->validation = proof; page->validationCurrent = true;
            }
            if (!first && proof->firstOrder <= previousOrder) return false;
            previousOrder = proof->lastOrder; first = false;
        }
        auto completed = std::make_shared<DrawPageProof>();
        completed->transforms = transforms; completed->casters = casters; completed->sourceCount = sourceCount;
        draws.m_Validation->proof = std::move(completed);
        draws.m_Validation->current = true; draws.m_Validation->dirtyPages.clear();
        return true;
    }
    static bool ValidateOpaque(const VansRenderSceneFrameSnapshot& scene, const std::shared_ptr<const TransformProof>& transforms)
    {
        VANS_PROFILE_SCOPE("FrameAdmission::ValidateOpaqueDrawInput", Vans::ProfileCategory::RenderPrepare);
        const auto& draws = scene.opaqueDraws;
        const auto sourceCount = scene.shadowOpaqueNodeCount;
        EnsureProofCell(draws);
        const auto previous = std::static_pointer_cast<const DrawPageProof>(draws.m_Validation->proof);
        if (draws.m_Validation->current && previous && previous->transforms == transforms && previous->sourceCount == sourceCount) return true;
        bool first = true; std::uint64_t previousOrder = 0;
        for (const auto& page : draws.m_Pages)
        {
            auto proof = std::static_pointer_cast<const DrawPageProof>(page->validation);
            if (!page->validationCurrent || proof->transforms != transforms || proof->sourceCount != sourceCount)
            {
                auto checked = std::make_shared<DrawPageProof>();
                checked->transforms = transforms; checked->sourceCount = sourceCount;
                bool firstInPage = true; std::uint64_t previousInPage = 0;
                for (const auto& draw : page->values)
                {
                    const auto* resource = draw.resourceBinding;
                    if (!draw.proxy.IsValid() || draw.stableOrder >= sourceCount || (!firstInPage && draw.stableOrder <= previousInPage) ||
                        draw.transformIndex >= scene.transforms.size() || scene.transforms[draw.transformIndex].proxy != draw.proxy ||
                        !draw.mesh || !resource || !resource->passBinding || !resource->passBinding->shader || !resource->passBinding->instancedDrawEligible ||
                        !draw.geometry.vertexBuffer || !draw.geometry.indexBuffer || !draw.geometry.indexCount ||
                        draw.instanceData.transformIndex < 0 || std::uint32_t(draw.instanceData.transformIndex) != scene.transforms[draw.transformIndex].transformSlot ||
                        (draw.requiresGlobalMaterialIndex && draw.instanceData.materialIndex < 0)) return false;
                    if (firstInPage) checked->firstOrder = draw.stableOrder;
                    previousInPage = draw.stableOrder; firstInPage = false;
                }
                checked->lastOrder = previousInPage;
                proof = std::move(checked); page->validation = proof; page->validationCurrent = true;
            }
            if (!first && proof->firstOrder <= previousOrder) return false;
            previousOrder = proof->lastOrder; first = false;
        }
        auto completed = std::make_shared<DrawPageProof>();
        completed->transforms = transforms; completed->sourceCount = sourceCount;
        draws.m_Validation->proof = std::move(completed);
        draws.m_Validation->current = true; draws.m_Validation->dirtyPages.clear();
        return true;
    }
    static bool ValidatePunctual(const VansRenderSceneFrameSnapshot& scene)
    {
        const auto& input = scene.punctualShadow;
        const auto& light = scene.light;
        std::unordered_set<std::uint32_t> stableLightIds;
        stableLightIds.reserve(input.lights.size());
        for (const auto& shadowLight : input.lights)
        {
            if (shadowLight.stableLightId == 0 || !stableLightIds.insert(shadowLight.stableLightId).second) return false;
            switch (shadowLight.type)
            {
            case VansPunctualShadowLightType::Point: if (shadowLight.gpuLightIndex >= light.pointLights.size()) return false; break;
            case VansPunctualShadowLightType::Spot: if (shadowLight.gpuLightIndex >= light.spotLights.size()) return false; break;
            case VansPunctualShadowLightType::Rect: if (shadowLight.gpuLightIndex >= light.rectLights.size()) return false; break;
            default: return false;
            }
        }
        return true;
    }
public:
    static bool Validate(const VansRenderSceneFrameSnapshot& scene)
    {
        const auto transforms = ValidateTransforms(scene);
        if (!transforms) return false;
        if (!scene.sceneReady) return true;
        VANS_PROFILE_SCOPE("FrameAdmission::ValidateShadowInput", Vans::ProfileCategory::RenderPrepare);
        if (!ValidatePunctual(scene)) return false;
        const auto casters = ValidateCasters(scene);
        return casters && ValidateDraws(scene, transforms, casters) && ValidateOpaque(scene, transforms);
    }
};

VansGraphics::VansRenderFrameBuilder::VansRenderFrameBuilder(
	VansRenderFrameId frameId,
	VansLogicFrameId sourceLogicFrameId,
	VansSurfaceEpoch surfaceEpoch)
	: m_FrameId(frameId),
	  m_SourceLogicFrameId(sourceLogicFrameId),
	  m_SurfaceEpoch(surfaceEpoch)
{
}

bool VansGraphics::VansRenderFrameBuilder::SetView(VansRenderViewSnapshot view)
{
	if (m_Finalized || m_View.has_value() ||
		view.viewportWidth == 0 || view.viewportHeight == 0)
	{
		return false;
	}

	m_View = std::move(view);
	return true;
}

bool VansGraphics::VansRenderFrameBuilder::SetTiming(
	VansRenderFrameTimingSnapshot timing)
{
	if (m_Finalized || m_Timing.has_value() ||
		timing.elapsedSeconds < 0.0 || timing.deltaSeconds < 0.0 ||
		timing.renderDeltaSeconds < 0.0)
	{
		return false;
	}

	m_Timing = timing;
	return true;
}

bool VansGraphics::VansRenderFrameBuilder::SetScene(
	VansRenderSceneFrameSnapshot scene)
{
	const auto validMaterialBuffer = [](const VansRenderMaterialBufferSnapshot& buffer)
	{
		return buffer.elementStride > 0 &&
			(!buffer.bytes || buffer.bytes->size() % buffer.elementStride == 0);
	};
	const bool validMaterialFrame = scene.materials.prepared &&
		validMaterialBuffer(scene.materials.pbr) &&
		validMaterialBuffer(scene.materials.cloth) &&
		validMaterialBuffer(scene.materials.treeLeaf) &&
		validMaterialBuffer(scene.materials.skin) &&
		validMaterialBuffer(scene.materials.custom);
	if (m_Finalized || m_Scene.has_value() ||
		(!scene.sceneReady &&
			(HasLightPayload(scene.light) || HasPunctualShadowInput(scene.punctualShadow) ||
				!scene.frameDraws.meshes.empty() || !scene.transforms.empty() ||
				!scene.animations.empty() || !scene.cloth.empty() ||
				!scene.particles.empty() || !scene.rectLightVideos.empty() ||
				scene.materials.prepared ||
				scene.gi.prepared || scene.postProcess.prepared ||
				!scene.mainCameraCull.Inputs().empty() || !scene.textureDemand.empty() || !scene.shadowCasters.empty() || !scene.shadowDraws.empty() || !scene.opaqueDraws.empty() ||
                scene.shadowOpaqueNodeCount!=0 || scene.shadowHairNodeCount!=0 ||
				scene.features.Any())) ||
		(scene.sceneReady &&
			(!scene.light.IsComplete() || !scene.punctualShadow.IsComplete() ||
				!scene.gi.prepared || !scene.postProcess.prepared ||
				!validMaterialFrame ||
				scene.features.hasPunctualShadowJobs)) ||
        !VansRenderFrameAdmission::Validate(scene) ||
		!scene.punctualShadowJobs.empty())
		return false;

	m_Scene = std::move(scene);
	return true;
}

std::optional<VansGraphics::VansRenderFramePacket>
VansGraphics::VansRenderFrameBuilder::Finalize() &&
{
	if (m_Finalized || !m_View.has_value() || !m_Timing.has_value() ||
		!m_Scene.has_value())
		return std::nullopt;

	m_Finalized = true;
	VansRenderFramePacket packet(
		m_FrameId,
		m_SourceLogicFrameId,
		m_SurfaceEpoch,
		std::move(*m_View),
		*m_Timing,
		std::move(*m_Scene));
	VansRuntime::VansUISystem::Get().CollectFrames(packet.m_UI);
	return packet;
}
