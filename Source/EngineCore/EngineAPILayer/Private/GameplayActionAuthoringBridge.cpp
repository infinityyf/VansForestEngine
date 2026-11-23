#include "GameplayActionAuthoringBridge.h"

#include "../../AuthoringCore/IVansAuthoringSaveHost.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../AuthoringCore/GameplayAction/VansGameplayAssetEditorModel.h"
#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../../GameplayActionExecution/VansActionExecutionGraph.h"
#include "../../GameplayActionCore/VansGAFExtensionRegistry.h"
#include "../../GameplayActionSchema/VansGameplayAssetCompiler.h"
#include "../../GameplayCues/VansGameplayCues.h"
#include "../../ProjectSystem/VansProjectManager.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>
#include <optional>

namespace Vans::EditorAPI
{
namespace
{
AssetType ToEditorAssetType(VansAssetType type)
{
	switch (type)
	{
	case VansAssetType::ActionDefinition: return AssetType::ActionDefinition;
	case VansAssetType::ActionSet: return AssetType::ActionSet;
	case VansAssetType::GameplayEffect: return AssetType::GameplayEffect;
	case VansAssetType::GameplayCue: return AssetType::GameplayCue;
	case VansAssetType::AttributeSet: return AssetType::AttributeSet;
	case VansAssetType::TargetingPolicy: return AssetType::TargetingPolicy;
	case VansAssetType::GameplayTagTree: return AssetType::GameplayTagTree;
	case VansAssetType::PayloadSchema: return AssetType::PayloadSchema;
	case VansAssetType::ActionGraph: return AssetType::ActionGraph;
	case VansAssetType::CameraRigProfile: return AssetType::CameraRigProfile;
	case VansAssetType::CameraShakeProfile: return AssetType::CameraShakeProfile;
	case VansAssetType::DamageProfile: return AssetType::DamageProfile;
	case VansAssetType::GAFEditorLayout: return AssetType::GAFEditorLayout;
	default: return AssetType::Unknown;
	}
}

GAFEditorPropertyKind ToEditorPropertyKind(VansGameplayPropertyKind kind)
{
	switch (kind)
	{
	case VansGameplayPropertyKind::Bool: return GAFEditorPropertyKind::Bool;
	case VansGameplayPropertyKind::Int: return GAFEditorPropertyKind::Int;
	case VansGameplayPropertyKind::Float: return GAFEditorPropertyKind::Float;
	case VansGameplayPropertyKind::String: return GAFEditorPropertyKind::String;
	case VansGameplayPropertyKind::Enum: return GAFEditorPropertyKind::Enum;
	case VansGameplayPropertyKind::Object: return GAFEditorPropertyKind::Object;
	case VansGameplayPropertyKind::Array: return GAFEditorPropertyKind::Array;
	case VansGameplayPropertyKind::Tag: return GAFEditorPropertyKind::Tag;
	case VansGameplayPropertyKind::TagQuery: return GAFEditorPropertyKind::TagQuery;
	case VansGameplayPropertyKind::AssetReference: return GAFEditorPropertyKind::AssetReference;
	case VansGameplayPropertyKind::Payload: return GAFEditorPropertyKind::Payload;
	case VansGameplayPropertyKind::Graph: return GAFEditorPropertyKind::Graph;
	case VansGameplayPropertyKind::Vec2: return GAFEditorPropertyKind::Vec2;
	case VansGameplayPropertyKind::Vec3: return GAFEditorPropertyKind::Vec3;
	case VansGameplayPropertyKind::Vec4: return GAFEditorPropertyKind::Vec4;
	case VansGameplayPropertyKind::Quaternion: return GAFEditorPropertyKind::Quaternion;
	case VansGameplayPropertyKind::Color: return GAFEditorPropertyKind::Color;
	case VansGameplayPropertyKind::Map: return GAFEditorPropertyKind::Map;
	case VansGameplayPropertyKind::EntityBinding: return GAFEditorPropertyKind::EntityBinding;
	case VansGameplayPropertyKind::ComponentBinding: return GAFEditorPropertyKind::ComponentBinding;
	}
	return GAFEditorPropertyKind::String;
}

GAFEditorPropertyKind ToEditorPropertyKind(VansActionGraphPropertyKind kind)
{
	switch (kind)
	{
	case VansActionGraphPropertyKind::Bool: return GAFEditorPropertyKind::Bool;
	case VansActionGraphPropertyKind::Int: return GAFEditorPropertyKind::Int;
	case VansActionGraphPropertyKind::Float: return GAFEditorPropertyKind::Float;
	case VansActionGraphPropertyKind::String: return GAFEditorPropertyKind::String;
	case VansActionGraphPropertyKind::AssetReference: return GAFEditorPropertyKind::AssetReference;
	case VansActionGraphPropertyKind::StringArray: return GAFEditorPropertyKind::Array;
	case VansActionGraphPropertyKind::Payload: return GAFEditorPropertyKind::Payload;
	}
	return GAFEditorPropertyKind::Payload;
}

const std::vector<VansActionGraphNodeDescriptor>& AuthoringGraphNodeDescriptors()
{
	static const std::vector<VansActionGraphNodeDescriptor> descriptors = []
	{
		return VansBuiltInActionGraphNodeDescriptors();
	}();
	return descriptors;
}

bool LoadActiveGAFConfiguration(VansGAFProjectConfiguration& configuration)
{
	auto& projectManager = VansProjectManager::Get();
	const VansGAFProjectConfiguration* active =
		projectManager.GetGAFProjectConfiguration();
	if (!projectManager.IsProjectLoaded() || !active) return false;
	configuration = *active;
	return true;
}

std::string GraphNodeKindName(VansActionGraphNodeKind kind)
{
	switch (kind)
	{
	case VansActionGraphNodeKind::Command: return "Command";
	case VansActionGraphNodeKind::Latent: return "Latent";
	case VansActionGraphNodeKind::State: return "State";
	case VansActionGraphNodeKind::Flow: return "Flow";
	case VansActionGraphNodeKind::Bridge: return "Bridge";
	case VansActionGraphNodeKind::SubAction: return "SubAction";
	default: return "Pure";
	}
}

const VansActionGraphNodeDescriptor* FindGraphNodeDescriptor(std::string_view stableName)
{
	const auto& descriptors = AuthoringGraphNodeDescriptors();
	const auto found = std::find_if(descriptors.begin(), descriptors.end(),
		[&](const VansActionGraphNodeDescriptor& descriptor)
		{ return descriptor.stableName == stableName; });
	return found == descriptors.end() ? nullptr : &*found;
}

GAFEditorDiagnostic ToEditorDiagnostic(const VansGameplayDiagnostic& diagnostic)
{
	GAFEditorDiagnostic result;
	switch (diagnostic.severity)
	{
	case VansGameplayDiagnosticSeverity::Warning:
		result.severity = GAFEditorDiagnosticSeverity::Warning; break;
	case VansGameplayDiagnosticSeverity::Error:
		result.severity = GAFEditorDiagnosticSeverity::Error; break;
	case VansGameplayDiagnosticSeverity::Fatal:
		result.severity = GAFEditorDiagnosticSeverity::Fatal; break;
	default:
		result.severity = GAFEditorDiagnosticSeverity::Info; break;
	}
	result.code = diagnostic.code;
	result.message = diagnostic.message;
	result.fieldPath = diagnostic.fieldPath;
	return result;
}

GAFEditorValue ToEditorValue(const VansSerializedValue& value)
{
	GAFEditorValue result;
	switch (value.kind)
	{
	case VansSerializedValue::Kind::Bool:
		result.kind = GAFEditorValueKind::Bool;
		result.boolValue = value.boolValue;
		break;
	case VansSerializedValue::Kind::Int:
		result.kind = GAFEditorValueKind::Int;
		result.intValue = value.intValue;
		break;
	case VansSerializedValue::Kind::Float:
		result.kind = GAFEditorValueKind::Float;
		result.floatValue = value.floatValue;
		break;
	case VansSerializedValue::Kind::String:
		result.kind = GAFEditorValueKind::String;
		result.stringValue = value.stringValue;
		break;
	case VansSerializedValue::Kind::Array:
		result.kind = GAFEditorValueKind::Array;
		break;
	case VansSerializedValue::Kind::Object:
		result.kind = GAFEditorValueKind::Object;
		break;
	default:
		result.kind = GAFEditorValueKind::Null;
		break;
	}
	result.canonicalJson = EncodeSerializedValueJson<nlohmann::ordered_json>(value).dump();
	return result;
}

GAFGraphSnapshot BuildGraphSnapshot(const VansSerializedValue& root)
{
	GAFGraphSnapshot graph;
	const VansSerializedValue* nodes = FindObjectField(root, "nodes");
	const VansSerializedValue* edges = FindObjectField(root, "edges");
	if (!nodes || nodes->kind != VansSerializedValue::Kind::Array ||
		!edges || edges->kind != VansSerializedValue::Kind::Array) return graph;
	graph.available = true;
	graph.entryNode = ReadSerializedStringField(root, "entryNode");
	graph.nodes.reserve(nodes->arrayItems.size());
	for (std::size_t index = 0; index < nodes->arrayItems.size(); ++index)
	{
		const VansSerializedValue& source = nodes->arrayItems[index];
		if (source.kind != VansSerializedValue::Kind::Object) continue;
		GAFGraphNodeSnapshot node;
		node.index = index;
		node.guid = ReadSerializedStringField(source, "guid");
		node.type = ReadSerializedStringField(source, "type");
		node.nodeKind = ReadSerializedStringField(source, "kind", "Pure");
		if (const VansSerializedValue* editor = FindObjectField(source, "editor"))
		{
			if (const VansSerializedValue* x = FindObjectField(*editor, "x"))
				node.x = ReadSerializedNumber(*x, 0.0);
			if (const VansSerializedValue* y = FindObjectField(*editor, "y"))
				node.y = ReadSerializedNumber(*y, 0.0);
		}
		if (const VansSerializedValue* properties = FindObjectField(source, "properties"))
		{
			node.properties = ToEditorValue(*properties);
			for (const auto& [name, value] : properties->objectFields)
				node.propertyValues.push_back({ name, ToEditorValue(value) });
		}
		else node.properties = ToEditorValue(VansSerializedValue::Object({}));
		graph.nodes.push_back(std::move(node));
	}
	graph.edges.reserve(edges->arrayItems.size());
	for (std::size_t index = 0; index < edges->arrayItems.size(); ++index)
	{
		const VansSerializedValue& source = edges->arrayItems[index];
		if (source.kind != VansSerializedValue::Kind::Object) continue;
		graph.edges.push_back({ index, ReadSerializedStringField(source, "from"),
			ReadSerializedStringField(source, "output", "Success"),
			ReadSerializedStringField(source, "to"),
			static_cast<std::int32_t>(ReadSerializedIntField(source, "order", 0)) });
	}
	return graph;
}

std::string EscapePointerToken(std::string_view token)
{
	std::string result;
	result.reserve(token.size());
	for (const char character : token)
	{
		if (character == '~') result += "~0";
		else if (character == '/') result += "~1";
		else result.push_back(character);
	}
	return result;
}

void AppendDiagnostics(
	const VansGameplayDiagnostics& diagnostics,
	const std::string& path,
	std::vector<GAFEditorDiagnostic>& output)
{
	for (const VansGameplayDiagnostic& diagnostic : diagnostics)
		if (diagnostic.fieldPath == path)
			output.push_back(ToEditorDiagnostic(diagnostic));
}

GAFEditorFieldSnapshot BuildStructuredField(
	const VansGameplayPropertySchema& schema,
	const VansSerializedValue& value,
	bool exists,
	std::string path,
	std::string group,
	const VansGameplayDiagnostics& diagnostics,
	const VansGAFSchemaRegistry* extensions = nullptr,
	bool isArrayElement = false,
	std::size_t arrayIndex = 0);

struct GAFExtensionCatalog
{
	VansGAFTypeRegistry types;
	VansGAFSchemaRegistry schemas;
	std::string error;

