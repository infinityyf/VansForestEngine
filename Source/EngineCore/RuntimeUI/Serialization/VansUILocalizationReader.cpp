#include "VansUILocalizationReader.h"

#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <algorithm>

namespace VansRuntime
{
	bool VansUILocalizationReader::Read(
		const Vans::VansSerializedValue& root,
		VansUILocalizationConfig& config,
		std::vector<std::string>& diagnostics)
	{
		using Kind = Vans::VansSerializedValue::Kind;
		if (root.kind != Kind::Object)
		{
			diagnostics.push_back("UI localization root must be an object.");
			return false;
		}

		config.schemaVersion = static_cast<std::uint32_t>(
			std::max<std::int64_t>(1, Vans::ReadSerializedIntField(root, "schemaVersion", 1)));
		config.locale = Vans::ReadSerializedStringField(root, "locale", "default");
		const auto* locale = Vans::FindObjectField(root, "locale");
		if (locale && locale->kind != Kind::String)
			diagnostics.push_back("UI localization locale must be text.");
		else if (config.locale.empty())
			diagnostics.push_back("UI localization locale must not be empty.");

		const auto* strings = Vans::FindObjectField(root, "strings");
		if (!strings || strings->kind != Kind::Object)
		{
			diagnostics.push_back("UI localization strings must be an object.");
			return false;
		}
		for (const auto& [key, value] : strings->objectFields)
		{
			if (key.empty())
				diagnostics.push_back("UI localization key must not be empty.");
			else if (value.kind != Kind::String)
				diagnostics.push_back("UI localization value must be text: " + key);
			else
				config.strings.emplace(key, value.stringValue);
		}
		if (config.strings.empty())
			diagnostics.push_back("UI localization strings must not be empty.");
		return diagnostics.empty();
	}
}
