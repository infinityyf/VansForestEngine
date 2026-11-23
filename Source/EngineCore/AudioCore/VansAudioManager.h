#pragma once
#include "VansAudioBus.h"
#include "VansAudioNode.h"
#include "VansAudioSourceBinding.h"
#include "../RuntimeCore/VansGenerationPool.h"
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <string>
#include <vector>

namespace Vans
{
    struct VansSceneAudioResourceRequest;
}

namespace VansEngine
{
    struct VansAudioMixConfig;

    struct AudioBusDebugEntry
    {
        std::string name;
        AudioBusState state;
        float effectiveGain = 1.0f;
        int activeVoiceCount = 0;
    };

    struct AudioDuckingRuleDebugEntry
    {
        AudioDuckingRule rule;
        bool active = false;
    };

    struct AudioVoiceLeaseFrameStats
    {
        int suspendedThisFrame = 0;
        int resumedThisFrame = 0;
    };

    using VansAudioOneShotHandle = Vans::VansGenerationHandle;

    struct VansAudioOneShotRequest
    {
        std::string sourceName;
        float volume = 1.0f;
        float pitch = 1.0f;
        float stereoPan = 0.0f;
        std::string bus = "SFX";
        bool spatial = false;
        bool loop = false;
        float referenceDistance = 1.0f;
        float maxDistance = 100.0f;
        float rolloff = 1.0f;
        float reverbSend = 0.0f;
        float positionX = 0.0f;
        float positionY = 0.0f;
        float positionZ = 0.0f;
        double startSeconds = 0.0;
    };

    // ===========================================================================
    // VansAudioManager — 管理场景内所有音频节点的生命周期
    //
    // 对标 VansVideoManager（VansGraphics 命名空间），但音频无 GPU 依赖，
    // 因此放在 VansEngine 命名空间下。
    //
    // 使用方式：
    //   VansScene 内嵌一个 VansAudioManager 成员，无需 new/delete。
    //
    // 加载流程：Load() 消费 typed resource audio batch，逐条创建
    // VansAudioNode 并调用 Open() 加载解码。运行时组件通过既有绑定接口控制实例。
    //
    // 卸载策略：
    //   UnLoadProject -> Clear()：停止后台线程 + 释放所有资源
    //   UnloadScene   -> StopAll()：仅停止播放，保留已解码资源（静态模式）
    // ===========================================================================
    class VansAudioManager
    {
    public:
        VansAudioManager()  = default;
        ~VansAudioManager();

        VansAudioManager(const VansAudioManager&)            = delete;
        VansAudioManager& operator=(const VansAudioManager&) = delete;
        VansAudioManager(VansAudioManager&&)                 = default;
        VansAudioManager& operator=(VansAudioManager&&)      = default;

        // ── 项目级加载（LoadResources 中调用） ──────────────────────────────
        // audioArray: generated descriptors containing resolved path/playback settings.
        void Load(const std::vector<Vans::VansSceneAudioResourceRequest>& audios);

        // ── 按资产 GUID 查找，未找到返回 nullptr ─────────────────────────────
        VansAudioNode* Get(const std::string& assetGuid) const;
        // 按音频资产自身配置创建一次性播放实例；GAF 与脚本空间音效共用同一条路径。
        VansAudioOneShotHandle PlayAssetOneShot(
            const std::string& sourceName,
            float volumeScale = 1.0f,
            float pitchScale = 1.0f,
            bool spatial = false,
            float positionX = 0.0f,
            float positionY = 0.0f,
            float positionZ = 0.0f);
        VansAudioOneShotHandle PlayOneShot(const VansAudioOneShotRequest& request);
        bool StopOneShot(VansAudioOneShotHandle handle);

        // Freeze mix before gameplay. Scene-selected voices supply this frame's
        // ducking inputs. TickAll advances the faders for the next frame.
        void BeginMixFrame();
        bool IsMixFrameActive() const { return m_MixFrameActive; }
        float GetFrameBusGain(const VansAudioVoice& voice) const;
        void ApplyVoiceMix(VansAudioVoice& voice) const;
        void SubmitSelectedDuckingVoice(const VansAudioVoice& voice);

