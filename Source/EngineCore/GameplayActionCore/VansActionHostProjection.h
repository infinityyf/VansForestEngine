#pragma once

#include "VansActionHost.h"

// ActionHost 实现内部的不可变投影；Host 仍拥有 Spec、Instance 与资源账本。
namespace Vans
{
enum class VansRuntimeRequirementKind : std::uint8_t
{
	Attribute,
	PrimaryTarget,
	TargetData,
	Service
};

enum class VansRuntimeRequirementComparison : std::uint8_t
{
	Less,
	LessOrEqual,
	Equal,
	NotEqual,
	GreaterOrEqual,
	Greater
};

struct VansRuntimeRequirement
{
	VansRuntimeRequirementKind kind = VansRuntimeRequirementKind::Attribute;
	VansAttributeId attribute;
	VansRuntimeRequirementComparison comparison =
		VansRuntimeRequirementComparison::GreaterOrEqual;
	double value = 0.0;
	std::uint32_t minimumTargets = 1;
	VansActionServiceId service;
};

struct VansRuntimeCost
{
	VansAttributeId attribute;
	double amount = 0.0;
	bool attributeCost = true;
	std::string externalOperation;
	std::string resource;
	VansSerializedValue payload = VansSerializedValue::Object({});
};

struct VansRuntimeCooldown
{
	double durationSeconds = 0.0;
	VansGameplayTagId tag;
};

struct VansRuntimeEffect
{
	VansEffectId effect;
	bool removeOnEnd = false;
	std::unordered_map<VansActionFieldId, double> setByCaller;
};

enum class VansRuntimeTransitionTrigger : std::uint8_t
{
	Event,
	Input,
	Completed,
	Failed
};

struct VansRuntimeTransitionRule
{
	std::string name;
	VansRuntimeTransitionTrigger trigger = VansRuntimeTransitionTrigger::Event;
	VansActionFieldId event;
	std::string inputBinding;
	VansActionId targetAction;
	double minimumTimeSeconds = 0.0;
	double maximumTimeSeconds = -1.0;
	std::int32_t priority = 0;
	bool consumeTrigger = false;
	bool cancelSource = true;
	VansGameplayTagQuery requirements;
	VansSerializedValue contextPatch = VansSerializedValue::Object({});
};

struct VansRuntimeInputBufferPolicy
{
	bool enabled = false;
	double durationSeconds = 0.0;
	std::uint32_t maximumEntries = 1;
};

struct VansRuntimeFailureFallback
{
	VansActionId action;
	std::vector<VansActionError> errors;
	VansSerializedValue contextPatch = VansSerializedValue::Object({});
};

struct VansActionRuntimeProjection
{
	VansGameplayTagQuery activationRequirements;
	VansGameplayTagQuery blockedByTags;
	VansTargetingPolicyId targetingPolicy;
	std::vector<VansRuntimeRequirement> commitRequirements;
	std::vector<VansRuntimeCost> costs;
	std::vector<VansRuntimeCooldown> cooldowns;
	std::vector<VansGameplayTagId> runningTags;
	std::vector<VansRuntimeEffect> effects;
	std::vector<VansCueId> cues;
	std::vector<VansActionServiceId> requiredServices;
	std::vector<VansRuntimeTransitionRule> transitionRules;
	VansRuntimeInputBufferPolicy inputBuffer;
	VansRuntimeFailureFallback failureFallback;
};

namespace ActionHostDetail
{
struct VansResolvedActionGrantConfiguration
{
	double level = 1.0;
	std::string inputBinding;
	std::vector<VansGameplayTagId> dynamicTags;
	std::int32_t charges = -1;
	VansActionGrantPersistence persistence = VansActionGrantPersistence::OwnerLifetime;
};

bool ResolveGrantConfiguration(
	const VansActionGrantDesc& desc,
	const VansGameplayTagDictionary* tags,
	VansResolvedActionGrantConfiguration& result,
	std::string& error);

bool BuildActionRuntimeProjection(
	const VansCompiledActionDefinition& definition,
	std::shared_ptr<const VansActionRuntimeProjection>& output,
	std::string& error);

std::vector<std::string> RuntimeStringArray(const VansSerializedValue* value);
}
}