	explicit GAFExtensionCatalog(const VansGAFProjectConfiguration* configuration)
	{
		VansGameplayAssetStorage::BuildExtensionRegistries(configuration, types, schemas, error);
	}
};

VansGameplayPropertyKind InputPropertyKind(const VansGAFInputFieldDescriptor& input)
{
	using Kind = VansGameplayPropertyKind;
	if (!input.enumValues.empty()) return Kind::Enum;
	if (input.valueType == "Core.Value.Bool") return Kind::Bool;
	if (input.valueType == "Core.Value.Int") return Kind::Int;
	if (input.valueType == "Core.Value.Float") return Kind::Float;
	if (input.valueType == "Core.Value.String") return Kind::String;
	return Kind::Payload;
}

VansGameplayPropertySchema RegisteredInputProperty(
	const VansGAFInputSchemaDescriptor& descriptor, const VansGAFInputFieldDescriptor& input)
{
	using Kind = VansGameplayPropertyKind;
	using Value = VansSerializedValue;
	VansGameplayPropertySchema property;
	property.path = input.name;
	property.displayName = input.name;
	property.kind = InputPropertyKind(input);
	property.required = input.required;
	property.defaultValue = input.defaultValue;
	property.enumValues = input.enumValues;
	if (descriptor.typeId == "Gameplay.Cue.Invoke" &&
		(input.name == "invoke" || input.name == "update" || input.name == "release"))
	{
		property.kind = Kind::Object;
		if (property.defaultValue.IsNull()) property.defaultValue = Value::Object({});
		const auto child = [](const char* name, const char* caption, Kind kind, Value fallback)
		{
			VansGameplayPropertySchema result;
			result.path = name;
			result.displayName = caption;
			result.kind = kind;
			result.defaultValue = std::move(fallback);
			return result;
		};
		property.children = {
			child("command", "Command", Kind::String, Value::String({})),
			child("values", "Constant Values", Kind::Map, Value::Object({})),
			child("bindings", "Field Bindings", Kind::Map, Value::Object({}))
		};
		using Source = VansGameplayCueSource;
		auto& sources = property.children.back().enumValues;
		for (unsigned index = static_cast<unsigned>(Source::Asset);
			index <= static_cast<unsigned>(Source::Payload); ++index)
			sources.emplace_back(VansGameplayCueSourceName(static_cast<Source>(index)));
	}
	else if (descriptor.typeId == "Gameplay.Effect.CueBinding" && input.name == "assets")
	{
		property.kind = Kind::Array;
		property.defaultValue = Value::Array({});
		property.hasArrayElement = true;
		property.arrayElementKind = Kind::AssetReference;
		property.arrayElementDefault = Value::Object({});
		property.allowedAssetTypes = { VansAssetType::GameplayCue };
	}
	return property;
}

void AppendRegisteredInputs(
	GAFEditorFieldSnapshot& field,
	const VansGAFInputSchemaDescriptor& descriptor,
	const VansSerializedValue& inputs,
	const VansGameplayDiagnostics& diagnostics)
{
	field.registeredInputs = true;
	field.children.reserve(descriptor.fields.size());
	for (const auto& input : descriptor.fields)
	{
		const auto property = RegisteredInputProperty(descriptor, input);
		const auto* value = FindObjectField(inputs, input.name);
		auto child = BuildStructuredField(property, value ? *value : property.defaultValue, value != nullptr,
			field.path + "/" + EscapePointerToken(input.name), field.group, diagnostics);
		child.canReset = !input.required || !input.defaultValue.IsNull();
		field.children.push_back(std::move(child));
	}
}

void AppendStructuredChildren(
	GAFEditorFieldSnapshot& result,
	const VansGameplayPropertySchema& schema,
	const VansSerializedValue& value,
	const VansGameplayDiagnostics& diagnostics,
	const VansGAFSchemaRegistry* extensions)
{
	if (value.kind == VansSerializedValue::Kind::Array && schema.hasArrayElement)
	{
		result.children.reserve(value.arrayItems.size());
		for (std::size_t index = 0; index < value.arrayItems.size(); ++index)
		{
			VansGameplayPropertySchema element;
			element.fieldId = schema.fieldId;
			element.path = std::to_string(index);
			element.displayName = "Item " + std::to_string(index + 1);
			element.kind = schema.arrayElementKind;
			element.defaultValue = schema.arrayElementDefault;
			element.cook = schema.cook;
			element.deprecated = schema.deprecated;
			element.readOnly = schema.readOnly;
			element.allowedAssetTypes = schema.allowedAssetTypes;
			element.children = schema.children;
			const auto& stored = value.arrayItems[index];
			const auto elementPath = result.path + "/" + std::to_string(index);
			if (result.path == "/tags" && element.kind == VansGameplayPropertyKind::Payload &&
				stored.kind == VansSerializedValue::Kind::String)
			{
				const auto projected = VansSerializedValue::Object({ { "name", stored } });
				auto row = BuildStructuredField(element, projected, true, elementPath,
					result.group, diagnostics, extensions, true, index);
				row.value = ToEditorValue(stored);
				for (auto& child : row.children) child.canReset = false;
				result.children.push_back(std::move(row));
			}
			else
				result.children.push_back(BuildStructuredField(element, stored, true, elementPath,
					result.group, diagnostics, extensions, true, index));
		}
		return;
	}
	if (value.kind != VansSerializedValue::Kind::Object) return;
	if (schema.kind == VansGameplayPropertyKind::Map)
	{
		using Kind = VansGameplayPropertyKind;
		using ValueKind = VansSerializedValue::Kind;
		result.children.reserve(value.objectFields.size());
		for (const auto& [name, stored] : value.objectFields)
		{
			VansGameplayPropertySchema entry;
			entry.displayName = name;
			entry.kind = Kind::Payload;
			entry.readOnly = schema.readOnly;
			entry.deprecated = schema.deprecated;
			if (!schema.enumValues.empty())
			{
				entry.kind = Kind::Enum;
				entry.enumValues = schema.enumValues;
			}
			else
			{
				switch (stored.kind)
				{
				case ValueKind::Bool: entry.kind = Kind::Bool; break;
				case ValueKind::Int: entry.kind = Kind::Int; break;
				case ValueKind::Float: entry.kind = Kind::Float; break;
				case ValueKind::String: entry.kind = Kind::String; break;
				default: break;
				}
			}
			auto snapshot = BuildStructuredField(entry, stored, true,
				result.path + "/" + EscapePointerToken(name), result.group, diagnostics);
			snapshot.canReset = false;
			result.children.push_back(std::move(snapshot));
		}
		return;
	}
	result.children.reserve(result.children.size() + schema.children.size());
	for (const VansGameplayPropertySchema& child : schema.children)
	{
		const VansSerializedValue* childValue = FindObjectField(value, child.path);
		const auto& displayValue = childValue ? *childValue : child.defaultValue;
		auto childSnapshot = BuildStructuredField(child, displayValue, childValue != nullptr,
			result.path + "/" + EscapePointerToken(child.path), result.group, diagnostics, extensions);
		if (extensions && child.path == "inputs" && child.kind == VansGameplayPropertyKind::Payload &&
			childSnapshot.children.empty())
		{
			const std::string type = ReadSerializedStringField(value, "type");
			if (const auto* descriptor = extensions->Resolve(type))
				AppendRegisteredInputs(childSnapshot, *descriptor, displayValue, diagnostics);
		}
		result.children.push_back(std::move(childSnapshot));
	}
}

GAFEditorFieldSnapshot BuildStructuredField(
	const VansGameplayPropertySchema& schema,
	const VansSerializedValue& value,
	bool exists,
	std::string path,
	std::string group,
	const VansGameplayDiagnostics& diagnostics,
	const VansGAFSchemaRegistry* extensions,
	bool isArrayElement,
	std::size_t arrayIndex)
{
	GAFEditorFieldSnapshot field;
	field.fieldId = schema.fieldId.value;
	field.path = std::move(path);
	field.displayName = schema.displayName;
	field.group = group.empty() ? schema.group : std::move(group);
	field.description = schema.description;
	field.unit = schema.unit;
	field.kind = ToEditorPropertyKind(schema.kind);
	field.value = ToEditorValue(value);
	if (schema.kind == VansGameplayPropertyKind::AssetReference &&
		value.kind == VansSerializedValue::Kind::Object)
	{
		for (const char* name : { "assetGuid", "guid", "assetPath", "path", "stableId", "id" })
			if (const VansSerializedValue* reference = FindObjectField(value, name);
				reference && reference->kind == VansSerializedValue::Kind::String &&
				!reference->stringValue.empty())
			{
				field.value.stringValue = reference->stringValue;
				break;
			}
	}
	field.exists = exists;
	field.enabled = !schema.deprecated && !schema.readOnly;
	field.required = schema.required;
	field.deprecated = schema.deprecated;
	field.readOnly = schema.readOnly;
	field.arraySize = value.kind == VansSerializedValue::Kind::Array
		? value.arrayItems.size() : 0;
	field.hasMinimum = schema.hasMinimum;
	field.hasMaximum = schema.hasMaximum;
	field.minimum = schema.minimum;
	field.maximum = schema.maximum;
	field.step = schema.step;
	field.hasStep = schema.hasStep;
	field.enumValues = schema.enumValues;
	field.hasArrayElement = schema.hasArrayElement;
	field.arrayElementKind = ToEditorPropertyKind(schema.arrayElementKind);
	field.arrayElementDefault = ToEditorValue(schema.arrayElementDefault);
	field.isArrayElement = isArrayElement;
	field.arrayIndex = arrayIndex;
	for (const VansAssetType type : schema.allowedAssetTypes)
		field.allowedAssetTypes.push_back(ToEditorAssetType(type));
	AppendDiagnostics(diagnostics, field.path, field.diagnostics);
	AppendStructuredChildren(field, schema, value, diagnostics, extensions);
	return field;
}

bool FromEditorValue(const GAFEditorValue& value, VansSerializedValue& result, std::string& error)
{
	error.clear();
	switch (value.kind)
	{
	case GAFEditorValueKind::Null:
		result = VansSerializedValue::Null(); return true;
	case GAFEditorValueKind::Bool:
		result = VansSerializedValue::Bool(value.boolValue); return true;
	case GAFEditorValueKind::Int:
		result = VansSerializedValue::Int(value.intValue); return true;
	case GAFEditorValueKind::Float:
		result = VansSerializedValue::Float(value.floatValue); return true;
	case GAFEditorValueKind::String:
		result = VansSerializedValue::String(value.stringValue); return true;
	case GAFEditorValueKind::Array:
	case GAFEditorValueKind::Object:
	case GAFEditorValueKind::Json:
		try
		{
			const nlohmann::ordered_json json = nlohmann::ordered_json::parse(value.canonicalJson);
			result = DecodeSerializedValueJson(json);
			if (value.kind == GAFEditorValueKind::Json) return true;
			const VansSerializedValue::Kind expected = value.kind == GAFEditorValueKind::Array
				? VansSerializedValue::Kind::Array : VansSerializedValue::Kind::Object;
			if (result.kind != expected)
			{
				error = "GAF structured value has the wrong JSON root type";
				return false;
			}
			return true;
		}
		catch (const std::exception& exception)
		{
			error = exception.what();
			return false;
		}
	}
	error = "GAF editor value kind is unsupported";
	return false;
}

GAFEditorDocumentSnapshot BuildSnapshot(VansGameplayAssetEditorModel& model)
{
	GAFEditorDocumentSnapshot result;
	if (!model.IsOpen())
	{
		result.message = "No GAF asset is open";
		return result;
	}
	result.success = true;
	result.sourcePath = model.SourcePath().string();
	result.assetType = ToEditorAssetType(model.AssetType());
	const auto& assetSchemas = VansGameplayAssetSchemaRegistry::BuiltIns();
	const auto* schema = assetSchemas.Resolve(model.AssetType());
	if (schema) result.assetKind = schema->assetKind;
	result.dirty = model.Document()->sourceDocument.IsDirty();
	result.canUndo = VansAssetDocumentEditService::CanUndo(model.Document()->sourceDocument);
	result.canRedo = VansAssetDocumentEditService::CanRedo(model.Document()->sourceDocument);
	const VansSerializedValue root = model.Snapshot();
	result.canonicalJson = EncodeSerializedValueJson<nlohmann::ordered_json>(root).dump();
	if (model.AssetType() == VansAssetType::ActionGraph)
		result.graph = BuildGraphSnapshot(root);
	VansGAFProjectConfiguration configuration;
	const auto* activeConfiguration = LoadActiveGAFConfiguration(configuration) ? &configuration : nullptr;
	const GAFExtensionCatalog extensions(activeConfiguration);
	VansGameplayDiagnostics diagnostics;
	if (schema && !schema->editorOnly && extensions.schemas.IsSealed())
	{
		auto cook = VansGameplayAssetStorage::Cook(
			model.AssetType(), root, assetSchemas, activeConfiguration, &extensions.schemas);
		diagnostics = std::move(cook.diagnostics);
		if (cook)
		{
			VansGameplayDiagnostics authoringDiagnostics;
			VansGameplayAssetCompiler::AppendAuthoringDiagnostics(model.AssetType(), root, authoringDiagnostics);
			if (activeConfiguration)
				configuration.ApplyValidationPolicy(authoringDiagnostics);
			result.cookable = std::none_of(authoringDiagnostics.begin(), authoringDiagnostics.end(),
				[activeConfiguration](const auto& issue)
				{
					return activeConfiguration
						? activeConfiguration->IsBlockingDiagnostic(issue, VansGAFValidationStage::Cook)
						: issue.severity == VansGameplayDiagnosticSeverity::Error ||
							issue.severity == VansGameplayDiagnosticSeverity::Fatal;
				});
			diagnostics.insert(diagnostics.end(), std::make_move_iterator(authoringDiagnostics.begin()),
				std::make_move_iterator(authoringDiagnostics.end()));
			if (result.cookable)
			{
				result.contentHash = cook.asset.contentHash;
				result.dependencies = std::move(cook.asset.dependencies);
			}
		}
	}
	else
	{
		diagnostics = model.Validate();
		if (activeConfiguration)
		{
			VansGameplayAssetStorage::AppendProjectDiagnostics(
				model.AssetType(), root, configuration, diagnostics);
			configuration.ApplyValidationPolicy(diagnostics);
		}
		if (!extensions.schemas.IsSealed())
			diagnostics.push_back({ VansGameplayDiagnosticSeverity::Error, "GAF-EXTENSION-REGISTRY",
				"GAF extension registry construction failed: " + extensions.error, {}, {} });
	}
	for (const VansGameplayDiagnostic& diagnostic : diagnostics)
		result.diagnostics.push_back(ToEditorDiagnostic(diagnostic));
	const std::vector<VansGameplayEditorFieldView> sourceFields = model.Fields();
	std::vector<GAFEditorFieldSnapshot> snapshots;
	snapshots.reserve(sourceFields.size());
	for (const VansGameplayEditorFieldView& source : sourceFields)
	{
		GAFEditorFieldSnapshot field = BuildStructuredField(source.schema, source.value,
			source.exists, source.schema.path, source.schema.group, diagnostics, &extensions.schemas);
		field.visible = source.visible;
		field.enabled = source.enabled;
		snapshots.push_back(std::move(field));
	}
	std::vector<int> parents(snapshots.size(), -1);
	for (std::size_t child = 0; child < snapshots.size(); ++child)
	{
		std::size_t bestLength = 0;
		for (std::size_t candidate = 0; candidate < snapshots.size(); ++candidate)
		{
			if (candidate == child || snapshots[candidate].kind != GAFEditorPropertyKind::Object &&
				snapshots[candidate].kind != GAFEditorPropertyKind::TagQuery &&
				snapshots[candidate].kind != GAFEditorPropertyKind::Payload &&
				snapshots[candidate].kind != GAFEditorPropertyKind::Graph &&
				snapshots[candidate].kind != GAFEditorPropertyKind::Vec2 &&
				snapshots[candidate].kind != GAFEditorPropertyKind::Vec3 &&
				snapshots[candidate].kind != GAFEditorPropertyKind::Vec4 &&
				snapshots[candidate].kind != GAFEditorPropertyKind::Quaternion &&
				snapshots[candidate].kind != GAFEditorPropertyKind::Color &&
				snapshots[candidate].kind != GAFEditorPropertyKind::Map &&
				snapshots[candidate].kind != GAFEditorPropertyKind::EntityBinding &&
				snapshots[candidate].kind != GAFEditorPropertyKind::ComponentBinding) continue;
			const std::string prefix = snapshots[candidate].path + "/";
			if (snapshots[child].path.rfind(prefix, 0) == 0 && prefix.size() > bestLength)
			{
				parents[child] = static_cast<int>(candidate);
				bestLength = prefix.size();
			}
		}
	}
	const auto appendTree = [&](const auto& self, std::size_t index) -> GAFEditorFieldSnapshot
	{
		GAFEditorFieldSnapshot field = std::move(snapshots[index]);
		for (std::size_t child = 0; child < snapshots.size(); ++child)
			if (parents[child] == static_cast<int>(index))
				field.children.push_back(self(self, child));
		return field;
	};
	for (std::size_t index = 0; index < snapshots.size(); ++index)
		if (parents[index] < 0) result.fields.push_back(appendTree(appendTree, index));
	return result;
}

std::optional<AssetDocumentEditResult> SetLegacyTagTreeField(
	VansGameplayAssetEditorModel& model, const std::string& path, const VansSerializedValue& value)
{
	if (model.AssetType() != VansAssetType::GameplayTagTree) return std::nullopt;
	const auto tokens = SplitSerializedPointer(path);
	if (tokens.size() != 3 || tokens[0] != "tags") return std::nullopt;
	const std::string recordPath = "/tags/" + EscapePointerToken(tokens[1]);
	const auto root = model.Snapshot();
	const auto* tag = FindSerializedPointer(root, recordPath);
	if (!tag || tag->kind != VansSerializedValue::Kind::String) return std::nullopt;
	const auto& field = tokens[2];
	if (field == "name") return model.SetValue(recordPath, value);
	if (field != "description" && field != "deprecated" && field != "replacement")
		return std::nullopt;
	auto replacement = VansSerializedValue::Object({ { "name", *tag }, { field, value } });
	return model.SetValue(recordPath, std::move(replacement));
}

std::optional<AssetDocumentEditResult> SetRegisteredRecordType(
	VansGameplayAssetEditorModel& model,
	const std::string& path,
	const VansSerializedValue& value)
{
	constexpr std::string_view typeSuffix = "/type";
	if (value.kind != VansSerializedValue::Kind::String || path.size() <= typeSuffix.size() ||
		path.compare(path.size() - typeSuffix.size(), typeSuffix.size(), typeSuffix) != 0)
		return std::nullopt;
	const std::string recordPath = path.substr(0, path.size() - typeSuffix.size());
	const auto root = model.Snapshot();
	const auto* record = FindSerializedPointer(root, recordPath);
	const auto* inputs = record ? FindObjectField(*record, "inputs") : nullptr;
	if (!inputs || inputs->kind != VansSerializedValue::Kind::Object)
		return std::nullopt;
	const std::string oldType = ReadSerializedStringField(*record, "type");
	if (oldType == value.stringValue) return std::nullopt;

	VansGAFProjectConfiguration configuration;
	const GAFExtensionCatalog catalog(LoadActiveGAFConfiguration(configuration) ? &configuration : nullptr);
	const auto* previous = catalog.schemas.Resolve(oldType);
	const auto* next = catalog.schemas.Resolve(value.stringValue);
	if (!previous || !next) return std::nullopt;

	auto replacement = *record;
	auto nextInputs = VansSerializedValue::Object({});
	for (const auto& field : next->fields)
	{
		const auto* existing = FindObjectField(*inputs, field.name);
		const auto compatible = std::find_if(previous->fields.begin(), previous->fields.end(),
			[&field](const auto& prior) { return prior.name == field.name && prior.valueType == field.valueType; });
		if (existing && compatible != previous->fields.end() &&
			(field.enumValues.empty() || (existing->kind == VansSerializedValue::Kind::String &&
				std::find(field.enumValues.begin(), field.enumValues.end(), existing->stringValue) != field.enumValues.end())))
			SetSerializedObjectField(nextInputs, field.name, *existing);
		else if (field.required && !field.defaultValue.IsNull())
			SetSerializedObjectField(nextInputs, field.name, field.defaultValue);
	}
	SetSerializedObjectField(replacement, "type", value);
	SetSerializedObjectField(replacement, "inputs", std::move(nextInputs));
	return model.SetValue(recordPath, std::move(replacement));
}

std::optional<AssetDocumentEditResult> ResetRegisteredInput(
	VansGameplayAssetEditorModel& model,
	const std::string& path)
{
	constexpr std::string_view inputSegment = "/inputs/";
	const auto position = path.rfind(inputSegment);
	if (position == std::string::npos) return std::nullopt;
	const auto tokens = SplitSerializedPointer(path.substr(position + inputSegment.size() - 1));
	if (tokens.empty() || tokens.size() > 2) return std::nullopt;
	const std::string recordPath = path.substr(0, position);
	const auto root = model.Snapshot();
	const auto* record = FindSerializedPointer(root, recordPath);
	const auto* inputs = record ? FindObjectField(*record, "inputs") : nullptr;
	if (!inputs || inputs->kind != VansSerializedValue::Kind::Object)
		return std::nullopt;

	VansGAFProjectConfiguration configuration;
	const GAFExtensionCatalog catalog(LoadActiveGAFConfiguration(configuration) ? &configuration : nullptr);
	const auto* schema = catalog.schemas.Resolve(ReadSerializedStringField(*record, "type"));
	if (!schema) return std::nullopt;
	const auto field = std::find_if(schema->fields.begin(), schema->fields.end(),
		[&tokens](const auto& input) { return input.name == tokens.front(); });
	if (field == schema->fields.end()) return std::nullopt;
	if (tokens.size() == 2)
	{
		const auto property = RegisteredInputProperty(*schema, *field);
		const auto child = std::find_if(property.children.begin(), property.children.end(),
			[&tokens](const auto& member) { return member.path == tokens[1]; });
		if (child == property.children.end()) return std::nullopt;
		const auto* input = FindObjectField(*inputs, field->name);
		if (!input || !FindObjectField(*input, child->path))
			return AssetDocumentEditResult{ true, {} };
		return model.SetValue(path, child->defaultValue);
	}
	if (field->required)
	{
		if (field->defaultValue.IsNull()) return std::nullopt;
		return model.SetValue(path, field->defaultValue);
	}
	auto replacement = *inputs;
	if (!EraseSerializedObjectField(replacement, field->name))
		return AssetDocumentEditResult{ true, {} };
	return model.SetValue(recordPath + "/inputs", std::move(replacement));
}

GAFEditorOperationResult OperationResult(
	VansGameplayAssetEditorModel& model,
	const AssetDocumentEditResult& operation)
{
	GAFEditorOperationResult result;
	result.success = operation.success;
	result.message = operation.message;
	result.document = BuildSnapshot(model);
	return result;
}

bool OpenModel(const std::string& sourcePath, VansGameplayAssetEditorModel& model, std::string& error)
{
	return model.Open(sourcePath, error);
}

VansSerializedValue DefaultGraphNodeProperties(const VansActionGraphNodeDescriptor& descriptor)
{
	VansSerializedValue properties = VansSerializedValue::Object({});
	for (const VansActionGraphPropertyDescriptor& property : descriptor.properties)
		SetSerializedObjectField(properties, property.name, property.defaultValue);
	return properties;
}

bool GraphOutputExists(const VansActionGraphNodeDescriptor& descriptor, std::string_view output)
{
	for (const VansActionGraphPinDescriptor& pin : descriptor.pins)
	{
		if (pin.input) continue;
		if (pin.name == output || pin.name == "*") return true;
		if (pin.name.size() > 2 && pin.name.compare(pin.name.size() - 2, 2, ".*") == 0 &&
			output.rfind(pin.name.substr(0, pin.name.size() - 1), 0) == 0) return true;
	}
	return false;
}

bool GraphPropertyValueIsValid(
	const VansActionGraphPropertyDescriptor& property,
	const VansSerializedValue& value,
	std::string& error)
{
	bool compatible = false;
	switch (property.kind)
	{
	case VansActionGraphPropertyKind::Bool:
		compatible = value.kind == VansSerializedValue::Kind::Bool; break;
	case VansActionGraphPropertyKind::Int:
		compatible = value.kind == VansSerializedValue::Kind::Int; break;
	case VansActionGraphPropertyKind::Float:
		compatible = value.kind == VansSerializedValue::Kind::Float ||
			value.kind == VansSerializedValue::Kind::Int; break;
	case VansActionGraphPropertyKind::String:
	case VansActionGraphPropertyKind::AssetReference:
		compatible = value.kind == VansSerializedValue::Kind::String; break;
	case VansActionGraphPropertyKind::StringArray:
		compatible = value.kind == VansSerializedValue::Kind::Array &&
			std::all_of(value.arrayItems.begin(), value.arrayItems.end(), [](const auto& item)
			{ return item.kind == VansSerializedValue::Kind::String; });
		break;
	case VansActionGraphPropertyKind::Payload:
		compatible = true; break;
	}
	if (!compatible)
	{
		error = "Graph node property value has the wrong type";
		return false;
	}
	if (property.hasMinimum || property.hasMaximum)
	{
		const double number = ReadSerializedNumber(value);
		if ((property.hasMinimum && number < property.minimum) ||
			(property.hasMaximum && number > property.maximum))
		{
			error = "Graph node property value is outside its allowed range";
			return false;
		}
	}
	return true;
}

std::size_t FindGraphNodeIndex(const VansSerializedValue& nodes, std::string_view guid)
{
	if (nodes.kind != VansSerializedValue::Kind::Array) return static_cast<std::size_t>(-1);
	for (std::size_t index = 0; index < nodes.arrayItems.size(); ++index)
		if (ReadSerializedStringField(nodes.arrayItems[index], "guid") == guid) return index;
	return static_cast<std::size_t>(-1);
}

std::vector<std::string> Sorted(const std::unordered_set<std::string>& values)
{
	std::vector<std::string> result(values.begin(), values.end());
	std::sort(result.begin(), result.end());
	return result;
}

template <typename Range>
bool HasEmptyOrDuplicate(const Range& values)
{
	std::unordered_set<std::string> unique;
	for (const std::string& value : values)
		if (value.empty() || !unique.insert(value).second) return true;
	return false;
}
}

GAFEditorDocumentSnapshot GameplayActionAuthoringBridge::Open(const std::string& sourcePath)
{
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(sourcePath, model, error))
	{
		GAFEditorDocumentSnapshot result;
		result.message = std::move(error);
		return result;
	}
	return BuildSnapshot(model);
}

