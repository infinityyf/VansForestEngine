#include "VansAudioManager.h"
#include "VansAudioMixConfig.h"
#include "VansAudioSystem.h"
#include "../SceneCore/VansSceneResourcePlan.h"
#include "../Util/VansLog.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <utility>

namespace VansEngine
{

VansAudioManager::~VansAudioManager() = default;

bool VansAudioManager::Load(
    const std::vector<Vans::VansSceneAudioResourceRequest>& audios)
{
    bool success = true;
    for (const Vans::VansSceneAudioResourceRequest& entry : audios)
    {
        const std::string& key = entry.assetGuid;
        const std::string displayName = entry.name.empty() ? entry.assetGuid : entry.name;
        const std::string& rel = entry.path;

        if (key.empty() || rel.empty())
        {
            VANS_LOG_WARN("[VansAudioManager] Load: assetGuid or path is empty, skipped");
            success = false;
            continue;
        }

        if (m_Nodes.count(key))
        {
            VANS_LOG_WARN("[VansAudioManager] Load: duplicate audio assetGuid '" << key << "', skipped");
            continue;
        }

        const std::string fullPath = std::filesystem::path(rel).lexically_normal().string();

        VansAudioProperties props;
        props.m_Name = displayName;
        props.m_FilePath = fullPath;
        std::string playMode = entry.playMode;
        std::transform(playMode.begin(), playMode.end(), playMode.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        props.m_PlayMode = playMode == "streaming" ? VansAudioPlayMode::Streaming : VansAudioPlayMode::Static;
        props.m_Loop = entry.loop;
        props.m_AutoPlay = entry.autoPlay;
        props.m_Volume = entry.volume;
        props.m_Pitch = entry.pitch;
        props.m_Spatial = entry.spatial;
        props.m_RefDist = entry.referenceDistance;
        props.m_MaxDist = entry.maxDistance;
        props.m_RollOff = entry.rolloff;
        props.m_AttenuationMode = entry.attenuationMode;
        props.m_ReverbSend = entry.reverbSend;
        props.m_BusName = entry.bus;
        props.m_LowpassHighFrequencyGain = entry.lowpassHighFrequencyGain;
        EditBus(props.m_BusName);

        auto node = std::make_unique<VansAudioNode>();
        const bool loaded = props.m_PlayMode == VansAudioPlayMode::Static
            ? node->LoadStaticAsset(props, entry.input)
            : node->Open(props, entry.input);
        if (!loaded)
        {
            VANS_LOG_ERROR("[VansAudioManager] Audio resource load failed: " << fullPath);
            success = false;
            continue;
        }

        VANS_LOG("[VansAudioManager] Loaded audio: " << key
            << " (" << displayName << ") <- " << rel);
        m_Nodes[key] = std::move(node);
    }
    return success;
}

VansAudioNode* VansAudioManager::Get(const std::string& assetGuid) const
{
    auto it = m_Nodes.find(assetGuid);
    return (it != m_Nodes.end()) ? it->second.get() : nullptr;
}

VansAudioOneShotHandle VansAudioManager::PlayAssetOneShot(
    const std::string& sourceName,
    float volumeScale,
    float pitchScale,
    bool spatial,
    float positionX,
    float positionY,
    float positionZ)
{
    auto* asset = Get(sourceName);
    if (!asset)
        return {};

    VansAudioOneShotRequest request;
    request.sourceName = sourceName;
    request.volume = asset->GetVolume() * volumeScale;
    request.pitch = asset->GetPitch() * pitchScale;
    request.spatial = spatial;
    request.bus = asset->GetBusName();
    request.referenceDistance = asset->GetRefDistance();
    request.maxDistance = asset->GetMaxDistance();
    request.rolloff = asset->GetRolloff();
    request.reverbSend = asset->GetReverbSend();
    request.positionX = positionX;
    request.positionY = positionY;
    request.positionZ = positionZ;
    return PlayOneShot(request);
}

VansAudioOneShotHandle VansAudioManager::PlayOneShot(const VansAudioOneShotRequest& request)
{
    if (request.sourceName.empty() || !Get(request.sourceName)) return {};
    auto binding = std::make_unique<VansAudioSourceBinding>();
    if (!binding->Bind(this, request.sourceName)) return {};
    VansAudioVoice* voice = binding->GetVoice();
    voice->SetVolume(request.volume);
    voice->SetPitch(request.pitch);
    voice->SetStereoPan(request.stereoPan);
    voice->SetBusName(request.bus);
    voice->SetSpatial(request.spatial);
    voice->SetLoop(request.loop);
    voice->SetRefDistance(request.referenceDistance);
    voice->SetMaxDistance(request.maxDistance);
    voice->SetRolloff(request.rolloff);
    voice->SetReverbSend(request.reverbSend);
    voice->SetPosition(request.positionX, request.positionY, request.positionZ);
    ApplyVoiceMix(*voice);
    if (request.startSeconds > 0.0) voice->Seek(request.startSeconds);
    voice->Play();
    return m_OneShots.Emplace(std::move(binding));
}

bool VansAudioManager::StopOneShot(VansAudioOneShotHandle handle)
{
    auto* binding = m_OneShots.Resolve(handle);
    if (!binding) return false;
    if (auto* voice = (*binding)->GetVoice())
        voice->Stop();
    return m_OneShots.Release(handle);
}

void VansAudioManager::TickAll(
    double deltaTime,
    float camPosX,
    float camPosY,
    float camPosZ,
    float camFwdX,
    float camFwdY,
    float camFwdZ,
    float camUpX,
    float camUpY,
    float camUpZ,
    float camVelX,
    float camVelY,
    float camVelZ)
{
    VansAudioSystem::GetInstance().UpdateListener(
        camPosX,
        camPosY,
        camPosZ,
        camFwdX,
        camFwdY,
        camFwdZ,
        camUpX,
        camUpY,
        camUpZ,
        camVelX,
        camVelY,
        camVelZ);

    if (!m_MixFrameActive)
        BeginMixFrame();

    std::vector<VansAudioOneShotHandle> completedOneShots;
    m_OneShots.ForEach([&](VansAudioOneShotHandle handle, auto& binding)
    {
        VansAudioVoice* voice = binding->GetVoice();
        if (!voice)
        {
            completedOneShots.push_back(handle);
            return;
        }
        voice->Tick();
        voice->UpdateDistanceGain(camPosX, camPosY, camPosZ);
        ApplyVoiceMix(*voice);
        if (!voice->IsPlaying() && !voice->IsPaused())
            completedOneShots.push_back(handle);
    });
    for (VansAudioOneShotHandle handle : completedOneShots) m_OneShots.Release(handle);

    for (auto& [name, node] : m_Nodes)
    {
        if (node)
        {
            ApplyVoiceMix(*node);
            node->Tick();
        }
    }

    AdvanceBusMix(static_cast<float>(deltaTime));
    m_MixFrameActive = false;
}

AudioBusState& VansAudioManager::EditBus(const std::string& busName)
{
    auto [it, inserted] = m_Buses.try_emplace(NormalizeAudioBusName(busName));
    if (inserted)
        it->second.frameMix = m_DefaultFrameMix;
    m_MixDirty = true;
    return it->second.state;
}

const AudioBusState& VansAudioManager::ReadBus(const std::string& normalizedName) const
{
    static const AudioBusState neutral;
    const auto it = m_Buses.find(normalizedName);
    return it == m_Buses.end() ? neutral : it->second.state;
}

bool VansAudioManager::HasSoloedBus() const
{
    return std::any_of(m_Buses.begin(), m_Buses.end(), [](const auto& entry)
    {
        return entry.second.state.soloed;
    });
}

VansAudioManager::BusMix VansAudioManager::ResolveMix(
    const AudioBusState& master, const AudioBusState& bus,
    bool anySoloed, bool isMaster)
{
    return { ComputeAudioBusEffectiveGain(master, bus, anySoloed, isMaster),
             ComputeAudioBusEffectiveLowpassGain(master, bus, isMaster) };
}

VansAudioManager::BusMix VansAudioManager::GetLiveMix(const std::string& normalizedName) const
{
    return ResolveMix(ReadBus("Master"), ReadBus(normalizedName),
        HasSoloedBus(), normalizedName == "Master");
}

VansAudioManager::BusMix VansAudioManager::GetVoiceMix(const VansAudioVoice& voice) const
{
    const std::string& busName = voice.GetBusName();
    if (!m_MixFrameActive)
        return GetLiveMix(busName);
    const auto it = m_Buses.find(busName);
    return it == m_Buses.end() ? m_DefaultFrameMix : it->second.frameMix;
}

void VansAudioManager::BeginMixFrame()
{
    m_MixFrameActive = true;
    m_VoiceLeaseFrameStats = {};
    if (m_MixDirty)
    {
        const AudioBusState& master = ReadBus("Master");
        const bool anySoloed = HasSoloedBus();
        m_DefaultFrameMix = ResolveMix(master, AudioBusState{}, anySoloed, false);
        for (auto& [name, bus] : m_Buses)
            bus.frameMix = ResolveMix(master, bus.state, anySoloed, name == "Master");
        m_MixDirty = false;
    }
    for (auto& [name, bus] : m_Buses)
        bus.selectedVoices = 0;
}

float VansAudioManager::GetFrameBusGain(const VansAudioVoice& voice) const
{
    return GetVoiceMix(voice).gain;
}

void VansAudioManager::ApplyVoiceMix(VansAudioVoice& voice) const
{
    const BusMix mix = GetVoiceMix(voice);
    voice.SetBusGain(mix.gain);
    voice.SetBusLowpassHighFrequencyGain(mix.lowpass);
}

void VansAudioManager::SubmitSelectedDuckingVoice(const VansAudioVoice& voice)
{
    const auto it = m_Buses.find(voice.GetBusName());
    if (it != m_Buses.end())
        ++it->second.selectedVoices;
}

void VansAudioManager::AdvanceBusMix(float deltaTime)
{
    for (DuckingRule& entry : m_DuckingRules)
    {
        const AudioDuckingRule& rule = entry.rule;
        entry.active = rule.enabled && m_Buses.at(rule.triggerBusName).selectedVoices > 0;
        if (!rule.enabled)
            continue;

        Bus& target = m_Buses.at(rule.targetBusName);
        target.duckingRelease = std::max(target.duckingRelease, rule.releaseSeconds);
        if (!entry.active)
            continue;

        if (!target.hasActiveDuckingRule || rule.targetGain < target.duckingTarget)
        {
            target.duckingTarget = rule.targetGain;
            target.duckingAttack = rule.attackSeconds;
            target.hasActiveDuckingRule = true;
        }
        else if (rule.targetGain == target.duckingTarget)
        {
            target.duckingAttack = std::min(target.duckingAttack, rule.attackSeconds);
        }
    }

    for (auto& [name, bus] : m_Buses)
    {
        AudioBusState& state = bus.state;
        const float gainBefore = state.gain;
        const float duckingBefore = state.duckingGain;
        if (bus.duckingTarget != state.duckingTargetGain)
        {
            StartAudioBusDuckingFade(state, bus.duckingTarget,
                bus.hasActiveDuckingRule ? bus.duckingAttack : bus.duckingRelease);
        }
        bus.duckingTarget = 1.0f;
        bus.duckingAttack = 0.0f;
        bus.duckingRelease = 0.0f;
        bus.hasActiveDuckingRule = false;
        if (deltaTime > 0.0f && (IsAudioBusFading(state) || IsAudioBusDuckingFading(state)))
            TickAudioBusFade(state, deltaTime);
        m_MixDirty |= gainBefore != state.gain || duckingBefore != state.duckingGain;
    }
}

void VansAudioManager::SetBusGain(const std::string& busName, float gain)
{
    AudioBusState& bus = EditBus(busName);
    SetAudioBusGainImmediate(bus, gain);
}

void VansAudioManager::SetBusLowpassHighFrequencyGain(const std::string& busName, float highFrequencyGain)
{
    AudioBusState& bus = EditBus(busName);
    bus.lowpassHighFrequencyGain = std::clamp(highFrequencyGain, 0.0f, 1.0f);
}

void VansAudioManager::SetBusMuted(const std::string& busName, bool muted)
{
    EditBus(busName).muted = muted;
}

void VansAudioManager::SetBusSoloed(const std::string& busName, bool soloed)
{
    EditBus(busName).soloed = soloed;
}

void VansAudioManager::FadeBusGain(const std::string& busName, float targetGain, float fadeSeconds)
{
    AudioBusState& bus = EditBus(busName);
    StartAudioBusGainFade(bus, targetGain, fadeSeconds);
}

void VansAudioManager::ApplyBusSnapshot(const AudioBusSnapshot& snapshot)
{
    for (const AudioBusSnapshotEntry& entry : snapshot.buses)
    {
        AudioBusState& bus = EditBus(entry.busName);
        StartAudioBusGainFade(bus, entry.gain, snapshot.fadeSeconds);
        if (entry.overrideMuted)
            bus.muted = entry.muted;
        if (entry.overrideSoloed)
            bus.soloed = entry.soloed;
        if (entry.overrideLowpassHighFrequencyGain)
            bus.lowpassHighFrequencyGain = std::clamp(entry.lowpassHighFrequencyGain, 0.0f, 1.0f);
    }
}

bool VansAudioManager::ApplyNamedBusSnapshot(const std::string& snapshotName)
{
    const auto it = m_NamedSnapshots.find(snapshotName);
    if (it == m_NamedSnapshots.end())
        return false;
    ApplyBusSnapshot(it->second);
    return true;
}

void VansAudioManager::ApplyMixConfig(const VansAudioMixConfig& config)
{
    for (const VansAudioMixBusConfig& busConfig : config.buses)
    {
        AudioBusState& bus = EditBus(busConfig.busName);
        SetAudioBusGainImmediate(bus, busConfig.gain);
        bus.muted = busConfig.muted;
        bus.soloed = busConfig.soloed;
        bus.lowpassHighFrequencyGain =
            std::clamp(busConfig.lowpassHighFrequencyGain, 0.0f, 1.0f);
    }

    m_NamedSnapshots = config.snapshots;
    ClearDuckingRules();
    for (AudioDuckingRule rule : config.duckingRules)
        AddDuckingRule(std::move(rule));

    if (!config.defaultSnapshot.empty())
        ApplyNamedBusSnapshot(config.defaultSnapshot);
}

void VansAudioManager::AddDuckingRule(AudioDuckingRule rule)
{
    rule.Normalize();
    if (rule.triggerBusName == rule.targetBusName)
        return;
    EditBus(rule.triggerBusName);
    EditBus(rule.targetBusName);
    m_DuckingRules.push_back({ std::move(rule), false });
}

void VansAudioManager::ClearDuckingRules()
{
    m_DuckingRules.clear();
    for (auto& [name, bus] : m_Buses)
        SetAudioBusDuckingGainImmediate(bus.state, 1.0f);
    m_MixDirty = true;
}

AudioBusState VansAudioManager::GetBusState(const std::string& busName) const
{
    return ReadBus(NormalizeAudioBusName(busName));
}

float VansAudioManager::GetEffectiveBusGain(const std::string& busName) const
{
    return GetLiveMix(NormalizeAudioBusName(busName)).gain;
}

float VansAudioManager::GetEffectiveBusLowpassHighFrequencyGain(
    const std::string& busName) const
{
    return GetLiveMix(NormalizeAudioBusName(busName)).lowpass;
}

std::vector<AudioBusDebugEntry> VansAudioManager::GetBusDebugSnapshot() const
{
    std::vector<AudioBusDebugEntry> snapshot;
    snapshot.reserve(m_Buses.size());

    const AudioBusState& master = ReadBus("Master");
    const bool anySoloed = HasSoloedBus();
    for (const auto& [name, bus] : m_Buses)
    {
        snapshot.push_back(AudioBusDebugEntry{
            name,
            bus.state,
            ComputeAudioBusEffectiveGain(master, bus.state, anySoloed, name == "Master"),
            bus.selectedVoices });
    }

    std::sort(snapshot.begin(), snapshot.end(),
        [](const AudioBusDebugEntry& lhs, const AudioBusDebugEntry& rhs)
        {
            if (lhs.name == "Master" || rhs.name == "Master")
                return lhs.name == "Master" && rhs.name != "Master";
            return lhs.name < rhs.name;
        });
    return snapshot;
}

std::vector<AudioDuckingRuleDebugEntry> VansAudioManager::GetDuckingRuleDebugSnapshot() const
{
    std::vector<AudioDuckingRuleDebugEntry> snapshot;
    snapshot.reserve(m_DuckingRules.size());
    for (const DuckingRule& entry : m_DuckingRules)
        snapshot.push_back({ entry.rule, entry.active });
    return snapshot;
}

void VansAudioManager::RecordVoiceLeaseTransition(
    bool hardwareActiveBefore,
    bool hardwareActiveAfter)
{
    if (hardwareActiveBefore && !hardwareActiveAfter)
        ++m_VoiceLeaseFrameStats.suspendedThisFrame;
    else if (!hardwareActiveBefore && hardwareActiveAfter)
        ++m_VoiceLeaseFrameStats.resumedThisFrame;
}

void VansAudioManager::SuppressResourceAutoPlay(const std::string& sourceName)
{
    if (!sourceName.empty())
        m_SuppressedResourceAutoPlay.insert(sourceName);
}

void VansAudioManager::PlayAutoPlay()
{
    for (auto& [name, node] : m_Nodes)
    {
        if (!node)
        {
            continue;
        }

        if (m_SuppressedResourceAutoPlay.count(name) != 0)
            continue;

        if (node->IsAutoPlay())
        {
            ApplyVoiceMix(*node);
            node->Play();
            VANS_LOG("[VansAudioManager] AutoPlay: " << name);
        }
    }
}

void VansAudioManager::StopAll()
{
	std::vector<VansAudioOneShotHandle> oneShots;
	m_OneShots.ForEach([&](VansAudioOneShotHandle handle, auto& binding)
	{
		if (auto* voice = binding->GetVoice())
			voice->Stop();
		oneShots.push_back(handle);
	});
	for (VansAudioOneShotHandle handle : oneShots) m_OneShots.Release(handle);
    for (auto& [name, node] : m_Nodes)
    {
        if (node)
        {
            node->Stop();
        }
    }
    for (DuckingRule& entry : m_DuckingRules)
        entry.active = false;
    for (auto& [name, bus] : m_Buses)
    {
        bus.selectedVoices = 0;
        SetAudioBusDuckingGainImmediate(bus.state, 1.0f);
    }
    m_VoiceLeaseFrameStats = {};
    m_MixDirty = true;
    m_MixFrameActive = false;
}

void VansAudioManager::Clear()
{
	m_OneShots.Clear();
    for (auto& [name, node] : m_Nodes)
    {
        if (node)
        {
            node->Close();
        }
    }
    m_Nodes.clear();
    m_Buses.clear();
    m_NamedSnapshots.clear();
    m_DuckingRules.clear();
    m_VoiceLeaseFrameStats = {};
    m_MixDirty = true;
    m_MixFrameActive = false;
    m_SuppressedResourceAutoPlay.clear();
}

} // namespace VansEngine
