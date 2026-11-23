#include "EngineAPIImpl.h"
#include "GameplayActionAuthoringBridge.h"
#include "GameplayActionSimulationBridge.h"
#include "../../GameplayActionDebug/VansGameplayActionDebug.h"
#include "../../GameplayActionCore/VansGameplayRuntime.h"
#include "../../GameplayActionAdapters/Combat/VansCombatActionService.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../RenderCore/VansScene.h"
#include "../../TimelineCore/VansTimelineSerialization.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace Vans::EditorAPI
{
	namespace
	{
		std::shared_ptr<const VansTimelinePayloadSchemaRegistry> GetRegisteredTimelinePayloads(
			const VansGraphics::VansScene* scene)
		{
			const auto* gameplay = scene ? scene->GetGameplayRuntime() : nullptr;
			auto payloads = gameplay ? gameplay->Assets().PayloadSchemas() : nullptr;
			return payloads && payloads->IsSealed() ? payloads : nullptr;
		}
	}

	std::vector<TimelinePayloadSchemaInfo> EngineAPIImpl::GetTimelinePayloadSchemas() const
	{
		const auto payloads = GetRegisteredTimelinePayloads(static_cast<const VansGraphics::VansScene*>(m_Scene));
		if (!payloads) return {};
		std::vector<TimelinePayloadSchemaInfo> result;
		result.reserve(payloads->Schemas().size());
		for (const auto& schema : payloads->Schemas())
		{
			TimelinePayloadSchemaInfo entry{schema.typeId.value, schema.stableName, {}};
			entry.fields.reserve(schema.fields.size());
			for (const auto& field : schema.fields)
				entry.fields.push_back({field.name, VansTimelineSerialization::ValueTypeName(field.type), field.required});
			result.push_back(std::move(entry));
		}
		std::sort(result.begin(), result.end(), [](const auto& left, const auto& right)
			{ return left.stableName < right.stableName; });
		return result;
	}

	bool EngineAPIImpl::ValidateTimelinePayload(std::uint64_t typeId,
		const VansSerializedValue& payload, std::string& error) const
	{
		const auto payloads = GetRegisteredTimelinePayloads(static_cast<const VansGraphics::VansScene*>(m_Scene));
		if (!payloads) { error = "Event.PayloadRegistryUnavailable"; return false; }
		return payloads->Validate(VansTimelinePayloadTypeId{typeId}, payload, error);
	}

	GAFEditorDocumentSnapshot EngineAPIImpl::OpenGAFAsset(const std::string& sourcePath)
	{
		return GameplayActionAuthoringBridge::Open(sourcePath);
	}

	GAFEditorOperationResult EngineAPIImpl::SetGAFAssetField(const GAFEditorFieldEditRequest& request)
	{
		return GameplayActionAuthoringBridge::SetField(request);
	}

	GAFEditorOperationResult EngineAPIImpl::ResetGAFAssetField(
		const std::string& sourcePath,
		const std::string& fieldPath)
	{
		return GameplayActionAuthoringBridge::ResetField(sourcePath, fieldPath);
	}

	GAFEditorOperationResult EngineAPIImpl::EditGAFAssetArray(
		const GAFEditorArrayEditRequest& request)
	{
		return GameplayActionAuthoringBridge::EditArray(request);
	}

	std::vector<GAFGraphNodeTypeSnapshot> EngineAPIImpl::GetGAFGraphNodeCatalog() const
	{
		return GameplayActionAuthoringBridge::GetGraphNodeCatalog();
	}

	GAFEditorOperationResult EngineAPIImpl::EditGAFGraph(const GAFGraphEditRequest& request)
	{
		return GameplayActionAuthoringBridge::EditGraph(request);
	}

	GAFEditorOperationResult EngineAPIImpl::UndoGAFAsset(const std::string& sourcePath)
	{
		return GameplayActionAuthoringBridge::Undo(sourcePath);
	}

	GAFEditorOperationResult EngineAPIImpl::RedoGAFAsset(const std::string& sourcePath)
	{
		return GameplayActionAuthoringBridge::Redo(sourcePath);
	}

	GAFEditorOperationResult EngineAPIImpl::RevertGAFAsset(const std::string& sourcePath)
	{
		return GameplayActionAuthoringBridge::Revert(sourcePath);
	}

	GAFEditorOperationResult EngineAPIImpl::SaveGAFAsset(const std::string& sourcePath)
	{
		if (!m_AuthoringSaveHost)
			return { false, "Editor authoring save host is not bound.", {} };
		return GameplayActionAuthoringBridge::Save(*m_AuthoringSaveHost, sourcePath);
	}

	GAFSemanticDiffResult EngineAPIImpl::DiffGAFAsset(
		const std::string& sourcePath,
		const std::string& baselineCanonicalJson)
	{
		return GameplayActionAuthoringBridge::Diff(sourcePath, baselineCanonicalJson);
	}

	GAFProjectConfigurationSnapshot EngineAPIImpl::GetGAFProjectConfiguration() const
	{
		return GameplayActionAuthoringBridge::GetProjectConfiguration();
	}

	std::vector<std::string> EngineAPIImpl::GetGAFTagCatalog() const
	{
		return GameplayActionAuthoringBridge::GetTagCatalog();
	}

	GAFProjectConfigurationResult EngineAPIImpl::ApplyGAFProjectConfiguration(
		const GAFProjectConfigurationSnapshot& configuration)
	{
		return GameplayActionAuthoringBridge::ApplyProjectConfiguration(configuration);
	}

	namespace
	{
		std::string GAFHandle(Vans::VansGenerationHandle handle)
		{
			if (!handle.IsValid()) return "None";
			return std::to_string(handle.index) + ":" + std::to_string(handle.generation);
		}

		const char* GAFTaskState(Vans::VansActionTaskState state)
		{
			switch (state)
			{
			case Vans::VansActionTaskState::Waiting: return "Waiting";
			case Vans::VansActionTaskState::Completed: return "Completed";
			case Vans::VansActionTaskState::Cancelled: return "Cancelled";
			case Vans::VansActionTaskState::Failed: return "Failed";
			case Vans::VansActionTaskState::TimedOut: return "TimedOut";
			}
			return "Unknown";
		}

		bool ParseGAFActionState(std::string_view name, Vans::VansActionInstanceState& state)
		{
			for (int value = static_cast<int>(Vans::VansActionInstanceState::Created);
				value <= static_cast<int>(Vans::VansActionInstanceState::Ended); ++value)
			{
				const auto candidate = static_cast<Vans::VansActionInstanceState>(value);
				if (name == Vans::VansActionInstanceStateName(candidate)) { state = candidate; return true; }
			}
			return false;
		}

		bool ParseGAFActionError(std::string_view name, Vans::VansActionError& error)
		{
			for (int value = static_cast<int>(Vans::VansActionError::None);
				value <= static_cast<int>(Vans::VansActionError::Internal); ++value)
			{
				const auto candidate = static_cast<Vans::VansActionError>(value);
				if (name == Vans::VansActionErrorCategoryName(candidate)) { error = candidate; return true; }
			}
			return false;
		}

		GAFDebugBreakpointSnapshot BuildGAFBreakpointDTO(const Vans::VansActionBreakpoint& source)
		{
			GAFDebugBreakpointSnapshot result;
			result.id = source.id;
			result.kind = static_cast<GAFDebugBreakpointKind>(source.kind);
			result.expression = source.expression;
			result.comparison = static_cast<GAFDebugBreakpointComparison>(source.comparison);
			result.value = source.value;
			result.epsilon = source.epsilon;
			result.enabled = source.enabled;
			return result;
		}

		std::string GAFValue(const Vans::VansSerializedValue& value)
		{
			return Vans::EncodeSerializedValueJson<nlohmann::ordered_json>(value).dump();
		}

		GAFRuntimeDebugSnapshot BuildGAFDebugDTO(
			const Vans::VansGameplayDebugSnapshot& source,
			const Vans::VansGameplayAssetLibrary* assets,
			bool recording,
			bool replay,
			std::size_t replayFrame,
			std::size_t replayFrameCount)
		{
			GAFRuntimeDebugSnapshot result;
			result.available = true;
			result.recording = recording;
			result.replay = replay;
			result.frame = source.frame;
			result.timeSeconds = source.timeSeconds;
			result.contentManifestHash = source.contentManifestHash;
			result.replayFrame = replayFrame;
			result.replayFrameCount = replayFrameCount;
			for (const auto& sourceHost : source.hosts)
			{
				GAFDebugHostSnapshot host;
				host.owner = GAFHandle({ sourceHost.owner.index, sourceHost.owner.generation });
				host.enabled = sourceHost.enabled;
				host.activeCueCount = sourceHost.activeCueCount;
				for (const auto& [tag, count] : sourceHost.tags)
				{
					const std::optional<std::string> name =
						assets ? assets->Tags().FindName(tag) : std::nullopt;
					host.tags.push_back({ name ? *name : std::to_string(tag.value),
						std::to_string(count) });
				}
				for (const auto& attribute : sourceHost.attributes)
				{
					const auto* definition = assets ? assets->Attributes().Resolve(attribute.attribute) : nullptr;
					std::ostringstream value;
					value << attribute.currentValue << " (base " << attribute.baseValue << ")";
					host.attributes.push_back({ definition ? definition->name :
						std::to_string(attribute.attribute.value), value.str() });
				}
				for (const auto& effect : sourceHost.effects)
					host.effects.push_back({ std::to_string(effect.effect.value),
						"stacks=" + std::to_string(effect.stacks) +
						" remaining=" + std::to_string(effect.remainingSeconds) });
				for (const auto& grant : sourceHost.grants)
				{
					const auto definition = assets ? assets->Actions().Resolve(grant.action) : nullptr;
					host.grants.push_back({ definition ? definition->name : std::to_string(grant.action.value),
						"extensions=" + std::to_string(grant.extensions.size()) +
						(grant.pendingRemoval ? " pending-removal" : "") });
				}
				for (const auto& sourceAction : sourceHost.actions)
				{
					GAFDebugActionSnapshot action;
					action.handle = GAFHandle(sourceAction.handle.value);
					const auto definition = assets ? assets->Actions().Resolve(sourceAction.action) : nullptr;
					action.actionId = definition ? definition->name : std::to_string(sourceAction.action.value);
					action.state = Vans::VansActionInstanceStateName(sourceAction.state);
					action.endReason = Vans::VansActionEndReasonName(sourceAction.endReason);
					action.error = Vans::VansActionErrorCategoryName(sourceAction.error);
					action.elapsedSeconds = sourceAction.elapsedSeconds;
					action.correlationId = std::to_string(sourceAction.correlationId);
					action.executor = sourceAction.executor.executor;
					action.activeNodes = sourceAction.executor.activeNodes;
					action.waitingNodes = sourceAction.executor.waitingNodes;
					if (sourceAction.hasTargetData)
						for (const auto& target : sourceAction.targetData.values)
							action.targets.push_back(Vans::VansFormatTargetDataValue(target));
					for (const auto& variable : sourceAction.variables)
					{
						std::string name = std::to_string(variable.field.value);
						if (definition)
							for (const auto& field : definition->variables)
								if (field.id == variable.field) { name = field.name; break; }
						action.variables.push_back({ std::move(name), GAFValue(variable.value) });
					}
					for (const auto& sourceTask : sourceAction.tasks)
						action.tasks.push_back({ GAFHandle(sourceTask.handle.value),
							std::to_string(sourceTask.type.value), sourceTask.debugName,
							GAFTaskState(sourceTask.state), sourceTask.elapsedSeconds,
							sourceTask.timeoutSeconds });
					for (const auto& sourceResource : sourceAction.resources)
						action.resources.push_back({ GAFHandle(sourceResource.handle.value),
							sourceResource.type, sourceResource.debugName,
							GAFHandle(sourceResource.dependsOn.value) });
					for (const auto& event : sourceAction.recentEvents)
						action.recentEvents.push_back(std::to_string(event.sequence) + " " + event.stableName);
					for (const auto& entry : sourceAction.trace)
						action.trace.push_back(std::to_string(entry.elapsedSeconds) + " " +
							Vans::VansActionInstanceStateName(entry.state) + " " + entry.message);
					host.actions.push_back(std::move(action));
				}
				result.hosts.push_back(std::move(host));
			}
			return result;
		}
	}

	GAFRuntimeDebugSnapshot EngineAPIImpl::GetGAFRuntimeDebugSnapshot()
	{
		if (m_GAFReplaySession && m_GAFReplaySession->Current())
		{
			GAFRuntimeDebugSnapshot result = BuildGAFDebugDTO(*m_GAFReplaySession->Current(), nullptr,
				m_GAFTraceRecorder && m_GAFTraceRecorder->IsRecording(), true,
				m_GAFReplaySession->FrameIndex(), m_GAFReplaySession->FrameCount());
			return result;
		}
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		auto* runtime = scene ? scene->GetGameplayRuntime() : nullptr;
		if (!runtime || !runtime->IsInitialized())
		{
			m_GAFPreviousDebugSnapshot.reset();
			m_GAFBreakpointHits.clear();
			GAFRuntimeDebugSnapshot result;
			result.message = "Gameplay Runtime is not available in the current scene";
			return result;
		}
		const double time = std::chrono::duration<double>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
		Vans::VansGameplayDebugSnapshot snapshot = Vans::VansGameplayActionDebugService::Capture(
			*runtime, ++m_GAFDebugFrame, time, runtime->Assets().ContentManifestHash());
		const Vans::VansGameplayDebugSnapshot empty;
		m_GAFBreakpointHits = m_GAFBreakpoints.Evaluate(
			m_GAFPreviousDebugSnapshot ? *m_GAFPreviousDebugSnapshot : empty, snapshot);
		m_GAFPreviousDebugSnapshot = snapshot;
		if (!m_GAFBreakpointHits.empty())
			SetPlayState(EnginePlayState::Pause);
		std::string recordError;
		// A budget/manifest failure rejects this frame, not the accepted prefix.
		// Keep that recording available to StopAndSave or CancelRecording.
		if (m_GAFTraceRecorder && m_GAFTraceRecorder->IsRecording())
			m_GAFTraceRecorder->Record(snapshot, recordError);
		GAFRuntimeDebugSnapshot result = BuildGAFDebugDTO(snapshot, &runtime->Assets(),
			m_GAFTraceRecorder && m_GAFTraceRecorder->IsRecording(), false, 0, 0);
		for (const Vans::VansActionBreakpointHit& hit : m_GAFBreakpointHits)
			result.breakpointHits.push_back("#" + std::to_string(hit.breakpoint) + " owner " +
				GAFHandle({ hit.owner.index, hit.owner.generation }) + " action " +
				GAFHandle(hit.action.value) + ": " + hit.reason);
		if (!recordError.empty()) result.message = std::move(recordError);
		return result;
	}

	GAFCombatDebugSnapshot EngineAPIImpl::GetGAFCombatDebugSnapshot() const
	{
		GAFCombatDebugSnapshot result;
		const auto* scene = static_cast<const VansGraphics::VansScene*>(m_Scene);
		const Vans::VansGameplayRuntime* runtime = scene ? scene->GetGameplayRuntime() : nullptr;
		const auto service = runtime
			? std::dynamic_pointer_cast<Vans::VansCombatActionService>(
				runtime->Services().Resolve(Vans::VansCombatActionCapability().service))
			: nullptr;
		if (!service)
			return result;

		const Vans::VansCombatDebugSnapshot source = service->CaptureDebugSnapshot();
		result.available = source.available;
		const auto toDto = [](const glm::vec3& value)
		{
			return Vec3{ value.x, value.y, value.z };
		};
		result.windows.reserve(source.windows.size());
		for (const Vans::VansCombatDebugMeleeWindow& sourceWindow : source.windows)
		{
			GAFCombatWindowDebugSnapshot window;
			window.owner = sourceWindow.owner;
			window.window = sourceWindow.window;
			window.active = sourceWindow.active;
			window.origin = toDto(sourceWindow.origin);
			window.forward = toDto(sourceWindow.forward);
			window.previousBase = toDto(sourceWindow.previousBase);
			window.previousTip = toDto(sourceWindow.previousTip);
			window.currentBase = toDto(sourceWindow.currentBase);
			window.currentTip = toDto(sourceWindow.currentTip);
			window.range = sourceWindow.range;
			window.halfAngleDegrees = sourceWindow.halfAngleDegrees;
			window.sweepRadius = sourceWindow.sweepRadius;
			window.hitCount = sourceWindow.hitCount;
			result.windows.push_back(std::move(window));
		}
		result.hurtBodies.reserve(source.hurtBodies.size());
		for (const Vans::VansCombatDebugHurtBody& sourceBody : source.hurtBodies)
		{
			GAFHurtBodyDebugSnapshot body;
			body.target = sourceBody.target;
			body.center = toDto(sourceBody.center);
			body.radius = sourceBody.radius;
			body.halfHeight = sourceBody.halfHeight;
			body.hit = sourceBody.hit;
			body.axis = toDto(sourceBody.axis);
			body.region = sourceBody.region;
			result.hurtBodies.push_back(std::move(body));
		}
		return result;
	}

	GAFDebugCommandResult EngineAPIImpl::ControlGAFDebugger(const GAFDebugCommand& command)
	{
		GAFDebugCommandResult result;
		const auto finish = [&]()
		{
			for (const auto& breakpoint : m_GAFBreakpoints.All())
				result.breakpoints.push_back(BuildGAFBreakpointDTO(breakpoint));
			return result;
		};
		switch (command.kind)
		{
		case GAFDebugCommandKind::Query:
			result.success = true;
			break;
		case GAFDebugCommandKind::AddBreakpoint:
		{
			const auto& source = command.breakpoint;
			if (source.expression.empty() || !std::isfinite(source.value) ||
				!std::isfinite(source.epsilon) || source.epsilon < 0.0)
			{
				result.message = "Gameplay breakpoint expression or numeric condition is invalid";
				return finish();
			}
			Vans::VansActionBreakpoint breakpoint;
			breakpoint.kind = static_cast<Vans::VansActionBreakpointKind>(source.kind);
			breakpoint.expression = source.expression;
			breakpoint.comparison =
				static_cast<Vans::VansActionBreakpointComparison>(source.comparison);
			breakpoint.value = source.value;
			breakpoint.epsilon = source.epsilon;
			breakpoint.enabled = source.enabled;
			switch (source.kind)
			{
			case GAFDebugBreakpointKind::Action:
				breakpoint.action = Vans::VansMakeStableId<Vans::VansActionIdTag>(source.expression); break;
			case GAFDebugBreakpointKind::State:
				if (!ParseGAFActionState(source.expression, breakpoint.state))
					{ result.message = "Gameplay breakpoint state is invalid"; return finish(); }
				break;
			case GAFDebugBreakpointKind::Node: breakpoint.node = source.expression; break;
			case GAFDebugBreakpointKind::Event: breakpoint.event = source.expression; break;
			case GAFDebugBreakpointKind::Error:
				if (!ParseGAFActionError(source.expression, breakpoint.error))
					{ result.message = "Gameplay breakpoint ErrorCode is invalid"; return finish(); }
				break;
			case GAFDebugBreakpointKind::Attribute:
				breakpoint.attribute =
					Vans::VansMakeStableId<Vans::VansAttributeIdTag>(source.expression); break;
			case GAFDebugBreakpointKind::Window: breakpoint.window = source.expression; break;
			}
			m_GAFBreakpoints.Add(std::move(breakpoint));
			result.success = true;
			break;
		}
		case GAFDebugCommandKind::RemoveBreakpoint:
			result.success = m_GAFBreakpoints.Remove(command.breakpointId);
			if (!result.success) result.message = "Gameplay breakpoint was not found";
			break;
		case GAFDebugCommandKind::SetBreakpointEnabled:
			result.success = m_GAFBreakpoints.SetEnabled(command.breakpointId, command.enabled);
			if (!result.success) result.message = "Gameplay breakpoint was not found";
			break;
		case GAFDebugCommandKind::ClearBreakpoints:
			m_GAFBreakpoints.Clear();
			m_GAFBreakpointHits.clear();
			result.success = true;
			break;
		case GAFDebugCommandKind::Pause:
			SetPlayState(EnginePlayState::Pause);
			result.success = true;
			break;
		case GAFDebugCommandKind::Resume:
			SetPlayState(EnginePlayState::Play);
			result.success = true;
			break;
		case GAFDebugCommandKind::Step:
		{
			auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
			auto* runtime = scene ? scene->GetGameplayRuntime() : nullptr;
			if (!runtime || !runtime->IsInitialized() || GetPlayState() != EnginePlayState::Pause ||
				!std::isfinite(command.stepSeconds) || command.stepSeconds < 0.0)
			{
				result.message = "GAF single-step requires a paused local runtime and valid delta";
				return finish();
			}
			runtime->TickEarly(command.stepSeconds);
			runtime->RunLateContinuation();
			result.success = true;
			break;
		}
		}
		return finish();
	}

	GAFTraceCommandResult EngineAPIImpl::ControlGAFTrace(const GAFTraceCommand& command)
	{
		GAFTraceCommandResult result;
		std::string error;
		switch (command.kind)
		{
		case GAFTraceCommandKind::StartRecording:
		{
			auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
			auto* runtime = scene ? scene->GetGameplayRuntime() : nullptr;
			if (!runtime || !runtime->IsInitialized() || command.path.empty())
			{
				result.message = "Trace recording requires a running Gameplay Runtime and output path";
				return result;
			}
			if (m_GAFTraceRecorder && m_GAFTraceRecorder->IsRecording())
			{
				result.message = "A Gameplay Trace recording is already active";
				return result;
			}
			m_GAFReplaySession.reset();
			m_GAFTraceRecorder = std::make_shared<Vans::VansGameplayTraceRecorder>();
			if (!m_GAFTraceRecorder->Begin(runtime->Assets().ContentManifestHash(),
				command.maximumFrames, command.maximumBytes, error))
			{
				m_GAFTraceRecorder.reset();
				result.message = std::move(error);
				return result;
			}
			m_GAFTracePath = command.path;
			result.success = true;
			break;
		}
		case GAFTraceCommandKind::StopAndSave:
			if (!m_GAFTraceRecorder || !m_GAFTraceRecorder->IsRecording())
			{
				result.message = "No Gameplay Trace recording is active";
				return result;
			}
			result.success = m_GAFTraceRecorder->StopAndSave(
				command.path.empty() ? std::filesystem::path(m_GAFTracePath) :
					std::filesystem::path(command.path), error);
			if (result.success) m_GAFTraceRecorder.reset();
			result.message = std::move(error);
			break;
		case GAFTraceCommandKind::CancelRecording:
			if (m_GAFTraceRecorder) m_GAFTraceRecorder->End();
			m_GAFTraceRecorder.reset();
			result.success = true;
			break;
		case GAFTraceCommandKind::OpenReplay:
		{
			Vans::VansGameplayTraceArchive archive;
			if (command.path.empty() || !Vans::VansGameplayTraceRecorder::Load(
				command.path, archive, error))
			{
				result.message = command.path.empty() ? "Gameplay Trace path is empty" : std::move(error);
				return result;
			}
			auto replay = std::make_shared<Vans::VansGameplayReplaySession>();
			if (!replay->Load(std::move(archive), error))
			{
				result.message = std::move(error);
				return result;
			}
			m_GAFReplaySession = std::move(replay);
			result.success = true;
			break;
		}
		case GAFTraceCommandKind::CloseReplay:
			m_GAFReplaySession.reset();
			result.success = true;
			break;
		case GAFTraceCommandKind::SeekReplay:
			result.success = m_GAFReplaySession && m_GAFReplaySession->SeekFrame(command.frame);
			if (!result.success) result.message = "Gameplay replay frame is outside the archive";
			break;
		case GAFTraceCommandKind::StepReplay:
			result.success = m_GAFReplaySession && m_GAFReplaySession->Step(command.step);
			if (!result.success) result.message = "Gameplay replay cannot step beyond the archive";
			break;
		}
		result.snapshot = GetGAFRuntimeDebugSnapshot();
		return result;
	}

	GAFSimulationResult EngineAPIImpl::SimulateGAFAction(const GAFSimulationRequest& request)
	{
		return GameplayActionSimulationBridge::Simulate(request);
	}
}