GAFEditorOperationResult GameplayActionAuthoringBridge::SetField(
	const GAFEditorFieldEditRequest& request)
{
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(request.sourcePath, model, error)) return { false, std::move(error), {} };
	VansSerializedValue value;
	if (!FromEditorValue(request.value, value, error))
		return { false, std::move(error), BuildSnapshot(model) };
	if (const auto result = SetLegacyTagTreeField(model, request.fieldPath, value))
		return OperationResult(model, *result);
	if (const auto result = SetRegisteredRecordType(model, request.fieldPath, value))
		return OperationResult(model, *result);
	return OperationResult(model, model.SetValue(request.fieldPath, std::move(value)));
}

GAFEditorOperationResult GameplayActionAuthoringBridge::ResetField(
	const std::string& sourcePath,
	const std::string& fieldPath)
{
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(sourcePath, model, error)) return { false, std::move(error), {} };
	if (const auto result = ResetRegisteredInput(model, fieldPath))
		return OperationResult(model, *result);
	return OperationResult(model, model.ResetField(fieldPath));
}

GAFEditorOperationResult GameplayActionAuthoringBridge::EditArray(
	const GAFEditorArrayEditRequest& request)
{
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(request.sourcePath, model, error)) return { false, std::move(error), {} };
	AssetDocumentEditResult operation;
	switch (request.operation)
	{
	case GAFEditorArrayOperation::Append:
	case GAFEditorArrayOperation::Insert:
	{
		VansSerializedValue value;
		if (!FromEditorValue(request.value, value, error))
			return { false, std::move(error), BuildSnapshot(model) };
		if (request.operation == GAFEditorArrayOperation::Append &&
			!FindSerializedPointer(model.Snapshot(), request.fieldPath))
		{
			const auto snapshot = BuildSnapshot(model);
			const auto isDeclaredArray = [&](const auto& self, const auto& fields) -> bool
			{
				return std::any_of(fields.begin(), fields.end(), [&](const auto& field)
				{
					return (field.path == request.fieldPath && field.kind == GAFEditorPropertyKind::Array) ||
						self(self, field.children);
				});
			};
			if (isDeclaredArray(isDeclaredArray, snapshot.fields))
			{
				operation = model.SetValue(request.fieldPath, VansSerializedValue::Array({ std::move(value) }));
				break;
			}
		}
		operation = request.operation == GAFEditorArrayOperation::Append
			? model.AppendArrayItem(request.fieldPath, std::move(value))
			: model.InsertArrayItem(request.fieldPath, request.index, std::move(value));
		break;
	}
	case GAFEditorArrayOperation::Duplicate:
		operation = model.DuplicateArrayItem(request.fieldPath, request.index); break;
	case GAFEditorArrayOperation::Remove:
		operation = model.RemoveArrayItem(request.fieldPath, request.index); break;
	case GAFEditorArrayOperation::Move:
		operation = model.MoveArrayItem(
			request.fieldPath, request.index, request.destinationIndex); break;
	}
	return OperationResult(model, operation);
}

