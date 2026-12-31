#include "VansSceneEntityFactory.h"
#include "VansSceneParentReference.h"

#include "../AssetCore/VansAssetGuid.h"

#include <unordered_set>
#include <utility>

namespace Vans
{
namespace
{
using SerializedField = std::pair<std::string, VansSerializedValue>;

std::string NewGuidString()
{
    return VansAssetGuid::New().ToString();
}

VansSerializedValue Object(std::initializer_list<SerializedField> fields)
{
    return VansSerializedValue::Object(std::vector<SerializedField>(fields));
}

VansSerializedValue String(const std::string& value)
{
    return VansSerializedValue::String(value);
}

VansSerializedValue Int(std::int64_t value)
{
    return VansSerializedValue::Int(value);
}

VansSerializedValue Bool(bool value)
{
    return VansSerializedValue::Bool(value);
}

VansSerializedValue Float(float value)
{
    return VansSerializedValue::Float(value);
}

VansSerializedValue FloatArray(
	float x,
	float y)
{
	return VansSerializedValue::Array({
		VansSerializedValue::Float(x),
		VansSerializedValue::Float(y)
	});
}

VansSerializedValue FloatArray(
    float x,
    float y,
    float z)
{
    return VansSerializedValue::Array({
        VansSerializedValue::Float(x),
        VansSerializedValue::Float(y),
        VansSerializedValue::Float(z)
    });
}

VansSerializedValue FloatArray(
    float x,
    float y,
    float z,
    float w)
{
    return VansSerializedValue::Array({
        VansSerializedValue::Float(x),
        VansSerializedValue::Float(y),
        VansSerializedValue::Float(z),
        VansSerializedValue::Float(w)
    });
}

VansSerializedValue GuidReference(const std::string& guid)
{
    return Object({ { "guid", String(guid) } });
}

std::string MakeSubmeshSlotName(
    const std::string& nodeName,
    const std::string& materialName,
    std::uint32_t index,
    std::unordered_set<std::string>& usedSlots)
{
    std::string base = (!nodeName.empty() || !materialName.empty())
        ? nodeName + "/" + materialName
        : "Submesh_" + std::to_string(index);
    if (base == "/")
        base = "Submesh_" + std::to_string(index);

    std::string candidate = base;
    std::uint32_t suffix = 1;
    while (!usedSlots.insert(candidate).second)
        candidate = base + "_" + std::to_string(suffix++);
    return candidate;
}

VansSerializedValue BuildMaterialOverrides(const std::string& materialGuid)
{
    if (materialGuid.empty())
        return VansSerializedValue::Object({});
    return Object({ { "default", GuidReference(materialGuid) } });
}

VansSerializedValue BuildTransformComponent(
    const std::array<float, 3>& position,
    const std::array<float, 4>& rotation,
    const std::array<float, 3>& scale,
    const std::string& componentGuid = {})
{
    return Object({
        { "id", String(componentGuid.empty() ? NewGuidString() : componentGuid) },
        { "type", String("Transform") },
        { "version", Int(1) },
        { "enabled", Bool(true) },
        { "data", Object({
            { "position", FloatArray(position[0], position[1], position[2]) },
            { "rotation", FloatArray(rotation[0], rotation[1], rotation[2], rotation[3]) },
            { "scale", FloatArray(scale[0], scale[1], scale[2]) }
        }) }
    });
}

VansSerializedValue BuildModelRendererComponent(
    VansSerializedValue data,
    const std::string& componentGuid = {})
{
    return Object({
        { "id", String(componentGuid.empty() ? NewGuidString() : componentGuid) },
        { "type", String("ModelRenderer") },
        { "version", Int(1) },
        { "enabled", Bool(true) },
        { "data", std::move(data) }
    });
}

VansSerializedValue BuildLocalVolumetricFogComponent(
    const VansSceneLocalVolumetricFogComponentConfig& settings,
    const std::string& componentGuid)
{
    return Object({
        { "id", String(componentGuid.empty() ? NewGuidString() : componentGuid) },
        { "type", String("LocalVolumetricFog") },
        { "version", Int(1) },
        { "enabled", Bool(settings.enabled) },
		{ "data", VansSceneEntityFactory::BuildLocalVolumetricFogComponentData(settings) }
    });
}

void AppendSceneEntity(
    SceneModelEntityFactoryResult& result,
    VansSerializedValue entity)
{
    result.entities.push_back(std::move(entity));
}
}

VansSerializedValue VansSceneEntityFactory::BuildLocalVolumetricFogComponentData(
	const VansSceneLocalVolumetricFogComponentConfig& inputSettings)
{
	VansSceneLocalVolumetricFogComponentConfig settings = inputSettings;
	NormalizeLocalVolumetricFogConfig(settings);
	auto buildMapping = [](const VansLocalFogTextureMapping2DConfig& mapping)
	{
		return Object({
			{ "projection", String(ToString(mapping.projection)) },
			{ "tiling", FloatArray(mapping.tiling[0], mapping.tiling[1]) },
			{ "offset", FloatArray(mapping.offset[0], mapping.offset[1]) },
			{ "addressMode", String(ToString(mapping.addressMode)) }
		});
	};
	auto buildScalarLayer = [&](const VansLocalFogScalarDensityLayerConfig& layer)
	{
		return Object({
			{ "enabled", Bool(layer.enabled) },
			{ "source", Object({
				{ "asset", GuidReference(layer.source.assetGuid) },
				{ "channels", String(ToString(layer.source.channel)) }
			}) },
			{ "mapping", buildMapping(layer.mapping) },
			{ "inputRange", FloatArray(layer.inputMinimum, layer.inputMaximum) },
			{ "influence", Float(layer.influence) },
			{ "lodBias", Float(layer.lodBias) },
			{ "invert", Bool(layer.invert) }
		});
	};
	std::string flowChannels = ToString(settings.flow.source.xChannel);
	flowChannels += ToString(settings.flow.source.zChannel);
	return Object({
		{ "visibilityDistanceMeters", Float(settings.visibilityDistanceMeters) },
		{ "singleScatteringAlbedo", FloatArray(
			settings.singleScatteringAlbedo[0],
			settings.singleScatteringAlbedo[1],
			settings.singleScatteringAlbedo[2]) },
		{ "anisotropy", Float(settings.anisotropy) },
		{ "emissivePerMeter", FloatArray(
			settings.emissivePerMeter[0],
			settings.emissivePerMeter[1],
			settings.emissivePerMeter[2]) },
		{ "edgeFadeDistanceMeters", Float(settings.edgeFadeDistanceMeters) },
		{ "castSmokeShadow", Bool(settings.castSmokeShadow) },
		{ "noiseScaleMeters", Float(settings.noiseScaleMeters) },
		{ "noiseStrength", Float(settings.noiseStrength) },
		{ "noiseVelocity", FloatArray(settings.noiseVelocity[0], settings.noiseVelocity[1], settings.noiseVelocity[2]) },
		{ "rollSpeed", Float(settings.rollSpeed) },
		{ "distanceFadeStartMeters", Float(settings.distanceFadeStartMeters) },
		{ "distanceFadeEndMeters", Float(settings.distanceFadeEndMeters) },
		{ "directLightingScale", Float(settings.directLightingScale) },
		{ "skyLightingScale", Float(settings.skyLightingScale) },
		{ "receiveCloudShadows", Bool(settings.receiveCloudShadows) },
		{ "shapeMask", buildScalarLayer(settings.shapeMask) },
		{ "detailNoise", buildScalarLayer(settings.detailNoise) },
		{ "flow", Object({
			{ "enabled", Bool(settings.flow.enabled) },
			{ "source", Object({
				{ "asset", GuidReference(settings.flow.source.assetGuid) },
				{ "channels", String(flowChannels) }
			}) },
			{ "mapping", buildMapping(settings.flow.mapping) },
			{ "fallbackDirectionLocalXZ", FloatArray(
				settings.flow.fallbackDirectionLocalXZ[0],
				settings.flow.fallbackDirectionLocalXZ[1]) },
			{ "speedMetersPerSecond", Float(settings.flow.speedMetersPerSecond) },
			{ "loopDistanceMeters", Float(settings.flow.loopDistanceMeters) },
			{ "phaseOffset01", Float(settings.flow.phaseOffset01) },
			{ "lodBias", Float(settings.flow.lodBias) }
		}) }
	});
}

VansSerializedValue VansSceneEntityFactory::BuildEmptyEntity(
    const SceneEmptyEntityFactoryRequest& request,
    const std::string& entityId)
{
    return Object({
        { "id", String(entityId.empty() ? NewGuidString() : entityId) },
        { "name", String(request.entityName.empty() ? "Empty Object" : request.entityName) },
        { "parent", !request.parent
            ? VansSerializedValue::Null()
			: WriteSceneParentReference(*request.parent) },
        { "components", VansSerializedValue::Array({
            BuildTransformComponent(
                request.position,
                request.rotation,
                request.scale,
                request.transformComponentGuid)
        }) }
    });
}

VansSerializedValue VansSceneEntityFactory::BuildLocalVolumetricFogEntity(
    const SceneLocalVolumetricFogEntityFactoryRequest& request,
    const std::string& entityId)
{
    return Object({
        { "id", String(entityId.empty() ? NewGuidString() : entityId) },
        { "name", String(request.entityName.empty()
            ? "Local Volumetric Fog" : request.entityName) },
        { "parent", VansSerializedValue::Null() },
        { "components", VansSerializedValue::Array({
            BuildTransformComponent(
                request.position,
                request.rotation,
                request.scale,
                request.transformComponentGuid),
            BuildLocalVolumetricFogComponent(
                request.settings,
                request.fogComponentGuid)
        }) }
    });
}

SceneModelEntityFactoryResult VansSceneEntityFactory::BuildSingleModelEntity(
    const SceneModelEntityFactoryRequest& request,
    const std::string& entityId)
{
    SceneModelEntityFactoryResult result;
    result.rootEntityId = entityId.empty() ? NewGuidString() : entityId;

    VansSerializedValue modelData = Object({
        { "model", GuidReference(request.modelGuid) },
        { "castShadows", Bool(true) },
        { "receiveShadows", Bool(true) },
        { "rayTracingMode", String("auto") },
        { "visibilityMask", Int(0xffffffffll) },
        { "shadowCasterMask", Int(0xffffffffll) },
        { "materialOverrides", BuildMaterialOverrides(request.defaultMaterialGuid) },
        { "orphanOverrides", VansSerializedValue::Object({}) }
    });

    VansSerializedValue entity = Object({
        { "id", String(result.rootEntityId) },
        { "name", String(request.entityName) },
        { "parent", VansSerializedValue::Null() },
        { "components", VansSerializedValue::Array({
        BuildTransformComponent(
            request.position,
            request.rotation,
            request.scale,
            request.transformComponentGuid),
        BuildModelRendererComponent(std::move(modelData), request.modelRendererComponentGuid)
        }) }
    });

    AppendSceneEntity(result, std::move(entity));
    return result;
}

SceneModelEntityFactoryResult VansSceneEntityFactory::BuildMultiMeshEntityHierarchy(
    const SceneModelEntityFactoryRequest& request,
    const std::string& rootEntityId)
{
    SceneModelEntityFactoryResult result;
    result.rootEntityId = rootEntityId.empty() ? NewGuidString() : rootEntityId;

    VansSerializedValue rootComp = Object({
        { "id", String(NewGuidString()) },
        { "type", String("MultiMeshRoot") },
        { "version", Int(1) },
        { "enabled", Bool(true) },
        { "data", Object({
            { "model", GuidReference(request.modelGuid) },
            { "submeshCount", Int(static_cast<std::int64_t>(request.submeshes.size())) },
            { "generation", String("object-hierarchy") }
        }) }
    });

    VansSerializedValue parentEntity = Object({
        { "id", String(result.rootEntityId) },
        { "name", String(request.entityName) },
        { "parent", VansSerializedValue::Null() },
        { "components", VansSerializedValue::Array({
        BuildTransformComponent(
            request.position,
            request.rotation,
            request.scale,
            request.transformComponentGuid),
        std::move(rootComp)
        }) }
    });
    AppendSceneEntity(result, std::move(parentEntity));

    std::unordered_set<std::string> usedSlots;
    for (std::uint32_t index = 0; index < request.submeshes.size(); ++index)
    {
        const SceneSubmeshEntityDescriptor& submesh = request.submeshes[index];
        if (submesh.vertexCount == 0 || submesh.indexCount == 0)
            continue;

        const std::string slotName = MakeSubmeshSlotName(
            submesh.sourceNodeName,
            submesh.materialName,
            index,
            usedSlots);

        VansSerializedValue modelData = Object({
            { "model", GuidReference(request.modelGuid) },
            { "submesh", Object({
                { "index", Int(index) },
                { "sourceNode", String(submesh.sourceNodeName) },
                { "sourceMaterial", String(submesh.materialName) },
                { "slotName", String(slotName) }
            }) },
            { "castShadows", Bool(true) },
            { "receiveShadows", Bool(true) },
            { "rayTracingMode", String("auto") },
            { "visibilityMask", Int(0xffffffffll) },
            { "shadowCasterMask", Int(0xffffffffll) },
            { "materialOverrides", BuildMaterialOverrides(submesh.materialGuid) },
            { "orphanOverrides", VansSerializedValue::Object({}) }
        });

        const std::string childName = request.entityName + "_" +
            (!submesh.sourceNodeName.empty()
                ? submesh.sourceNodeName
                : ("Submesh_" + std::to_string(index)));

        VansSerializedValue childEntity = Object({
            { "id", String(NewGuidString()) },
            { "name", String(childName) },
			{ "parent", WriteEntityParentReference(result.rootEntityId) },
            { "components", VansSerializedValue::Array({
            BuildTransformComponent({ 0.0f, 0.0f, 0.0f },
                { 0.0f, 0.0f, 0.0f, 1.0f },
                { 1.0f, 1.0f, 1.0f }),
            BuildModelRendererComponent(std::move(modelData))
            }) }
        });
        AppendSceneEntity(result, std::move(childEntity));
    }

    return result;
}
}
