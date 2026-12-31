#pragma once
#include "../AssetCore/VansAssetGuid.h"
#include "VansParticleData.h"
#include "VansParticleProjectShader.h"
#include "VansParticleInstanceData.h"
#include "VansParticleSortPolicy.h"
#include "Modules/VansInitModules.h"
#include "Modules/VansUpdateModules.h"
#include <glm/glm.hpp>
#include <vector>
#include <memory>
#include <string>

namespace VansGraphics
{
    // ============================================================
    // 发射配置
    // ============================================================

    enum class VansSpawnType
    {
        RateOverTime,       // 按速率持续发射
        Burst,              // 爆发式发射
        Event,              // 由脚本或独立预览发送的命名事件
    };

    struct BurstConfig
    {
        float    time     = 0.f;  // 在 systemTime 等于该值时触发
        uint32_t count    = 10;   // 一次爆发数量
        uint32_t cycles   = 1;    // 循环次数，0 为无限。
        float    interval = 0.1f; // 多次爆发的间隔（秒）

    };

    struct VansParticleSpawnConfig
    {
        VansSpawnType       m_Type = VansSpawnType::RateOverTime;
        float               m_Rate = 30.f;               // 每秒发射数
        std::vector<BurstConfig> m_Bursts;
        std::string m_EventName = "Impact";
        uint32_t m_EventCount = 1;

    };

    // ============================================================
    // 渲染配置
    // ============================================================

    enum class VansParticleRendererType { Billboard, Ribbon, Volume, StretchedBillboard, Beam, Trail, Mesh, Light, Decal, Distortion };
    enum class VansParticleLightingMode  { UnlitFlipbook, SixWayLit, SpriteCard, ProjectGLSL, MeshLit };

    enum class VansParticleCardOrientation { Camera, Axis, Surface };
    enum class VansParticleCardOutput { Alpha, Additive, HalfBlendAdd, BlendAdd };
    enum class VansParticleCardChannels { RGBA, RGBAlpha, RedAlpha };
    enum class VansParticleCardBreakup { None, Standard, Zoom };
    struct VansParticleCardSequence { uint32_t firstFrame = 0, frameCount = 1; };
    enum class VansParticleCardAlphaClock { NormalizedEffect, EffectSeconds, EmissionPointSeconds };
    // Explicit opt-in; existing billboard/Ribbon materials retain their program and ABI.
    struct VansParticleCardConfig
    {
        VansParticleCardOrientation orientation = VansParticleCardOrientation::Camera;
        VansParticleCardOutput output = VansParticleCardOutput::Alpha;
        VansParticleCardChannels channels = VansParticleCardChannels::RGBA;
        float aspectRatio = 1, pivotY = 0, softIntersection = 0;
        float desaturation = 0, overbright = 1, lookupBlend = 0;
        std::string lookupTextureGuid;
        // 显式颜色组合选项；默认保持现有材质的替换查表和去饱和顺序。
        bool lookupMultiply = false, tintBeforeDesaturation = false;
        VansParticleCardBreakup breakup = VansParticleCardBreakup::None;
        std::string breakupTextureGuid;
        bool breakupPreserveAlpha = false;
        float breakupZoomScale = 0.1f;
        VansFloatCurve breakupWeightOverEffect;
        std::vector<VansParticleCardSequence> sequences;
        VansFloatCurve sizeOverEffect;
        VansFloatCurve alphaOverEffect;
        VansParticleCardAlphaClock alphaClock = VansParticleCardAlphaClock::NormalizedEffect;
    };

    enum class VansRibbonRootMode { None, FollowSource };
    enum class VansRibbonStopAttachment { KeepUntilInvisible, DetachOnStop };
    struct VansParticleRibbonConfig
    {
        VansRibbonRootMode rootMode = VansRibbonRootMode::None;
        VansRibbonStopAttachment stopAttachment = VansRibbonStopAttachment::KeepUntilInvisible;
        float rootWidth = 0.008f;
        glm::vec4 rootColor{0.55f, 0.55f, 0.55f, 0.25f};
        float maxSegmentLength = 0.5f;
        float uvFlowSpeed = 1.0f;
        float softIntersection = 0.02f;
        float tipFadeDistance = 0.0f;
        float uvTileLength=0.f,edgeSoftness=.8f;
    };