std::vector<GAFGraphNodeTypeSnapshot> GameplayActionAuthoringBridge::GetGraphNodeCatalog()
{
	std::unordered_set<std::string> allowedNodeTypes;
	VansGAFProjectConfiguration configuration;
	const bool hasProjectAllowlist = LoadActiveGAFConfiguration(configuration);
	if (hasProjectAllowlist) allowedNodeTypes = configuration.allowlist.nodeTypes;
	std::vector<GAFGraphNodeTypeSnapshot> result;
	for (const VansActionGraphNodeDescriptor& descriptor : AuthoringGraphNodeDescriptors())
	{
		GAFGraphNodeTypeSnapshot node;
		node.type = descriptor.stableName;
		node.displayName = descriptor.displayName;
		node.category = descriptor.category;
		node.nodeKind = GraphNodeKindName(descriptor.kind);
		node.allowed = !hasProjectAllowlist ||
			allowedNodeTypes.find(descriptor.stableName) != allowedNodeTypes.end();
		for (const VansActionGraphPinDescriptor& source : descriptor.pins)
			node.pins.push_back({ source.name, source.dataType, source.input, source.multiple });
		for (const VansActionGraphPropertyDescriptor& source : descriptor.properties)
		{
			GAFGraphPropertySnapshot property;
			property.name = source.name;
			property.displayName = source.displayName;
			property.kind = ToEditorPropertyKind(source.kind);
			property.defaultValue = ToEditorValue(source.defaultValue);
			property.required = source.required;
			property.hasMinimum = source.hasMinimum;
			property.hasMaximum = source.hasMaximum;
			property.minimum = source.minimum;
			property.maximum = source.maximum;
			for (const VansAssetType type : source.allowedAssetTypes)
				property.allowedAssetTypes.push_back(ToEditorAssetType(type));
			node.properties.push_back(std::move(property));
		}
		result.push_back(std::move(node));
	}
	return result;
}

