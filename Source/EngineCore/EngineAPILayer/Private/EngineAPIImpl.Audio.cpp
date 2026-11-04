#include "EngineAPIImpl.h"
#include "VansEditorRuntimeComponentAccess.h"
#include "../Public/IAudioPreviewSession.h"
#include "../../AudioCore/VansAudioBus.h"
#include "../../AudioCore/VansAudioNode.h"

#include "../../AudioCore/VansAudioManager.h"
#include "../../AudioCore/VansAudioReverbEnvironment.h"
#include "../../AudioCore/VansAudioSourceBinding.h"
#include "../../AudioCore/VansAudioSystem.h"
#include "../../AudioCore/VansAudioVoice.h"
#include "../../RenderCore/VansCamera.h"
#include "../../RenderCore/VansScene.h"
#include "../../SceneRuntime/Transform/VansTransformStore.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Vans::EditorAPI
{
    namespace
    {
        class VansAudioPreviewSession final : public IAudioPreviewSession
        {
        public:
            ~VansAudioPreviewSession() override
            {
                Stop();
            }

            bool Play(const std::filesystem::path& filePath,
                const AudioPreviewSettings& settings, std::string& error) override
            {
                error.clear();
                Stop();

                if (filePath.empty())
                {
                    error = "Audio file path is empty";
                    return false;
                }

                if (!VansEngine::VansAudioSystem::GetInstance().IsInitialized())
                {
                    error = "Audio system is not initialized";
                    return false;
                }

                VansEngine::VansAudioProperties props;
                props.m_Name = "EditorAudioPreview";
                props.m_FilePath = filePath.lexically_normal().string();
                props.m_PlayMode = settings.streaming ? VansEngine::VansAudioPlayMode::Streaming : VansEngine::VansAudioPlayMode::Static;
                props.m_Loop = settings.loop;
                props.m_AutoPlay = false;
                props.m_Volume = std::clamp(settings.volume, 0.0f, 4.0f);
                props.m_Pitch = std::max(settings.pitch, 0.01f);
                props.m_Spatial = settings.spatial;
                props.m_RefDist = settings.referenceDistance;
                props.m_MaxDist = settings.maxDistance;
                props.m_RollOff = settings.rolloff;
                props.m_AttenuationMode = settings.attenuationMode;
                props.m_ReverbSend = settings.reverbSend;
                props.m_BusName = VansEngine::NormalizeAudioBusName(settings.bus);

                auto previewNode = std::make_unique<VansEngine::VansAudioNode>();
                if (!previewNode->Open(props))
                {
                    error = "Cannot open audio preview: " + props.m_FilePath;
                    return false;
                }

                previewNode->Play();
                m_CurrentPath = filePath;
                m_Node = std::move(previewNode);
                return true;
            }

            void Stop() override
            {
                if (m_Node)
                {
                    m_Node->Stop();
                    m_Node->Close();
                    m_Node.reset();
                }
                m_CurrentPath.clear();
            }

            void Tick() override
            {
                if (m_Node)
                    m_Node->Tick();
            }

            bool IsPlaying() const override
            {
                return m_Node && m_Node->IsPlaying();
            }

            const std::filesystem::path& CurrentPath() const override { return m_CurrentPath; }

        private:
            std::unique_ptr<VansEngine::VansAudioNode> m_Node;
            std::filesystem::path m_CurrentPath;
        };
    }

    std::unique_ptr<IAudioPreviewSession> EngineAPIImpl::CreateAudioPreviewSession()
    {
        return std::make_unique<VansAudioPreviewSession>();
    }

	AudioBusDebugSnapshot EngineAPIImpl::GetAudioBusDebugSnapshot() const
	{
		AudioBusDebugSnapshot snapshot;
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (!scene)
			return snapshot;

		const VansEngine::VansAudioManager* audioManager = scene->GetAudioManager();
		if (!audioManager)
			return snapshot;

		snapshot.available = true;
		const VansEngine::VansAudioSystem& audioSystem = VansEngine::VansAudioSystem::GetInstance();
		snapshot.audioSystemInitialized = audioSystem.IsInitialized();
		snapshot.efxSupported = audioSystem.IsEfxSupported();
		snapshot.maxActiveVoices =
			static_cast<int>(scene->GetAudioVoiceBudgetSettings().maxActiveVoices);
		snapshot.defaultReverbPreset = audioSystem.GetDefaultReverbPresetName();
		snapshot.defaultReverbWetGain = audioSystem.GetDefaultReverbWetGain();
		snapshot.activeSourceLeaseCount = static_cast<int>(audioSystem.GetActiveSourceLeaseCount());
		snapshot.pooledSourceCount = static_cast<int>(audioSystem.GetPooledSourceCount());
		snapshot.sourceLimit = static_cast<int>(audioSystem.GetSourceLimit());
		snapshot.sourceLimitRejectionCount =
			static_cast<int>(audioSystem.GetSourceLimitRejectionCount());
		snapshot.sourceBackendFailureCount =
			static_cast<int>(audioSystem.GetSourceBackendFailureCount());
		const VansEngine::AudioVoiceLeaseFrameStats voiceLeaseStats =
			audioManager->GetVoiceLeaseFrameStats();
		snapshot.hardwareVoiceSuspendedThisFrame = voiceLeaseStats.suspendedThisFrame;
		snapshot.hardwareVoiceResumedThisFrame = voiceLeaseStats.resumedThisFrame;
		const std::vector<VansEngine::AudioBusDebugEntry> buses =
			audioManager->GetBusDebugSnapshot();
		snapshot.buses.reserve(buses.size());
		for (const VansEngine::AudioBusDebugEntry& bus : buses)
		{
			snapshot.buses.push_back(AudioBusDebugState{
				bus.name,
				bus.state.gain,
				bus.state.duckingGain,
				bus.effectiveGain,
				bus.activeVoiceCount,
				bus.state.muted,
				bus.state.soloed });
		}
		const std::vector<VansEngine::AudioDuckingRuleDebugEntry> duckingRules =
			audioManager->GetDuckingRuleDebugSnapshot();
		snapshot.duckingRules.reserve(duckingRules.size());
		for (const VansEngine::AudioDuckingRuleDebugEntry& entry : duckingRules)
		{
			snapshot.duckingRules.push_back(AudioDuckingRuleDebugState{
				entry.rule.triggerBusName,
				entry.rule.targetBusName,
				entry.rule.targetGain,
				entry.rule.attackSeconds,
				entry.rule.releaseSeconds,
				entry.rule.enabled,
				entry.active });
		}

		glm::vec3 listenerPosition(0.0f);
		if (VansGraphics::VansCamera* camera = scene->GetCamera())
		{
			const glm::vec4 cameraPosition = camera->GetPosition();
			listenerPosition = glm::vec3(cameraPosition.x, cameraPosition.y, cameraPosition.z);
			snapshot.listenerAvailable = true;
			snapshot.listenerPosition = Vec3{ listenerPosition.x, listenerPosition.y, listenerPosition.z };
		}

		int selectedReverbZoneIndex = -1;
		VansEngine::AudioReverbZoneEvaluation selectedReverbEvaluation;
		const Vans::VansRuntimeWorld* runtimeWorld = scene->GetRuntimeWorld();
		if (!runtimeWorld)
			return snapshot;

		const std::vector<Vans::VansEntityHandle> entities =
			runtimeWorld->Entities().CollectAliveEntities();
		snapshot.sources.reserve(entities.size());
		snapshot.reverbZones.reserve(entities.size());
		for (Vans::VansEntityHandle entity : entities)
		{
			const Vans::VansEntityRecord* entityRecord = runtimeWorld->Entities().Get(entity);
			if (!entityRecord)
				continue;

			const std::uint32_t transformId = Detail::ResolveRuntimeEntityTransformId(*runtimeWorld, entity);
			const bool hasTransform = Vans::VansTransformStore::IsAllocated(transformId);
			glm::vec3 objectPosition(0.0f);
			if (hasTransform)
			{
				const Vans::VansTransform& transform =
					Vans::VansTransformStore::Read(transformId);
				objectPosition = glm::vec3(
					transform.m_Position.x,
					transform.m_Position.y,
					transform.m_Position.z);
			}

			const std::vector<Vans::VansComponentHandle> components =
				runtimeWorld->CollectComponentsOwnedBy(entity);
			for (Vans::VansComponentHandle component : components)
			{
				if (const auto* audio = Detail::GetRuntimeComponentPayload<Vans::VansRuntimeAudioComponent>(
					*runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_Audio))
				{
					AudioSourceDebugState source;
					source.objectName = entityRecord->name;
					source.sourceName = audio->assetGuid;
					source.position = Vec3{ objectPosition.x, objectPosition.y, objectPosition.z };
					if (snapshot.listenerAvailable)
					{
						const glm::vec3 delta = objectPosition - listenerPosition;
						source.listenerDistance = std::sqrt(
							delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
					}
					if (audio->sourceBinding)
					{
						source.sourceName = audio->sourceBinding->GetSourceName();
						source.bound = audio->sourceBinding->IsBound();
						if (auto* voice = audio->sourceBinding->GetVoice())
						{
							source.busName = voice->GetBusName();
							source.volume = voice->GetVolume();
							source.reverbSend = voice->GetReverbSend();
							source.playing = voice->IsPlaying();
							source.paused = voice->IsPaused();
							source.spatial = voice->GetSpatial();
							source.voiceKind = VansEngine::VansAudioVoiceKindName(voice->GetKind());
							source.hardwareVoiceActive = voice->IsHardwareVoiceActive();
							source.virtualized =
								source.playing && voice->GetVirtualizationGain() <= 0.0005f;
						}
					}
					source.effectiveBusGain = audioManager->GetEffectiveBusGain(source.busName);
					source.objectActive = entityRecord->selfActive;
					source.componentEnabled = runtimeWorld->IsComponentSelfEnabled(component);
					source.dopplerEnabled = audio->dopplerEnabled;
					source.occlusionGain = audio->occlusionState.gain;
					source.occlusionHighFrequencyGain = audio->occlusionState.highFrequencyGain;
					source.occlusionMaterial = audio->occlusionSettings.material;
					source.occlusionMaterialThickness = audio->occlusionSettings.materialThickness;
					source.occlusionQueryTimer = audio->occlusionState.queryTimer;
					source.occlusionEnabled = audio->occlusionSettings.enabled;
					source.occlusionBlocked = audio->occlusionState.lastBlocked;

					snapshot.sourceCount += 1;
					if (source.bound) snapshot.boundSourceCount += 1;
					if (source.playing) snapshot.playingSourceCount += 1;
					if (source.spatial) snapshot.spatialSourceCount += 1;
					if (source.virtualized) snapshot.virtualizedSourceCount += 1;
					if (source.hardwareVoiceActive) snapshot.hardwareVoiceActiveCount += 1;
					snapshot.sources.push_back(std::move(source));
				}

				if (component.typeId == Vans::VansRuntimeComponentType_AudioReverbZone ||
					component.typeId == Vans::VansRuntimeComponentType_AudioVolume)
				{
					const auto* zone = Detail::GetRuntimeComponentPayload<Vans::VansRuntimeAudioReverbZoneComponent>(
						*runtimeWorld,
						component,
						component.typeId);
					if (!zone)
						continue;

					VansEngine::AudioReverbZoneState zoneState;
					zoneState.shape = VansEngine::AudioReverbZoneShapeFromString(zone->shape);
					zoneState.centerX = objectPosition.x;
					zoneState.centerY = objectPosition.y;
					zoneState.centerZ = objectPosition.z;
					zoneState.radius = zone->radius;
					zoneState.halfExtentX = zone->halfExtentX;
					zoneState.halfExtentY = zone->halfExtentY;
					zoneState.halfExtentZ = zone->halfExtentZ;
					zoneState.fadeDistance = zone->fadeDistance;
					zoneState.wetGain = zone->wetGain;
					zoneState.priority = zone->priority;
					zoneState.preset = VansEngine::AudioReverbPresetFromString(zone->preset);
					zoneState.presetParameters = zone->presetParameters;
					zoneState.overridePresetParameters = zone->overridePresetParameters;

					const VansEngine::AudioReverbZoneEvaluation evaluation =
						snapshot.listenerAvailable
						? VansEngine::EvaluateReverbZone(
							listenerPosition.x,
							listenerPosition.y,
							listenerPosition.z,
							zoneState)
						: VansEngine::AudioReverbZoneEvaluation{};
					if (VansEngine::ShouldSelectReverbZoneCandidate(
						selectedReverbEvaluation,
						evaluation))
					{
						selectedReverbEvaluation = evaluation;
						selectedReverbZoneIndex = static_cast<int>(snapshot.reverbZones.size());
					}

					AudioReverbZoneDebugState zoneDebug;
					zoneDebug.objectName = entityRecord->name;
					zoneDebug.componentType =
						component.typeId == Vans::VansRuntimeComponentType_AudioVolume
						? "AudioVolume"
						: "AudioReverbZone";
					zoneDebug.shape = VansEngine::AudioReverbZoneShapeToString(zoneState.shape);
					zoneDebug.preset = zone->overridePresetParameters
						? (VansEngine::AudioReverbPresetToString(zoneState.preset) + std::string(" custom"))
						: VansEngine::AudioReverbPresetToString(zoneState.preset);
					zoneDebug.position = Vec3{ objectPosition.x, objectPosition.y, objectPosition.z };
					zoneDebug.blend = evaluation.blend;
					zoneDebug.wetGain = zoneState.wetGain;
					zoneDebug.effectiveWetGain = evaluation.wetGain;
					zoneDebug.priority = zoneState.priority;
					zoneDebug.affectsListener = evaluation.affectsListener;
					snapshot.reverbZoneCount += 1;
					if (zoneDebug.affectsListener)
						snapshot.affectingReverbZoneCount += 1;
					snapshot.reverbZones.push_back(std::move(zoneDebug));
				}
			}
		}
		if (selectedReverbZoneIndex >= 0 &&
			selectedReverbZoneIndex < static_cast<int>(snapshot.reverbZones.size()))
		{
			snapshot.reverbZones[static_cast<std::size_t>(selectedReverbZoneIndex)].selected = true;
		}
		return snapshot;
	}

	void EngineAPIImpl::SetAudioBusGain(const std::string& busName, float gain)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->GetAudioManager())
			scene->GetAudioManager()->SetBusGain(busName, gain);
	}

	void EngineAPIImpl::SetAudioBusMuted(const std::string& busName, bool muted)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->GetAudioManager())
			scene->GetAudioManager()->SetBusMuted(busName, muted);
	}

	void EngineAPIImpl::SetAudioBusSoloed(const std::string& busName, bool soloed)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene && scene->GetAudioManager())
			scene->GetAudioManager()->SetBusSoloed(busName, soloed);
	}

	void EngineAPIImpl::SetAudioMaxActiveVoices(int maxActiveVoices)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene)
			scene->SetAudioMaxActiveVoices(static_cast<std::size_t>(std::max(1, maxActiveVoices)));
	}

	void EngineAPIImpl::SetAudioSourceLimit(int sourceLimit)
	{
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		if (scene)
			scene->SetAudioSourceLimit(static_cast<std::size_t>(std::max(1, sourceLimit)));
	}
}
