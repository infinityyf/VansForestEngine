#pragma once

#include "AssetTypes.h"
#include "EditorMathDTOs.h"
#include "../../GameplayActionSchema/VansGAFPerformanceBudget.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	enum class GAFEditorValueKind
	{
		Null,
		Bool,
		Int,
		Float,
		String,
		Array,
		Object,
		Json
	};

	struct GAFEditorValue
	{
		GAFEditorValueKind kind = GAFEditorValueKind::Null;
		bool boolValue = false;
		std::int64_t intValue = 0;
		double floatValue = 0.0;
		std::string stringValue;
		std::string canonicalJson;
	};

	enum class GAFEditorPropertyKind
	{
		Bool,
		Int,
		Float,
		String,
		Enum,
		Object,
		Array,
		Tag,
		TagQuery,
		AssetReference,
		Payload,
		Graph,
		Vec2,
		Vec3,
		Vec4,
		Quaternion,
		Color,
		Map,
		EntityBinding,
		ComponentBinding
	};

	enum class GAFEditorDiagnosticSeverity { Info, Warning, Error, Fatal };

	struct GAFEditorDiagnostic
	{
		GAFEditorDiagnosticSeverity severity = GAFEditorDiagnosticSeverity::Info;
		std::string code;
		std::string message;
		std::string fieldPath;
	};

	struct GAFEditorFieldSnapshot
	{
		std::uint64_t fieldId = 0;
		std::string path;
		std::string displayName;
		std::string group;
		std::string description;
		std::string unit;
		GAFEditorPropertyKind kind = GAFEditorPropertyKind::String;
		GAFEditorValue value;
		bool exists = false;
		bool visible = true;
		bool enabled = true;
		bool required = false;
		bool deprecated = false;
		bool readOnly = false;
		std::size_t arraySize = 0;
		bool hasMinimum = false;
		bool hasMaximum = false;
		double minimum = 0.0;
		double maximum = 0.0;
		double step = 0.0;
		bool hasStep = false;
		std::vector<std::string> enumValues;
		std::vector<AssetType> allowedAssetTypes;
		bool hasArrayElement = false;
		GAFEditorPropertyKind arrayElementKind = GAFEditorPropertyKind::Object;
		GAFEditorValue arrayElementDefault;
		bool isArrayElement = false;
		bool canReset = true;
		bool registeredInputs = false;
		std::size_t arrayIndex = 0;
		std::vector<GAFEditorFieldSnapshot> children;
		std::vector<GAFEditorDiagnostic> diagnostics;
	};

	struct GAFGraphPinSnapshot
	{
		std::string name;
		std::string dataType;
		bool input = false;
		bool multiple = false;
	};

	struct GAFGraphPropertySnapshot
	{
		std::string name;
		std::string displayName;
		GAFEditorPropertyKind kind = GAFEditorPropertyKind::String;
		GAFEditorValue defaultValue;
		bool required = false;
		bool hasMinimum = false;
		bool hasMaximum = false;
		double minimum = 0.0;
		double maximum = 0.0;
		std::vector<AssetType> allowedAssetTypes;
	};

	struct GAFGraphNodeTypeSnapshot
	{
		std::string type;
		std::string displayName;
		std::string category;
		std::string nodeKind;
		bool allowed = true;
		std::vector<GAFGraphPinSnapshot> pins;
		std::vector<GAFGraphPropertySnapshot> properties;
	};

	struct GAFGraphNodePropertyValueSnapshot
	{
		std::string name;
		GAFEditorValue value;
	};

	struct GAFGraphNodeSnapshot
	{
		std::size_t index = 0;
		std::string guid;
		std::string type;
		std::string nodeKind;
		double x = 0.0;
		double y = 0.0;
		GAFEditorValue properties;
		std::vector<GAFGraphNodePropertyValueSnapshot> propertyValues;
	};

	struct GAFGraphEdgeSnapshot
	{
		std::size_t index = 0;
		std::string from;
		std::string output;
		std::string to;
		std::int32_t order = 0;
	};

	struct GAFGraphSnapshot
	{
		bool available = false;
		std::string entryNode;
		std::vector<GAFGraphNodeSnapshot> nodes;
		std::vector<GAFGraphEdgeSnapshot> edges;
	};

	struct GAFEditorDocumentSnapshot
	{
		bool success = false;
		std::string sourcePath;
		AssetType assetType = AssetType::Unknown;
		std::string assetKind;
		std::uint64_t contentHash = 0;
		bool dirty = false;
		bool canUndo = false;
		bool canRedo = false;
		bool cookable = false;
		std::vector<std::string> dependencies;
		std::vector<GAFEditorFieldSnapshot> fields;
		std::vector<GAFEditorDiagnostic> diagnostics;
		GAFGraphSnapshot graph;
		std::string canonicalJson;
		std::string message;
	};

	struct GAFEditorFieldEditRequest
	{
		std::string sourcePath;
		std::string fieldPath;
		GAFEditorValue value;
	};

	enum class GAFEditorArrayOperation { Append, Insert, Duplicate, Remove, Move };

	struct GAFEditorArrayEditRequest
	{
		std::string sourcePath;
		std::string fieldPath;
		GAFEditorArrayOperation operation = GAFEditorArrayOperation::Append;
		std::size_t index = 0;
		std::size_t destinationIndex = 0;
		GAFEditorValue value;
	};

	struct GAFEditorOperationResult
	{
		bool success = false;
		std::string message;
		GAFEditorDocumentSnapshot document;
	};

	enum class GAFGraphEditOperation
	{
		AddNode,
		RemoveNode,
		MoveNode,
		Connect,
		Disconnect,
		SetEntryNode,
		SetNodeProperty
	};

	struct GAFGraphEditRequest
	{
		std::string sourcePath;
		GAFGraphEditOperation operation = GAFGraphEditOperation::AddNode;
		std::string nodeGuid;
		std::string nodeType;
		double x = 0.0;
		double y = 0.0;
		std::string fromNode;
		std::string outputPin;
		std::string toNode;
		std::int32_t order = 0;
		std::string propertyName;
		GAFEditorValue value;
	};

	enum class GAFSemanticChangeKind { Added, Removed, Modified };

	struct GAFSemanticDiffEntry
	{
		std::string fieldPath;
		GAFSemanticChangeKind kind = GAFSemanticChangeKind::Modified;
		GAFEditorValue before;
		GAFEditorValue after;
	};

	struct GAFSemanticDiffResult
	{
		bool success = false;
		std::vector<GAFSemanticDiffEntry> entries;
		std::string message;
	};

	struct GAFNamedString
	{
		std::string name;
		std::string value;
	};

	struct GAFProjectTemplateSnapshot
	{
		std::string assetKind;
		GAFEditorValue document;
	};

	struct GAFProjectConfigurationSnapshot
	{
		bool available = false;
		std::string settingsDirectory;
		std::vector<std::string> defaultTagRoots;
		bool deterministicCook = true;
		bool stripEditorMetadata = true;
		bool treatCookWarningsAsErrors = false;
		std::string templateDirectory;
		VansGAFPerformanceBudget performance;
		std::vector<std::string> allowedNodeTypes;
		std::vector<std::string> allowedModules;
		std::vector<std::string> allowedCapabilities;
		std::vector<std::string> allowedPolicies;
		std::vector<std::string> allowedGuards;
		std::vector<std::string> allowedDrivers;
		std::vector<std::string> allowedSignals;
		std::vector<std::string> allowedValueTypes;
		std::vector<GAFNamedString> severityOverrides;
		std::vector<std::string> saveBlockingCodes;
		std::vector<std::string> cookBlockingCodes;
		std::vector<std::string> ciBlockingCodes;
		std::vector<GAFProjectTemplateSnapshot> templates;
		std::string message;
	};

	struct GAFProjectConfigurationResult
	{
		bool success = false;
		std::string message;
		GAFProjectConfigurationSnapshot configuration;
	};

	struct GAFDebugNamedValue
	{
		std::string name;
		std::string value;
	};

	struct GAFDebugTaskSnapshot
	{
		std::string handle;
		std::string type;
		std::string name;
		std::string state;
		double elapsedSeconds = 0.0;
		double timeoutSeconds = 0.0;
	};

	struct GAFDebugResourceSnapshot
	{
		std::string handle;
		std::string type;
		std::string name;
		std::string dependency;
	};

	struct GAFDebugActionSnapshot
	{
		std::string handle;
		std::string actionId;
		std::string state;
		std::string endReason;
		std::string error;
		double elapsedSeconds = 0.0;
		std::string correlationId;
		std::string executor;
		std::vector<std::string> activeNodes;
		std::vector<std::string> waitingNodes;
		std::vector<std::string> targets;
		std::vector<GAFDebugNamedValue> variables;
		std::vector<GAFDebugTaskSnapshot> tasks;
		std::vector<GAFDebugResourceSnapshot> resources;
		std::vector<std::string> recentEvents;
		std::vector<std::string> trace;
	};

	struct GAFDebugHostSnapshot
	{
		std::string owner;
		bool enabled = false;
		std::size_t activeCueCount = 0;
		std::vector<GAFDebugNamedValue> tags;
		std::vector<GAFDebugNamedValue> attributes;
		std::vector<GAFDebugNamedValue> effects;
		std::vector<GAFDebugNamedValue> grants;
		std::vector<GAFDebugActionSnapshot> actions;
	};

	struct GAFCombatWindowDebugSnapshot
	{
		std::string owner;
		std::string window;
		bool active = false;
		Vec3 origin;
		Vec3 forward;
		Vec3 previousBase;
		Vec3 previousTip;
		Vec3 currentBase;
		Vec3 currentTip;
		float range = 0.0f;
		float halfAngleDegrees = 0.0f;
		float sweepRadius = 0.0f;
		std::size_t hitCount = 0;
	};

	struct GAFHurtBodyDebugSnapshot
	{
		std::string target;
		Vec3 center;
		float radius = 0.0f;
		float halfHeight = 0.0f;
		bool hit = false;
		Vec3 axis{ 1.0f, 0.0f, 0.0f };
		std::string region;
	};

	struct GAFCombatDebugSnapshot
	{
		bool available = false;
		std::vector<GAFCombatWindowDebugSnapshot> windows;
		std::vector<GAFHurtBodyDebugSnapshot> hurtBodies;
	};

	struct GAFRuntimeDebugSnapshot
	{
		bool available = false;
		bool replay = false;
		bool recording = false;
		std::uint64_t frame = 0;
		double timeSeconds = 0.0;
		std::uint64_t contentManifestHash = 0;
		std::size_t replayFrame = 0;
		std::size_t replayFrameCount = 0;
		std::vector<GAFDebugHostSnapshot> hosts;
		std::vector<std::string> breakpointHits;
		std::string message;
	};

	enum class GAFDebugBreakpointKind
	{
		Action,
		State,
		Node,
		Event,
		Error,
		Attribute,
		Window
	};

	enum class GAFDebugBreakpointComparison
	{
		Changed,
		Equal,
		Less,
		LessOrEqual,
		Greater,
		GreaterOrEqual
	};

	struct GAFDebugBreakpointSnapshot
	{
		std::uint64_t id = 0;
		GAFDebugBreakpointKind kind = GAFDebugBreakpointKind::Action;
		std::string expression;
		GAFDebugBreakpointComparison comparison = GAFDebugBreakpointComparison::Changed;
		double value = 0.0;
		double epsilon = 1e-6;
		bool enabled = true;
	};

	enum class GAFDebugCommandKind
	{
		Query,
		AddBreakpoint,
		RemoveBreakpoint,
		SetBreakpointEnabled,
		ClearBreakpoints,
		Pause,
		Resume,
		Step
	};

	struct GAFDebugCommand
	{
		GAFDebugCommandKind kind = GAFDebugCommandKind::AddBreakpoint;
		GAFDebugBreakpointSnapshot breakpoint;
		std::uint64_t breakpointId = 0;
		bool enabled = true;
		double stepSeconds = 1.0 / 60.0;
	};

	struct GAFDebugCommandResult
	{
		bool success = false;
		std::string message;
		std::vector<GAFDebugBreakpointSnapshot> breakpoints;
	};

	enum class GAFTraceCommandKind
	{
		StartRecording,
		StopAndSave,
		CancelRecording,
		OpenReplay,
		CloseReplay,
		SeekReplay,
		StepReplay
	};

	struct GAFTraceCommand
	{
		GAFTraceCommandKind kind = GAFTraceCommandKind::StartRecording;
		std::string path;
		std::size_t maximumFrames = 3600;
		std::size_t maximumBytes = 64 * 1024 * 1024;
		std::size_t frame = 0;
		std::int32_t step = 0;
	};

	struct GAFTraceCommandResult
	{
		bool success = false;
		std::string message;
		GAFRuntimeDebugSnapshot snapshot;
	};

	enum class GAFSimulationMode
	{
		CanActivate,
		Execute
	};

	enum class GAFSimulationTargetKind
	{
		None,
		Entity,
		Location,
		Ray,
		EntitySet
	};

	struct GAFSimulationEntity
	{
		std::uint32_t index = 0;
		std::uint32_t generation = 0;
	};

	struct GAFSimulationInitializer
	{
		std::string type;
		std::string inputsJson = "{}";
	};

	struct GAFSimulationRequest
	{
		std::string sourcePath;
		std::string actionReference;
		GAFSimulationMode mode = GAFSimulationMode::CanActivate;
		GAFSimulationEntity owner{ 1, 1 };
		GAFSimulationEntity instigator{ 1, 1 };
		GAFSimulationTargetKind targetKind = GAFSimulationTargetKind::Entity;
		GAFSimulationEntity primaryTarget{ 2, 1 };
		std::vector<GAFSimulationEntity> targetEntities;
		double targetX = 0.0;
		double targetY = 0.0;
		double targetZ = 0.0;
		double rayDirectionX = 0.0;
		double rayDirectionY = 0.0;
		double rayDirectionZ = 1.0;
		double rayLength = 100.0;
		std::vector<GAFSimulationInitializer> initializers;
		std::string payloadJson = "{}";
		std::uint64_t randomSeed = 1;
		std::uint32_t tickCount = 1;
		double deltaSeconds = 1.0 / 60.0;
	};

	struct GAFSimulationResult
	{
		bool success = false;
		bool canActivate = false;
		bool activated = false;
		std::string actionReference;
		std::string disposition;
		std::string error;
		std::string reasonCode;
		std::string message;
		std::vector<GAFNamedString> serviceActivity;
		std::vector<GAFRuntimeDebugSnapshot> steps;
	};
}