GAFEditorOperationResult GameplayActionAuthoringBridge::EditGraph(
	const GAFGraphEditRequest& request)
{
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(request.sourcePath, model, error)) return { false, std::move(error), {} };
	if (model.AssetType() != VansAssetType::ActionGraph)
		return { false, "GAF Graph operations require an ActionGraph asset", BuildSnapshot(model) };
	auto fail = [&](std::string message)
	{
		return GAFEditorOperationResult{ false, std::move(message), BuildSnapshot(model) };
	};
	VansSerializedValue root = model.Snapshot();
	VansSerializedValue* nodes = FindObjectField(root, "nodes");
	VansSerializedValue* edges = FindObjectField(root, "edges");
	if (!nodes || nodes->kind != VansSerializedValue::Kind::Array ||
		!edges || edges->kind != VansSerializedValue::Kind::Array)
		return fail("Action Graph nodes or edges collection is invalid");
	const std::size_t missing = static_cast<std::size_t>(-1);
	switch (request.operation)
	{
	case GAFGraphEditOperation::AddNode:
	{
		const VansActionGraphNodeDescriptor* descriptor = FindGraphNodeDescriptor(request.nodeType);
		if (!descriptor) return fail("Action Graph node type is not registered");
		for (const GAFGraphNodeTypeSnapshot& candidate : GetGraphNodeCatalog())
			if (candidate.type == request.nodeType && !candidate.allowed)
				return fail("Action Graph node type is blocked by the project allowlist");
		if (!std::isfinite(request.x) || !std::isfinite(request.y))
			return fail("Action Graph node position is invalid");
		std::string guid = request.nodeGuid;
		if (guid.empty())
		{
			std::size_t suffix = nodes->arrayItems.size() + 1;
			do guid = "node-" + std::to_string(suffix++);
			while (FindGraphNodeIndex(*nodes, guid) != missing);
		}
		if (FindGraphNodeIndex(*nodes, guid) != missing)
			return fail("Action Graph node GUID is duplicated");
		nodes->arrayItems.push_back(VansSerializedValue::Object({
			{ "guid", VansSerializedValue::String(guid) },
			{ "type", VansSerializedValue::String(descriptor->stableName) },
			{ "kind", VansSerializedValue::String(GraphNodeKindName(descriptor->kind)) },
			{ "properties", DefaultGraphNodeProperties(*descriptor) },
			{ "editor", VansSerializedValue::Object({
				{ "x", VansSerializedValue::Float(request.x) },
				{ "y", VansSerializedValue::Float(request.y) } }) }
		}));
		if (ReadSerializedStringField(root, "entryNode").empty())
			SetSerializedObjectField(root, "entryNode", VansSerializedValue::String(guid));
		break;
	}
	case GAFGraphEditOperation::RemoveNode:
	{
		if (nodes->arrayItems.size() <= 1)
			return fail("Action Graph must retain at least one node");
		const std::size_t index = FindGraphNodeIndex(*nodes, request.nodeGuid);
		if (index == missing) return fail("Action Graph node GUID does not exist");
		nodes->arrayItems.erase(nodes->arrayItems.begin() + static_cast<std::ptrdiff_t>(index));
		edges->arrayItems.erase(std::remove_if(edges->arrayItems.begin(), edges->arrayItems.end(),
			[&](const VansSerializedValue& edge)
			{
				return ReadSerializedStringField(edge, "from") == request.nodeGuid ||
					ReadSerializedStringField(edge, "to") == request.nodeGuid;
			}), edges->arrayItems.end());
		if (ReadSerializedStringField(root, "entryNode") == request.nodeGuid)
			SetSerializedObjectField(root, "entryNode", VansSerializedValue::String(
				ReadSerializedStringField(nodes->arrayItems.front(), "guid")));
		break;
	}
	case GAFGraphEditOperation::MoveNode:
	{
		if (!std::isfinite(request.x) || !std::isfinite(request.y))
			return fail("Action Graph node position is invalid");
		const std::size_t index = FindGraphNodeIndex(*nodes, request.nodeGuid);
		if (index == missing) return fail("Action Graph node GUID does not exist");
		VansSerializedValue& editor = EnsureSerializedObjectField(nodes->arrayItems[index], "editor");
		SetSerializedObjectField(editor, "x", VansSerializedValue::Float(request.x));
		SetSerializedObjectField(editor, "y", VansSerializedValue::Float(request.y));
		break;
	}
	case GAFGraphEditOperation::Connect:
	{
		const std::size_t from = FindGraphNodeIndex(*nodes, request.fromNode);
		const std::size_t to = FindGraphNodeIndex(*nodes, request.toNode);
		if (from == missing || to == missing || request.outputPin.empty())
			return fail("Action Graph connection endpoint or output pin is invalid");
		const std::string fromType = ReadSerializedStringField(nodes->arrayItems[from], "type");
		const VansActionGraphNodeDescriptor* descriptor = FindGraphNodeDescriptor(fromType);
		if (!descriptor || !GraphOutputExists(*descriptor, request.outputPin))
			return fail("Action Graph output pin is not declared by its node type");
		for (const VansSerializedValue& edge : edges->arrayItems)
			if (ReadSerializedStringField(edge, "from") == request.fromNode &&
				ReadSerializedStringField(edge, "output") == request.outputPin &&
				ReadSerializedStringField(edge, "to") == request.toNode)
				return fail("Action Graph connection is duplicated");
		edges->arrayItems.push_back(VansSerializedValue::Object({
			{ "from", VansSerializedValue::String(request.fromNode) },
			{ "output", VansSerializedValue::String(request.outputPin) },
			{ "to", VansSerializedValue::String(request.toNode) },
			{ "order", VansSerializedValue::Int(request.order) }
		}));
		break;
	}
	case GAFGraphEditOperation::Disconnect:
	{
		const auto found = std::find_if(edges->arrayItems.begin(), edges->arrayItems.end(),
			[&](const VansSerializedValue& edge)
			{
				return ReadSerializedStringField(edge, "from") == request.fromNode &&
					ReadSerializedStringField(edge, "output") == request.outputPin &&
					ReadSerializedStringField(edge, "to") == request.toNode;
			});
		if (found == edges->arrayItems.end()) return fail("Action Graph connection does not exist");
		edges->arrayItems.erase(found);
		break;
	}
	case GAFGraphEditOperation::SetEntryNode:
		if (FindGraphNodeIndex(*nodes, request.nodeGuid) == missing)
			return fail("Action Graph entry node does not exist");
		SetSerializedObjectField(root, "entryNode", VansSerializedValue::String(request.nodeGuid));
		break;
	case GAFGraphEditOperation::SetNodeProperty:
	{
		const std::size_t index = FindGraphNodeIndex(*nodes, request.nodeGuid);
		if (index == missing) return fail("Action Graph node GUID does not exist");
		const VansActionGraphNodeDescriptor* descriptor = FindGraphNodeDescriptor(
			ReadSerializedStringField(nodes->arrayItems[index], "type"));
		if (!descriptor) return fail("Action Graph node type is not registered");
		const auto property = std::find_if(descriptor->properties.begin(), descriptor->properties.end(),
			[&](const VansActionGraphPropertyDescriptor& candidate)
			{ return candidate.name == request.propertyName; });
		if (property == descriptor->properties.end())
			return fail("Action Graph node property is not declared by its node type");
		VansSerializedValue value;
		if (!FromEditorValue(request.value, value, error) ||
			!GraphPropertyValueIsValid(*property, value, error)) return fail(error);
		VansSerializedValue& properties = EnsureSerializedObjectField(
			nodes->arrayItems[index], "properties");
		SetSerializedObjectField(properties, property->name, std::move(value));
		break;
	}
	}
	return OperationResult(model, model.ReplaceDocument(std::move(root)));
}