    struct VansParticleTrailConfig
    {
        static constexpr uint32_t MaxHistoryPoints=65536;
        uint32_t samples=16;
        float lifetime=.5f, minDistance=.02f, maxDistance=1.f;
        float tailWidth=0.f, tailAlpha=0.f, taperExponent=1.f;
    };

    struct VansParticleSixWayLightingConfig
    {
        std::string m_PositiveAxesTextureGuid;
        std::string m_NegativeAxesTextureGuid;
        float       m_LightIntensity        = 1.f;
        float       m_AmbientIntensity      = 0.25f;
        float       m_EmissiveIntensity     = 1.f;
        float       m_AbsorptionStrength    = 0.f;
        float       m_LightmapRemapMin      = 0.f;
        float       m_LightmapRemapMax      = 1.f;
        bool        m_PremultipliedAxes     = false; // Both RGB triplets include positive-map alpha.
        bool        m_BlendFrames           = false;
        bool        m_CastSmokeShadow       = true;
        float       m_ShadowDensity         = 1.f;
        float       m_ShadowSoftness        = 0.f; // 投影纹素
        float       m_ShadowFadeStartMeters = 0.f;
        float       m_ShadowFadeEndMeters   = 0.f; // 两者均为零时跟随灯光覆盖范围
        float       m_ReceiveShadowStrength = 1.f;
    };

    // 可选的 Froxel 介质注入。默认关闭，关闭时所有字段均不参与 Runtime/GPU。
    struct VansParticleVolumetricConfig
    {
        float m_RadiusScale = 1.0f;
        float m_MaxDistanceMeters = 100.0f;
        float m_DensityMultiplier = 1.0f;
        float m_ExtinctionPerMeter = 0.1f;
        glm::vec3 m_SingleScatteringAlbedo{ 0.9f };
        float m_Anisotropy = 0.0f;
        glm::vec3 m_EmissivePerMeter{ 0.0f };
        float m_EdgeSoftness = 0.35f;
        bool m_CastSmokeShadow = false;
        float m_NoiseScaleMeters = 1.0f;
        float m_NoiseStrength = 0.0f;
        glm::vec3 m_NoiseVelocity{0.0f, 0.35f, 0.0f};
        float m_RollSpeed = 0.6f;
        float m_DirectLightingScale = 1.0f;
        float m_SkyLightingScale = 1.0f;
        bool m_ReceiveCloudShadows = true;
        std::uint32_t m_InjectionPriority = 128u;
    };

    enum class VansParticleTextureSlot : uint8_t { Color, PositiveAxes, NegativeAxes, Lookup, Breakup, Detail, Mask, Count };

    struct VansParticleRendererConfig
    {
        uint32_t m_NodeId = 0;
        bool m_Enabled = true;
        VansParticleRendererType  m_Type      = VansParticleRendererType::Billboard;
        // Explicit output controls. Point light intensity uses the engine's prepared point light units.
        float m_LightRadius=2, m_LightPower=1;
        uint32_t m_LightLimit=4;
        float m_DecalDepth=.25f;
        uint32_t m_DecalPlane=0;
        float m_DistortionPixels=8;
        std::string               m_MeshGuid;
        std::string               m_TextureGuid = "34a4e372-93c5-44a1-a985-768a099c3c95";

        // Sprite Sheet
        bool     m_SpriteSheetEnabled = false;
        int      m_SpriteColumns      = 4;
        int      m_SpriteRows         = 4;