        // ── 每帧驱动（VansScene::Tick 中调用） ──────────────────────────────
        // deltaTime : 本帧耗时（秒），用于推进 Bus fade 与 ducking fade
        // camPosX/Y/Z : 主摄像机世界坐标（传给 OpenAL Listener）
        // camFwdX/Y/Z : 摄像机 Forward 方向（归一化）
        // camUpX/Y/Z  : 摄像机 Up 方向（归一化）
        void TickAll(double deltaTime,
                     float camPosX, float camPosY, float camPosZ,
                     float camFwdX, float camFwdY, float camFwdZ,
                     float camUpX,  float camUpY,  float camUpZ,
                     float camVelX = 0.0f, float camVelY = 0.0f, float camVelZ = 0.0f);

        void SetBusGain(const std::string& busName, float gain);
        void SetBusLowpassHighFrequencyGain(const std::string& busName, float highFrequencyGain);
        void SetBusMuted(const std::string& busName, bool muted);
        void SetBusSoloed(const std::string& busName, bool soloed);
        void FadeBusGain(const std::string& busName, float targetGain, float fadeSeconds);
        void ApplyBusSnapshot(const AudioBusSnapshot& snapshot);
        bool ApplyNamedBusSnapshot(const std::string& snapshotName);
        void ApplyMixConfig(const VansAudioMixConfig& config);
        void AddDuckingRule(AudioDuckingRule rule);
        void ClearDuckingRules();
        AudioBusState GetBusState(const std::string& busName) const;
        float GetEffectiveBusGain(const std::string& busName) const;
        float GetEffectiveBusLowpassHighFrequencyGain(const std::string& busName) const;
        std::vector<AudioBusDebugEntry> GetBusDebugSnapshot() const;
        std::vector<AudioDuckingRuleDebugEntry> GetDuckingRuleDebugSnapshot() const;
        void RecordVoiceLeaseTransition(bool hardwareActiveBefore, bool hardwareActiveAfter);
        AudioVoiceLeaseFrameStats GetVoiceLeaseFrameStats() const { return m_VoiceLeaseFrameStats; }
        void SuppressResourceAutoPlay(const std::string& sourceName);

        // ── 场景切换时停止所有播放（不释放资源） ─────────────────────────────
        void StopAll();

        // ── 场景（重新）加载完成后，把所有 auto_play=true 的节点重新 Play ──────
        void PlayAutoPlay();

        // ── 项目卸载时释放全部资源 ────────────────────────────────────────────
        void Clear();

        bool   IsEmpty() const { return m_Nodes.empty(); }
        size_t Count()   const { return m_Nodes.size();  }

    private:
        // asset GUID → VansAudioNode（unique_ptr 持有所有权）
        struct BusMix
        {
            float gain = 1.0f;
            float lowpass = 1.0f;
        };

        struct Bus
        {
            AudioBusState state;
            BusMix frameMix;
            int selectedVoices = 0;
            float duckingTarget = 1.0f;
            float duckingAttack = 0.0f;
            float duckingRelease = 0.0f;
            bool hasActiveDuckingRule = false;
        };

        struct DuckingRule
        {
            AudioDuckingRule rule;
            bool active = false;
        };

        AudioBusState& EditBus(const std::string& busName);
        const AudioBusState& ReadBus(const std::string& normalizedName) const;
        bool HasSoloedBus() const;
        static BusMix ResolveMix(const AudioBusState& master, const AudioBusState& bus,
                                 bool anySoloed, bool isMaster);
        BusMix GetLiveMix(const std::string& normalizedName) const;
        BusMix GetVoiceMix(const VansAudioVoice& voice) const;
        void AdvanceBusMix(float deltaTime);

        std::unordered_map<std::string, std::unique_ptr<VansAudioNode>> m_Nodes;
        std::unordered_map<std::string, Bus> m_Buses;
        BusMix m_DefaultFrameMix;
        bool m_MixFrameActive = false;
        bool m_MixDirty = true;
        std::unordered_map<std::string, AudioBusSnapshot> m_NamedSnapshots;
        std::vector<DuckingRule> m_DuckingRules;
        std::unordered_set<std::string> m_SuppressedResourceAutoPlay;
        AudioVoiceLeaseFrameStats m_VoiceLeaseFrameStats;
        Vans::VansGenerationPool<std::unique_ptr<VansAudioSourceBinding>> m_OneShots;
    };

} // namespace VansEngine