GAFEditorOperationResult GameplayActionAuthoringBridge::Undo(const std::string& sourcePath)
{
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(sourcePath, model, error)) return { false, std::move(error), {} };
	return OperationResult(model, model.Undo());
}

GAFEditorOperationResult GameplayActionAuthoringBridge::Redo(const std::string& sourcePath)
{
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(sourcePath, model, error)) return { false, std::move(error), {} };
	return OperationResult(model, model.Redo());
}

GAFEditorOperationResult GameplayActionAuthoringBridge::Revert(const std::string& sourcePath)
{
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(sourcePath, model, error)) return { false, std::move(error), {} };
	return OperationResult(model, VansAssetDocumentEditService::RevertToSaved(
		model.Document()->sourceDocument));
}

GAFEditorOperationResult GameplayActionAuthoringBridge::Save(
	Vans::IVansAuthoringSaveHost& saveHost,
	const std::string& sourcePath)
{
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(sourcePath, model, error)) return { false, std::move(error), {} };
	const VansAuthoringSaveResult save = saveHost.SaveAssetDocument(model.Document());
	GAFEditorOperationResult result;
	result.success = save.success;
	result.message = save.message;
	result.document = BuildSnapshot(model);
	return result;
}

GAFSemanticDiffResult GameplayActionAuthoringBridge::Diff(
	const std::string& sourcePath,
	const std::string& baselineCanonicalJson)
{
	GAFSemanticDiffResult result;
	VansGameplayAssetEditorModel model;
	std::string error;
	if (!OpenModel(sourcePath, model, error))
	{
		result.message = std::move(error);
		return result;
	}
	try
	{
		const VansSerializedValue baseline = DecodeSerializedValueJson(
			nlohmann::ordered_json::parse(baselineCanonicalJson));
		for (const VansGameplaySemanticDiffEntry& source : model.DiffAgainst(baseline))
		{
			GAFSemanticDiffEntry entry;
			entry.fieldPath = source.path;
			if (source.kind == VansGameplaySemanticChangeKind::Added)
				entry.kind = GAFSemanticChangeKind::Added;
			else if (source.kind == VansGameplaySemanticChangeKind::Removed)
				entry.kind = GAFSemanticChangeKind::Removed;
			entry.before = ToEditorValue(source.before);
			entry.after = ToEditorValue(source.after);
			result.entries.push_back(std::move(entry));
		}
		result.success = true;
	}
	catch (const std::exception& exception)
	{
		result.message = exception.what();
	}
	return result;
}