        VansParticleSimulationOrder m_SimulationOrder = VansParticleSimulationOrder::Stable;
        VansParticleRenderSortMode m_RenderSortMode = VansParticleRenderSortMode::None;
        VansParticleLightingMode   m_LightingMode = VansParticleLightingMode::UnlitFlipbook;
        // 速度拉伸的基本长宽比和速度对应的拖伸秒数。
        float m_LengthScale = 1.f;
        float m_VelocityScale = 0.08f;
        bool UsesViewAxis() const
        {
            return m_Type==VansParticleRendererType::StretchedBillboard || m_Type==VansParticleRendererType::Beam;
        }
        std::shared_ptr<const VansParticleProjectShader> m_ProjectShader;
        VansParticleSixWayLightingConfig m_SixWayLighting;
        bool m_MeshPbr=false;
        float m_MeshMetallic=0.f, m_MeshRoughness=.5f;
        VansParticleVolumetricConfig m_Volumetric;
        bool UsesPolyline() const
        {
            return m_Type==VansParticleRendererType::Ribbon || m_Type==VansParticleRendererType::Trail;
        }
        VansParticleTrailConfig m_Trail;
        VansParticleRibbonConfig m_Ribbon;
        VansParticleCardConfig m_Card;

        // 资产收集与场景绑定使用同一活动槽集合，未启用的作者参数只参与保存。
        template<class Visitor>
        void VisitTextures(Visitor&& visit) const
        {
            if (!m_Enabled || m_Type == VansParticleRendererType::Volume || m_Type==VansParticleRendererType::Light) return;
            if (m_LightingMode == VansParticleLightingMode::SixWayLit)
            {
                visit(VansParticleTextureSlot::PositiveAxes, m_SixWayLighting.m_PositiveAxesTextureGuid);
                visit(VansParticleTextureSlot::NegativeAxes, m_SixWayLighting.m_NegativeAxesTextureGuid);
                return;
            }
            visit(VansParticleTextureSlot::Color, m_TextureGuid);
            if (m_LightingMode==VansParticleLightingMode::ProjectGLSL && m_ProjectShader)
            {
                if (!m_ProjectShader->detailGuid.empty()) visit(VansParticleTextureSlot::Detail,m_ProjectShader->detailGuid);
                if (!m_ProjectShader->maskGuid.empty()) visit(VansParticleTextureSlot::Mask,m_ProjectShader->maskGuid);
            }
            if (m_LightingMode != VansParticleLightingMode::SpriteCard) return;
            if (!m_Card.lookupTextureGuid.empty()) visit(VansParticleTextureSlot::Lookup, m_Card.lookupTextureGuid);
            if (m_Card.breakup != VansParticleCardBreakup::None)
                visit(VansParticleTextureSlot::Breakup, m_Card.breakupTextureGuid);
        }

    };

    // 不可变资产定义。解码阶段不创建模拟池；共享定义内没有运行时状态。
    enum class VansParticleBackend { Auto, CPU, GPU };
    class VansParticleEmitter
    {
    public:
        uint32_t m_NodeId = 0;
        std::string m_Name;
        bool m_Enabled = true;
        VansParticleBackend m_Backend=VansParticleBackend::CPU;
        // Empty means a visual batch can be evaluated without scene or pool queries.
        std::string GpuRestriction() const;
        bool UsesGpuBatches() const;
        uint32_t m_MaxParticles = 1000;
        uint32_t m_EmissionChannel = 0; // Zero accepts all supplied input channels.
        VansParticleSpawnConfig m_SpawnConfig;
        std::vector<std::unique_ptr<const VansParticleModule>> m_InitModules;
        std::vector<std::unique_ptr<const VansParticleModule>> m_UpdateModules;
        std::vector<VansParticleRendererConfig> m_Outputs{VansParticleRendererConfig{}};

        uint64_t ReservedPoints() const
        {
            uint64_t perParticle=1;
            for (const auto& out : m_Outputs)
                if (out.m_Enabled && out.m_Type==VansParticleRendererType::Trail)
                    perParticle+=out.m_Trail.samples;
            return perParticle*m_MaxParticles;
        }
    };
}
