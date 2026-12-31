#include "VansEditorRuntimePreviewProjector.h"
#include "VansSceneEditService.h"

#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../MaterialCore/VansClothMaterialParameters.h"
#include "../MaterialCore/VansTreeLeafMaterialParameters.h"
#include "../SceneCore/VansSceneAuthoringEntityProjection.h"
#include "../SceneCore/VansSceneRuntimeProjection.h"
#include "../SceneCore/VansSceneDocument.h"
#include "../SceneCore/VansSceneParentReference.h"
#include "../EngineAPILayer/Public/ISceneInteractionEditorAPI.h"
#include "../EngineAPILayer/Public/IRenderEditorAPI.h"
#include "../EngineAPILayer/Public/IRuntimeSceneEditorAPI.h"

#define GLM_ENABLE_EXPERIMENTAL
#include <../../GLM/glm.hpp>
#include <../../GLM/gtc/quaternion.hpp>
#include <../../GLM/gtx/quaternion.hpp>

#include <cstdint>
#include <algorithm>
#include <limits>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace Vans
{
namespace
{
bool AppendRuntimeLightPreview(
	const std::string& entityGuid,
	const VansSceneAuthoringLightProjection& projection,
    EditorAPI::RuntimePreviewLightType lightType,
    std::vector<EditorAPI::RuntimeLightEdit>& edits)
{
    EditorAPI::RuntimeLightEdit edit;
    edit.type = lightType;
    edit.entityGuid = entityGuid;
    if (edit.entityGuid.empty())
        return false;
	const auto applyCookie = [&](const VansSceneLightCookieConfig& cookie)
    {
		edit.writeCookie = projection.hasCookie;
		edit.cookie.enabled = cookie.enabled;
		edit.cookie.textureGuid = cookie.textureGuid;
		edit.cookie.strength = cookie.strength;
		edit.cookie.sizeX = cookie.sizeX;
		edit.cookie.sizeY = cookie.sizeY;
		edit.cookie.scaleX = cookie.scaleX;
		edit.cookie.scaleY = cookie.scaleY;
		edit.cookie.offsetX = cookie.offsetX;
		edit.cookie.offsetY = cookie.offsetY;
		edit.cookie.rotationDegrees = cookie.rotationDegrees;
		edit.cookie.repeat = cookie.repeat;
		edit.cookie.useAlpha = cookie.useAlpha;
	};
	const auto applyCommon = [&](const auto& config)
	{
		applyCookie(config.cookie);
		if (config.color) { edit.color = {(*config.color)[0], (*config.color)[1], (*config.color)[2]}; edit.writeColor = true; }
		using T = std::decay_t<decltype(config)>;
		if constexpr (std::is_same_v<T, VansSceneRectLightComponentConfig>)
		{
			if (config.luminousFluxLumens) { edit.luminousFluxLumens = *config.luminousFluxLumens; edit.writeLuminousFluxLumens = true; }
		}
		else if (config.intensity) { edit.intensity = *config.intensity; edit.writeIntensity = true; }
	};
	std::visit([&](const auto& config)
	{
		applyCommon(config);
		using T = std::decay_t<decltype(config)>;
		if constexpr (std::is_same_v<T, VansSceneDirectionalLightComponentConfig>)
		{
			edit.sceneDirectScale = config.sceneDirectScale;
			edit.writeSceneDirectScale = true;
		}
		if constexpr (std::is_same_v<T, VansScenePointLightComponentConfig> ||
			std::is_same_v<T, VansSceneSpotLightComponentConfig>)
			if (config.radius) { edit.radius = *config.radius; edit.writeRadius = true; }
		if constexpr (std::is_same_v<T, VansSceneSpotLightComponentConfig>)
		{
			if (config.innerCutoffDegrees) { edit.innerCutoffRadians = glm::radians(*config.innerCutoffDegrees); edit.writeInnerCutoff = true; }
			if (config.outerCutoffDegrees) { edit.outerCutoffRadians = glm::radians(*config.outerCutoffDegrees); edit.writeOuterCutoff = true; }
		}
		if constexpr (std::is_same_v<T, VansSceneRectLightComponentConfig>)
		{
			if (config.width) { edit.rectWidth = *config.width; edit.writeRectWidth = true; }
			if (config.height) { edit.rectHeight = *config.height; edit.writeRectHeight = true; }
			if (config.range) { edit.rectRange = *config.range; edit.writeRectRange = true; }
			if (config.twoSided) { edit.rectTwoSided = *config.twoSided ? 1.0f : 0.0f; edit.writeRectTwoSided = true; }
			if (config.shadow.castShadows) { edit.rectShadowIndex = *config.shadow.castShadows ? 0.0f : -1.0f; edit.writeRectShadow = true; }
		}
	}, projection.config);

    if (edit.writeCookie || edit.writeColor || edit.writeIntensity || edit.writeSceneDirectScale || edit.writeLuminousFluxLumens || edit.writeRadius ||
        edit.writeInnerCutoff || edit.writeOuterCutoff ||
        edit.writeRectWidth || edit.writeRectHeight || edit.writeRectRange ||
        edit.writeRectTwoSided || edit.writeRectShadow)
    {
        edits.push_back(edit);
        return true;
    }
    return false;
}

EditorAPI::RuntimeEntityPreviewChange TranslateRuntimeEntityPreview(
	const VansSceneAuthoringEntityProjection& projection)
{
	EditorAPI::RuntimeEntityPreviewChange change;
	change.nameEdits.push_back({ projection.entityGuid, projection.name });
	change.activeEdits.push_back({ projection.entityGuid, projection.active });
    EditorAPI::RuntimeClothComponentEdit cloth{projection.entityGuid,{},std::nullopt,true};
	for (const VansSceneAuthoringComponentProjection& component : projection.components)
	{
		if (component.guid.empty()) continue;
        if(component.type!="Cloth") change.componentEnabled.push_back({
            projection.entityGuid,component.guid,component.type,component.enabled});
		if (component.localVolumetricFogComponent)
			change.localVolumetricFogEdits.push_back({
				projection.entityGuid, component.guid, *component.localVolumetricFogComponent });
		if (component.sparseVolumeComponent)
			change.sparseVolumeEdits.push_back({
				projection.entityGuid, component.guid, *component.sparseVolumeComponent });
		if(component.navigationData) change.navigationEdits.push_back({
			projection.entityGuid,component.guid,component.type,*component.navigationData});
        if(component.clothData) cloth={projection.entityGuid,component.guid,*component.clothData,component.enabled};
	}
    change.clothComponentEdits.push_back(std::move(cloth));
	if (projection.transform)
	{
		change.hasTransform = true;
		change.transform.entityGuid = projection.entityGuid;
		change.transform.space = EditorAPI::RuntimeTransformSpace::Local;
		const auto toVec3 = [](const std::array<float, 3>& value)
		{ return EditorAPI::Vec3{ value[0], value[1], value[2] }; };
		if (projection.transform->position)
		{
			change.transform.position = toVec3(*projection.transform->position);
			change.transform.writePosition = true;
		}
        if (projection.transform->rotation)
		{
            const auto& q=*projection.transform->rotation;
            change.transform.rotation={q[0],q[1],q[2],q[3]};
			change.transform.writeRotation = true;
		}
		if (projection.transform->scale)
		{
			change.transform.scale = toVec3(*projection.transform->scale);
			change.transform.writeScale = true;
		}
	}
	for (const VansSceneAuthoringLightProjection& light : projection.lights)
	{
		EditorAPI::RuntimePreviewLightType type;
		if (light.componentType == "DirectionalLight")
			type = EditorAPI::RuntimePreviewLightType::Directional;
		else if (light.componentType == "PointLight")
			type = EditorAPI::RuntimePreviewLightType::Point;
		else if (light.componentType == "SpotLight")
			type = EditorAPI::RuntimePreviewLightType::Spot;
		else if (light.componentType == "RectLight")
			type = EditorAPI::RuntimePreviewLightType::Rect;
		else
			continue;
		AppendRuntimeLightPreview(projection.entityGuid, light, type, change.lights);
	}
	return change;
}
}

EditorAPI::RuntimeEntityPreviewChange BuildRuntimeEntityPreviewChange(
    const VansSerializedValue& entity)
{
	VansSceneAuthoringEntityProjection projection;
	return VansSceneRuntimeProjection::ProjectAuthoringEntity(entity, projection)
		? TranslateRuntimeEntityPreview(projection)
		: EditorAPI::RuntimeEntityPreviewChange{};
}

EditorAPI::RuntimeEntityPreviewChange BuildRuntimeEntityHierarchyPreviewChange(const VansSerializedValue& entity)
{
    const auto preview = BuildRuntimeEntityPreviewChange(entity);
    EditorAPI::RuntimeEntityPreviewChange change;
    change.hasTransform = preview.hasTransform;
    change.transform = preview.transform;
    EditorAPI::RuntimeEntityParentEdit parent;
    parent.entityGuid = ReadSerializedStringField(entity, "id");
    parent.transformPolicy = EditorAPI::RuntimeReparentTransformPolicy::KeepWorld;
    const auto* value = FindObjectField(entity, "parent");
    if (value && !value->IsNull())
    {
        VansSceneParentReference reference;
        std::string error;
        if (!TryReadSceneParentReference(*value, reference, error)) return {};
        parent.parent.kind = reference.kind == VansSceneParentKind::Entity ? EditorAPI::RuntimeParentKind::Entity :
            reference.kind == VansSceneParentKind::Bone ? EditorAPI::RuntimeParentKind::Bone : EditorAPI::RuntimeParentKind::Socket;
        parent.parent.entityGuid = reference.entityGuid.ToString();
        if (reference.IsAnchor())
        {
            parent.parent.animationComponentGuid = reference.animationComponentGuid.ToString();
            parent.parent.anchorGuid = reference.anchorGuid.ToString();
            parent.parent.poseCheckpoint = reference.poseCheckpoint;
        }
    }
    change.parentEdits.push_back(std::move(parent));
    return change;
}

bool RequiresRuntimeEntityRebuild(const VansSerializedValue& before, const VansSerializedValue& after)
{
    // Incremental writes do not reset omitted fields to construction defaults.
    const auto removedField = [](const auto& self, const VansSerializedValue& oldValue,
        const VansSerializedValue& newValue) -> bool
    {
        if (oldValue.kind == VansSerializedValue::Kind::Object)
            for (const auto& [key, value] : oldValue.objectFields)
            {
                const auto* next = FindObjectField(newValue, key);
                if (!next || self(self, value, *next)) return true;
            }
        if (oldValue.kind == VansSerializedValue::Kind::Array)
        {
            if (newValue.kind != VansSerializedValue::Kind::Array || oldValue.arrayItems.size() > newValue.arrayItems.size()) return true;
            for (std::size_t i = 0; i < oldValue.arrayItems.size(); ++i)
                if (self(self, oldValue.arrayItems[i], newValue.arrayItems[i])) return true;
        }
        return false;
    };
    // Cloth owns complete component upsert/removal, including fields and pins
    // removed by Undo. Other components retain their established rebuild rules.
    const auto withoutCloth=[](VansSerializedValue entity)
    {
        if(auto* components=FindObjectField(entity,"components"))
            components->arrayItems.erase(std::remove_if(components->arrayItems.begin(),components->arrayItems.end(),
                [](const auto& component){return ReadSerializedStringField(component,"type")=="Cloth";}),components->arrayItems.end());
        return entity;
    };
    const auto oldEntity=withoutCloth(before),newEntity=withoutCloth(after);
    if (removedField(removedField,oldEntity,newEntity)) return true;
    VansSceneAuthoringEntityProjection oldProjection, newProjection;
    if (!VansSceneRuntimeProjection::ProjectAuthoringEntity(oldEntity, oldProjection) ||
        !VansSceneRuntimeProjection::ProjectAuthoringEntity(newEntity, newProjection) ||
        oldProjection.entityGuid != newProjection.entityGuid ||
        oldProjection.components.size() != newProjection.components.size()) return true;
    for (std::size_t i = 0; i < oldProjection.components.size(); ++i)
        if (!SerializedValuesEqual(oldProjection.components[i].unprojectedData, newProjection.components[i].unprojectedData))
            return true;
    auto oldFields = before, newFields = after;
    for (const char* field : {"name", "active", "components"})
    {
        EraseSerializedObjectField(oldFields, field);
        EraseSerializedObjectField(newFields, field);
    }
    return !SerializedValuesEqual(oldFields, newFields);
}

SceneEditResult CommitRuntimeEntityPreview(EditorAPI::ISceneInteractionEditorAPI& api,
    VansSceneEditService& edits,VansSceneDocument& document,const VansSerializedValue& entity)
{
    const auto guid=ReadSerializedStringField(entity,"id");
    auto candidate=document.SerializedRootSnapshot();
    auto* entities=FindObjectField(candidate,"entities");
    if(!entities)return {false,"Scene document has no entities"};
    const auto found=std::find_if(entities->arrayItems.begin(),entities->arrayItems.end(),
        [&](const auto& value){return ReadSerializedStringField(value,"id")==guid;});
    if(found==entities->arrayItems.end() || RequiresRuntimeEntityRebuild(*found,entity))
        return {false,"Entity edit requires structural reconstruction"};
    const auto transformData=[](const VansSerializedValue& value)->const VansSerializedValue*
    {
        const auto* components=FindObjectField(value,"components");
        if(components)for(const auto& component:components->arrayItems)
            if(ReadSerializedStringField(component,"type")=="Transform")return FindObjectField(component,"data");
        return nullptr;
    };
    const auto* oldTransform=transformData(*found);const auto* newTransform=transformData(entity);
    const bool writesTransform=bool(oldTransform)!=bool(newTransform) ||
        (oldTransform && !SerializedValuesEqual(*oldTransform,*newTransform));
    *found=entity;
    const auto apply=[api=&api,guid,writesTransform](const VansSceneDocument& document)
    {
        auto change=BuildRuntimeEntityPreviewChangeFromSceneRoot(document.SerializedRootSnapshot(),guid);
        // A component-only command must not rewrite an unchanged Transform
        // through quaternion/Euler conversion or disturb its running pose.
        if(!writesTransform)change.hasTransform=false;
        return api->ApplyRuntimeEntityPreviewChange(change);
    };
    return edits.ReplaceRoot(std::move(candidate),{apply,apply,apply});
}

bool RestoreRuntimeChildHierarchy(EditorAPI::ISceneInteractionEditorAPI& api,
    const SceneDocumentSnapshot& snapshot, const std::string& parentGuid)
{
    const auto* entities = FindObjectField(snapshot.Root(), "entities");
    if (!entities || entities->kind != VansSerializedValue::Kind::Array) return false;
    for (const auto& entity : entities->arrayItems)
    {
        const auto* parent = FindObjectField(entity, "parent");
        if (!parent || ReadSceneParentEntityGuid(*parent) != parentGuid) continue;
        const auto change = BuildRuntimeEntityHierarchyPreviewChange(entity);
        if (change.Empty() || !api.ApplyRuntimeEntityPreviewChange(change)) return false;
    }
    return true;
}

VansSceneEditPreparer PrepareRuntimeEntityRebuild(EditorAPI::IRenderEditorAPI& render,
    EditorAPI::IRuntimeSceneEditorAPI& runtime, EditorAPI::ISceneInteractionEditorAPI& interaction,
    const VansSceneDocument& document, std::string entityGuid, std::function<void()> recoverScene)
{
    return [&render, &runtime, &interaction, &document, entityGuid = std::move(entityGuid),
        recoverScene = std::move(recoverScene)](const SceneDocumentSnapshot& candidate, VansAuthoringPublication publication)
    {
        const auto before = document.CreateSnapshot();
        const auto findEntity = [&entityGuid](const SceneDocumentSnapshot& snapshot) -> const VansSerializedValue*
        {
            const auto* entities = FindObjectField(snapshot.Root(), "entities");
            if (entities && entities->kind == VansSerializedValue::Kind::Array)
                for (const auto& entity : entities->arrayItems)
                    if (ReadSerializedStringField(entity, "id") == entityGuid)
                        return &entity;
            return nullptr;
        };
        const auto* target = findEntity(candidate);
        const auto* previous = findEntity(before);
        if (!target || !previous)
            return VansSceneAuthoringResult{false, "The entity is no longer available for rebuilding"};
        publication.applyRuntimeStructure = [&runtime, &interaction, before, candidate,
            entityGuid, target = *target, previous = *previous, recoverScene](std::string& error)
        {
            if (!runtime.DestroyRuntimeEntity({entityGuid}).destroyed)
            {
                error = "The current runtime entity could not be synchronized for rebuilding";
                return false;
            }
            try
            {
                const auto result = runtime.CreateRuntimeSceneEntities({{target}});
                if (result.created && RestoreRuntimeChildHierarchy(interaction, candidate, entityGuid))
                    return true;
                error = result.created ? "The rebuilt entity could not restore its child hierarchy" : result.message;
                if (error.empty())
                    error = "The runtime rejected the entity edit";
            }
            catch (const std::exception& exception)
            {
                error = exception.what();
            }
            // 作者文档尚未发布。创建失败的 batch 已回滚；成功创建后继承关系失败则先移除候选。
            bool recovered = false;
            try
            {
                runtime.DestroyRuntimeEntity({entityGuid});
                recovered = runtime.CreateRuntimeSceneEntities({{previous}}).created &&
                    RestoreRuntimeChildHierarchy(interaction, before, entityGuid);
            }
            catch (const std::exception& exception)
            {
                error += "\n" + std::string(exception.what());
            }
            if (!recovered)
            {
                error += "\nThe previous runtime entity could not be restored; reloading the authored Scene";
                if (recoverScene)
                    recoverScene();
            }
            return false;
        };
        return render.PrepareSceneRenderResourceEdit(candidate, std::move(publication));
    };
}

EditorAPI::RuntimeEntityPreviewChange BuildRuntimeEntityPreviewChangeFromSceneRoot(
    const VansSerializedValue& sceneRoot,
    const std::string& entityGuid)
{
	VansSceneAuthoringEntityProjection projection;
	return VansSceneRuntimeProjection::ProjectAuthoringEntityFromSceneRoot(
		sceneRoot, entityGuid, projection)
		? TranslateRuntimeEntityPreview(projection)
		: EditorAPI::RuntimeEntityPreviewChange{};
}

VansPrepareAssetDocumentEdit PrepareMaterialAssetPreview(EditorAPI::IRenderEditorAPI& api)
{
    return [&api](const std::filesystem::path& path, const VansSerializedValue& before,
        const VansSerializedValue& after, VansAuthoringPublication publication)
    {
        return api.PrepareMaterialAssetEdit(path, before, after, std::move(publication));
    };
}
}
