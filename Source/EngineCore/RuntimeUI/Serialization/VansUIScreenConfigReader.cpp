#include "VansUIScreenConfigReader.h"

#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <algorithm>
#include <utility>

namespace VansRuntime
{
	namespace
	{
		VansUIScreenLayer ParseLayer(const std::string& value)
		{
			if (value == "WorldSpaceUI") return VansUIScreenLayer::WorldSpaceUI;
			if (value == "HUD") return VansUIScreenLayer::HUD;
			if (value == "ModalDim") return VansUIScreenLayer::ModalDim;
			if (value == "Modal") return VansUIScreenLayer::Modal;
			if (value == "Tooltip") return VansUIScreenLayer::Tooltip;
			if (value == "Toast") return VansUIScreenLayer::Toast;
			if (value == "DebugUI") return VansUIScreenLayer::DebugUI;
			return VansUIScreenLayer::Screen;
		}

		VansUIInputMode ReadInputMode(const Vans::VansSerializedValue& policy, const char* field,
			std::vector<std::string>& diagnostics)
		{
			const auto* item = Vans::FindObjectField(policy, field);
			if (!item)
				return VansUIInputMode::PassThrough;

			if (item->kind == Vans::VansSerializedValue::Kind::String)
			{
				const auto& value = item->stringValue;
				if (value == "PassThrough") return VansUIInputMode::PassThrough;
				if (value == "ConsumeIfHit") return VansUIInputMode::ConsumeIfHit;
				if (value == "Exclusive") return VansUIInputMode::Exclusive;
				if (value == "Modal") return VansUIInputMode::Modal;
			}
			diagnostics.push_back(std::string("Unsupported UI input mode: inputPolicy.") + field);
			return VansUIInputMode::PassThrough;
		}

		std::string ReadGuidReference(const Vans::VansSerializedValue& root, const char* fieldName)
		{
			const Vans::VansSerializedValue* field = Vans::FindObjectField(root, fieldName);
			if (!field || field->kind != Vans::VansSerializedValue::Kind::Object)
				return {};
			return Vans::ReadSerializedStringField(*field, "guid");
		}

		void ReadGuidReferenceArray(const Vans::VansSerializedValue& root, const char* fieldName,
			std::vector<std::string>& out, std::vector<std::string>& diagnostics)
		{
			const auto* field = Vans::FindObjectField(root, fieldName);
			if (!field)
				return;
			if (field->kind != Vans::VansSerializedValue::Kind::Array)
			{
				diagnostics.push_back(std::string("UI screen reference list must be an array: ") + fieldName);
				return;
			}
			for (std::size_t i = 0; i < field->arrayItems.size(); ++i)
			{
				const auto& item = field->arrayItems[i];
				const std::string guid = Vans::ReadSerializedStringField(item, "guid");
				if (guid.empty())
					diagnostics.push_back(std::string("UI screen reference requires a GUID: ") +
						fieldName + "/" + std::to_string(i));
				else
					out.push_back(guid);
			}
		}

		void ReadStringArray(const Vans::VansSerializedValue& root, const char* fieldName, std::vector<std::string>& out)
		{
			const Vans::VansSerializedValue* field = Vans::FindObjectField(root, fieldName);
			if (!field || field->kind != Vans::VansSerializedValue::Kind::Array)
				return;
			for (const Vans::VansSerializedValue& item : field->arrayItems)
				if (item.kind == Vans::VansSerializedValue::Kind::String) out.push_back(item.stringValue);
		}

		VansUIVariant ReadVariant(const Vans::VansSerializedValue& value)
		{
			switch (value.kind)
			{
			case Vans::VansSerializedValue::Kind::Bool:
				return VansUIVariant(value.boolValue);
			case Vans::VansSerializedValue::Kind::Int:
				return VansUIVariant(value.intValue);
			case Vans::VansSerializedValue::Kind::Float:
				return VansUIVariant(value.floatValue);
			case Vans::VansSerializedValue::Kind::String:
				return VansUIVariant(value.stringValue);
			case Vans::VansSerializedValue::Kind::Array:
			{
				VansUIVariantArray result;
				result.reserve(value.arrayItems.size());
				for (const Vans::VansSerializedValue& item : value.arrayItems)
					result.push_back(ReadVariant(item));
				return VansUIVariant(std::move(result));
			}
			case Vans::VansSerializedValue::Kind::Object:
			{
				VansUIVariantMap result;
				for (const auto& [name, field] : value.objectFields)
					result.emplace(name, ReadVariant(field));
				return VansUIVariant(std::move(result));
			}
			case Vans::VansSerializedValue::Kind::Null:
			default:
				return VansUIVariant();
			}
		}

	}

