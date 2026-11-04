#include "VansActionHostProjection.h"

#include "../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace Vans::ActionHostDetail
{
namespace
{
template <typename Tag>
VansStableId<Tag> RuntimeStableId(std::string_view name)
{
	return name.empty() ? VansStableId<Tag>{} : VansMakeStableId<Tag>(name);
}

std::string RuntimeReference(const VansSerializedValue* value)
{
	if (!value) return {};
	if (value->kind == VansSerializedValue::Kind::String) return value->stringValue;
	if (value->kind != VansSerializedValue::Kind::Object) return {};
	for (const char* field : { "stableId", "id", "guid", "path", "assetGuid", "assetPath" })
	{
		const std::string reference = ReadSerializedStringField(*value, field);
		if (!reference.empty()) return reference;
	}
	return {};
}

double RuntimeNumberField(
	const VansSerializedValue& object,
	const char* name,
	double fallback = 0.0)
{
	const VansSerializedValue* value = FindObjectField(object, name);
	return value ? ReadSerializedNumber(*value, fallback) : fallback;
}

VansGameplayTagQuery RuntimeTagQuery(const VansSerializedValue* value)
{
	VansGameplayTagQuery query;
	if (!value || value->kind != VansSerializedValue::Kind::Object) return query;
	for (const std::string& tag : RuntimeStringArray(FindObjectField(*value, "all")))
		query.all.push_back(RuntimeStableId<VansGameplayTagIdTag>(tag));
	for (const std::string& tag : RuntimeStringArray(FindObjectField(*value, "any")))
		query.any.push_back(RuntimeStableId<VansGameplayTagIdTag>(tag));
	for (const std::string& tag : RuntimeStringArray(FindObjectField(*value, "none")))
		query.none.push_back(RuntimeStableId<VansGameplayTagIdTag>(tag));
	query.exact = ReadSerializedBoolField(*value, "exact", false);
	return query;
}

VansRuntimeRequirementComparison RuntimeComparison(std::string_view value)
{
	if (value == "Less") return VansRuntimeRequirementComparison::Less;
	if (value == "LessOrEqual") return VansRuntimeRequirementComparison::LessOrEqual;
	if (value == "Equal") return VansRuntimeRequirementComparison::Equal;
	if (value == "NotEqual") return VansRuntimeRequirementComparison::NotEqual;
	if (value == "Greater") return VansRuntimeRequirementComparison::Greater;
	return VansRuntimeRequirementComparison::GreaterOrEqual;
}

VansRuntimeTransitionTrigger RuntimeTransitionTrigger(std::string_view value)
{
	if (value == "Input") return VansRuntimeTransitionTrigger::Input;
	if (value == "Completed") return VansRuntimeTransitionTrigger::Completed;
	if (value == "Failed") return VansRuntimeTransitionTrigger::Failed;
	return VansRuntimeTransitionTrigger::Event;
}

VansActionError RuntimeActionError(std::string_view value)
{
	if (value == "InvalidDefinition") return VansActionError::InvalidDefinition;
	if (value == "Rejected") return VansActionError::Rejected;
	if (value == "Dependency") return VansActionError::Dependency;
	if (value == "Timeout") return VansActionError::Timeout;
	if (value == "Cancelled") return VansActionError::Cancelled;
	if (value == "Resource") return VansActionError::Resource;
	if (value == "Budget") return VansActionError::Budget;
	if (value == "Internal") return VansActionError::Internal;
	return VansActionError::Execution;
}

}

std::vector<std::string> RuntimeStringArray(const VansSerializedValue* value)
{
	std::vector<std::string> result;
	if (!value || value->kind != VansSerializedValue::Kind::Array) return result;
	result.reserve(value->arrayItems.size());
	for (const VansSerializedValue& item : value->arrayItems)
	{
		const std::string text = RuntimeReference(&item);
		if (!text.empty()) result.push_back(text);
	}
	return result;
}

bool ResolveGrantConfiguration(
	const VansActionGrantDesc& desc,
	const VansGameplayTagDictionary* tags,
	VansResolvedActionGrantConfiguration& result,
	std::string& error)
{
	result = {};
	std::unordered_set<std::string> uniqueTypes;
	for (const VansCompiledActionRecord& extension : desc.extensions)
	{
		if (extension.type.empty() || extension.inputs.kind != VansSerializedValue::Kind::Object)
		{
			error = "Action grant extension is invalid";
			return false;
		}
		if (!uniqueTypes.insert(extension.type).second)
		{
			error = "Action grant extension type is duplicated: " + extension.type;
			return false;
		}
		if (extension.type == "Core.Level")
			result.level = RuntimeNumberField(extension.inputs, "value", 1.0);
		else if (extension.type == "Gameplay.Input.Binding")
			result.inputBinding = ReadSerializedStringField(extension.inputs, "binding");
		else if (extension.type == "Gameplay.Tags.Dynamic")
		{
			for (const std::string& tagName :
				RuntimeStringArray(FindObjectField(extension.inputs, "tags")))
			{
				const std::optional<VansGameplayTagId> tag =
					tags ? tags->FindId(tagName) : std::nullopt;
				if (!tag)
				{
					error = "Action grant dynamic Tag is unresolved: " + tagName;
					return false;
				}
				result.dynamicTags.push_back(*tag);
			}
		}
		else if (extension.type == "Gameplay.Charges")
			result.charges = static_cast<std::int32_t>(
				ReadSerializedIntField(extension.inputs, "count", -1));
		else if (extension.type == "Core.Grant.Lifetime")
		{
			const std::string policy =
				ReadSerializedStringField(extension.inputs, "policy", "OwnerLifetime");
			if (policy == "Transient")
				result.persistence = VansActionGrantPersistence::Transient;
			else if (policy == "Persistent")
				result.persistence = VansActionGrantPersistence::Persistent;
			else if (policy != "OwnerLifetime")
			{
				error = "Action grant lifetime policy is invalid: " + policy;
				return false;
			}
		}
	}
	if (!std::isfinite(result.level) || result.level <= 0.0 || result.charges < -1)
	{
		error = "Action grant extension values are invalid";
		return false;
	}
	return true;
}

bool BuildActionRuntimeProjection(
	const VansCompiledActionDefinition& definition,
	std::shared_ptr<const VansActionRuntimeProjection>& output,
	std::string& error)
{
	auto projection = std::make_shared<VansActionRuntimeProjection>();
	for (const std::string& capability : definition.program.capabilities)
		projection->requiredServices.push_back(
			RuntimeStableId<VansActionServiceIdTag>(capability));
	for (const VansCompiledActionRecord& guard : definition.program.activate.guards)
	{
		if (guard.type == "Gameplay.Tags.Require")
			projection->activationRequirements = RuntimeTagQuery(
				FindObjectField(guard.inputs, "query"));
		else if (guard.type == "Gameplay.Tags.Block")
			projection->blockedByTags = RuntimeTagQuery(
				FindObjectField(guard.inputs, "query"));
	}
	for (const VansCompiledActionRecord& operation : definition.program.activate.operations)
		if (operation.type == "Gameplay.Targeting.Resolve")
			projection->targetingPolicy = RuntimeStableId<VansTargetingPolicyIdTag>(
				RuntimeReference(FindObjectField(operation.inputs, "asset")));
	for (const VansCompiledActionRecord& guard : definition.program.commit.guards)
	{
		VansRuntimeRequirement requirement;
		if (guard.type == "Gameplay.Attributes.Compare")
		{
			requirement.kind = VansRuntimeRequirementKind::Attribute;
			requirement.attribute = RuntimeStableId<VansAttributeIdTag>(
				ReadSerializedStringField(guard.inputs, "attribute"));
			requirement.comparison = RuntimeComparison(
				ReadSerializedStringField(guard.inputs, "comparison", "GreaterOrEqual"));
			requirement.value = RuntimeNumberField(guard.inputs, "value", 0.0);
		}
		else if (guard.type == "Core.Target.MinimumCount")
		{
			requirement.kind = VansRuntimeRequirementKind::TargetData;
			requirement.minimumTargets = static_cast<std::uint32_t>((std::max<std::int64_t>)(
				1, ReadSerializedIntField(guard.inputs, "minimumTargets", 1)));
		}
		else if (guard.type == "Core.Target.PrimaryRequired")
			requirement.kind = VansRuntimeRequirementKind::PrimaryTarget;
		else if (guard.type == "Core.Capability.Available")
		{
			requirement.kind = VansRuntimeRequirementKind::Service;
			requirement.service = RuntimeStableId<VansActionServiceIdTag>(
				ReadSerializedStringField(guard.inputs, "capability"));
		}
		else continue;
		projection->commitRequirements.push_back(requirement);
	}
	for (const VansCompiledActionRecord& operation : definition.program.commit.operations)
	{
		if (operation.type == "Gameplay.Attributes.Consume" ||
			operation.type == "Core.ExternalCost.Commit")
		{
			VansRuntimeCost cost;
			cost.attributeCost = operation.type == "Gameplay.Attributes.Consume";
			cost.externalOperation = ReadSerializedStringField(
				operation.inputs, "operation");
			cost.attribute = RuntimeStableId<VansAttributeIdTag>(
				ReadSerializedStringField(operation.inputs, "attribute"));
			cost.amount = RuntimeNumberField(operation.inputs, "amount", 0.0);
			cost.resource = ReadSerializedStringField(operation.inputs, "resource");
			if (const VansSerializedValue* payload = FindObjectField(operation.inputs, "payload"))
				cost.payload = *payload;
			projection->costs.push_back(std::move(cost));
		}
		else if (operation.type == "Gameplay.Cooldown.Apply")
			projection->cooldowns.push_back({
				RuntimeNumberField(operation.inputs, "duration", 0.0),
				RuntimeStableId<VansGameplayTagIdTag>(
					ReadSerializedStringField(operation.inputs, "tag")) });
		else if (operation.type == "Gameplay.Tags.Grant")
			for (const std::string& tag : RuntimeStringArray(
				FindObjectField(operation.inputs, "tags")))
				projection->runningTags.push_back(
					RuntimeStableId<VansGameplayTagIdTag>(tag));
		else if (operation.type == "Gameplay.Effects.Apply")
		{
			const std::string reference = RuntimeReference(
				FindObjectField(operation.inputs, "asset"));
			if (!reference.empty())
			{
				VansRuntimeEffect effect;
				effect.effect = RuntimeStableId<VansEffectIdTag>(reference);
				effect.removeOnEnd = ReadSerializedBoolField(
					operation.inputs, "removeOnEnd", false);
				if (!VansDecodeEffectSetByCaller(
					FindObjectField(operation.inputs, "setByCaller"),
					effect.setByCaller, error)) return false;
				projection->effects.push_back(std::move(effect));
			}
		}
	}
	for (const VansCompiledActionRecord& operation : definition.program.execute.operations)
		if (operation.type == "Gameplay.Cue.Emit")
			for (const std::string& cue : RuntimeStringArray(
				FindObjectField(operation.inputs, "assets")))
				projection->cues.push_back(RuntimeStableId<VansCueIdTag>(cue));
	for (const VansCompiledActionRecord& policy : definition.program.policies)
	{
		if (policy.type == "Core.Policy.InputBuffer")
		{
			projection->inputBuffer.enabled =
				ReadSerializedBoolField(policy.inputs, "enabled", false);
			projection->inputBuffer.durationSeconds =
				RuntimeNumberField(policy.inputs, "duration", 0.0);
			projection->inputBuffer.maximumEntries = static_cast<std::uint32_t>(
				(std::max<std::int64_t>)(1,
					ReadSerializedIntField(policy.inputs, "maximumEntries", 1)));
		}
		else if (policy.type == "Core.Policy.Failure")
		{
			projection->failureFallback.action = RuntimeStableId<VansActionIdTag>(
				RuntimeReference(FindObjectField(policy.inputs, "action")));
			for (const std::string& name : RuntimeStringArray(
				FindObjectField(policy.inputs, "errors")))
				projection->failureFallback.errors.push_back(RuntimeActionError(name));
			if (const VansSerializedValue* patch = FindObjectField(policy.inputs, "contextPatch"))
				projection->failureFallback.contextPatch = *patch;
		}
	}
	for (const VansCompiledActionRecord& transition : definition.program.transitions)
	{
		const bool combo = transition.type == "Core.Transition.Combo";
		if (!combo && transition.type != "Core.Transition.Rule") continue;
		VansRuntimeTransitionRule rule;
		rule.name = ReadSerializedStringField(
			transition.inputs, "name", combo ? "Combo" : "Transition");
		rule.trigger = combo ? VansRuntimeTransitionTrigger::Input : RuntimeTransitionTrigger(
			ReadSerializedStringField(transition.inputs, "trigger", "Event"));
		rule.event = RuntimeStableId<VansActionFieldIdTag>(
			ReadSerializedStringField(transition.inputs, "event"));
		rule.inputBinding = ReadSerializedStringField(transition.inputs, "input");
		rule.targetAction = RuntimeStableId<VansActionIdTag>(
			RuntimeReference(FindObjectField(transition.inputs, "target")));
		rule.minimumTimeSeconds = RuntimeNumberField(
			transition.inputs, combo ? "openTime" : "minimumTime", 0.0);
		rule.maximumTimeSeconds = RuntimeNumberField(
			transition.inputs, combo ? "closeTime" : "maximumTime", -1.0);
		rule.priority = static_cast<std::int32_t>(
			ReadSerializedIntField(transition.inputs, "priority", 0));
		rule.consumeTrigger = ReadSerializedBoolField(transition.inputs, "consume", false);
		rule.cancelSource = ReadSerializedBoolField(transition.inputs, "cancelSource", true);
		rule.requirements = RuntimeTagQuery(FindObjectField(transition.inputs, "requirements"));
		if (const VansSerializedValue* patch = FindObjectField(transition.inputs, "contextPatch"))
			rule.contextPatch = *patch;
		projection->transitionRules.push_back(std::move(rule));
	}
	std::stable_sort(projection->transitionRules.begin(), projection->transitionRules.end(),
		[](const VansRuntimeTransitionRule& left, const VansRuntimeTransitionRule& right)
		{ return left.priority > right.priority; });

	for (const VansRuntimeRequirement& requirement : projection->commitRequirements)
		if ((requirement.kind == VansRuntimeRequirementKind::Attribute &&
			(!requirement.attribute || !std::isfinite(requirement.value))) ||
			(requirement.kind == VansRuntimeRequirementKind::Service && !requirement.service))
		{
			error = "Action runtime requirement is invalid";
			return false;
		}
	for (const VansRuntimeCost& cost : projection->costs)
		if (!std::isfinite(cost.amount) || cost.amount < 0.0 ||
			(cost.attributeCost ? !cost.attribute : cost.resource.empty()) ||
			cost.payload.kind != VansSerializedValue::Kind::Object)
		{
			error = "Action runtime cost is invalid";
			return false;
		}
	for (const VansRuntimeCooldown& cooldown : projection->cooldowns)
		if (!std::isfinite(cooldown.durationSeconds) || cooldown.durationSeconds <= 0.0)
		{
			error = "Action runtime cooldown is invalid";
			return false;
		}
	std::unordered_set<std::string> transitionNames;
	for (const VansRuntimeTransitionRule& rule : projection->transitionRules)
	{
		const bool triggerValid =
			(rule.trigger != VansRuntimeTransitionTrigger::Event || rule.event) &&
			(rule.trigger != VansRuntimeTransitionTrigger::Input || !rule.inputBinding.empty());
		if (rule.name.empty() || !transitionNames.insert(rule.name).second ||
			!rule.targetAction || !triggerValid || !std::isfinite(rule.minimumTimeSeconds) ||
			!std::isfinite(rule.maximumTimeSeconds) || rule.minimumTimeSeconds < 0.0 ||
			(rule.maximumTimeSeconds >= 0.0 &&
				rule.maximumTimeSeconds < rule.minimumTimeSeconds) ||
			rule.contextPatch.kind != VansSerializedValue::Kind::Object)
		{
			error = "Action runtime transition record is invalid";
			return false;
		}
	}
	if (!std::isfinite(projection->inputBuffer.durationSeconds) ||
		projection->inputBuffer.durationSeconds < 0.0 ||
		projection->inputBuffer.maximumEntries == 0 ||
		(projection->inputBuffer.enabled && projection->inputBuffer.durationSeconds <= 0.0))
	{
		error = "Action runtime input buffer policy is invalid";
		return false;
	}
	if (projection->failureFallback.action &&
		projection->failureFallback.contextPatch.kind != VansSerializedValue::Kind::Object)
	{
		error = "Action runtime failure fallback is invalid";
		return false;
	}
	output = std::move(projection);
	return true;
}

}
