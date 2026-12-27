#include "VansAudioSystem.h"
#include "VansAudioVoice.h"
#include "../Util/VansLog.h"

// OpenAL-Soft 头文件仅在此 .cpp 中引入，不暴露到其他模块
#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>
#include <AL/efx.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace VansEngine
{
namespace
{
struct EfxApi
{
    LPALGENEFFECTS GenEffects = nullptr;
    LPALDELETEEFFECTS DeleteEffects = nullptr;
    LPALEFFECTI Effecti = nullptr;
    LPALEFFECTF Effectf = nullptr;
    LPALGENFILTERS GenFilters = nullptr;
    LPALDELETEFILTERS DeleteFilters = nullptr;
    LPALFILTERI Filteri = nullptr;
    LPALFILTERF Filterf = nullptr;
    LPALGENAUXILIARYEFFECTSLOTS GenAuxiliaryEffectSlots = nullptr;
    LPALDELETEAUXILIARYEFFECTSLOTS DeleteAuxiliaryEffectSlots = nullptr;
    LPALAUXILIARYEFFECTSLOTI AuxiliaryEffectSloti = nullptr;
    LPALAUXILIARYEFFECTSLOTF AuxiliaryEffectSlotf = nullptr;

    bool IsLoaded() const
    {
        return GenEffects && DeleteEffects && Effecti && Effectf &&
            GenFilters && DeleteFilters && Filteri && Filterf &&
            GenAuxiliaryEffectSlots && DeleteAuxiliaryEffectSlots &&
            AuxiliaryEffectSloti && AuxiliaryEffectSlotf;
    }
};

EfxApi g_EfxApi;

template <typename T>
T LoadEfxProc(const char* name)
{
    return reinterpret_cast<T>(alGetProcAddress(name));
}

void ClearAlErrors()
{
    while (alGetError() != AL_NO_ERROR) {}
}

bool ConfigureLowpass(std::uint32_t& id, float gain, float highFrequencyGain)
{
    ALuint filter = id;
    if (!filter)
    {
        ClearAlErrors();
        g_EfxApi.GenFilters(1, &filter);
        if (alGetError() != AL_NO_ERROR || !filter)
        {
            VANS_LOG_WARN("[VansAudioSystem] Failed to create EFX lowpass filter");
            return false;
        }
        id = filter;
    }
    g_EfxApi.Filteri(filter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
    g_EfxApi.Filterf(filter, AL_LOWPASS_GAIN, gain);
    g_EfxApi.Filterf(filter, AL_LOWPASS_GAINHF, highFrequencyGain);
    return true;
}

void ResetSourceDefaults(ALuint source)
{
    const VansAudioProperties properties;
    const AudioConeSettings cone;
    alSourceStop(source);
    alSourcei(source, AL_BUFFER, 0);
    alSourcef(source, AL_GAIN, properties.m_Volume);
    alSourcef(source, AL_PITCH, properties.m_Pitch);
    alSourcei(source, AL_LOOPING, properties.m_Loop ? AL_TRUE : AL_FALSE);
    alSourcei(source, AL_SOURCE_RELATIVE, properties.m_Spatial ? AL_FALSE : AL_TRUE);
    alSource3f(source, AL_POSITION, properties.m_StereoPan, 0.0f, 0.0f);
    alSource3f(source, AL_VELOCITY, 0.0f, 0.0f, 0.0f);
    alSource3f(source, AL_DIRECTION, 0.0f, 0.0f, 1.0f);
    alSourcef(source, AL_CONE_INNER_ANGLE, cone.innerAngleDegrees);
    alSourcef(source, AL_CONE_OUTER_ANGLE, cone.outerAngleDegrees);
    alSourcef(source, AL_CONE_OUTER_GAIN, cone.outerGain);
}

const char* HrtfStatusName(ALCint status)
{
    switch (status)
    {
    case ALC_HRTF_DISABLED_SOFT: return "disabled";
    case ALC_HRTF_ENABLED_SOFT: return "enabled";
    case ALC_HRTF_DENIED_SOFT: return "denied";
    case ALC_HRTF_REQUIRED_SOFT: return "required";
    case ALC_HRTF_HEADPHONES_DETECTED_SOFT: return "headphones_detected";
    case ALC_HRTF_UNSUPPORTED_FORMAT_SOFT: return "unsupported_format";
    default: return "unknown";
    }
}

bool IsHrtfActive(ALCint status)
{
    return status == ALC_HRTF_ENABLED_SOFT ||
        status == ALC_HRTF_REQUIRED_SOFT ||
        status == ALC_HRTF_HEADPHONES_DETECTED_SOFT;
}

ALCenum OutputSpecifier()
{
    return alcIsExtensionPresent(nullptr, "ALC_ENUMERATE_ALL_EXT")
        ? ALC_ALL_DEVICES_SPECIFIER : ALC_DEVICE_SPECIFIER;
}

const ALCint* HrtfAttributes(ALCdevice* device, VansAudioHrtfMode mode)
{
    if (!alcIsExtensionPresent(device, "ALC_SOFT_HRTF")) return nullptr;
    static constexpr ALCint on[] = { ALC_HRTF_SOFT, ALC_TRUE, 0 };
    static constexpr ALCint off[] = { ALC_HRTF_SOFT, ALC_FALSE, 0 };
    return mode == VansAudioHrtfMode::Disabled ? off : on;
}

bool ReadOutput(ALCdevice* device, VansAudioHrtfMode policy, std::string& name, std::string& status)
{
    const bool supported = alcIsExtensionPresent(device, "ALC_SOFT_HRTF");
    ALCint hrtf = ALC_HRTF_DISABLED_SOFT;
    if (supported) alcGetIntegerv(device, ALC_HRTF_STATUS_SOFT, 1, &hrtf);
    const auto actual = alcGetString(device, OutputSpecifier());
    name = actual ? actual : "";
    status = supported ? HrtfStatusName(hrtf) : "unsupported";
    return policy == VansAudioHrtfMode::Enabled ||
        IsHrtfActive(hrtf) == (policy == VansAudioHrtfMode::Required);
}
}

const char* VansAudioSourceAcquireStatusName(VansAudioSourceAcquireStatus status)
{
    switch (status)
    {
    case VansAudioSourceAcquireStatus::Acquired: return "acquired";
    case VansAudioSourceAcquireStatus::NotInitialized: return "not_initialized";
    case VansAudioSourceAcquireStatus::LimitReached: return "limit_reached";
    case VansAudioSourceAcquireStatus::BackendFailure: return "backend_failure";
    default: return "unknown";
    }
}

// ===========================================================================
// GetInstance — 单例访问器
// ===========================================================================
VansAudioSystem& VansAudioSystem::GetInstance()
{
    static VansAudioSystem s_Instance;
    return s_Instance;
}

// ===========================================================================
// Initialize — 打开默认设备，创建并激活上下文
// ===========================================================================
bool VansAudioSystem::Initialize(const VansAudioDeviceConfig& config)
{
    if (m_Initialized)
    {
        std::string error;
        const bool applied = ApplyDeviceConfig(config, error);
        if (!applied)
            VANS_LOG_ERROR("[VansAudioSystem] " << error);
        return applied;
    }

    const VansAudioDeviceConfig candidate = NormalizeAudioDeviceConfig(config);
    const auto mode = candidate.m_HrtfMode;
    auto* device = alcOpenDevice(candidate.m_OutputDevice.empty() ? nullptr : candidate.m_OutputDevice.c_str());
    if (!device)
    {
        VANS_LOG_ERROR("[VansAudioSystem] Cannot open requested audio output");
        return false;
    }
    ALCcontext* ctx = nullptr;
    const auto fail = [&](const char* reason)
    {
        VANS_LOG_ERROR("[VansAudioSystem] " << reason);
        if (ctx)
        {
            if (alcGetCurrentContext() == ctx) alcMakeContextCurrent(nullptr);
            alcDestroyContext(ctx);
        }
        alcCloseDevice(device);
        return false;
    };
    const auto* attributes = HrtfAttributes(device, mode);
    if (!attributes && mode == VansAudioHrtfMode::Required)
        return fail("Required HRTF is not supported");
    ctx = alcCreateContext(device, attributes);
    if (attributes && !ctx && mode == VansAudioHrtfMode::Enabled)
    {
        VANS_LOG_WARN("[VansAudioSystem] Retrying default context on the requested output");
        ctx = alcCreateContext(device, nullptr);
    }
    if (!ctx || !alcMakeContextCurrent(ctx))
        return fail("Could not activate the audio context");
    if (!ReadOutput(device, mode, m_ActiveDeviceName, m_HrtfStatus))
    {
        m_ActiveDeviceName.clear();
        m_HrtfStatus = "unavailable";
        return fail("Device did not honor the requested HRTF policy");
    }

    m_Device = static_cast<void*>(device);
    m_Context = static_cast<void*>(ctx);
    m_DeviceConfig = candidate;
    m_Initialized = true;
    m_PooledSources.clear();
    m_ActiveSources.clear();
    m_SourceLimitRejections = 0;
    m_SourceBackendFailures = 0;

    // 初始化 listener 默认值
    alListener3f(AL_POSITION,    0.0f, 0.0f,  0.0f);
    alListener3f(AL_VELOCITY,    0.0f, 0.0f,  0.0f);
    const float orientation[6] = { 0.0f, 0.0f, -1.0f,  0.0f, 1.0f, 0.0f };
    alListenerfv(AL_ORIENTATION, orientation);
    alListenerf(AL_GAIN, m_DeviceConfig.m_MasterGain);

    m_PollDisconnect = alcIsExtensionPresent(device, "ALC_EXT_disconnect") &&
        alcIsExtensionPresent(device, "ALC_SOFT_reopen_device");
    if (m_PollDisconnect && alIsExtensionPresent("AL_SOFTX_hold_on_disconnect"))
        alDisable(alGetEnumValue("AL_STOP_SOURCES_ON_DISCONNECT_SOFT"));
    m_NextProbe = {};
    VANS_LOG("[VansAudioSystem] Initialized device="
        << (m_ActiveDeviceName.empty() ? "(unknown)" : m_ActiveDeviceName)
        << ", hrtfPolicy=" << VansAudioHrtfModeName(m_DeviceConfig.m_HrtfMode)
        << ", hrtfStatus=" << m_HrtfStatus
        << ", sourceLimit=" << m_DeviceConfig.m_SourceLimit);

    // Distance attenuation is authored and applied by VansAudioVoice.
    // Keep OpenAL source positions active for panning while avoiding a second attenuation pass.
    alDistanceModel(AL_NONE);
    InitializeEffects();
    return true;
}

bool VansAudioSystem::ApplyDeviceConfig(const VansAudioDeviceConfig& config, std::string& error)
{
    const VansAudioDeviceConfig candidate = NormalizeAudioDeviceConfig(config);
    if (!m_Initialized)
    {
        if (Initialize(candidate))
        {
            error.clear();
            return true;
        }
        error = "Audio device configuration could not be initialized";
        return false;
    }

    if (candidate.m_HrtfMode == m_DeviceConfig.m_HrtfMode)
    {
        if (candidate.m_OutputDevice != m_DeviceConfig.m_OutputDevice && !SelectOutput(candidate.m_OutputDevice))
        {
            error = "Audio output change failed";
            return false;
        }
        SetMasterVolume(candidate.m_MasterGain);
        SetSourceLimit(candidate.m_SourceLimit);
        error.clear();
        return true;
    }
    if (!m_ActiveSources.empty())
    {
        error = "Audio device configuration cannot change while sources are active";
        return false;
    }

    const VansAudioDeviceConfig previous = m_DeviceConfig;
    Shutdown();
    if (Initialize(candidate))
    {
        error.clear();
        return true;
    }

    const bool restored = Initialize(previous);
    error = restored
        ? "Audio device configuration failed; the previous configuration was restored"
        : "Audio device configuration and rollback both failed";
    return false;
}

std::vector<std::string> VansAudioSystem::ListOutputs()
{
    std::vector<std::string> names;
    const auto attr = OutputSpecifier();
    if (attr == ALC_DEVICE_SPECIFIER && !alcIsExtensionPresent(nullptr, "ALC_ENUMERATION_EXT"))
        return names;
    for (auto p = alcGetString(nullptr, attr); p && *p; p += std::strlen(p) + 1)
        names.emplace_back(p);
    return names;
}

bool VansAudioSystem::SelectOutput(const std::string& name)
{
    auto* device = static_cast<ALCdevice*>(m_Device);
    if (!device || name.find('\0') != std::string::npos || !alcIsExtensionPresent(device, "ALC_SOFT_reopen_device"))
        return false;
    const auto reopen = reinterpret_cast<LPALCREOPENDEVICESOFT>(alcGetProcAddress(device, "alcReopenDeviceSOFT"));
    // Move the existing context. Rebuilding it would invalidate every leased source and buffer.
    const auto mode = m_DeviceConfig.m_HrtfMode;
    const auto* attributes = HrtfAttributes(device, mode);
    const auto moveTo = [&](const std::string& target) {
        return reopen(device, target.empty() ? nullptr : target.c_str(), attributes);
    };
    if (!reopen || !moveTo(name)) return false;
    if (!ReadOutput(device, mode, m_ActiveDeviceName, m_HrtfStatus))
    {
        if (!moveTo(m_DeviceConfig.m_OutputDevice) || !ReadOutput(device, mode, m_ActiveDeviceName, m_HrtfStatus))
            VANS_LOG_ERROR("[VansAudioSystem] Could not restore output after HRTF rejection");
        return false;
    }
    m_DeviceConfig.m_OutputDevice = name;
    return true;
}

VansAudioSourceAcquireStatus VansAudioSystem::TryAcquireSource(std::uint32_t& sourceId)
{
    sourceId = 0;
    if (!m_Initialized)
        return VansAudioSourceAcquireStatus::NotInitialized;

    if (m_ActiveSources.size() >= m_DeviceConfig.m_SourceLimit)
    {
        ++m_SourceLimitRejections;
        return VansAudioSourceAcquireStatus::LimitReached;
    }

    if (!m_PooledSources.empty())
    {
        sourceId = m_PooledSources.back();
        m_PooledSources.pop_back();
        m_ActiveSources.insert(sourceId);
        ResetSourceDefaults(static_cast<ALuint>(sourceId));
        ClearAlErrors();
        return VansAudioSourceAcquireStatus::Acquired;
    }

    ALuint source = 0;
    ClearAlErrors();
    alGenSources(1, &source);
    const ALenum generationError = alGetError();
    if (generationError != AL_NO_ERROR || source == 0)
    {
        if (source != 0)
            alDeleteSources(1, &source);
        ++m_SourceBackendFailures;
        return VansAudioSourceAcquireStatus::BackendFailure;
    }
    sourceId = static_cast<std::uint32_t>(source);
    m_ActiveSources.insert(sourceId);
    return VansAudioSourceAcquireStatus::Acquired;
}

void VansAudioSystem::ReleaseSource(std::uint32_t& sourceId)
{
    ALuint source = std::exchange(sourceId, 0u);
    if (!source || !m_Initialized) return;
    if (!m_ActiveSources.erase(source))
    {
        VANS_LOG_WARN("[VansAudioSystem] Ignored release of unknown source " << source);
        return;
    }
    ResetSourceDefaults(source);
    ClearAlErrors();
    if (m_ActiveSources.size() + m_PooledSources.size() >= m_DeviceConfig.m_SourceLimit)
        alDeleteSources(1, &source);
    else
        m_PooledSources.push_back(source);
}

void VansAudioSystem::SetSourceLimit(std::size_t sourceLimit)
{
    m_DeviceConfig.m_SourceLimit = std::clamp<std::size_t>(sourceLimit, 1, 256);
    if (!m_Initialized)
        return;

    while (m_ActiveSources.size() + m_PooledSources.size() > m_DeviceConfig.m_SourceLimit &&
        !m_PooledSources.empty())
    {
        ALuint source = static_cast<ALuint>(m_PooledSources.back());
        m_PooledSources.pop_back();
        alDeleteSources(1, &source);
    }
}

void VansAudioSystem::InitializeEffects()
{
    m_EfxSupported = false;
    m_DefaultReverbEffect = 0;
    m_DefaultReverbSlot = 0;

    auto* device = static_cast<ALCdevice*>(m_Device);
    if (!device || !alcIsExtensionPresent(device, ALC_EXT_EFX_NAME))
    {
        VANS_LOG_WARN("[VansAudioSystem] OpenAL EFX is not available; reverb will be disabled");
        return;
    }

    g_EfxApi.GenEffects = LoadEfxProc<LPALGENEFFECTS>("alGenEffects");
    g_EfxApi.DeleteEffects = LoadEfxProc<LPALDELETEEFFECTS>("alDeleteEffects");
    g_EfxApi.Effecti = LoadEfxProc<LPALEFFECTI>("alEffecti");
    g_EfxApi.Effectf = LoadEfxProc<LPALEFFECTF>("alEffectf");
    g_EfxApi.GenFilters = LoadEfxProc<LPALGENFILTERS>("alGenFilters");
    g_EfxApi.DeleteFilters = LoadEfxProc<LPALDELETEFILTERS>("alDeleteFilters");
    g_EfxApi.Filteri = LoadEfxProc<LPALFILTERI>("alFilteri");
    g_EfxApi.Filterf = LoadEfxProc<LPALFILTERF>("alFilterf");
    g_EfxApi.GenAuxiliaryEffectSlots =
        LoadEfxProc<LPALGENAUXILIARYEFFECTSLOTS>("alGenAuxiliaryEffectSlots");
    g_EfxApi.DeleteAuxiliaryEffectSlots =
        LoadEfxProc<LPALDELETEAUXILIARYEFFECTSLOTS>("alDeleteAuxiliaryEffectSlots");
    g_EfxApi.AuxiliaryEffectSloti =
        LoadEfxProc<LPALAUXILIARYEFFECTSLOTI>("alAuxiliaryEffectSloti");
    g_EfxApi.AuxiliaryEffectSlotf =
        LoadEfxProc<LPALAUXILIARYEFFECTSLOTF>("alAuxiliaryEffectSlotf");

    if (!g_EfxApi.IsLoaded())
    {
        VANS_LOG_WARN("[VansAudioSystem] OpenAL EFX extension is present but function loading failed");
        return;
    }

    ALuint effect = 0;
    ALuint slot = 0;
    ClearAlErrors();
    g_EfxApi.GenEffects(1, &effect);
    g_EfxApi.GenAuxiliaryEffectSlots(1, &slot);
    if (alGetError() != AL_NO_ERROR || effect == 0 || slot == 0)
    {
        if (slot != 0)
            g_EfxApi.DeleteAuxiliaryEffectSlots(1, &slot);
        if (effect != 0)
            g_EfxApi.DeleteEffects(1, &effect);
        VANS_LOG_WARN("[VansAudioSystem] Failed to create OpenAL EFX default reverb resources");
        return;
    }

    g_EfxApi.Effecti(effect, AL_EFFECT_TYPE, AL_EFFECT_REVERB);
    m_DefaultReverbEffect = effect;
    m_HasCommittedDefaultReverbParameters = false;
    CommitDefaultReverbParameters();
    g_EfxApi.AuxiliaryEffectSloti(slot, AL_EFFECTSLOT_EFFECT, static_cast<ALint>(effect));
    g_EfxApi.AuxiliaryEffectSlotf(slot, AL_EFFECTSLOT_GAIN, m_DefaultReverbWetGain);

    if (alGetError() != AL_NO_ERROR)
    {
        g_EfxApi.AuxiliaryEffectSloti(slot, AL_EFFECTSLOT_EFFECT, AL_EFFECTSLOT_NULL);
        g_EfxApi.DeleteAuxiliaryEffectSlots(1, &slot);
        g_EfxApi.DeleteEffects(1, &effect);
        VANS_LOG_WARN("[VansAudioSystem] Failed to initialize OpenAL EFX default reverb");
        return;
    }

    m_DefaultReverbSlot = slot;
    m_LastCommittedDefaultReverbWetGain = m_DefaultReverbWetGain;
    m_EfxSupported = true;
    VANS_LOG("[VansAudioSystem] OpenAL EFX default reverb slot initialized");
}

void VansAudioSystem::ShutdownEffects()
{
    if (m_DefaultReverbSlot != 0 && g_EfxApi.DeleteAuxiliaryEffectSlots)
    {
        ALuint slot = static_cast<ALuint>(m_DefaultReverbSlot);
        if (g_EfxApi.AuxiliaryEffectSloti)
            g_EfxApi.AuxiliaryEffectSloti(slot, AL_EFFECTSLOT_EFFECT, AL_EFFECTSLOT_NULL);
        g_EfxApi.DeleteAuxiliaryEffectSlots(1, &slot);
    }
    if (m_DefaultReverbEffect != 0 && g_EfxApi.DeleteEffects)
    {
        ALuint effect = static_cast<ALuint>(m_DefaultReverbEffect);
        g_EfxApi.DeleteEffects(1, &effect);
    }
    m_DefaultReverbSlot = 0;
    m_DefaultReverbEffect = 0;
    m_EfxSupported = false;
    m_LastCommittedDefaultReverbWetGain = -1.0f;
    m_DefaultReverbPreset = AudioReverbPreset::Generic;
    m_DefaultReverbPresetName = AudioReverbPresetToString(AudioReverbPreset::Generic);
    m_DefaultReverbParameters = GetAudioReverbPresetParameters(AudioReverbPreset::Generic);
    m_LastCommittedDefaultReverbParameters = AudioReverbPresetParameters{};
    m_HasCommittedDefaultReverbParameters = false;
}

void VansAudioSystem::CommitDefaultReverbParameters()
{
    if (m_DefaultReverbEffect == 0 || !g_EfxApi.Effectf)
        return;
    m_DefaultReverbParameters.Normalize();
    if (m_HasCommittedDefaultReverbParameters &&
        AudioReverbPresetParametersNearlyEqual(
            m_LastCommittedDefaultReverbParameters,
            m_DefaultReverbParameters))
    {
        return;
    }

    const AudioReverbPresetParameters params = m_DefaultReverbParameters;
    g_EfxApi.Effectf(static_cast<ALuint>(m_DefaultReverbEffect), AL_REVERB_DENSITY, params.density);
    g_EfxApi.Effectf(static_cast<ALuint>(m_DefaultReverbEffect), AL_REVERB_DIFFUSION, params.diffusion);
    g_EfxApi.Effectf(static_cast<ALuint>(m_DefaultReverbEffect), AL_REVERB_GAIN, params.gain);
    g_EfxApi.Effectf(static_cast<ALuint>(m_DefaultReverbEffect), AL_REVERB_GAINHF, params.gainHF);
    g_EfxApi.Effectf(static_cast<ALuint>(m_DefaultReverbEffect), AL_REVERB_DECAY_TIME, params.decayTime);
    m_LastCommittedDefaultReverbParameters = params;
    m_HasCommittedDefaultReverbParameters = true;
}

bool VansAudioSystem::ApplyDefaultReverbSend(
    std::uint32_t sourceId,
    float sendGain,
    std::uint32_t& sourceSendFilter) const
{
    if (sourceId == 0)
        return false;

    const float clampedSend = std::clamp(sendGain, 0.0f, 1.0f);
    if (!m_EfxSupported || m_DefaultReverbSlot == 0 || clampedSend <= 0.0001f)
    {
        alSource3i(
            static_cast<ALuint>(sourceId),
            AL_AUXILIARY_SEND_FILTER,
            AL_EFFECTSLOT_NULL,
            0,
            AL_FILTER_NULL);
        ReleaseSourceEffectFilter(sourceSendFilter);
        return clampedSend <= 0.0001f;
    }

    if (!ConfigureLowpass(sourceSendFilter, clampedSend, 1.0f))
        return false;
    alSource3i(
        static_cast<ALuint>(sourceId),
        AL_AUXILIARY_SEND_FILTER,
        static_cast<ALint>(m_DefaultReverbSlot),
        0,
        static_cast<ALint>(sourceSendFilter));

    const ALenum error = alGetError();
    if (error != AL_NO_ERROR)
    {
        VANS_LOG_WARN("[VansAudioSystem] Failed to apply EFX reverb send, error=" << error);
        return false;
    }
    return true;
}

bool VansAudioSystem::ApplySourceDirectLowpass(
    std::uint32_t sourceId,
    float highFrequencyGain,
    std::uint32_t& sourceFilter) const
{
    if (sourceId == 0)
        return false;

    const float clampedHighFrequencyGain = std::clamp(highFrequencyGain, 0.0f, 1.0f);
    if (!m_EfxSupported || clampedHighFrequencyGain >= 0.999f)
    {
        alSourcei(static_cast<ALuint>(sourceId), AL_DIRECT_FILTER, AL_FILTER_NULL);
        ReleaseSourceEffectFilter(sourceFilter);
        return clampedHighFrequencyGain >= 0.999f;
    }

    if (!ConfigureLowpass(sourceFilter, 1.0f, clampedHighFrequencyGain))
        return false;
    alSourcei(static_cast<ALuint>(sourceId), AL_DIRECT_FILTER, static_cast<ALint>(sourceFilter));

    const ALenum error = alGetError();
    if (error != AL_NO_ERROR)
    {
        VANS_LOG_WARN("[VansAudioSystem] Failed to apply EFX direct lowpass, error=" << error);
        return false;
    }
    return true;
}

void VansAudioSystem::ReleaseSourceEffectFilter(std::uint32_t& sourceSendFilter) const
{
    if (sourceSendFilter == 0 || !g_EfxApi.DeleteFilters)
        return;
    ALuint filter = static_cast<ALuint>(sourceSendFilter);
    g_EfxApi.DeleteFilters(1, &filter);
    sourceSendFilter = 0;
}

void VansAudioSystem::SetDefaultReverbWetGain(float wetGain)
{
    m_DefaultReverbWetGain = std::clamp(wetGain, 0.0f, 1.0f);
    if (!m_EfxSupported || m_DefaultReverbSlot == 0 || !g_EfxApi.AuxiliaryEffectSlotf)
        return;

    if (m_LastCommittedDefaultReverbWetGain >= 0.0f &&
        std::abs(m_DefaultReverbWetGain - m_LastCommittedDefaultReverbWetGain) < 0.0005f)
    {
        return;
    }

    g_EfxApi.AuxiliaryEffectSlotf(
        static_cast<ALuint>(m_DefaultReverbSlot),
        AL_EFFECTSLOT_GAIN,
        m_DefaultReverbWetGain);
    m_LastCommittedDefaultReverbWetGain = m_DefaultReverbWetGain;
}

void VansAudioSystem::SetDefaultReverbPreset(AudioReverbPreset preset)
{
    m_DefaultReverbPreset = preset;
    m_DefaultReverbPresetName = AudioReverbPresetToString(preset);
    m_DefaultReverbParameters = GetAudioReverbPresetParameters(preset);
    if (!m_EfxSupported || m_DefaultReverbEffect == 0)
        return;
    CommitDefaultReverbParameters();
}

void VansAudioSystem::SetDefaultReverbParameters(
    AudioReverbPresetParameters parameters,
    const char* presetName)
{
    parameters.Normalize();
    m_DefaultReverbParameters = parameters;
    if (presetName && *presetName)
        m_DefaultReverbPresetName = presetName;
    if (!m_EfxSupported || m_DefaultReverbEffect == 0)
        return;
    CommitDefaultReverbParameters();
}

void VansAudioSystem::SetPlaybackPaused(bool paused)
{
    // Suspend the device clock without changing individual voices' play states.
    auto* device = static_cast<ALCdevice*>(m_Device);
    if (!device || !m_Initialized) return;
    auto suspend = reinterpret_cast<LPALCDEVICEPAUSESOFT>(alcGetProcAddress(device, "alcDevicePauseSOFT"));
    auto resume = reinterpret_cast<LPALCDEVICERESUMESOFT>(alcGetProcAddress(device, "alcDeviceResumeSOFT"));
    if (suspend && resume)
    {
        if (paused) suspend(device);
        else resume(device);
    }
    else VANS_LOG_WARN("[Audio] Device pause is unavailable");
}

// Shutdown — 释放上下文和设备
void VansAudioSystem::Shutdown()
{
    if (!m_Initialized)
        return;

    ShutdownEffects();
    if (!m_ActiveSources.empty())
    {
        VANS_LOG_WARN("[VansAudioSystem] Shutdown reclaiming "
            << m_ActiveSources.size() << " active source lease(s)");
    }
    if (!m_PooledSources.empty())
        alDeleteSources(static_cast<ALsizei>(m_PooledSources.size()), m_PooledSources.data());
    m_PooledSources.clear();
    for (ALuint source : m_ActiveSources)
        alDeleteSources(1, &source);
    m_ActiveSources.clear();
    alcMakeContextCurrent(nullptr);

    alcDestroyContext(static_cast<ALCcontext*>(std::exchange(m_Context, nullptr)));
    alcCloseDevice(static_cast<ALCdevice*>(std::exchange(m_Device, nullptr)));

    m_Initialized = false;
    m_ActiveDeviceName.clear();
    m_HrtfStatus = "unavailable";
    VANS_LOG("[VansAudioSystem] 已关闭");
}

// ===========================================================================
// UpdateListener — 每帧更新监听者空间变换
// ===========================================================================
void VansAudioSystem::UpdateListener(float px, float py, float pz,
                                      float fx, float fy, float fz,
                                      float ux, float uy, float uz,
                                      float vx, float vy, float vz)
{
    if (!m_Initialized) return;
    const auto now = std::chrono::steady_clock::now();
    if (m_PollDisconnect && now >= m_NextProbe)
    {
        m_NextProbe = now + std::chrono::seconds(1);
        ALCint connected = ALC_TRUE;
        alcGetIntegerv(static_cast<ALCdevice*>(m_Device), ALC_CONNECTED, 1, &connected);
        if (!connected && !SelectOutput(m_DeviceConfig.m_OutputDevice)) return;
    }

    alListener3f(AL_POSITION, px, py, pz);
    alListener3f(AL_VELOCITY, vx, vy, vz);

    // OpenAL orientation 格式：[forward(3), up(3)]
    const float orientation[6] = { fx, fy, fz, ux, uy, uz };
    alListenerfv(AL_ORIENTATION, orientation);
}

// ===========================================================================
// SetMasterVolume
// ===========================================================================
void VansAudioSystem::SetMasterVolume(float gain)
{
    m_DeviceConfig.m_MasterGain = std::clamp(gain, 0.0f, 1.0f);
    if (!m_Initialized) return;
    alListenerf(AL_GAIN, m_DeviceConfig.m_MasterGain);
}

} // namespace VansEngine