	bool VansUIScreenConfigReader::Read(
		const Vans::VansSerializedValue& root,
		VansUIScreenConfig& config,
		std::vector<std::string>& diagnostics)
	{
		if (root.kind != Vans::VansSerializedValue::Kind::Object)
		{
			diagnostics.push_back("UI screen config root must be an object.");
			return false;
		}

		config.schemaVersion = static_cast<std::uint32_t>(
			std::max<std::int64_t>(1, Vans::ReadSerializedIntField(root, "schemaVersion", 1)));
		config.guid = Vans::ReadSerializedStringField(root, "guid");
		config.name = Vans::ReadSerializedStringField(root, "name");
		config.xamlAssetGuid = ReadGuidReference(root, "xaml");
		config.layer = ParseLayer(Vans::ReadSerializedStringField(root, "layer", "Screen"));
		config.zOrder = static_cast<std::int32_t>(Vans::ReadSerializedIntField(root, "zOrder", 0));

		if (const Vans::VansSerializedValue* inputPolicy = Vans::FindObjectField(root, "inputPolicy");
			inputPolicy && inputPolicy->kind == Vans::VansSerializedValue::Kind::Object)
		{
			config.inputPolicy.mouse = ReadInputMode(*inputPolicy, "mouse", diagnostics);
			config.inputPolicy.keyboard = ReadInputMode(*inputPolicy, "keyboard", diagnostics);
			config.inputPolicy.gamepad = ReadInputMode(*inputPolicy, "gamepad", diagnostics);
			config.inputPolicy.touch = ReadInputMode(*inputPolicy, "touch", diagnostics);
		}
		else if (Vans::FindObjectField(root, "inputPolicy"))
			diagnostics.push_back("UI screen inputPolicy must be an object.");

		ReadGuidReferenceArray(root, "themes", config.themeAssetGuids, diagnostics);
		ReadGuidReferenceArray(root, "tokens", config.tokenAssetGuids, diagnostics);
		ReadGuidReferenceArray(root, "localization", config.localizationAssetGuids, diagnostics);
		ReadStringArray(root, "dependencies", config.dependencies);

		if (const Vans::VansSerializedValue* viewModel = Vans::FindObjectField(root, "viewModel");
			viewModel && viewModel->kind == Vans::VansSerializedValue::Kind::Object)
		{
			config.viewModel.type = Vans::ReadSerializedStringField(*viewModel, "type");
			config.viewModel.source = Vans::ReadSerializedStringField(*viewModel, "source");
			config.viewModel.factory = Vans::ReadSerializedStringField(*viewModel, "factory");
		}

		if (const Vans::VansSerializedValue* events = Vans::FindObjectField(root, "events");
			events && events->kind == Vans::VansSerializedValue::Kind::Array)
		{
			for (const Vans::VansSerializedValue& event : events->arrayItems)
			{
				if (event.kind != Vans::VansSerializedValue::Kind::Object)
				{
					diagnostics.push_back("UI screen event entry must be an object.");
					continue;
				}
				VansUIScreenEventBindingConfig binding;
				binding.source = Vans::ReadSerializedStringField(event, "source");
				binding.eventName = Vans::ReadSerializedStringField(event, "event");
				binding.action = Vans::ReadSerializedStringField(event, "action");
				if (const auto* params = Vans::FindObjectField(event, "params"))
				{
					if (params->kind != Vans::VansSerializedValue::Kind::Object)
						diagnostics.push_back("UI screen event params must be an object.");
					else
						binding.params = std::get<VansUIVariantMap>(ReadVariant(*params).value);
				}
				config.events.push_back(std::move(binding));
			}
		}

		else if (Vans::FindObjectField(root, "events"))
			diagnostics.push_back("UI screen events must be an array.");

		if (const Vans::VansSerializedValue* states = Vans::FindObjectField(root, "states");
			states && states->kind == Vans::VansSerializedValue::Kind::Array)
		{
			for (const Vans::VansSerializedValue& stateValue : states->arrayItems)
			{
				if (stateValue.kind != Vans::VansSerializedValue::Kind::Object)
				{
					diagnostics.push_back("UI screen state group must be an object.");
					continue;
				}

				VansUIScreenStateGroupConfig state;
				state.name = Vans::ReadSerializedStringField(stateValue, "name");
				state.defaultState = Vans::ReadSerializedStringField(stateValue, "default");
				ReadStringArray(stateValue, "values", state.values);
				config.states.push_back(std::move(state));
			}
		}

		if (const Vans::VansSerializedValue* animations = Vans::FindObjectField(root, "animations");
			animations && animations->kind == Vans::VansSerializedValue::Kind::Object)
		{
			for (const auto& [name, value] : animations->objectFields)
			{
				if (value.kind == Vans::VansSerializedValue::Kind::String)
					config.animations.emplace(name, value.stringValue);
			}
		}

		if (const Vans::VansSerializedValue* budget = Vans::FindObjectField(root, "performanceBudget");
			budget && budget->kind == Vans::VansSerializedValue::Kind::Object)
		{
			config.performanceBudget.maxDrawCalls = static_cast<std::uint32_t>(
				std::max<std::int64_t>(0, Vans::ReadSerializedIntField(*budget, "maxDrawCalls", config.performanceBudget.maxDrawCalls)));
			config.performanceBudget.maxTextureMemoryMB = static_cast<std::uint32_t>(
				std::max<std::int64_t>(0, Vans::ReadSerializedIntField(*budget, "maxTextureMemoryMB", config.performanceBudget.maxTextureMemoryMB)));
			if (const Vans::VansSerializedValue* maxLayoutMs = Vans::FindObjectField(*budget, "maxLayoutMs"))
			{
				config.performanceBudget.maxLayoutMs = Vans::ReadSerializedNumber(
					*maxLayoutMs,
					config.performanceBudget.maxLayoutMs);
			}
			config.performanceBudget.maxBindingUpdatesPerFrame = static_cast<std::uint32_t>(
				std::max<std::int64_t>(0, Vans::ReadSerializedIntField(*budget, "maxBindingUpdatesPerFrame", config.performanceBudget.maxBindingUpdatesPerFrame)));
			config.performanceBudget.maxAnimations = static_cast<std::uint32_t>(
				std::max<std::int64_t>(0, Vans::ReadSerializedIntField(*budget, "maxAnimations", config.performanceBudget.maxAnimations)));
		}

		if (config.guid.empty())
			diagnostics.push_back("UI screen config is missing required field: guid.");
		if (config.name.empty())
			diagnostics.push_back("UI screen config is missing required field: name.");
		if (config.xamlAssetGuid.empty())
			diagnostics.push_back("UI screen config is missing required field: xaml.");

		return diagnostics.empty();
	}
}
