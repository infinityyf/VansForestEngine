#include "VansRenderPropertyTimelineIntegration.h"

#include "../BRDFData/VansLight.h"
#include "../VansRenderNode.h"
#include "../VansScene.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../SceneBuild/VansSceneMaterialBuilder.h"
#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../SceneRuntime/VansRuntimeWorld.h"
#include "../../SceneCore/VansSceneLightComponentConfig.h"
#include "../../TimelineCore/VansTimelineTrackExtensionRegistry.h"
#include "../../TimelineRuntime/VansTimelineEvaluator.h"
#include "../../TimelineRuntime/VansTimelineModuleApplierState.h"
#include "../../TimelineRuntime/VansTimelinePropertyAccessRegistry.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../VansCamera.h"
#include "../../Util/VansLog.h"
#include "../../TimelineRuntime/VansTimelineSampleExtension.h"

#include <algorithm>
#include <cmath>
#include <variant>
#include <unordered_map>
#include <type_traits>

namespace VansGraphics
{
namespace
{
using namespace Vans;

VansCamera* ResolveCamera(const VansTimelinePropertyAccessContext& context)
{
	if (!context.world) return nullptr;
	auto* storage = context.world->FindStorage<VansRuntimeCameraComponent>(
		VansRuntimeComponentType_Camera);
	if (!storage) return nullptr;
	if (context.target.component.IsValid() && context.target.component.typeId == VansRuntimeComponentType_Camera)
		if (const auto* runtime = storage->Get(context.target.component)) return runtime->camera;
	if (!context.world->IsAlive(context.target.entity)) return nullptr;
	for (VansComponentHandle component : context.world->CollectComponentsOwnedBy(context.target.entity))
		if (component.typeId == VansRuntimeComponentType_Camera)
			if (const auto* runtime = storage->Get(component)) return runtime->camera;
	return nullptr;
}

#define VANS_CAMERA_FLOAT_PROPERTY(Name, Getter, Setter) \
	bool ReadCamera##Name(const VansTimelinePropertyAccessContext& context, VansTimelineValue& value, std::string& error) \
	{ auto* camera = ResolveCamera(context); if (!camera) { error = "Camera." #Name " requires a Camera binding"; return false; } value = static_cast<float>(camera->Getter()); return true; } \
	bool WriteCamera##Name(const VansTimelinePropertyAccessContext& context, const VansTimelineValue& value, std::string& error) \
	{ auto* camera = ResolveCamera(context); const auto* typed = std::get_if<float>(&value); if (!camera || !typed) { error = "Camera." #Name " target or value is invalid"; return false; } camera->Setter(*typed); return true; }
VANS_CAMERA_FLOAT_PROPERTY(FieldOfView, GetFov, SetFov)
VANS_CAMERA_FLOAT_PROPERTY(NearClip, GetNearClip, SetNearClip)
VANS_CAMERA_FLOAT_PROPERTY(FarClip, GetFarClip, SetFarClip)
#undef VANS_CAMERA_FLOAT_PROPERTY

VansComponentHandle ResolveLightComponent(VansRuntimeWorld& world,
	const VansResolvedTimelineTarget& target)
{
	if (target.component.IsValid() && target.component.typeId >= VansRuntimeComponentType_DirectionalLight &&
		target.component.typeId <= VansRuntimeComponentType_RectLight) return target.component;
	if (!world.IsAlive(target.entity)) return {};
	for (VansComponentHandle component : world.CollectComponentsOwnedBy(target.entity))
		if (component.typeId >= VansRuntimeComponentType_DirectionalLight &&
			component.typeId <= VansRuntimeComponentType_RectLight) return component;
	return {};
}

VansRuntimeLightComponent* ResolveLight(VansRuntimeWorld& world,
	const VansResolvedTimelineTarget& target, VansComponentHandle* handle = nullptr)
{
	const VansComponentHandle component = ResolveLightComponent(world, target);
	if (handle) *handle = component;
	if (!component.IsValid()) return nullptr;
	auto* storage = world.FindStorage<VansRuntimeLightComponent>(component.typeId);
	return storage ? storage->Get(component) : nullptr;
}

double Number(const VansTimelineValue& value, double fallback)
{
	if (const auto* typed = std::get_if<std::int32_t>(&value)) return *typed;
	if (const auto* typed = std::get_if<std::int64_t>(&value)) return static_cast<double>(*typed);
	if (const auto* typed = std::get_if<float>(&value)) return *typed;
	if (const auto* typed = std::get_if<double>(&value)) return *typed;
	return fallback;
}

bool Boolean(const VansTimelineValue& value, bool fallback)
{
	if (const auto* typed = std::get_if<bool>(&value)) return *typed;
	return Number(value, fallback ? 1.0 : 0.0) != 0.0;
}

glm::vec3 Color(const VansTimelineValue& value, const glm::vec3& fallback)
{
	if (const auto* typed = std::get_if<VansTimelineColorLinear>(&value))
		return { typed->value[0], typed->value[1], typed->value[2] };
	if (const auto* typed = std::get_if<VansTimelineColorSrgb>(&value))
	{
		const glm::vec3 srgb(typed->value[0], typed->value[1], typed->value[2]);
		return glm::pow(glm::max(srgb, glm::vec3(0.0f)), glm::vec3(2.2f));
	}
	if (const auto* typed = std::get_if<VansTimelineVec3>(&value))
		return { typed->value[0], typed->value[1], typed->value[2] };
	return fallback;
}

glm::vec3 TemperatureColor(double kelvin)
{
	const double temperature = std::clamp(kelvin, 1000.0, 40000.0) / 100.0;
	const double red = temperature <= 66.0 ? 255.0 :
		329.698727446 * std::pow(temperature - 60.0, -0.1332047592);
	const double green = temperature <= 66.0
		? 99.4708025861 * std::log(temperature) - 161.1195681661
		: 288.1221695283 * std::pow(temperature - 60.0, -0.0755148492);
	const double blue = temperature >= 66.0 ? 255.0 : (temperature <= 19.0 ? 0.0 :
		138.5177312231 * std::log(temperature - 10.0) - 305.0447927307);
	return glm::pow(glm::vec3(
		static_cast<float>(std::clamp(red, 0.0, 255.0) / 255.0),
		static_cast<float>(std::clamp(green, 0.0, 255.0) / 255.0),
		static_cast<float>(std::clamp(blue, 0.0, 255.0) / 255.0)), glm::vec3(2.2f));
}

double BlendNumber(double current, double sampled, VansTimelineBlendMode mode)
{
	if (mode == VansTimelineBlendMode::Additive || mode == VansTimelineBlendMode::Relative)
		return current + sampled;
	if (mode == VansTimelineBlendMode::Multiply) return current * sampled;
	return sampled;
}

glm::vec3 BlendColor(const glm::vec3& current, const glm::vec3& sampled,
	VansTimelineBlendMode mode)
{
	if (mode == VansTimelineBlendMode::Additive || mode == VansTimelineBlendMode::Relative)
		return current + sampled;
	if (mode == VansTimelineBlendMode::Multiply) return current * sampled;
	return sampled;
}

struct LightSnapshot
{
	VansTimelineWriterHandle writer;
	VansComponentHandle component;
	VansLightManager* manager = nullptr;
	int index = -1;
	VansRuntimeLightKind kind = VansRuntimeLightKind::Directional;
	std::variant<VansDirectionalLight, VansPointLight, VansSpotLight, VansRectLight> light;
	VansPunctualShadowSettings shadow;
	bool hasShadow = false;
};

bool CaptureLight(const VansRuntimeLightComponent& runtime, VansComponentHandle component,
	VansTimelineWriterHandle writer, LightSnapshot& snapshot, std::string& error)
{
	if (!runtime.lightManager || runtime.lightIndex < 0)
	{ error = "Light binding has no live renderer light"; return false; }
	snapshot.writer = writer; snapshot.component = component; snapshot.manager = runtime.lightManager;
	snapshot.index = runtime.lightIndex; snapshot.kind = runtime.kind;
	const std::size_t index = static_cast<std::size_t>(runtime.lightIndex);
	if (runtime.kind == VansRuntimeLightKind::Directional)
	{
		auto& lights = runtime.lightManager->GetDirectionLights();
		if (index >= lights.size()) { error = "Directional Light runtime index is invalid"; return false; }
		snapshot.light = lights[index]; return true;
	}
	if (runtime.kind == VansRuntimeLightKind::Point)
	{
		auto& lights = runtime.lightManager->GetPointLights();
		if (index >= lights.size()) { error = "Point Light runtime index is invalid"; return false; }
		snapshot.light = lights[index];
		auto& shadows = runtime.lightManager->GetPointShadowRegistrations();
		if (index < shadows.size()) { snapshot.shadow = shadows[index].settings; snapshot.hasShadow = true; }
		return true;
	}
	if (runtime.kind == VansRuntimeLightKind::Spot)
	{
		auto& lights = runtime.lightManager->GetSpotLight();
		if (index >= lights.size()) { error = "Spot Light runtime index is invalid"; return false; }
		snapshot.light = lights[index];
		auto& shadows = runtime.lightManager->GetSpotShadowRegistrations();
		if (index < shadows.size()) { snapshot.shadow = shadows[index].settings; snapshot.hasShadow = true; }
		return true;
	}
	auto& lights = runtime.lightManager->GetRectLights();
	if (index >= lights.size()) { error = "Rect Light runtime index is invalid"; return false; }
	snapshot.light = lights[index];
	auto& shadows = runtime.lightManager->GetRectShadowRegistrations();
	if (index < shadows.size()) { snapshot.shadow = shadows[index].settings; snapshot.hasShadow = true; }
	return true;
}

void ApplyLightSnapshot(const LightSnapshot& snapshot)
{
	if (!snapshot.manager || snapshot.index < 0) return;
	const std::size_t index = static_cast<std::size_t>(snapshot.index);
	if (snapshot.kind == VansRuntimeLightKind::Directional)
	{
		auto& lights = snapshot.manager->GetDirectionLights();
		if (index < lights.size()) lights[index] = std::get<VansDirectionalLight>(snapshot.light);
	}
	else if (snapshot.kind == VansRuntimeLightKind::Point)
	{
		auto& lights = snapshot.manager->GetPointLights();
		if (index < lights.size()) lights[index] = std::get<VansPointLight>(snapshot.light);
		auto& shadows = snapshot.manager->GetPointShadowRegistrations();
		if (snapshot.hasShadow && index < shadows.size()) shadows[index].settings = snapshot.shadow;
	}
	else if (snapshot.kind == VansRuntimeLightKind::Spot)
	{
		auto& lights = snapshot.manager->GetSpotLight();
		if (index < lights.size()) lights[index] = std::get<VansSpotLight>(snapshot.light);
		auto& shadows = snapshot.manager->GetSpotShadowRegistrations();
		if (snapshot.hasShadow && index < shadows.size()) shadows[index].settings = snapshot.shadow;
	}
	else
	{
		auto& lights = snapshot.manager->GetRectLights();
		if (index < lights.size()) lights[index] = std::get<VansRectLight>(snapshot.light);
		auto& shadows = snapshot.manager->GetRectShadowRegistrations();
		if (snapshot.hasShadow && index < shadows.size()) shadows[index].settings = snapshot.shadow;
	}
}

class LightTimelineApplier final : public IVansTimelineOutputApplier
{
public:
	explicit LightTimelineApplier(VansRuntimeWorld& world) : m_World(world) {}
	VansTimelineOutputTypeId OutputType() const override
	{ return VansMakeStableId<VansTimelineOutputTypeTag>(std::string(TimelineNames::Light) + ".Output"); }
	std::string_view StableName() const override { return "Render.LightTimelineApplier"; }
	std::uint32_t PayloadSize() const override { return sizeof(VansTimelineSampleOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(VansTimelineSampleOutput); }
	VansTimelineApplyResult Apply(const VansTimelineApplyContext& context,
		const VansResolvedTimelineTarget& target, VansTimelineOutputPayloadView view) override
	{
		const auto* sample = view.As<VansTimelineSampleOutput>();
		if (!sample || !sample->active || !context.section) return { VansTimelineApplyStatus::Ignored };
		VansComponentHandle component; VansRuntimeLightComponent* runtime = ResolveLight(m_World, target, &component);
		if (!runtime) return { VansTimelineApplyStatus::Failed, {}, "Light track requires a runtime Light component" };
		std::string captureError;
		LightSnapshot previous;
		if (!CaptureLight(*runtime, component, context.writer, previous, captureError))
			return { VansTimelineApplyStatus::Failed, {}, captureError };
		// 一个输出可能有多个通道；先校验并计算完整候选，失败不能留下部分光照写入。
		LightSnapshot candidate = previous;
		for (const VansTimelineChannel& channel : context.section->channels)
		{
			const auto value = VansTimelineEvaluator::SampleChannel(channel, sample->localTick);
			if (!value) continue;
			const std::string& property = channel.name;
			auto sampledColor = [&](const glm::vec3& current)
			{
				return property == "temperature" ? TemperatureColor(Number(*value, 6500.0)) : Color(*value, current);
			};
			if (runtime->kind == VansRuntimeLightKind::Directional)
			{
				auto& light = std::get<VansDirectionalLight>(candidate.light);
				if (property == "color" || property == "temperature") light.m_Color = BlendColor(light.m_Color, sampledColor(light.m_Color), context.blendMode);
				else if (property == "intensity") light.m_Intensity = static_cast<float>(std::max(0.0, BlendNumber(light.m_Intensity, Number(*value, light.m_Intensity), context.blendMode)));
				else if (property == "sceneDirectScale")
				{
					const double scale = BlendNumber(light.m_SceneDirectScale,
						Number(*value, light.m_SceneDirectScale), context.blendMode);
					if (!TryNormalizeSceneDirectScale(scale, light.m_SceneDirectScale))
						return { VansTimelineApplyStatus::Failed, {}, "Directional Light sceneDirectScale must be finite within [0, 1]" };
				}
				else return { VansTimelineApplyStatus::Failed, {}, "Directional Light property is unavailable: " + property };
			}
			else if (runtime->kind == VansRuntimeLightKind::Point)
			{
				auto& light = std::get<VansPointLight>(candidate.light);
				if (property == "color" || property == "temperature") light.m_Color = BlendColor(light.m_Color, sampledColor(light.m_Color), context.blendMode);
				else if (property == "intensity") light.m_Intensity = static_cast<float>(std::max(0.0, BlendNumber(light.m_Intensity, Number(*value, light.m_Intensity), context.blendMode)));
				else if (property == "range" || property == "radius") light.m_Radius = static_cast<float>(std::max(0.0, BlendNumber(light.m_Radius, Number(*value, light.m_Radius), context.blendMode)));
				else if (property == "castShadows")
				{
					if (!candidate.hasShadow) return { VansTimelineApplyStatus::Failed, {}, "Point Light shadow registration is unavailable" };
					candidate.shadow.castShadows = Boolean(*value, false);
				}
				else return { VansTimelineApplyStatus::Failed, {}, "Point Light property is unavailable: " + property };
			}
			else if (runtime->kind == VansRuntimeLightKind::Spot)
			{
				auto& light = std::get<VansSpotLight>(candidate.light);
				if (property == "color" || property == "temperature") light.m_Color = BlendColor(light.m_Color, sampledColor(light.m_Color), context.blendMode);
				else if (property == "intensity") light.m_Intensity = static_cast<float>(std::max(0.0, BlendNumber(light.m_Intensity, Number(*value, light.m_Intensity), context.blendMode)));
				else if (property == "range" || property == "radius") light.m_Radius = static_cast<float>(std::max(0.0, BlendNumber(light.m_Radius, Number(*value, light.m_Radius), context.blendMode)));
				else if (property == "innerCone") light.m_InnerCutOff = static_cast<float>(BlendNumber(light.m_InnerCutOff, Number(*value, light.m_InnerCutOff), context.blendMode));
				else if (property == "outerCone") light.m_OuterCutOff = static_cast<float>(BlendNumber(light.m_OuterCutOff, Number(*value, light.m_OuterCutOff), context.blendMode));
				else if (property == "castShadows")
				{
					if (!candidate.hasShadow) return { VansTimelineApplyStatus::Failed, {}, "Spot Light shadow registration is unavailable" };
					candidate.shadow.castShadows = Boolean(*value, false);
				}
				else return { VansTimelineApplyStatus::Failed, {}, "Spot Light property is unavailable: " + property };
			}
			else
			{
				auto& light = std::get<VansRectLight>(candidate.light);
				if (property == "color" || property == "temperature") light.m_Color = BlendColor(light.m_Color, sampledColor(light.m_Color), context.blendMode);
				else if (property == "luminousFluxLumens") light.m_LuminousFluxLumens = static_cast<float>(BlendNumber(light.m_LuminousFluxLumens, Number(*value, light.m_LuminousFluxLumens), context.blendMode));
				else if (property == "range") light.m_Range = static_cast<float>(BlendNumber(light.m_Range, Number(*value, light.m_Range), context.blendMode));
				else if (property == "width") light.m_HalfWidth = static_cast<float>(BlendNumber(light.m_HalfWidth * 2.0, Number(*value, light.m_HalfWidth * 2.0), context.blendMode) * 0.5);
				else if (property == "height") light.m_HalfHeight = static_cast<float>(BlendNumber(light.m_HalfHeight * 2.0, Number(*value, light.m_HalfHeight * 2.0), context.blendMode) * 0.5);
				else if (property == "castShadows")
				{
					if (!candidate.hasShadow) return { VansTimelineApplyStatus::Failed, {}, "Rect Light shadow registration is unavailable" };
					candidate.shadow.castShadows = Boolean(*value, false);
				}
				else return { VansTimelineApplyStatus::Failed, {}, "Rect Light property is unavailable: " + property };
			}
		}
        if (runtime->kind == VansRuntimeLightKind::Rect)
        {
            VansRectLightGPU prepared{};
            if (!VansLightManager::BuildPreparedRectLight(std::get<VansRectLight>(candidate.light),prepared))
                return {VansTimelineApplyStatus::Failed,{},"Rect Light candidate violates author photometry constraints"};
        }
		auto [restore, state] = m_State.Acquire(context.writer, [&] { return previous; });
		if (!state) return { VansTimelineApplyStatus::Failed, {}, "Light restore state is unavailable" };
		ApplyLightSnapshot(candidate);
		const std::uint64_t instance = (static_cast<std::uint64_t>(component.generation) << 32) |
			(static_cast<std::uint64_t>(component.typeId) << 16) | (component.index + 1ull);
		return { VansTimelineApplyStatus::Applied,
			{ restore, {}, {}, { VansStableHash64("Render.Light"), instance } } };
	}
	bool Restore(VansTimelineRestoreToken token) override
	{
		LightSnapshot* state = m_State.Resolve(token.handle);
		if (!state) return false;
		bool restored = true;
		if (m_World.GetComponentHeader(state->component))
		{
			// 删除其它灯会交换稠密槽；稳定组件仍有效时必须重新解析当前槽位。
			VansResolvedTimelineTarget target; target.component = state->component;
			const auto* runtime = ResolveLight(m_World, target);
			LightSnapshot current; std::string error;
			restored = runtime && runtime->lightManager == state->manager && runtime->kind == state->kind &&
				CaptureLight(*runtime, state->component, state->writer, current, error);
			if (restored)
			{
				LightSnapshot restore = *state;
				restore.index = current.index;
				ApplyLightSnapshot(restore);
			}
		}
		const bool released = m_State.Release(token.handle);
		return released && restored;
	}
	void ReleaseWriter(VansTimelineWriterHandle writer) override { m_State.ReleaseWriter(writer); }
	void ReleaseAll() override { m_State.Clear(); }
private:
	VansRuntimeWorld& m_World;
	VansTimelineModuleApplierState<LightSnapshot> m_State;
};

VansComponentHandle ResolveRenderComponent(VansRuntimeWorld& world,
	const VansResolvedTimelineTarget& target)
{
	if (target.component.IsValid() && target.component.typeId == VansRuntimeComponentType_Render)
		return target.component;
	if (!world.IsAlive(target.entity)) return {};
	for (VansComponentHandle component : world.CollectComponentsOwnedBy(target.entity))
		if (component.typeId == VansRuntimeComponentType_Render) return component;
	return {};
}

std::vector<VansRenderNode*> ResolveRenderNodes(VansRuntimeWorld& world,
	const VansResolvedTimelineTarget& target, const std::string& slot)
{
	std::vector<VansRenderNode*> nodes;
	const VansComponentHandle component = ResolveRenderComponent(world, target);
	auto* storage = world.FindStorage<VansRuntimeRenderComponent>(
		VansRuntimeComponentType_Render);
	const VansRuntimeRenderComponent* runtime = storage ? storage->Get(component) : nullptr;
	if (!runtime) return nodes;
	if (!runtime->renderNodes.empty()) nodes = runtime->renderNodes;
	else if (runtime->renderNode) nodes.push_back(runtime->renderNode);
	nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [&](VansRenderNode* node)
	{
		if (!node) return true;
		if (slot.empty() || slot == "default" || slot == "all" || slot == "*") return false;
		if (slot == "0" && node->m_SubmeshIndex == UINT32_MAX) return false;
		return node->m_SubmeshIndex == UINT32_MAX || slot != std::to_string(node->m_SubmeshIndex);
	}), nodes.end());
	return nodes;
}

std::string String(const VansTimelineCompiledDataReader& reader,
	const VansTimelineCompiledDataView& data, std::size_t slot)
{
	const VansTimelineValue* value = reader.ValueAt(data, slot);
	const auto* typed = value ? std::get_if<std::string>(value) : nullptr;
	return typed ? *typed : std::string{};
}

VansMaterialParameterValue MaterialValue(const VansTimelineValue& value)
{
	return std::visit([](const auto& typed) -> VansMaterialParameterValue
	{
		using T = std::decay_t<decltype(typed)>;
		if constexpr (std::is_same_v<T, std::monostate>) return std::monostate{};
		else if constexpr (std::is_same_v<T, bool>) return typed;
		else if constexpr (std::is_same_v<T, std::int32_t>) return typed;
		else if constexpr (std::is_same_v<T, std::int64_t>) return static_cast<std::int32_t>(typed);
		else if constexpr (std::is_same_v<T, float>) return typed;
		else if constexpr (std::is_same_v<T, double>) return static_cast<float>(typed);
		else if constexpr (std::is_same_v<T, std::string>) return typed;
		else if constexpr (std::is_same_v<T, VansTimelineVec2>) return glm::vec2(typed.value[0], typed.value[1]);
		else if constexpr (std::is_same_v<T, VansTimelineVec3>) return glm::vec3(typed.value[0], typed.value[1], typed.value[2]);
		else if constexpr (std::is_same_v<T, VansTimelineVec4> ||
			std::is_same_v<T, VansTimelineQuaternion> ||
			std::is_same_v<T, VansTimelineColorLinear> ||
			std::is_same_v<T, VansTimelineColorSrgb>)
			return glm::vec4(typed.value[0], typed.value[1], typed.value[2], typed.value[3]);
		else if constexpr (std::is_same_v<T, VansTimelineObjectReference>) return typed.guid;
		else return std::monostate{};
	}, value);
}

RenderNodeType RuntimeNodeTypeForMaterial(const VansMaterial& material, RenderNodeType fallback)
{
    if (material.HasPass(VansPass::HAIR_VISIBILITY)) return HAIR_NODE;
    if (material.HasPass(VansPass::FORWARD_TRANSPARENT)) return TRANSPARENT_NODE;
    if (material.HasPass(VansPass::DECAL_MODIFIER) ||
        (fallback == DECAL_NODE && material.HasPass(VansPass::ROAD_DECAL_MODIFIER))) return DECAL_NODE;
    if (material.HasPass(VansPass::GBUFFER)) return OPAQUE_NODE;
    if (material.HasPass(VansPass::FORWARD_OPAQUE_PRE_ATMOSPHERE)) return FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE;
    return NONE_NODE;
}

bool RuntimeNodeClassCompatible(const VansRenderNode& node, RenderNodeType target)
{
	if ((node.GetNodeType() == DECAL_NODE) != (target == DECAL_NODE)) return false;
	return (node.GetNodeType() == TRANSPARENT_NODE) == (target == TRANSPARENT_NODE);
}

VansTimelineResourceId MaterialResource(VansRenderNode* node)
{
	return { VansStableHash64("Render.MaterialSlot"),
		static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(node)) };
}

class MaterialNodeMutationTransaction final : public IVansRenderThreadTransaction
{
public:
	MaterialNodeMutationTransaction(
		VansScene& scene,
		VansRenderNode& node,
		VansMaterial* material,
		RenderNodeType nodeType,
		bool rayTracingEnabled)
		: m_Scene(scene),
		  m_Node(node),
		  m_Material(material),
		  m_NodeType(nodeType),
		  m_RayTracingEnabled(rayTracingEnabled)
	{
	}

	bool Execute(VansGraphicsDevice& backend) override
	{
		VANS_ASSERT_RENDER_THREAD();
        auto* device = dynamic_cast<VansVKDevice*>(&backend);
        if (!m_Material || !device) return false;
        std::string reason;
        if ((m_NodeType == OPAQUE_NODE || m_NodeType == TRANSPARENT_NODE || m_NodeType == HAIR_NODE) &&
            !VansSceneMaterialBuilder::ValidateRayUse(m_Node, m_Material->m_Config, m_Material->m_Config.values.parameters, reason))
        { VANS_LOG_WARN("[Timeline] " << reason); return false; }
        const auto previousType = m_Node.GetNodeType();
        const bool previousRayTracing = m_Node.m_RayTracingEnabled;
        auto* previous = m_Node.m_Material;
        const bool sameRoute = previousType == m_NodeType && previousRayTracing == m_RayTracingEnabled;
        const bool lit = sameRoute && previous && previous->m_Lit && m_Material->m_Lit;
        if (lit && !device->ApplyRayTracingMaterialOverridesAtIdle({{&m_Node, m_Material}})) return false;
        const auto assign = [&](VansMaterial* material, RenderNodeType type, bool rayTracing) {
            if (m_Node.GetNodeType() != type)
            {
                m_Scene.RemoveRenderNodeFromVector(&m_Node);
                m_Node.SetNodeType(type);
                m_Scene.RegistRenderNode(&m_Node, type);
            }
            m_Node.SetMaterial(material);
            m_Node.SetRayTracingEnabled(rayTracing);
        };
        assign(m_Material, m_NodeType, m_RayTracingEnabled);
        if (!lit)
        {
            if (!sameRoute || m_Scene.GetRayTracingGeometry().meshIndices.count(&m_Node))
            {
                try { device->RebuildRayTracingGeometry(); }
                catch (const std::exception& error)
                {
                    assign(previous, previousType, previousRayTracing);
                    m_Node.PublishMaterialDrawBindings();
                    VANS_LOG_WARN("[Timeline] Material switch rejected: " << error.what());
                    return false;
                }
            }
            else m_Scene.NotifyRayMaterialStructureChanged();
        }
		m_Node.RecreateDescriptorSets(
			m_Scene.GetCamera(),
			*m_Scene.GetLightManager(),
			*m_Scene.GetMaterialManager());
		return true;
	}

private:
	VansScene& m_Scene;
	VansRenderNode& m_Node;
	VansMaterial* m_Material = nullptr;
	RenderNodeType m_NodeType = NONE_NODE;
	bool m_RayTracingEnabled = false;
};

bool ApplyMaterialNodeMutation(
	VansScene& scene,
	VansRenderNode* node,
	VansMaterial* material,
	RenderNodeType nodeType,
	bool rayTracingEnabled)
{
	if (node == nullptr || material == nullptr)
		return false;
	if (node->m_Material == material &&
		node->GetNodeType() == nodeType &&
		node->m_RayTracingEnabled == rayTracingEnabled)
	{
		return true;
	}
	return scene.ExecuteRenderThreadTransaction(
		std::make_unique<MaterialNodeMutationTransaction>(
			scene, *node, material, nodeType, rayTracingEnabled));
}

struct MaterialParameterState
{
    VansTimelineWriterHandle writer;
    std::string guid;
    std::string key;
};

class MaterialParameterTimelineApplier final : public IVansTimelineOutputApplier
{
public:
	explicit MaterialParameterTimelineApplier(VansScene& scene) : m_Scene(scene) {}
	VansTimelineOutputTypeId OutputType() const override
	{ return VansMakeStableId<VansTimelineOutputTypeTag>(std::string(TimelineNames::MaterialParameter) + ".Output"); }
	std::string_view StableName() const override { return "Render.MaterialParameterTimelineApplier"; }
	std::uint32_t PayloadSize() const override { return sizeof(VansTimelineSampleOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(VansTimelineSampleOutput); }
	VansTimelineApplyResult Apply(const VansTimelineApplyContext& context,
		const VansResolvedTimelineTarget& target, VansTimelineOutputPayloadView view) override
	{
		const auto* sample = view.As<VansTimelineSampleOutput>();
		if (!sample || !sample->active || !context.section) return { VansTimelineApplyStatus::Ignored };
		const VansTimelineCompiledDataReader reader(context.timeline.CompiledBytes(), context.timeline.CompiledValues());
        const auto key = String(reader, context.track.extensionData, 0);
        auto* material = target.kind == VansTimelineBindingKind::Asset ?
            dynamic_cast<VansMaterial*>(m_Scene.FindMaterialAsset(target.assetGuid)) : nullptr;
        if (!material || context.section->channels.size() != 1 || context.section->channels.front().name != "value")
            return { VansTimelineApplyStatus::Failed, {}, "Material track requires a shared material GUID and value channel" };
        const auto value = VansTimelineEvaluator::SampleChannel(context.section->channels.front(), sample->localTick);
        if (!value) return { VansTimelineApplyStatus::Ignored };
        if (const auto* previous = m_State.ResolveWriter(context.writer);
            previous && (previous->guid != target.assetGuid || previous->key != key))
            return { VansTimelineApplyStatus::Failed, {}, "Active material track target changed" };
        VansMaterialContribution contribution;
        contribution.writer = VansTimelineHandleKey(context.writer);
        contribution.bias = context.order.hierarchicalBias;
        contribution.priority = context.order.priority;
        contribution.order = context.order.trackOrder;
        contribution.mode = context.blendMode;
        contribution.weight = sample->weight;
        std::string error;
        if (!m_Scene.GetMaterialManager()->SetMaterialContribution(*material, key, std::move(contribution),
            MaterialValue(*value), error))
            return { VansTimelineApplyStatus::Failed, {}, target.assetGuid + "." + key + ": " + error };
        const auto restore = m_State.Acquire(context.writer, [&] {
            return MaterialParameterState{context.writer, target.assetGuid, key};
        }).first;
        // 每个写入者独立退出。混合与优先级在世界的共享材质上统一计算。
        return { VansTimelineApplyStatus::Applied, { restore, {}, {}, {} } };
    }

    bool Restore(VansTimelineRestoreToken token) override { return Finish(token, false); }
    void Discard(VansTimelineRestoreToken token) override { Finish(token, true); }
    void ReleaseWriter(VansTimelineWriterHandle writer) override
    {
        if (auto* state = m_State.ResolveWriter(writer)) Remove(*state, false);
        m_State.ReleaseWriter(writer);
    }
    void ReleaseAll() override
    {
        m_State.ForEach([&](const auto& state) { Remove(state, false); });
        m_State.Clear();
    }
private:
    bool Remove(const MaterialParameterState& state, bool keep)
    {
        auto* material = dynamic_cast<VansMaterial*>(m_Scene.FindMaterialAsset(state.guid));
        return !material || m_Scene.GetMaterialManager()->EndMaterialContribution(*material, state.key,
            VansTimelineHandleKey(state.writer), keep);
    }
    bool Finish(VansTimelineRestoreToken token, bool keep)
    {
        const auto* state = m_State.Resolve(token.handle);
        return state && Remove(*state, keep) && m_State.Release(token.handle);
    }
    VansScene& m_Scene;
    VansTimelineModuleApplierState<MaterialParameterState> m_State;
};

struct MaterialSwitchState
{
	VansTimelineWriterHandle writer;
	VansRenderNode* node = nullptr;
	VansMaterial* previous = nullptr;
	VansMaterial* applied = nullptr;
	RenderNodeType previousType = NONE_NODE;
	RenderNodeType appliedType = NONE_NODE;
	bool previousRayTracing = false;
};

class MaterialSwitchTimelineApplier final : public IVansTimelineOutputApplier
{
public:
	MaterialSwitchTimelineApplier(VansScene& scene, VansRuntimeWorld& world)
		: m_Scene(scene), m_World(world) {}
	VansTimelineOutputTypeId OutputType() const override
	{ return VansMakeStableId<VansTimelineOutputTypeTag>(std::string(TimelineNames::MaterialSwitch) + ".Output"); }
	std::string_view StableName() const override { return "Render.MaterialSwitchTimelineApplier"; }
	std::uint32_t PayloadSize() const override { return sizeof(VansTimelineSampleOutput); }
	std::uint32_t PayloadAlignment() const override { return alignof(VansTimelineSampleOutput); }
	VansTimelineApplyResult Apply(const VansTimelineApplyContext& context,
		const VansResolvedTimelineTarget& target, VansTimelineOutputPayloadView view) override
	{
		const auto* sample = view.As<VansTimelineSampleOutput>();
		if (!sample || !sample->active || !context.section) return { VansTimelineApplyStatus::Ignored };
		const VansTimelineCompiledDataReader reader(context.timeline.CompiledBytes(), context.timeline.CompiledValues());
		const std::string slot = String(reader, context.section->extensionData, 0);
		VansMaterial* material = dynamic_cast<VansMaterial*>(m_Scene.FindMaterialAsset(context.section->assetGuid));
		if (!material) return { VansTimelineApplyStatus::Failed, {}, "Material Switch dependency is not loaded: " + context.section->assetGuid };
		std::vector<VansRenderNode*> nodes = ResolveRenderNodes(m_World, target, slot);
		if (nodes.size() != 1)
			return { VansTimelineApplyStatus::Failed, {}, "Material Switch materialSlotId must resolve exactly one renderer slot" };
		VansRenderNode* node = nodes.front();
		const RenderNodeType targetType = RuntimeNodeTypeForMaterial(*material, node->GetNodeType());
		if (targetType == NONE_NODE || !RuntimeNodeClassCompatible(*node, targetType))
			return { VansTimelineApplyStatus::Failed, {}, "Material Switch crosses renderer node classes and requires a renderer rebuild" };
		auto [restore, state] = m_State.Acquire(context.writer, [&]
		{ return MaterialSwitchState{ context.writer, node, node->m_Material, material,
			node->GetNodeType(), targetType, node->m_RayTracingEnabled }; });
        const bool targetRayTracing = state->previousRayTracing && !material->HasPass(VansPass::FORWARD_TRANSPARENT);
		if (!ApplyMaterialNodeMutation(
			m_Scene, node, material, targetType, targetRayTracing))
		{
			m_State.Release(restore);
			return { VansTimelineApplyStatus::Failed, {},
				"Render-thread material switch failed" };
		}
		return { VansTimelineApplyStatus::Applied, { restore, {}, {}, MaterialResource(node) } };
	}
	void DeactivateWriter(VansTimelineWriterHandle writer) override
	{
		MaterialSwitchState* state = m_State.ResolveWriter(writer);
		if (!state || !state->node) return;
		// A hidden writer may leave while another Timeline writer owns this slot.
		// Only remove the material selection if this writer is still visible.
		if (state->node->m_Material != state->applied ||
			state->node->GetNodeType() != state->appliedType) return;
		ApplyMaterialNodeMutation(
			m_Scene,
			state->node,
			state->previous,
			state->previousType,
			state->previousRayTracing);
	}
	bool Restore(VansTimelineRestoreToken token) override
	{
		MaterialSwitchState* state = m_State.Resolve(token.handle);
		if (!state) return false;
		DeactivateWriter(state->writer); return m_State.Release(token.handle);
	}
	void ReleaseWriter(VansTimelineWriterHandle writer) override { m_State.ReleaseWriter(writer); }
	void ReleaseAll() override { m_State.Clear(); }
private:
	VansScene& m_Scene;
	VansRuntimeWorld& m_World;
	VansTimelineModuleApplierState<MaterialSwitchState> m_State;
};
}

bool VansRegisterRenderPropertyTimelineExtensions(
	VansTimelineTrackExtensionRegistry& registry,
	std::string& error)
{
	using F = VansTimelineValueType;
	if (!registry.Register(VansMakeTimelineSampleExtension(
		TimelineNames::Light, "Light", "Render", VansTimelineEvaluationPhase::PostScript,
		VansTimelineBindingRequirement::Required, VansTimelineContinuousTrackFlags(),
		{ {}, {
			VansMakeTimelineChannelSchema("color", F::ColorLinear),
			VansMakeTimelineChannelSchema("temperature", F::Float),
			VansMakeTimelineChannelSchema("intensity", F::Float),
			VansMakeTimelineChannelSchema("sceneDirectScale", F::Float),
			VansMakeTimelineChannelSchema("luminousFluxLumens", F::Float),
			VansMakeTimelineChannelSchema("range", F::Float),
			VansMakeTimelineChannelSchema("radius", F::Float),
			VansMakeTimelineChannelSchema("innerCone", F::Float),
			VansMakeTimelineChannelSchema("outerCone", F::Float),
			VansMakeTimelineChannelSchema("width", F::Float),
			VansMakeTimelineChannelSchema("height", F::Float),
			VansMakeTimelineChannelSchema("castShadows", F::Bool) }, false, false }), error)) return false;
	if (!registry.Register(VansMakeTimelineSampleExtension(
		TimelineNames::MaterialParameter, "Material Parameter", "Render", VansTimelineEvaluationPhase::PostScript,
		VansTimelineBindingRequirement::Required, VansTimelineContinuousTrackFlags(),
        { { VansMakeTimelineSourceField("parameterName", F::String, std::string(), true) },
            { VansTimelineChannelSchema{"value", F::Float, true, {}, {}, true} }, false, false }), error)) return false;
	auto materialSwitch = VansMakeTimelineSampleExtension(
		TimelineNames::MaterialSwitch, "Material Switch", "Render", VansTimelineEvaluationPhase::PostScript,
		VansTimelineBindingRequirement::Required, VansTimelineContinuousTrackFlags(false),
		{ { VansMakeTimelineSourceField("materialSlotId", F::String, std::string(), true) }, {}, false, false });
	materialSwitch.sectionAssetKind = "Material";
	return registry.Register(std::move(materialSwitch), error);
}

bool VansRegisterRenderTimelinePropertyAccessors(
	VansTimelinePropertyAccessRegistry& registry,
	std::string& error)
{
	auto add = [&](std::string name, VansTimelinePropertyReadFn read, VansTimelinePropertyWriteFn write)
	{
		VansTimelinePropertyAccessDescriptor descriptor;
		descriptor.id = VansMakeStableId<VansTimelinePropertyAccessTag>(name);
		descriptor.stableName = std::move(name); descriptor.componentTypeId = VansRuntimeComponentType_Camera;
		descriptor.valueType = VansTimelineValueType::Float; descriptor.read = read; descriptor.write = write;
		return registry.Register(std::move(descriptor), error);
	};
	return add("Camera.FieldOfView", ReadCameraFieldOfView, WriteCameraFieldOfView) &&
		add("Camera.NearClip", ReadCameraNearClip, WriteCameraNearClip) &&
		add("Camera.FarClip", ReadCameraFarClip, WriteCameraFarClip);
}

bool VansRegisterRenderPropertyTimelineIntegration(
	VansScene& scene,
	VansRuntimeWorld& world,
	VansTimelineApplierRegistry& registry,
	std::string& error)
{
	if (!registry.Register(std::make_shared<LightTimelineApplier>(world), error)) return false;
	if (!registry.Register(std::make_shared<MaterialParameterTimelineApplier>(scene), error)) return false;
	return registry.Register(std::make_shared<MaterialSwitchTimelineApplier>(scene, world), error);
}
}