GAFProjectConfigurationSnapshot GameplayActionAuthoringBridge::GetProjectConfiguration()
{
	GAFProjectConfigurationSnapshot result;
	auto& projectManager = VansProjectManager::Get();
	if (!projectManager.IsProjectLoaded())
	{
		result.message = "Open a project before editing GAF configuration";
		return result;
	}
	const VansGAFProjectConfiguration* active =
		projectManager.GetGAFProjectConfiguration();
	if (!active)
	{
		result.message = "GAF project configuration is unavailable in memory";
		return result;
	}
	const VansGAFProjectConfiguration& configuration = *active;
	const std::filesystem::path projectRoot = projectManager.GetProjectRootPath();
	result.available = true;
	result.settingsDirectory = (projectRoot / "ProjectSettings").string();
	result.defaultTagRoots = configuration.settings.defaultTagRoots;
	result.deterministicCook = configuration.settings.deterministicCook;
	result.stripEditorMetadata = configuration.settings.stripEditorMetadata;
	result.treatCookWarningsAsErrors = configuration.settings.treatCookWarningsAsErrors;
	result.templateDirectory = configuration.settings.templateDirectory;
	result.performance = configuration.settings.performance;
	result.allowedNodeTypes = Sorted(configuration.allowlist.nodeTypes);
	result.allowedModules = Sorted(configuration.allowlist.modules);
	result.allowedCapabilities = Sorted(configuration.allowlist.capabilities);
	result.allowedPolicies = Sorted(configuration.allowlist.policies);
	result.allowedGuards = Sorted(configuration.allowlist.guards);
	result.allowedDrivers = Sorted(configuration.allowlist.drivers);
	result.allowedSignals = Sorted(configuration.allowlist.signals);
	result.allowedValueTypes = Sorted(configuration.allowlist.valueTypes);
	std::vector<std::pair<std::string, std::string>> overrides(
		configuration.validation.severityOverrides.begin(),
		configuration.validation.severityOverrides.end());
	std::sort(overrides.begin(), overrides.end());
	for (const auto& entry : overrides) result.severityOverrides.push_back({ entry.first, entry.second });
	result.saveBlockingCodes = Sorted(configuration.validation.saveBlockingCodes);
	result.cookBlockingCodes = Sorted(configuration.validation.cookBlockingCodes);
	result.ciBlockingCodes = Sorted(configuration.validation.ciBlockingCodes);
	std::vector<std::string> templateNames;
	for (const auto& entry : configuration.templates) templateNames.push_back(entry.first);
	std::sort(templateNames.begin(), templateNames.end());
	for (const std::string& name : templateNames)
		result.templates.push_back({ name, ToEditorValue(configuration.templates.at(name)) });
	return result;
}

std::vector<std::string> GameplayActionAuthoringBridge::GetTagCatalog()
{
	std::unordered_set<std::string> unique;
	for (const VansAssetRecord& record : VansProjectManager::Get().EnumerateAssetRecords())
	{
		if (record.type != VansAssetType::GameplayTagTree ||
			record.state == VansAssetState::Missing) continue;
		const std::filesystem::path path = !record.authoringPath.empty()
			? record.authoringPath : record.sourcePath;
		if (path.empty()) continue;
		VansGameplayAssetEditorModel model;
		std::string error;
		if (!model.Open(path, error)) continue;
		const VansSerializedValue root = model.Snapshot();
		const VansSerializedValue* tags = FindObjectField(root, "tags");
		if (!tags || tags->kind != VansSerializedValue::Kind::Array) continue;
		for (const VansSerializedValue& tag : tags->arrayItems)
		{
			const std::string name = ReadSerializedStringField(tag, "name");
			if (!name.empty()) unique.insert(name);
		}
	}
	std::vector<std::string> result(unique.begin(), unique.end());
	std::sort(result.begin(), result.end());
	return result;
}

GAFProjectConfigurationResult GameplayActionAuthoringBridge::ApplyProjectConfiguration(
	const GAFProjectConfigurationSnapshot& source)
{
	GAFProjectConfigurationResult result;
	auto& projectManager = VansProjectManager::Get();
	if (!projectManager.IsProjectLoaded())
	{
		result.message = "Open a project before editing GAF configuration";
		return result;
	}
	if (HasEmptyOrDuplicate(source.defaultTagRoots) ||
		HasEmptyOrDuplicate(source.allowedNodeTypes) || HasEmptyOrDuplicate(source.allowedModules) ||
		HasEmptyOrDuplicate(source.allowedCapabilities) || HasEmptyOrDuplicate(source.allowedPolicies) ||
		HasEmptyOrDuplicate(source.allowedGuards) || HasEmptyOrDuplicate(source.allowedDrivers) ||
		HasEmptyOrDuplicate(source.allowedSignals) || HasEmptyOrDuplicate(source.allowedValueTypes) ||
		HasEmptyOrDuplicate(source.saveBlockingCodes) || HasEmptyOrDuplicate(source.cookBlockingCodes) ||
		HasEmptyOrDuplicate(source.ciBlockingCodes))
	{
		result.message = "GAF project lists contain an empty or duplicate entry";
		return result;
	}
	// 保留当前内存配置，只替换编辑器实际暴露的字段。
	const auto* active = projectManager.GetGAFProjectConfiguration();
	VansGAFProjectConfiguration configuration = active ? *active : VansGAFProjectConfiguration{};
	configuration.settings.defaultTagRoots = source.defaultTagRoots;
	configuration.settings.deterministicCook = source.deterministicCook;
	configuration.settings.stripEditorMetadata = source.stripEditorMetadata;
	configuration.settings.treatCookWarningsAsErrors = source.treatCookWarningsAsErrors;
	configuration.settings.templateDirectory = source.templateDirectory;
	configuration.settings.performance = source.performance;
	configuration.allowlist.nodeTypes = { source.allowedNodeTypes.begin(), source.allowedNodeTypes.end() };
	configuration.allowlist.modules = { source.allowedModules.begin(), source.allowedModules.end() };
	configuration.allowlist.capabilities = { source.allowedCapabilities.begin(), source.allowedCapabilities.end() };
	configuration.allowlist.policies = { source.allowedPolicies.begin(), source.allowedPolicies.end() };
	configuration.allowlist.guards = { source.allowedGuards.begin(), source.allowedGuards.end() };
	configuration.allowlist.drivers = { source.allowedDrivers.begin(), source.allowedDrivers.end() };
	configuration.allowlist.signals = { source.allowedSignals.begin(), source.allowedSignals.end() };
	configuration.allowlist.valueTypes = { source.allowedValueTypes.begin(), source.allowedValueTypes.end() };
	configuration.validation.severityOverrides.clear();
	for (const GAFNamedString& entry : source.severityOverrides)
	{
		if (entry.name.empty() ||
			!configuration.validation.severityOverrides.emplace(entry.name, entry.value).second)
		{
			result.message = "GAF severity overrides contain an empty or duplicate code";
			return result;
		}
	}
	configuration.validation.saveBlockingCodes = { source.saveBlockingCodes.begin(), source.saveBlockingCodes.end() };
	configuration.validation.cookBlockingCodes = { source.cookBlockingCodes.begin(), source.cookBlockingCodes.end() };
	configuration.validation.ciBlockingCodes = { source.ciBlockingCodes.begin(), source.ciBlockingCodes.end() };
	configuration.templates.clear();
	for (const GAFProjectTemplateSnapshot& sourceTemplate : source.templates)
	{
		if (sourceTemplate.assetKind.empty() || configuration.templates.count(sourceTemplate.assetKind) != 0)
		{
			result.message = "GAF templates contain an empty or duplicate asset kind";
			return result;
		}
		VansSerializedValue document;
		std::string error;
		if (!FromEditorValue(sourceTemplate.document, document, error) ||
			document.kind != VansSerializedValue::Kind::Object)
		{
			result.message = "GAF template " + sourceTemplate.assetKind + " is invalid: " + error;
			return result;
		}
		configuration.templates.emplace(sourceTemplate.assetKind, std::move(document));
	}
	std::string error;
	if (!projectManager.SetGAFProjectConfiguration(configuration, error))
	{
		result.message = std::move(error);
		return result;
	}
	result.configuration = GetProjectConfiguration();
	result.success = result.configuration.available;
	result.message = result.success
		? "GAF project configuration applied in memory; save the project to write it to disk"
		: result.configuration.message;
	return result;
}
}
