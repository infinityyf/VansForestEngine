#include "VansWaterSystem.h"
#include "../PcgCore/VansPcgSplineFieldResources.h"
#include "VansWaterFFT.h"
#include "../../Util/VansLog.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansRenderPass.h"
#include "../VulkanCore/VansShader.h"
#include "../VulkanCore/VansDescriptorSetLayouts.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../VulkanCore/VansPipeline.h"
#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansVKSampler.h"
#include <cmath>
#include <string>
#include <algorithm>
#include <cstddef>

namespace VansGraphics
{

VansWaterSystem::ResourceImages VansWaterSystem::GetResourceImages()
{
    if (!m_Initialized)
        return {};
    const bool fftReady = m_WaterMaterial != nullptr &&
        m_WaterMaterial->m_Config.m_Spectrum.m_Mode == VansWaveMode::FFT &&
        m_WaterFFT != nullptr && m_WaterFFT->IsReady();
    const auto skyImages = m_SkyReflection.Images(m_Device->GetFrameResourceSlot());
    return {
        m_WaveDisplacementImage.GetImage(), m_WaveDerivativeImage.GetImage(),
        m_FlowMapImage.GetImage(),
        fftReady ? m_WaterFFT->GetH0SpectrumImage().GetImage() : VK_NULL_HANDLE,
        fftReady ? m_WaterFFT->GetPingPongImage(0).GetImage() : VK_NULL_HANDLE,
        fftReady ? m_WaterFFT->GetPingPongImage(1).GetImage() : VK_NULL_HANDLE,
        m_WaterReflectionImage.GetImage(),
        m_WaterRefractionImage.GetImage(), m_WaterThicknessImage.GetImage(),
        m_WaterVolumeRawColorImage.GetImage(), m_WaterVolumeRawTransmittanceImage.GetImage(),
        m_WaterVolumeRawDepthImage.GetImage(), m_WaterVolumeColorImage.GetImage(),
        m_WaterVolumeTransmittanceImage.GetImage(), m_WaterVolumeDepthImage.GetImage(),
        skyImages.radiance, skyImages.specular
    };
}

namespace
{
    float ComputeMaxMipLevel(std::uint32_t width, std::uint32_t height)
    {
        const std::uint32_t largestExtent = (std::max)(width, height);
        return largestExtent > 0u
            ? std::floor(std::log2(float(largestExtent)))
            : 0.0f;
    }

    void AutoGenerateGerstnerWaves(std::vector<GerstnerWaveGPU>& waves,
                                    int count, const glm::vec2& windDir,
                                    float swellAmplitude, float windSpeed)
    {
        waves.clear();
        waves.reserve(count);
        glm::vec2 dir = glm::normalize(windDir);
        if (glm::length(dir) < 0.001f)
            dir = glm::vec2(0.7071f, 0.7071f);

        const float minWL = 0.5f;
        const float PI = 3.14159265358979323846f;
        const float GRAVITY = 9.81f;
        const float maxWL = std::clamp(2.0f * PI * windSpeed * windSpeed / GRAVITY, 8.0f, 512.0f);

        for (int i = 0; i < count; ++i)
        {
            float t = (count <= 1) ? 0.0f : static_cast<float>(i) / static_cast<float>(count - 1);
            float wavelength = maxWL * std::powf(minWL / maxWL, t);
            float k = 2.0f * PI / wavelength;
            float omega = std::sqrtf(GRAVITY * k);
            float speed = omega / k;

            float baseAmp = swellAmplitude * std::powf(wavelength / maxWL, 0.75f)
                * std::sqrt(2.0f / float((std::max)(count, 1)));
            float angleSpread = (static_cast<float>((i * 7 + 3) % 17) / 17.0f - 0.5f) * 0.6f;
            float angle = std::atan2f(dir.y, dir.x) + angleSpread;
            float dx = std::cosf(angle);
            float dy = std::sinf(angle);

            GerstnerWaveGPU wave = {};
            wave.amplitude  = baseAmp;
            wave.wavelength = wavelength;
            wave.directionX = dx;
            wave.directionY = dy;
            wave.phaseSpeed = speed;
            wave.steepness  = 0.05f + 0.55f * (1.0f - t);
            wave.padding0   = 0.0f;
            wave.padding1   = 0.0f;
            waves.push_back(wave);
        }
    }

    std::uint32_t HashU32(std::uint32_t value)
    {
        value ^= value >> 16;
        value *= 0x7feb352du;
        value ^= value >> 15;
        value *= 0x846ca68bu;
        value ^= value >> 16;
        return value;
    }

    float Hash01(std::uint32_t seed, std::uint32_t channel)
    {
        const std::uint32_t h = HashU32(seed ^ (channel * 0x9e3779b9u));
        return float(h & 0x00ffffffu) / float(0x01000000u);
    }

    float Fract01(float value)
    {
        return value - std::floor(value);
    }

    struct CompactPacketStatistics
    {
        float meanCompensation = 0.0f;
        float unitPhaseEnergy = 0.0f;
    };

    CompactPacketStatistics ComputeCompactPacketStatistics(float waveNumberRadius)
    {
        constexpr int integrationSteps = 64;
        constexpr double PI = 3.14159265358979323846;
        constexpr double denominator = 0.25 - 1.0 / (PI * PI);
        double meanIntegral = 0.0;
        for (int sample = 0; sample <= integrationSteps; ++sample)
        {
            const double x = double(sample) / double(integrationSteps);
            const double envelope = 0.5 + 0.5 * std::cos(PI * x);
            const double integrand = x * envelope
                * std::cyl_bessel_j(0.0, double(waveNumberRadius) * x);
            const double weight = sample == 0 || sample == integrationSteps
                ? 1.0 : (sample & 1) != 0 ? 4.0 : 2.0;
            meanIntegral += weight * integrand;
        }
        meanIntegral /= 3.0 * double(integrationSteps);

        CompactPacketStatistics statistics;
        statistics.meanCompensation = std::clamp(
            float(meanIntegral / denominator), -1.0f, 1.0f);
        double energyIntegral = 0.0;
        for (int sample = 0; sample <= integrationSteps; ++sample)
        {
            const double x = double(sample) / double(integrationSteps);
            const double envelope = 0.5 + 0.5 * std::cos(PI * x);
            const double bessel = std::cyl_bessel_j(
                0.0, double(waveNumberRadius) * x);
            const double compensation = statistics.meanCompensation;
            const double phaseAveragedEnergy = 0.5 * (1.0 + compensation * compensation)
                - compensation * bessel;
            const double integrand = x * envelope * envelope * phaseAveragedEnergy;
            const double weight = sample == 0 || sample == integrationSteps
                ? 1.0 : (sample & 1) != 0 ? 4.0 : 2.0;
            energyIntegral += weight * integrand;
        }
        energyIntegral *= 2.0 * PI / (3.0 * double(integrationSteps));
        statistics.unitPhaseEnergy = (std::max)(float(energyIntegral), 1e-6f);
        return statistics;
    }

    float ComputeWaterF0(float ior)
    {
        const float f = (ior - 1.0f) / (std::max)(ior + 1.0f, 0.0001f);
        return f * f;
    }

    void PopulateDetailNormalParams(
        WaterGBufferParamsGPU& params,
        const VansWaterConfig& config,
        float time)
    {
        const VansWaterDetailNormalConfig& detail = config.m_DetailNormal;
        int activeLayerCount = 0;
        glm::ivec4 layerEnabled(0);
        for (std::uint32_t layerIndex = 0;
            layerIndex < VansWaterDetailNormalConfig::MAX_LAYER_COUNT;
            ++layerIndex)
        {
            const VansWaterDetailNormalLayerConfig& layer = detail.m_Layers[layerIndex];
            const bool enabled = detail.m_Enabled && layer.m_Enabled && layer.m_Strength > 0.0f;
            layerEnabled[layerIndex] = enabled ? 1 : 0;
            activeLayerCount += enabled ? 1 : 0;
            params.detailLayerUvMotion[layerIndex] = glm::vec4(
                1.0f / layer.m_TileSizeMeters,
                layer.m_Direction.x,
                layer.m_Direction.y,
                layer.m_SpeedMetersPerSecond);
            params.detailLayerStrengthFade[layerIndex] = glm::vec4(
                layer.m_Strength,
                layer.m_Phase,
                layer.m_FadeStartMeters,
                layer.m_FadeEndMeters);
        }

        params.detailNormalFlags = glm::ivec4(
            detail.m_Enabled ? 1 : 0,
            activeLayerCount,
            static_cast<int>(detail.m_DecodeMode),
            detail.m_FlipGreen ? 1 : 0);
        params.detailNormalGlobal = glm::vec4(
            time,
            detail.m_GlobalStrength,
            detail.m_MaxSlope,
            detail.m_MipBias);
        params.detailLayerEnabled = layerEnabled;
        params.effectiveRoughnessParams = glm::vec4(
            static_cast<float>(config.m_EffectiveRoughness.m_Mode),
            config.m_EffectiveRoughness.m_DistanceStartMeters,
            config.m_EffectiveRoughness.m_DistanceEndMeters,
            config.m_EffectiveRoughness.m_DistanceStrength);
    }

    PBRWaterParamsGPU BuildPBRWaterParams(const VansWaterConfig& config,
                                          const glm::vec3& cameraPos,
                                          const glm::mat4& viewMatrix,
                                          const glm::mat4& vpMatrix,
                                          const glm::vec3& mainLightDir,
                                          const glm::vec3& mainLightColor,
                                          float maxColorMip)
    {
        PBRWaterParamsGPU params = {};
        const float ior = config.m_Medium.m_IOR;
        params.absorptionCoeff = glm::vec4(config.m_Medium.m_AbsorptionCoeff, 1.0f);
        params.scatteringCoeff = glm::vec4(config.m_Medium.m_ScatteringCoeff, 1.0f);
        params.cameraPosition = glm::vec4(cameraPos, 1.0f);
        params.mainLightDir = glm::vec4(glm::normalize(mainLightDir), 0.0f);
        params.mainLightColor = glm::vec4(glm::max(mainLightColor, glm::vec3(0.0f)), 1.0f);
        params.surfaceParams = glm::vec4(
            config.m_Medium.m_WaterRoughness,
            ior,
            ComputeWaterF0(ior),
            config.m_SpecularIntensity);
        params.refractionParams = glm::vec4(
            config.m_Refraction.m_DistortionStrength,
            config.m_Optics.m_MaxRefractionCrossDistance,
            config.m_Optics.m_WaterDispersionStrength,
            1.5f);
        params.volumeParams = glm::vec4(
            config.m_Optics.m_MaxCrossDistance,
            float(config.m_Volume.m_SampleCount),
            config.m_Volume.m_ResolutionScale,
            config.m_Optics.m_MultiScatterScale);
        params.thinSSSParams = glm::vec4(
            config.m_Optics.m_SSSPathScale,
            config.m_Optics.m_SSSNonlinearStrength,
            config.m_Optics.m_SSSScatterBoost,
            config.m_Medium.m_Anisotropy);
        params.backlitParams = glm::vec4(
            config.m_Optics.m_BacklitPathScale,
            config.m_Optics.m_BacklitPhaseG,
            0.0f,
            0.0f);
        params.filterParams = glm::vec4(
            config.m_Volume.m_SpatialDepthSensitivity,
            float(config.m_Volume.m_SpatialFilterIterations),
            0.0f,
            0.0f);
        params.effectFlags = glm::ivec4(
            config.m_SSR.m_Enabled ? 1 : 0,
            config.m_Refraction.m_Enabled ? 1 : 0,
            config.m_SSS.m_Enabled ? 1 : 0,
            0);
        params.colorMipParams0 = glm::vec4(
            config.m_ColorMip.m_RefractionScatterScale,
            config.m_ColorMip.m_RefractionRoughnessScale,
            config.m_ColorMip.m_ForwardScatterMipScale,
            config.m_ColorMip.m_LodBias);
        params.colorMipParams1 = glm::vec4(
            config.m_ColorMip.m_BackgroundScatterScale,
            maxColorMip,
            0.0f,
            0.0f);
        params.shadowParams = glm::vec4(
            config.m_Shadow.m_Enabled ? 1.0f : 0.0f,
            float(config.m_Shadow.m_Quality),
            config.m_Shadow.m_DepthBias,
            config.m_Shadow.m_NormalBias);
        params.shadowVolumeParams = glm::vec4(
            float(config.m_Shadow.m_VolumeStepStride),
            1.0f,
            1.0f,
            0.0f);
        params.invViewProjMatrix = glm::inverse(vpMatrix);
        params.viewMatrix = viewMatrix;
        params.projMatrix = vpMatrix * glm::inverse(viewMatrix);
        return params;
    }

    void AutoGenerateWaveParticles(std::vector<WaveParticleGPU>& particles,
                                   const VansWaterConfig& config)
    {
        const auto& wp = config.m_WaveParticle;
        const auto& spectrum = config.m_Spectrum;
        const int count = std::clamp(
            wp.m_ParticlesPerCascade, 0, VansWaterConfig::MAX_WAVE_PARTICLES_PER_CASCADE);
        particles.assign(VansWaterConfig::MAX_WAVE_PARTICLE_COUNT, WaveParticleGPU{});
        if (count == 0)
            return;

        glm::vec2 windDir = spectrum.m_WindDirection;
        if (glm::length(windDir) < 0.001f)
            windDir = glm::vec2(1.0f, 0.0f);
        else
            windDir = glm::normalize(windDir);

        const float PI = 3.14159265358979323846f;
        const float baseAngle = std::atan2f(windDir.y, windDir.x);
        float previousCoverage = spectrum.m_MinWavelength;
        for (int cascade = 0; cascade < VansWaterConfig::MAX_SPECTRUM_CASCADES; ++cascade)
        {
            const float coverage = spectrum.m_BaseCoverage
                * std::pow(spectrum.m_CascadeScale, float(cascade));
            const float lowerWavelength = cascade == 0
                ? spectrum.m_MinWavelength : previousCoverage;
            const float upperWavelength = coverage;
            const float wavelengthRatio = lowerWavelength / upperWavelength;
            const std::uint32_t cascadeSeed = wp.m_RandomSeed
                ^ HashU32(std::uint32_t(cascade + 1) * 0x85ebca6bu);
            const float seedOffsetX = Hash01(cascadeSeed, 101);
            const float seedOffsetZ = Hash01(cascadeSeed, 102);
            const float seedOffsetW = Hash01(cascadeSeed, 103);
            std::vector<int> phaseOrder(count);
            std::vector<std::uint32_t> phaseKeys(count);
            std::vector<int> phaseStratum(count);
            for (int i = 0; i < count; ++i)
            {
                const std::uint32_t seed = cascadeSeed
                    ^ HashU32(std::uint32_t(i) * 747796405u + 2891336453u);
                phaseOrder[i] = i;
                phaseKeys[i] = HashU32(seed ^ 0xa511e9b3u);
            }
            std::sort(phaseOrder.begin(), phaseOrder.end(),
                [&phaseKeys](int lhs, int rhs)
                {
                    return phaseKeys[lhs] != phaseKeys[rhs]
                        ? phaseKeys[lhs] < phaseKeys[rhs] : lhs < rhs;
                });
            for (int stratum = 0; stratum < count; ++stratum)
                phaseStratum[phaseOrder[stratum]] = stratum;
            float energySum = 0.0f;

            for (int i = 0; i < count; ++i)
            {
                const std::uint32_t seed = cascadeSeed
                    ^ HashU32(std::uint32_t(i) * 747796405u + 2891336453u);
                const float index = float(i) + 0.5f;
                const float px = Fract01(seedOffsetX + index * 0.754877666f);
                const float pz = Fract01(seedOffsetZ + index * 0.569840291f);
                const float wavelengthT = Fract01(seedOffsetW + index * 0.381966011f);
                const float wavelength = upperWavelength * std::pow(wavelengthRatio, wavelengthT);
                const float radius = (std::min)(
                    wp.m_PacketWidth * wavelength, coverage * 0.45f);
                const float normalizedRadius = radius / coverage;
                const float normalizedWavelength = wavelength / coverage;
                const float angle = baseAngle
                    + (Hash01(seed, 4) * 2.0f - 1.0f) * wp.m_DirectionSpread;
                const glm::vec2 dir(std::cosf(angle), std::sinf(angle));
                // Jittered phase strata keep every cascade phase-balanced while
                // the hashed permutation avoids correlating phase with position.
                const float phase = 2.0f * PI
                    * (float(phaseStratum[i]) + Hash01(seed, 5)) / float(count);
                const float spectralWeight = std::pow(wavelength / upperWavelength, 0.65f)
                    * (0.8f + 0.4f * Hash01(seed, 6));
                const CompactPacketStatistics packetStatistics =
                    ComputeCompactPacketStatistics(2.0f * PI * radius / wavelength);

                const int particleIndex = cascade
                    * VansWaterConfig::MAX_WAVE_PARTICLES_PER_CASCADE + i;
                WaveParticleGPU& particle = particles[particleIndex];
                particle.positionRadius = glm::vec4(
                    px, pz, normalizedRadius, spectralWeight);
                particle.directionWave = glm::vec4(
                    dir.x, dir.y, normalizedWavelength, phase);
                particle.meanCompensation = glm::vec4(
                    packetStatistics.meanCompensation,
                    0.0f, 0.0f, 0.0f);
                energySum += spectralWeight * spectralWeight
                    * normalizedRadius * normalizedRadius
                    * packetStatistics.unitPhaseEnergy;
            }

            // 每个 cascade 的系数单独归一化，使 RmsAmplitude 的含义不随
            // 粒子数量、波包覆盖率或半径分布变化。
            const float unitRmsScale = 1.0f
                / std::sqrt((std::max)(energySum, 1e-8f));
            for (int i = 0; i < count; ++i)
            {
                const int particleIndex = cascade
                    * VansWaterConfig::MAX_WAVE_PARTICLES_PER_CASCADE + i;
                particles[particleIndex].positionRadius.w *= unitRmsScale;
            }
            previousCoverage = coverage;
        }
    }

    struct ThicknessParamsGPU
    {
        float maxThickness;
        float deepFallback;
        float pad0;
        float pad1;
    };

    static_assert(offsetof(PBRWaterParamsGPU, invViewProjMatrix) == 256,
        "PBRWaterParamsGPU must match std140 shader layout");
    static_assert(sizeof(PBRWaterParamsGPU) == 448,
        "PBRWaterParamsGPU size must match std140 shader layout");
    static_assert(offsetof(WaterSSRParamsGPU, traceParams) == 208,
        "WaterSSRParamsGPU trace offset must match std140 shader layout");
    static_assert(offsetof(WaterSSRParamsGPU, screenParams) == 224,
        "WaterSSRParamsGPU screen offset must match std140 shader layout");
    static_assert(offsetof(WaterSSRParamsGPU, edgeParams) == 272,
        "WaterSSRParamsGPU edge offset must match std140 shader layout");
    static_assert(sizeof(WaterSSRParamsGPU) == 288,
        "WaterSSRParamsGPU size must match std140 shader layout");
    static_assert(offsetof(WaterGBufferParamsGPU, geometryParams) == 144,
        "WaterGBufferParamsGPU geometry offset must match std140 shader layout");
    static_assert(offsetof(WaterGBufferParamsGPU, waveParticleParams0) == 224,
        "WaterGBufferParamsGPU wave particle offset must match std140 shader layout");
    static_assert(offsetof(WaterGBufferParamsGPU, flowMapParams) == 272,
        "WaterGBufferParamsGPU flow map offset must match std140 shader layout");
    static_assert(offsetof(WaterGBufferParamsGPU, surfaceOptics) == 304,
        "WaterGBufferParamsGPU optics offset must match std140 shader layout");
    static_assert(offsetof(WaterGBufferParamsGPU, detailNormalFlags) == 352,
        "WaterGBufferParamsGPU detail normal offset must match std140 shader layout");
    static_assert(offsetof(WaterGBufferParamsGPU, detailLayerUvMotion) == 384,
        "WaterGBufferParamsGPU detail layer offset must match std140 shader layout");
    static_assert(offsetof(WaterGBufferParamsGPU, effectiveRoughnessParams) == 528,
        "WaterGBufferParamsGPU roughness offset must match std140 shader layout");
    static_assert(sizeof(WaterGBufferParamsGPU) == 560,
        "WaterGBufferParamsGPU size must match std140 shader layout");
    static_assert(sizeof(WaveParticleGPU) == 48,
        "WaveParticleGPU must match std430 shader layout");

}

// ============================================================
// Water buffer helpers
// ============================================================
bool VansWaterSystem::CreateWaterBuffer(
    VansVKBuffer& buffer, bool& created, VkDeviceSize size, VkBufferUsageFlags usage)
{
    if (m_Device == nullptr)
        return false;

    VkDevice logicDevice = m_Device->GetLogicDevice();
    created = buffer.CreatVulkanBuffer(logicDevice,
        size,
        VK_FORMAT_UNDEFINED,
        usage,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (!created)
        VANS_LOG_ERROR("[VansWaterSystem] water buffer create failed, size=" << size);
    return created;
}

void VansWaterSystem::DestroyWaterBuffer(VansVKBuffer& buffer, bool& created, VkDevice logicDevice)
{
    if (!created)
        return;
    buffer.DestroyVulkanBuffer(logicDevice);
    created = false;
}

VkBuffer VansWaterSystem::GetNativeBuffer(const VansVKBuffer& buffer, bool created)
{
    return created ? buffer.GetNativeBuffer() : VK_NULL_HANDLE;
}

void VansWaterSystem::SetDetailNormalTextures(
    VansTexture* detailNormal,
    VansTexture* neutralFallback)
{
    if (m_Initialized)
    {
        VANS_LOG_ERROR("[VansWaterSystem] Detail-normal textures must be assigned before Initialize");
        return;
    }
    m_DetailNormalTexture = detailNormal;
    m_NeutralNormalTexture = neutralFallback;
}

// ============================================================
// Initialize
// ============================================================
void VansWaterSystem::Initialize(VansVKDevice* device,
                                  uint32_t renderWidth,
                                  uint32_t renderHeight)
{
    m_Device       = device;
    m_RenderWidth  = renderWidth;
    m_RenderHeight = renderHeight;

    // V2 fixed 2:1 geometry clipmap.
    VansWaterGeometryConfig geometryConfig;
    if (m_WaterMaterial)
        geometryConfig = m_WaterMaterial->m_Config.m_Geometry;
    m_GeometryClipmap = new VansWaterGeometryClipmap();
    if (!m_GeometryClipmap->Initialize(device, geometryConfig))
        VANS_LOG_ERROR("[VansWaterSystem] geometry clipmap initialization failed");

    const std::string& projectRoot =
        Vans::VansProjectManager::Get().GetPathResolver().GetEngineRoot();
    VkDevice    logicDev    = device->GetLogicDevice();

    auto& shaderManager = VansShaderManager::Get();
    m_WaterGBufferShader = shaderManager.FindGraphicsShader("WaterGBuffer");
    

    m_WaveSimShader = shaderManager.FindComputeShader("WaterWave");
    m_WaveParticleShader = shaderManager.FindComputeShader("WaterWaveParticle");
    m_RiverWaves.Clear();
    for (FrameResources& frame : m_FrameResources)
    {
        CreateWaterBuffer(frame.riverWaveBuffer, frame.riverWaveCreated,
            VansRiverWaveSimulation::MaxGpuVectors * sizeof(glm::vec4),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        if (frame.riverWaveCreated)
            frame.riverWaveBuffer.SetBufferData(m_RiverWaves.GpuData().data(), 0,
                m_RiverWaves.GpuData().size() * sizeof(glm::vec4));
    }
    m_FlowMapShader = shaderManager.FindComputeShader("WaterFlowMap");
    m_WaterSSRShader = shaderManager.FindComputeShader("WaterSSR");
    m_WaterRefractionShader = shaderManager.FindComputeShader("WaterRefraction");
    m_WaterThicknessShader = shaderManager.FindComputeShader("WaterThickness");
    m_WaterVolumeShader = shaderManager.FindComputeShader("WaterVolume");
    m_WaterVolumeFilterShader = shaderManager.FindComputeShader("WaterVolumeFilter");
    m_WaterCompositeShader = shaderManager.FindGraphicsShader("WaterComposite");

    if (!m_WaterGBufferShader || !m_WaterCompositeShader || !m_WaveSimShader ||
        !m_WaveParticleShader || !m_FlowMapShader ||
        !m_WaterSSRShader || !m_WaterRefractionShader ||
        !m_WaterThicknessShader || !m_WaterVolumeShader || !m_WaterVolumeFilterShader)
    {
        VANS_LOG_ERROR("[VansWaterSystem] One or more managed water shaders are unavailable");
    }

    for (FrameResources& frame : m_FrameResources)
        CreateWaterBuffer(frame.gbufParamsBuffer, frame.gbufParamsCreated,
            sizeof(WaterGBufferParamsGPU), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);

    VansWaterConfig initialConfig;
    if (m_WaterMaterial)
        initialConfig = m_WaterMaterial->m_Config;
    initialConfig.Validate();

    VansTexture* sampledDetailNormal = m_DetailNormalTexture != nullptr
        ? m_DetailNormalTexture
        : m_NeutralNormalTexture;
    if (sampledDetailNormal == nullptr)
    {
        VANS_LOG_ERROR("[VansWaterSystem] Neither waterDetailWaveNormal nor defaultNormal is available");
    }
    else
    {
        const VkPhysicalDeviceFeatures& features = device->GetDeviceFeatures();
        const float requestedAnisotropy = initialConfig.m_DetailNormal.m_Anisotropy;
        const float deviceAnisotropy = device->GetDeviceProperties().limits.maxSamplerAnisotropy;
        const bool anisotropyEnabled = features.samplerAnisotropy == VK_TRUE && requestedAnisotropy > 1.0f;
        m_DetailNormalAnisotropy = anisotropyEnabled
            ? std::clamp(requestedAnisotropy, 1.0f, deviceAnisotropy)
            : 1.0f;
        const float maxLod = float((std::max)(
            sampledDetailNormal->GetImage().GetImageCreateInfo().mipLevels, 1u) - 1u);
        if (!VansVKSampler::CreateSampler(
            logicDev,
            m_DetailNormalSampler,
            VK_FILTER_LINEAR,
            VK_FILTER_LINEAR,
            VK_SAMPLER_MIPMAP_MODE_LINEAR,
            VK_SAMPLER_ADDRESS_MODE_REPEAT,
            VK_SAMPLER_ADDRESS_MODE_REPEAT,
            VK_SAMPLER_ADDRESS_MODE_REPEAT,
            0.0f,
            anisotropyEnabled ? VK_TRUE : VK_FALSE,
            m_DetailNormalAnisotropy,
            VK_FALSE,
            VK_COMPARE_OP_ALWAYS,
            0.0f,
            maxLod))
        {
            m_DetailNormalSampler = VK_NULL_HANDLE;
            m_DetailNormalAnisotropy = 1.0f;
            VANS_LOG_WARN("[VansWaterSystem] Dedicated detail-normal sampler creation failed; using texture sampler");
        }
    }

    WaterGBufferParamsGPU gbufParams = {};
    gbufParams.VPMatrix       = glm::mat4(1.0f);
    gbufParams.ViewMatrix     = glm::mat4(1.0f);
    gbufParams.cameraPosition = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    gbufParams.geometryParams = glm::ivec4(
        geometryConfig.m_LodCount, geometryConfig.m_MeshDim,
        initialConfig.m_Spectrum.m_CascadeCount, int(initialConfig.m_Spectrum.m_Mode));
    gbufParams.geometryScale = glm::vec4(geometryConfig.m_BasePatchSize, geometryConfig.m_MorphStartRatio, 1.0f, 2.0f);
    gbufParams.spectrumScale = glm::vec4(
        initialConfig.m_Spectrum.m_BaseCoverage,
        initialConfig.m_Spectrum.m_CascadeScale, 0.0f, 1.0f);
    gbufParams.windAndChop = glm::vec4(
        initialConfig.m_Spectrum.m_WindDirection,
        initialConfig.m_Spectrum.m_WindSpeed,
        initialConfig.m_Spectrum.m_Choppiness);
    gbufParams.simulationParams = glm::ivec4(
        initialConfig.m_Spectrum.m_GerstnerWaveCount,
        initialConfig.m_WaveParticle.m_ParticlesPerCascade,
        VansWaterConfig::MAX_WAVE_PARTICLES_PER_CASCADE,
        0);
    gbufParams.waveParticleParams0 = glm::vec4(
        initialConfig.m_WaveParticle.m_RmsAmplitude,
        initialConfig.m_WaveParticle.m_DispersionScale,
        initialConfig.m_WaveParticle.m_CascadeAmplitudeFalloff,
        initialConfig.m_Spectrum.m_Depth);
    gbufParams.waveParticleParams1 = glm::vec4(
        initialConfig.m_WaveParticle.m_FoamThreshold,
        initialConfig.m_WaveParticle.m_FoamSoftness,
        0.0f,
        float(initialConfig.m_WaveParticle.m_RandomSeed & 0xffffu));
    gbufParams.flowMapWorld = glm::vec4(
        initialConfig.m_FlowMap.m_WorldOrigin,
        initialConfig.m_FlowMap.m_WorldSize);
    gbufParams.flowMapParams = glm::vec4(
        initialConfig.m_FlowMap.m_Enabled ? 1.0f : 0.0f,
        initialConfig.m_FlowMap.m_Strength,
        initialConfig.m_FlowMap.m_Speed,
        initialConfig.m_FlowMap.m_PhaseLength);
    gbufParams.flowMapFallback = glm::vec4(
        initialConfig.m_FlowMap.m_FallbackDirection,
        initialConfig.m_FlowMap.m_NoiseAmount,
        0.0f);
    gbufParams.surfaceOptics = glm::vec4(
        initialConfig.m_Medium.m_WaterRoughness,
        initialConfig.m_Medium.m_IOR,
        ComputeWaterF0(initialConfig.m_Medium.m_IOR),
        initialConfig.m_SpecularIntensity);
    gbufParams.scatteringCoeff = glm::vec4(initialConfig.m_Medium.m_ScatteringCoeff, 1.0f);
    gbufParams.absorptionCoeff = glm::vec4(initialConfig.m_Medium.m_AbsorptionCoeff, 1.0f);
    PopulateDetailNormalParams(gbufParams, initialConfig, 0.0f);
    m_GBufParamsCache = gbufParams;
    for (FrameResources& frame : m_FrameResources)
        if (frame.gbufParamsCreated)
            frame.gbufParamsBuffer.SetBufferData(&m_GBufParamsCache, 0, sizeof(WaterGBufferParamsGPU));

    // Macro displacement and derivative cascade arrays.
    m_WaveDisplacementImage.CreateVulkanImage(
        logicDev,
        { WAVE_TEXTURE_SIZE, WAVE_TEXTURE_SIZE, 1 },
        VK_FORMAT_R16G16B16A16_SFLOAT,
        1, VansWaterConfig::MAX_SPECTRUM_CASCADES,
        VK_IMAGE_TYPE_2D,
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_SAMPLE_COUNT_1_BIT,
        false, false, true,
        VK_SAMPLER_ADDRESS_MODE_REPEAT);

    // Surface derivative map: layers are paired as dPdx/dPdz per cascade.
    m_WaveDerivativeImage.CreateVulkanImage(
        logicDev,
        { WAVE_TEXTURE_SIZE, WAVE_TEXTURE_SIZE, 1 },
        VK_FORMAT_R16G16B16A16_SFLOAT,
        1, VansWaterConfig::MAX_SPECTRUM_CASCADES * 2,
        VK_IMAGE_TYPE_2D,
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_SAMPLE_COUNT_1_BIT,
        false, false, true,
        VK_SAMPLER_ADDRESS_MODE_REPEAT);

    m_WaterFFT = new VansWaterFFT();
    if (!m_WaterFFT->Initialize(device, projectRoot, &m_WaveDisplacementImage, &m_WaveDerivativeImage))
    {
        VANS_LOG_WARN("[VansWaterSystem] FFT initialize failed; FFT mode will fall back to Gerstner");
        delete m_WaterFFT;
        m_WaterFFT = nullptr;
    }

    m_FlowMapImage.CreateVulkanImage(
        logicDev,
        { VansWaterConfig::FLOW_MAP_TEXTURE_SIZE, VansWaterConfig::FLOW_MAP_TEXTURE_SIZE, 1 },
        VK_FORMAT_R16G16B16A16_SFLOAT,
        1, 1,
        VK_IMAGE_TYPE_2D,
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_SAMPLE_COUNT_1_BIT,
        false, false, true,
        VK_SAMPLER_ADDRESS_MODE_REPEAT);

    auto createEffectImage = [&](VansVKImage& image)
    {
        image.CreateVulkanImage(
            logicDev,
            { m_RenderWidth, m_RenderHeight, 1 },
            VK_FORMAT_R16G16B16A16_SFLOAT,
            1, 1,
            VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_SAMPLE_COUNT_1_BIT,
            false, false, true,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    };
    createEffectImage(m_WaterReflectionImage);
    createEffectImage(m_WaterRefractionImage);
    // Thickness is declared as r16f in water_thickness.comp.  Keeping the
    // Vulkan image format identical to the storage-image declaration avoids
    // undefined format reinterpretation and saves 3 unused channels.
    m_WaterThicknessImage.CreateVulkanImage(
        logicDev,
        { m_RenderWidth, m_RenderHeight, 1 },
        VK_FORMAT_R16_SFLOAT,
        1, 1,
        VK_IMAGE_TYPE_2D,
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_SAMPLE_COUNT_1_BIT,
        false, false, true,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    m_VolumeWidth = (std::max)(1u, uint32_t(std::ceil(float(m_RenderWidth) * initialConfig.m_Volume.m_ResolutionScale)));
    m_VolumeHeight = (std::max)(1u, uint32_t(std::ceil(float(m_RenderHeight) * initialConfig.m_Volume.m_ResolutionScale)));
    auto createVolumeImage = [&](VansVKImage& image, VkFormat format)
    {
        image.CreateVulkanImage(
            logicDev,
            { m_VolumeWidth, m_VolumeHeight, 1 },
            format,
            1, 1,
            VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_SAMPLE_COUNT_1_BIT,
            false, false, true,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    };
    createVolumeImage(m_WaterVolumeRawColorImage, VK_FORMAT_R16G16B16A16_SFLOAT);
    createVolumeImage(m_WaterVolumeRawTransmittanceImage, VK_FORMAT_R16G16B16A16_SFLOAT);
    createVolumeImage(m_WaterVolumeRawDepthImage, VK_FORMAT_R16_SFLOAT);
    createVolumeImage(m_WaterVolumeColorImage, VK_FORMAT_R16G16B16A16_SFLOAT);
    createVolumeImage(m_WaterVolumeTransmittanceImage, VK_FORMAT_R16G16B16A16_SFLOAT);
    createVolumeImage(m_WaterVolumeDepthImage, VK_FORMAT_R16_SFLOAT);

    // All water compute outputs are advertised to descriptors as GENERAL.  A
    // freshly-created VkImage is still in UNDEFINED until a real GPU barrier
    // is submitted; merely updating the engine-side layout tracker is not
    // sufficient for descriptor validation.  Establish the common initial
    // state once during setup, before any water descriptor set is published.
    {
        VansVKCommandBuffer& initCommand = device->GetImmediateGraphicsCommandBuffer();
        bool initialized = initCommand.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        if (initialized)
        {
            auto initializeGeneral = [&](VansVKImage& image)
            {
                if (!image.HasResources())
                    return;
                image.SetImageMemoryBarrier(
                    initCommand,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    {
                        image.GetImage(),
                        VK_ACCESS_NONE,
                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                        image.GetImageLayout(),
                        VK_IMAGE_LAYOUT_GENERAL,
                        VK_QUEUE_FAMILY_IGNORED,
                        VK_QUEUE_FAMILY_IGNORED,
                        VK_IMAGE_ASPECT_COLOR_BIT
                    });
            };

            initializeGeneral(m_WaveDisplacementImage);
            initializeGeneral(m_WaveDerivativeImage);
            initializeGeneral(m_FlowMapImage);
            initializeGeneral(m_WaterReflectionImage);
            initializeGeneral(m_WaterRefractionImage);
            initializeGeneral(m_WaterThicknessImage);
            initializeGeneral(m_WaterVolumeRawColorImage);
            initializeGeneral(m_WaterVolumeRawTransmittanceImage);
            initializeGeneral(m_WaterVolumeRawDepthImage);
            initializeGeneral(m_WaterVolumeColorImage);
            initializeGeneral(m_WaterVolumeTransmittanceImage);
            initializeGeneral(m_WaterVolumeDepthImage);

            initialized = initCommand.EndCommandBufferRecord()
                && VansVKCommandBuffer::SubmitCommands(
                    device->GetGraphicsQueue(),
                    logicDev,
                    { initCommand.GetVKCommandBuffer() },
                    {},
                    {},
                    initCommand.m_CommandBufferFinishSubmitFence,
                    true)
                && initCommand.ResetCommandBuffer(false);
        }
        if (!initialized)
            VANS_LOG_ERROR("[VansWaterSystem] Failed to establish GENERAL layout for water compute images.");
    }

    // PBRWater shared optics/composite UBO.
    for (FrameResources& frame : m_FrameResources)
        CreateWaterBuffer(frame.compParamsBuffer, frame.compParamsCreated,
            sizeof(PBRWaterParamsGPU), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);

    PBRWaterParamsGPU compParams = BuildPBRWaterParams(
        initialConfig,
        glm::vec3(0.0f, 10.0f, 0.0f),
        glm::mat4(1.0f),
        glm::mat4(1.0f),
        glm::vec3(0.35f, 1.0f, 0.25f),
        glm::vec3(1.0f),
        ComputeMaxMipLevel(m_RenderWidth, m_RenderHeight));
    for (FrameResources& frame : m_FrameResources)
        if (frame.compParamsCreated)
            frame.compParamsBuffer.SetBufferData(&compParams, 0, sizeof(PBRWaterParamsGPU));

    for (FrameResources& frame : m_FrameResources)
        CreateWaterBuffer(frame.ssrParamsBuffer, frame.ssrParamsCreated,
            sizeof(WaterSSRParamsGPU), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);


    {
        for (FrameResources& frame : m_FrameResources)
            CreateWaterBuffer(frame.thicknessParamsBuffer, frame.thicknessParamsCreated,
                sizeof(ThicknessParamsGPU), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        ThicknessParamsGPU tp = { 15.0f, 0.8f, 0.0f, 0.0f };
        for (FrameResources& frame : m_FrameResources)
            if (frame.thicknessParamsCreated)
                frame.thicknessParamsBuffer.SetBufferData(&tp, 0, sizeof(ThicknessParamsGPU));
    }
    {
        VkDeviceSize ssboSize = MAX_WAVE_COUNT * sizeof(GerstnerWaveGPU);
        CreateWaterBuffer(m_WaveSSBO, m_WaveSSBOCreated,
            ssboSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

        VansWaterConfig initialConfig;
        if (m_WaterMaterial)
            initialConfig = m_WaterMaterial->m_Config;
        initialConfig.Validate();
        const auto& spectrum = initialConfig.m_Spectrum;
        std::vector<GerstnerWaveGPU> waves;
        AutoGenerateGerstnerWaves(waves, spectrum.m_GerstnerWaveCount,
            spectrum.m_WindDirection, spectrum.m_SwellAmplitude, spectrum.m_WindSpeed);
        const std::size_t activeCount = waves.size();
        waves.resize(MAX_WAVE_COUNT, GerstnerWaveGPU{});
        if (m_WaveSSBOCreated)
            m_WaveSSBO.SetBufferData(waves.data(), 0, waves.size() * sizeof(GerstnerWaveGPU));

        VANS_LOG("[VansWaterSystem] Wave SSBO: " << activeCount << " active waves, " << ssboSize << " bytes");
    }

    {
        VkDeviceSize ssboSize = VansWaterConfig::MAX_WAVE_PARTICLE_COUNT * sizeof(WaveParticleGPU);
        CreateWaterBuffer(m_WaveParticleSSBO, m_WaveParticleSSBOCreated,
            ssboSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

        std::vector<WaveParticleGPU> particles;
        AutoGenerateWaveParticles(particles, initialConfig);
        if (m_WaveParticleSSBOCreated)
            m_WaveParticleSSBO.SetBufferData(
                particles.data(), 0, particles.size() * sizeof(WaveParticleGPU));

        VANS_LOG("[VansWaterSystem] WaveParticle SSBO: "
            << initialConfig.m_WaveParticle.m_ParticlesPerCascade
            << " particles/cascade, " << ssboSize << " bytes");
    }

    m_Initialized = true;
    if (!m_SkyReflection.Initialize(*device))
    {
        VANS_LOG_ERROR("[VansWaterSystem] Private sky reflection initialization failed");
        Shutdown();
        return;
    }
    VANS_LOG("[VansWaterSystem] Initialize: " << renderWidth << "x" << renderHeight
             << " waterLevel=" << m_WaterLevel
             << " meshDim=" << m_GeometryClipmap->GetMeshDim());
}

// ============================================================
// ============================================================
void VansWaterSystem::SetGlobalDescriptorSet(
    VkDescriptorSetLayout globalLayout,
    VkDescriptorSet        globalSet)
{
    if (globalLayout == VK_NULL_HANDLE || globalSet == VK_NULL_HANDLE)
    {
        VANS_LOG_ERROR("[VansWaterSystem] SetGlobalDescriptorSet received null global descriptor set!");
        return;
    }
    m_GlobalLayout = globalLayout;
    m_GlobalSet    = globalSet;
    VANS_LOG("[VansWaterSystem] Global descriptor set updated (SetGlobalDescriptorSet).");
}

bool VansWaterSystem::SelectFrameDescriptorSets(
    VkDescriptorSet globalSet, std::uint32_t frameSlot,
    std::uint32_t gbufferTargetSlot)
{
    auto* renderPasses = VansRenderPassManager::GetInstance();
    if (globalSet == VK_NULL_HANDLE || frameSlot >= m_FrameResources.size() ||
        renderPasses == nullptr ||
        gbufferTargetSlot >= renderPasses->GetGBufferFrameTargetCount())
        return false;

    FrameResources& frame = m_FrameResources[frameSlot];
    const std::uint64_t targetGeneration = renderPasses->GetGBufferFrameTargetGeneration();
    if (m_DescriptorsReady &&
        (frame.boundGBufferTargetSlot != gbufferTargetSlot ||
            frame.boundGBufferTargetGeneration != targetGeneration))
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        if (descriptors == nullptr)
            return false;
        VansVKImage& gbuffer2 = renderPasses->GetGbuffer2(gbufferTargetSlot);
        const VkDescriptorImageInfo image = {
            gbuffer2.GetSampler(), gbuffer2.GetImageView(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(frame.compPassSet,
            WATER_COMP_BINDING_SCENE_GBUF2,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { image });
        descriptors->WriteImageDescriptor(frame.refractionSet,
            WATER_REFRACTION_BINDING_SCENE_GBUF2,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { image });
        descriptors->WriteImageDescriptor(frame.thicknessSet,
            WATER_THICKNESS_BINDING_SCENE_GBUF2,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { image });
        descriptors->WriteImageDescriptor(frame.volumeSet,
            WATER_VOLUME_BINDING_SCENE_GBUF2,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { image });
        if (frame.ssrSet != VK_NULL_HANDLE)
            descriptors->WriteImageDescriptor(frame.ssrSet,
                WATER_SSR_BINDING_SCENE_GBUF2,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { image });
        descriptors->CommitDescriptorUpdates();
        frame.boundGBufferTargetSlot = gbufferTargetSlot;
        frame.boundGBufferTargetGeneration = targetGeneration;
    }
    m_GlobalSet = globalSet;
    return true;
}

// ============================================================
// SetupDescriptors
// ============================================================
void VansWaterSystem::SetupDescriptors(
    VansRenderPassManager* renderPassManager,
    VkDescriptorSetLayout  globalLayout,
    VkDescriptorSet        globalSet,
    VansVKImage*           sceneHZBImage)
{
    if (!m_Initialized)
    {
        VANS_LOG_WARN("[VansWaterSystem] SetupDescriptors called before Initialize");
        return;
    }

    m_GlobalLayout = globalLayout;
    m_GlobalSet    = globalSet;
    auto* descMgr  = VansVKDescriptorManager::GetInstance();
    VansTexture* sampledDetailNormal = m_DetailNormalTexture != nullptr
        ? m_DetailNormalTexture : m_NeutralNormalTexture;
    if (descMgr == nullptr || renderPassManager == nullptr ||
        renderPassManager->GetGBufferFrameTargetCount() == 0 ||
        sampledDetailNormal == nullptr)
    {
        VANS_LOG_ERROR("[VansWaterSystem] Water descriptors require render passes and a detail-normal fallback");
        Shutdown();
        return;
    }
    for (const FrameResources& frame : m_FrameResources)
    {
        if (frame.gbufParamsCreated && frame.compParamsCreated &&
            frame.ssrParamsCreated && frame.thicknessParamsCreated &&
            frame.riverWaveCreated)
            continue;
        VANS_LOG_ERROR("[VansWaterSystem] Frame-local water buffer allocation failed");
        Shutdown();
        return;
    }
    if (!m_WaveSSBOCreated || !m_WaveParticleSSBOCreated)
    {
        VANS_LOG_ERROR("[VansWaterSystem] Shared water spectrum buffer allocation failed");
        Shutdown();
        return;
    }
    for (FrameResources& frame : m_FrameResources)
    {
        frame.boundGBufferTargetSlot = 0;
        frame.boundGBufferTargetGeneration = renderPassManager->GetGBufferFrameTargetGeneration();
    }
    const std::uint32_t frameCount = static_cast<std::uint32_t>(m_FrameResources.size());
    const auto setsReady = [this, descMgr, frameCount](
        VkDescriptorSetLayout& layout, std::vector<VkDescriptorSet>& sets)
    {
        const bool complete = layout != VK_NULL_HANDLE && sets.size() == frameCount &&
            std::all_of(sets.begin(), sets.end(), [](VkDescriptorSet set) { return set != VK_NULL_HANDLE; });
        if (complete)
            return true;
        descMgr->DestroyDescriptorSet(sets);
        descMgr->ReleaseDescriptorSetLayout(layout);
        Shutdown();
        return false;
    };

    {
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterGBuffer(
            m_GBufPassLayout, sets, frameCount);
        if (!setsReady(m_GBufPassLayout, sets)) return;
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
        {
        FrameResources& frame = m_FrameResources[slot];
        frame.gbufPassSet = sets[slot];
        descMgr->BeginDescriptorUpdate();
        descMgr->WriteBufferDescriptor(frame.gbufPassSet,WATER_GBUF_BINDING_RIVER_PARTICLES,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{GetNativeBuffer(frame.riverWaveBuffer,frame.riverWaveCreated),0,VansRiverWaveSimulation::MaxGpuVectors*sizeof(glm::vec4)}});

        descMgr->WriteBufferDescriptor(
            frame.gbufPassSet,
            WATER_GBUF_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.gbufParamsBuffer, frame.gbufParamsCreated), 0, sizeof(WaterGBufferParamsGPU) } });

        descMgr->WriteImageDescriptor(
            frame.gbufPassSet,
            WATER_GBUF_BINDING_DISPLACEMENT,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { {
                m_WaveDisplacementImage.GetSampler(),
                m_WaveDisplacementImage.GetImageView(),
                VK_IMAGE_LAYOUT_GENERAL
            } });

        descMgr->WriteImageDescriptor(
            frame.gbufPassSet,
            WATER_GBUF_BINDING_DERIVATIVE,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { {
                m_WaveDerivativeImage.GetSampler(),
                m_WaveDerivativeImage.GetImageView(),
                VK_IMAGE_LAYOUT_GENERAL
            } });

        descMgr->WriteImageDescriptor(
            frame.gbufPassSet,
            WATER_GBUF_BINDING_FLOW_MAP,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { {
                m_FlowMapImage.GetSampler(),
                m_FlowMapImage.GetImageView(),
                VK_IMAGE_LAYOUT_GENERAL
            } });

        VansVKImage& detailNormalImage = sampledDetailNormal->GetImage();
        descMgr->WriteImageDescriptor(
            frame.gbufPassSet,
            WATER_GBUF_BINDING_DETAIL_NORMAL,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { {
                m_DetailNormalSampler != VK_NULL_HANDLE
                    ? m_DetailNormalSampler
                    : detailNormalImage.GetSampler(),
                detailNormalImage.GetImageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            } });

        descMgr->CommitDescriptorUpdates();
        }
    }

    {
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterWaveCompute(
            m_WaveSimLayout, sets, frameCount);
        if (!setsReady(m_WaveSimLayout, sets)) return;
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
        {
        FrameResources& frame = m_FrameResources[slot];
        frame.waveSimSet = sets[slot];
        descMgr->BeginDescriptorUpdate();

        descMgr->WriteBufferDescriptor(
            frame.waveSimSet,
            WATER_WAVE_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.gbufParamsBuffer, frame.gbufParamsCreated), 0, sizeof(WaterGBufferParamsGPU) } });
        descMgr->WriteImageDescriptor(
            frame.waveSimSet,
            WATER_WAVE_BINDING_DISPLACEMENT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { {
                m_WaveDisplacementImage.GetSampler(),
                m_WaveDisplacementImage.GetImageView(),
                VK_IMAGE_LAYOUT_GENERAL
            } });
        descMgr->WriteBufferDescriptor(
            frame.waveSimSet,
            WATER_WAVE_BINDING_WAVE_SSBO,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            { { GetNativeBuffer(m_WaveSSBO, m_WaveSSBOCreated), 0, MAX_WAVE_COUNT * sizeof(GerstnerWaveGPU) } });
        descMgr->WriteImageDescriptor(
            frame.waveSimSet,
            WATER_WAVE_BINDING_DERIVATIVE,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaveDerivativeImage.GetSampler(), m_WaveDerivativeImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });

        descMgr->CommitDescriptorUpdates();
        }
    }

    {
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterWaveCompute(
            m_WaveParticleLayout, sets, frameCount);
        if (!setsReady(m_WaveParticleLayout, sets)) return;
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
        {
        FrameResources& frame = m_FrameResources[slot];
        frame.waveParticleSet = sets[slot];
        descMgr->BeginDescriptorUpdate();

        descMgr->WriteBufferDescriptor(
            frame.waveParticleSet,
            WATER_WAVE_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.gbufParamsBuffer, frame.gbufParamsCreated), 0, sizeof(WaterGBufferParamsGPU) } });
        descMgr->WriteImageDescriptor(
            frame.waveParticleSet,
            WATER_WAVE_BINDING_DISPLACEMENT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { {
                m_WaveDisplacementImage.GetSampler(),
                m_WaveDisplacementImage.GetImageView(),
                VK_IMAGE_LAYOUT_GENERAL
            } });
        descMgr->WriteBufferDescriptor(
            frame.waveParticleSet,
            WATER_WAVE_BINDING_WAVE_SSBO,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            { { GetNativeBuffer(m_WaveParticleSSBO, m_WaveParticleSSBOCreated), 0,
                VansWaterConfig::MAX_WAVE_PARTICLE_COUNT * sizeof(WaveParticleGPU) } });
        descMgr->WriteImageDescriptor(
            frame.waveParticleSet,
            WATER_WAVE_BINDING_DERIVATIVE,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaveDerivativeImage.GetSampler(), m_WaveDerivativeImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });

        descMgr->CommitDescriptorUpdates();
        }
    }

    {
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterFlowMapCompute(
            m_FlowMapLayout, sets, frameCount);
        if (!setsReady(m_FlowMapLayout, sets)) return;
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
        {
        FrameResources& frame = m_FrameResources[slot];
        frame.flowMapSet = sets[slot];
        descMgr->BeginDescriptorUpdate();

        descMgr->WriteBufferDescriptor(
            frame.flowMapSet,
            WATER_FLOW_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.gbufParamsBuffer, frame.gbufParamsCreated), 0, sizeof(WaterGBufferParamsGPU) } });
        descMgr->WriteImageDescriptor(
            frame.flowMapSet,
            WATER_FLOW_BINDING_OUTPUT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_FlowMapImage.GetSampler(), m_FlowMapImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });

        descMgr->CommitDescriptorUpdates();
        }
    }

    {
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterComposite(
            m_CompPassLayout, sets, frameCount);
        if (!setsReady(m_CompPassLayout, sets)) return;
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
        {
        FrameResources& frame = m_FrameResources[slot];
        frame.compPassSet = sets[slot];
        descMgr->BeginDescriptorUpdate();

        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_GBUF_NORMAL,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufNormal().GetSampler(), renderPassManager->GetWaterGBufNormal().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_GBUF_DEPTH,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufLinearDepth().GetSampler(), renderPassManager->GetWaterGBufLinearDepth().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteBufferDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.compParamsBuffer, frame.compParamsCreated), 0, sizeof(PBRWaterParamsGPU) } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_SCENE_GBUF2,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetGbuffer2(frame.boundGBufferTargetSlot).GetSampler(), renderPassManager->GetGbuffer2(frame.boundGBufferTargetSlot).GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_REFLECTION,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterReflectionImage.GetSampler(), m_WaterReflectionImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_REFRACTION_DATA,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterRefractionImage.GetSampler(), m_WaterRefractionImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_GBUF_SCATTER,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufScatter().GetSampler(), renderPassManager->GetWaterGBufScatter().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_GBUF_ABSORPTION,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufAbsorption().GetSampler(), renderPassManager->GetWaterGBufAbsorption().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_VOLUME_COLOR,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterVolumeColorImage.GetSampler(), m_WaterVolumeColorImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_VOLUME_TRANSMITTANCE,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterVolumeTransmittanceImage.GetSampler(), m_WaterVolumeTransmittanceImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_VOLUME_DEPTH,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterVolumeDepthImage.GetSampler(), m_WaterVolumeDepthImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_SCENE_COLOR,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterBackgroundPyramid().GetSampler(), renderPassManager->GetWaterBackgroundPyramid().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            frame.compPassSet, WATER_COMP_BINDING_CASCADE_SHADOW,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetCascadeShadowCompareSampler(), renderPassManager->GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(frame.compPassSet, WATER_COMP_BINDING_SKY_SPECULAR,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {m_SkyReflection.SpecularDescriptor(slot)});
        descMgr->WriteBufferDescriptor(frame.compPassSet, WATER_COMP_BINDING_SSR_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {{GetNativeBuffer(frame.ssrParamsBuffer,frame.ssrParamsCreated),0,sizeof(WaterSSRParamsGPU)}});
        descMgr->CommitDescriptorUpdates();
        }
    }


    {
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterRefractionCompute(
            m_RefractionLayout, sets, frameCount);
        if (!setsReady(m_RefractionLayout, sets)) return;
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
        {
        FrameResources& frame = m_FrameResources[slot];
        frame.refractionSet = sets[slot];
        descMgr->BeginDescriptorUpdate();

        descMgr->WriteImageDescriptor(
            frame.refractionSet, WATER_REFRACTION_BINDING_GBUF_NORMAL,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufNormal().GetSampler(), renderPassManager->GetWaterGBufNormal().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            frame.refractionSet, WATER_REFRACTION_BINDING_GBUF_DEPTH,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufLinearDepth().GetSampler(), renderPassManager->GetWaterGBufLinearDepth().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            frame.refractionSet, WATER_REFRACTION_BINDING_SCENE_GBUF2,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetGbuffer2(frame.boundGBufferTargetSlot).GetSampler(), renderPassManager->GetGbuffer2(frame.boundGBufferTargetSlot).GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            frame.refractionSet, WATER_REFRACTION_BINDING_THICKNESS,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterThicknessImage.GetSampler(), m_WaterThicknessImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteBufferDescriptor(
            frame.refractionSet, WATER_REFRACTION_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.compParamsBuffer, frame.compParamsCreated), 0, sizeof(PBRWaterParamsGPU) } });
        descMgr->WriteImageDescriptor(
            frame.refractionSet, WATER_REFRACTION_BINDING_REFRACTION_DATA_OUT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaterRefractionImage.GetSampler(), m_WaterRefractionImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });

        descMgr->CommitDescriptorUpdates();
        }
    }

    {
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterThicknessCompute(
            m_ThicknessLayout, sets, frameCount);
        if (!setsReady(m_ThicknessLayout, sets)) return;
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
        {
        FrameResources& frame = m_FrameResources[slot];
        frame.thicknessSet = sets[slot];
        descMgr->BeginDescriptorUpdate();

        descMgr->WriteImageDescriptor(
            frame.thicknessSet, WATER_THICKNESS_BINDING_GBUF_DEPTH,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufLinearDepth().GetSampler(),
                renderPassManager->GetWaterGBufLinearDepth().GetImageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            frame.thicknessSet, WATER_THICKNESS_BINDING_SCENE_GBUF2,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetGbuffer2(frame.boundGBufferTargetSlot).GetSampler(),
                renderPassManager->GetGbuffer2(frame.boundGBufferTargetSlot).GetImageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteBufferDescriptor(
            frame.thicknessSet, WATER_THICKNESS_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.thicknessParamsBuffer, frame.thicknessParamsCreated), 0, sizeof(float) * 4 } });
        descMgr->WriteImageDescriptor(
            frame.thicknessSet, WATER_THICKNESS_BINDING_THICKNESS_OUT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaterThicknessImage.GetSampler(),
                m_WaterThicknessImage.GetImageView(),
                VK_IMAGE_LAYOUT_GENERAL } });

        descMgr->CommitDescriptorUpdates();
        }
    }
    {
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterVolumeCompute(
            m_VolumeLayout, sets, frameCount);
        if (!setsReady(m_VolumeLayout, sets)) return;
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
        {
        FrameResources& frame = m_FrameResources[slot];
        frame.volumeSet = sets[slot];
        descMgr->BeginDescriptorUpdate();
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_GBUF_NORMAL, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufNormal().GetSampler(), renderPassManager->GetWaterGBufNormal().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_GBUF_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufLinearDepth().GetSampler(), renderPassManager->GetWaterGBufLinearDepth().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_GBUF_SCATTER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufScatter().GetSampler(), renderPassManager->GetWaterGBufScatter().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_GBUF_ABSORPTION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufAbsorption().GetSampler(), renderPassManager->GetWaterGBufAbsorption().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_THICKNESS, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterThicknessImage.GetSampler(), m_WaterThicknessImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_SCENE_GBUF2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetGbuffer2(frame.boundGBufferTargetSlot).GetSampler(), renderPassManager->GetGbuffer2(frame.boundGBufferTargetSlot).GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_REFRACTION_DATA, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterRefractionImage.GetSampler(), m_WaterRefractionImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteBufferDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.compParamsBuffer, frame.compParamsCreated), 0, sizeof(PBRWaterParamsGPU) } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_COLOR_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaterVolumeRawColorImage.GetSampler(), m_WaterVolumeRawColorImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_TRANSMITTANCE_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaterVolumeRawTransmittanceImage.GetSampler(), m_WaterVolumeRawTransmittanceImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_DEPTH_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaterVolumeRawDepthImage.GetSampler(), m_WaterVolumeRawDepthImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_BACKGROUND_PYRAMID, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterBackgroundPyramid().GetSampler(), renderPassManager->GetWaterBackgroundPyramid().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(frame.volumeSet, WATER_VOLUME_BINDING_CASCADE_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetCascadeShadowCompareSampler(), renderPassManager->GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL } });
        descMgr->CommitDescriptorUpdates();
        }
    }

    {
        std::vector<VkDescriptorSet> sets;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterVolumeFilterCompute(
            m_VolumeFilterLayout, sets, frameCount);
        if (!setsReady(m_VolumeFilterLayout, sets)) return;
        for (std::uint32_t slot = 0; slot < frameCount; ++slot)
        {
        FrameResources& frame = m_FrameResources[slot];
        frame.volumeFilterSet = sets[slot];
        descMgr->BeginDescriptorUpdate();
        descMgr->WriteImageDescriptor(frame.volumeFilterSet, WATER_VOLUME_FILTER_BINDING_GBUF_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { renderPassManager->GetWaterGBufLinearDepth().GetSampler(), renderPassManager->GetWaterGBufLinearDepth().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(frame.volumeFilterSet, WATER_VOLUME_FILTER_BINDING_RAW_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterVolumeRawColorImage.GetSampler(), m_WaterVolumeRawColorImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(frame.volumeFilterSet, WATER_VOLUME_FILTER_BINDING_RAW_TRANSMITTANCE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterVolumeRawTransmittanceImage.GetSampler(), m_WaterVolumeRawTransmittanceImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(frame.volumeFilterSet, WATER_VOLUME_FILTER_BINDING_RAW_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { m_WaterVolumeRawDepthImage.GetSampler(), m_WaterVolumeRawDepthImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteBufferDescriptor(frame.volumeFilterSet, WATER_VOLUME_FILTER_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.compParamsBuffer, frame.compParamsCreated), 0, sizeof(PBRWaterParamsGPU) } });
        descMgr->WriteImageDescriptor(frame.volumeFilterSet, WATER_VOLUME_FILTER_BINDING_COLOR_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaterVolumeColorImage.GetSampler(), m_WaterVolumeColorImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(frame.volumeFilterSet, WATER_VOLUME_FILTER_BINDING_TRANSMITTANCE_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaterVolumeTransmittanceImage.GetSampler(), m_WaterVolumeTransmittanceImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(frame.volumeFilterSet, WATER_VOLUME_FILTER_BINDING_DEPTH_OUT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaterVolumeDepthImage.GetSampler(), m_WaterVolumeDepthImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->CommitDescriptorUpdates();
        }
    }
    m_DescriptorsReady = true;
    if (sceneHZBImage != nullptr)
        EnsureSSRDescriptorSet(sceneHZBImage);
    VANS_LOG("[VansWaterSystem] SetupDescriptors completed");
}

void VansWaterSystem::ReinitializeResolutionResources(
    uint32_t renderWidth,
    uint32_t renderHeight,
    VansRenderPassManager* renderPassManager,
    VkDescriptorSetLayout globalLayout,
    VkDescriptorSet globalSet,
    VansVKImage* sceneHZBImage)
{
    if (!m_Initialized || m_Device == nullptr || renderPassManager == nullptr)
        return;

    VansVKDevice* device = m_Device;
    VansWaterMaterial* material = m_WaterMaterial;
    VansTexture* detailNormal = m_DetailNormalTexture;
    VansTexture* neutralNormal = m_NeutralNormalTexture;
    const float preservedTime = m_Time;
    auto preservedRiverWaves=std::move(m_RiverWaves);

    Shutdown();
    m_Time = preservedTime;
    m_WaterMaterial = material;
    SetDetailNormalTextures(detailNormal, neutralNormal);
    Initialize(device, renderWidth, renderHeight);
    m_RiverWaves=std::move(preservedRiverWaves);
    for (FrameResources& frame : m_FrameResources)
        if (frame.riverWaveCreated)
            frame.riverWaveBuffer.SetBufferData(m_RiverWaves.GpuData().data(), 0,
                m_RiverWaves.GpuData().size() * sizeof(glm::vec4));
    SetupDescriptors(
        renderPassManager, globalLayout, globalSet, sceneHZBImage);
}

void VansWaterSystem::ReinitializeConfiguredResources()
{
    if (!m_Initialized)
        return;
    ReinitializeResolutionResources(
        m_RenderWidth,
        m_RenderHeight,
        VansRenderPassManager::GetInstance(),
        m_GlobalLayout,
        m_GlobalSet,
        nullptr);
}

// ============================================================
// Shutdown
// ============================================================
void VansWaterSystem::Shutdown()
{
    if (!m_Initialized)
        return;

    VkDevice dev = m_Device->GetLogicDevice();
    auto*  descMgr = VansVKDescriptorManager::GetInstance();
    m_SkyReflection.Shutdown();

    auto destroySet = [descMgr](VkDescriptorSet& descriptorSet)
    {
        if (descriptorSet == VK_NULL_HANDLE)
            return;
        std::vector<VkDescriptorSet> sets = { descriptorSet };
        descMgr->DestroyDescriptorSet(sets);
        descriptorSet = VK_NULL_HANDLE;
    };
    for (FrameResources& frame : m_FrameResources)
    {
        destroySet(frame.gbufPassSet);
        destroySet(frame.compPassSet);
        destroySet(frame.waveSimSet);
        destroySet(frame.waveParticleSet);
        destroySet(frame.flowMapSet);
        destroySet(frame.ssrSet);
        destroySet(frame.refractionSet);
        destroySet(frame.thicknessSet);
        destroySet(frame.volumeSet);
        destroySet(frame.volumeFilterSet);
    }

    // Geometry clipmap owns immutable patch mesh buffers.
    if (m_GeometryClipmap)
    {
        m_GeometryClipmap->Shutdown(dev);
        delete m_GeometryClipmap;
        m_GeometryClipmap = nullptr;
    }
    if (m_WaterFFT)
    {
        m_WaterFFT->Shutdown(dev);
        delete m_WaterFFT;
        m_WaterFFT = nullptr;
    }

    if (m_GBufPassLayout != VK_NULL_HANDLE)   { descMgr->ReleaseDescriptorSetLayout(m_GBufPassLayout); m_GBufPassLayout = VK_NULL_HANDLE; }
    if (m_CompPassLayout != VK_NULL_HANDLE)   { descMgr->ReleaseDescriptorSetLayout(m_CompPassLayout); m_CompPassLayout = VK_NULL_HANDLE; }
    if (m_WaveSimLayout != VK_NULL_HANDLE)    { descMgr->ReleaseDescriptorSetLayout(m_WaveSimLayout);  m_WaveSimLayout  = VK_NULL_HANDLE; }
    if (m_WaveParticleLayout != VK_NULL_HANDLE) { descMgr->ReleaseDescriptorSetLayout(m_WaveParticleLayout); m_WaveParticleLayout = VK_NULL_HANDLE; }
    if (m_FlowMapLayout != VK_NULL_HANDLE)    { descMgr->ReleaseDescriptorSetLayout(m_FlowMapLayout);  m_FlowMapLayout  = VK_NULL_HANDLE; }
    if (m_SSRLayout != VK_NULL_HANDLE)        { descMgr->ReleaseDescriptorSetLayout(m_SSRLayout);      m_SSRLayout      = VK_NULL_HANDLE; }
    if (m_RefractionLayout != VK_NULL_HANDLE) { descMgr->ReleaseDescriptorSetLayout(m_RefractionLayout); m_RefractionLayout = VK_NULL_HANDLE; }
    if (m_ThicknessLayout != VK_NULL_HANDLE)   { descMgr->ReleaseDescriptorSetLayout(m_ThicknessLayout); m_ThicknessLayout = VK_NULL_HANDLE; }
    
    if (m_VolumeLayout != VK_NULL_HANDLE) { descMgr->ReleaseDescriptorSetLayout(m_VolumeLayout); m_VolumeLayout = VK_NULL_HANDLE; }
    if (m_VolumeFilterLayout != VK_NULL_HANDLE) { descMgr->ReleaseDescriptorSetLayout(m_VolumeFilterLayout); m_VolumeFilterLayout = VK_NULL_HANDLE; }

    VansVKSampler::DestroySampler(dev, m_DetailNormalSampler);
    m_DetailNormalAnisotropy = 1.0f;

    for (FrameResources& frame : m_FrameResources)
    {
        DestroyWaterBuffer(frame.gbufParamsBuffer, frame.gbufParamsCreated, dev);
        DestroyWaterBuffer(frame.compParamsBuffer, frame.compParamsCreated, dev);
        DestroyWaterBuffer(frame.ssrParamsBuffer, frame.ssrParamsCreated, dev);
        DestroyWaterBuffer(frame.thicknessParamsBuffer, frame.thicknessParamsCreated, dev);
        DestroyWaterBuffer(frame.riverWaveBuffer, frame.riverWaveCreated, dev);
    }
    DestroyWaterBuffer(m_WaveSSBO, m_WaveSSBOCreated, dev);
    m_RiverWaves.Clear();
    DestroyWaterBuffer(m_WaveParticleSSBO, m_WaveParticleSSBOCreated, dev);
    m_GBufParamsCache = {};

    m_WaveDisplacementImage.DestroyVulkanImage(dev);
    m_WaveDisplacementReady = false;
    m_WaveDerivativeImage.DestroyVulkanImage(dev);
    m_WaveDerivativeReady = false;
    m_FlowMapImage.DestroyVulkanImage(dev);
    m_FlowMapReady = false;
    m_WaterReflectionImage.DestroyVulkanImage(dev);
    m_WaterRefractionImage.DestroyVulkanImage(dev);
    m_WaterThicknessImage.DestroyVulkanImage(dev);
    m_WaterVolumeRawColorImage.DestroyVulkanImage(dev);
    m_WaterVolumeRawTransmittanceImage.DestroyVulkanImage(dev);
    m_WaterVolumeRawDepthImage.DestroyVulkanImage(dev);
    m_WaterVolumeColorImage.DestroyVulkanImage(dev);
    m_WaterVolumeTransmittanceImage.DestroyVulkanImage(dev);
    m_WaterVolumeDepthImage.DestroyVulkanImage(dev);
    m_ReflectionOutputReady = false;
    m_RefractionOutputReady = false;
    m_ThicknessOutputReady = false;
    m_VolumeOutputReady = false;
    m_VolumeFilterOutputReady = false;

    // Managed shader programs outlive scene-local water resources.
    m_WaterGBufferShader = nullptr;
    m_WaterCompositeShader = nullptr;
    m_WaveSimShader = nullptr;
    m_WaveParticleShader = nullptr;
    m_FlowMapShader = nullptr;
    m_WaterSSRShader = nullptr;
    m_WaterRefractionShader = nullptr;
    m_WaterThicknessShader = nullptr;
    m_WaterVolumeShader = nullptr;
    m_WaterVolumeFilterShader = nullptr;

    m_Initialized      = false;
    m_DescriptorsReady = false;
    m_WaterMaterial    = nullptr;
    m_DetailNormalTexture = nullptr;
    m_NeutralNormalTexture = nullptr;
    m_Device           = nullptr;
    m_GlobalLayout = VK_NULL_HANDLE;
    m_GlobalSet = VK_NULL_HANDLE;
    VANS_LOG("[VansWaterSystem] Shutdown");
}

// ============================================================
// ============================================================
void VansWaterSystem::UpdateWaveSSBO()
{
    if (!m_Initialized || !m_WaveSSBOCreated)
        return;
    if (!m_WaterMaterial)
        return;

    VansWaterConfig config = m_WaterMaterial->m_Config;
    config.Validate();
    const auto& spectrum = config.m_Spectrum;
    std::vector<GerstnerWaveGPU> waves;
    AutoGenerateGerstnerWaves(waves, spectrum.m_GerstnerWaveCount,
        spectrum.m_WindDirection, spectrum.m_SwellAmplitude, spectrum.m_WindSpeed);
    const std::size_t activeCount = waves.size();
    waves.resize(MAX_WAVE_COUNT, GerstnerWaveGPU{}); // clear stale SSBO tail
    m_WaveSSBO.SetBufferData(waves.data(), 0, waves.size() * sizeof(GerstnerWaveGPU));
    VANS_LOG("[VansWaterSystem] Gerstner spectrum regenerated: " << activeCount << " active waves");
}

void VansWaterSystem::UpdateWaveParticleSSBO()
{
    if (!m_Initialized || !m_WaveParticleSSBOCreated || !m_WaterMaterial)
        return;

    VansWaterConfig config = m_WaterMaterial->m_Config;
    config.Validate();
    std::vector<WaveParticleGPU> particles;
    AutoGenerateWaveParticles(particles, config);
    m_WaveParticleSSBO.SetBufferData(
        particles.data(), 0, particles.size() * sizeof(WaveParticleGPU));
    VANS_LOG("[VansWaterSystem] WaveParticle spectrum regenerated: "
        << config.m_WaveParticle.m_ParticlesPerCascade << " particles/cascade");
}

// ============================================================
// ============================================================
void VansWaterSystem::Update(float deltaTime, const glm::vec3& cameraPos,
                             const glm::mat4& viewMatrix, const glm::mat4& vpMatrix,
                             const glm::vec3& mainLightDir,
                             const glm::vec3& mainLightColor)
{
    m_Time += deltaTime;
    VansWaterConfig config;
    if (m_WaterMaterial)
    {
        config = m_WaterMaterial->m_Config;
        config.Validate();
        m_WaterMaterial->m_Config = config;
    }
    const auto& geometry = config.m_Geometry;
    const auto& spectrum = config.m_Spectrum;
    const auto& particle = config.m_WaveParticle;
    const auto& flowMap = config.m_FlowMap;
    FrameResources* frame = m_Device != nullptr
        ? &m_FrameResources[m_Device->GetFrameResourceSlot()] : nullptr;
    m_WaterLevel = config.m_WaterLevel;
    m_RiverWaves.Update(deltaTime,m_SplineFields?m_SplineFields->Snapshot():nullptr,
        glm::vec2(cameraPos.x,cameraPos.z),config.m_River.m_Wavelength,config.m_River.m_Lifetime);
    if (frame != nullptr && frame->riverWaveCreated)
        frame->riverWaveBuffer.SetBufferData(m_RiverWaves.GpuData().data(), 0,
            m_RiverWaves.GpuData().size() * sizeof(glm::vec4));

    const float windLength = spectrum.m_WindSpeed * spectrum.m_WindSpeed / 9.81f;
    const float spectralFourSigma = 5.5f * windLength
        * std::sqrt((std::max)(spectrum.m_SpectrumAmplitude, 0.0f));
    const float particleBound = spectrum.m_Mode == VansWaveMode::WaveParticle
        ? particle.m_RmsAmplitude * 4.0f : 0.0f;
    const float displacementBound = spectrum.m_SwellAmplitude * 2.0f
        + spectralFourSigma + particleBound + config.m_River.m_MaxHeight;
    if (m_GeometryClipmap)
    {
        m_GeometryClipmap->ApplyConfig(geometry);
        m_GeometryClipmap->GeneratePatches(cameraPos);
        const bool refined=!m_SplineFields || !m_SplineFields->Snapshot() ||
            m_GeometryClipmap->RefineForRiverFields(*m_SplineFields->Snapshot());
        if (!refined && !m_RiverGeometryBudgetError)
            VANS_LOG_ERROR("[Water] River refinement exceeded its admitted patch budget; inspect the PCG field quality.");
        m_RiverGeometryBudgetError=!refined;
        m_GeometryClipmap->FrustumCullPatches(vpMatrix, m_WaterLevel, displacementBound);
    }

    WaterGBufferParamsGPU gbufParams = {};
    gbufParams.riverRendering=glm::vec4(config.m_River.m_FlowGridSize,config.m_River.m_MaxHeight,config.m_River.m_FineDetailStrength,0);
    gbufParams.VPMatrix = vpMatrix;
    gbufParams.ViewMatrix = viewMatrix;
    gbufParams.cameraPosition = glm::vec4(cameraPos, 1.0f);
    gbufParams.geometryParams = glm::ivec4(
        geometry.m_LodCount, geometry.m_MeshDim, spectrum.m_CascadeCount, int(spectrum.m_Mode));
    gbufParams.geometryScale = glm::vec4(
        geometry.m_BasePatchSize, geometry.m_MorphStartRatio, displacementBound,
        VansWaterConfig::GEOMETRY_LOD_RATIO);
    gbufParams.spectrumScale = glm::vec4(
        spectrum.m_BaseCoverage, spectrum.m_CascadeScale, m_Time, 1.0f);
    gbufParams.windAndChop = glm::vec4(
        spectrum.m_WindDirection, spectrum.m_WindSpeed, spectrum.m_Choppiness);
    gbufParams.simulationParams = glm::ivec4(
        spectrum.m_GerstnerWaveCount, particle.m_ParticlesPerCascade,
        VansWaterConfig::MAX_WAVE_PARTICLES_PER_CASCADE, 0);
    gbufParams.waveParticleParams0 = glm::vec4(
        particle.m_RmsAmplitude, particle.m_DispersionScale,
        particle.m_CascadeAmplitudeFalloff, spectrum.m_Depth);
    gbufParams.waveParticleParams1 = glm::vec4(
        particle.m_FoamThreshold, particle.m_FoamSoftness,
        0.0f, float(particle.m_RandomSeed & 0xffffu));
    gbufParams.flowMapWorld = glm::vec4(flowMap.m_WorldOrigin, flowMap.m_WorldSize);
    gbufParams.flowMapParams = glm::vec4(
        flowMap.m_Enabled ? 1.0f : 0.0f,
        flowMap.m_Strength,
        flowMap.m_Speed,
        flowMap.m_PhaseLength);
    gbufParams.flowMapFallback = glm::vec4(
        flowMap.m_FallbackDirection,
        flowMap.m_NoiseAmount,
        0.0f);
    gbufParams.surfaceOptics = glm::vec4(
        config.m_Medium.m_WaterRoughness,
        config.m_Medium.m_IOR,
        ComputeWaterF0(config.m_Medium.m_IOR),
        config.m_SpecularIntensity);
    gbufParams.scatteringCoeff = glm::vec4(config.m_Medium.m_ScatteringCoeff, 1.0f);
    gbufParams.absorptionCoeff = glm::vec4(config.m_Medium.m_AbsorptionCoeff, 1.0f);
    PopulateDetailNormalParams(gbufParams, config, m_Time);

    if (m_WaterFFT)
    {
        VansWaterFFT::Params fp;
        fp.resolution = VansWaterFFT::FFT_RESOLUTION;
        fp.cascadeCount = std::uint32_t(spectrum.m_CascadeCount);
        fp.windDirection = spectrum.m_WindDirection;
        fp.windSpeed = spectrum.m_WindSpeed;
        fp.spectrumAmplitude = spectrum.m_SpectrumAmplitude;
        fp.choppiness = spectrum.m_Choppiness;
        fp.smallWaveDamping = spectrum.m_SmallWaveDamping;
        fp.windDependency = spectrum.m_WindDependency;
        fp.depth = spectrum.m_Depth;
        fp.repeatPeriod = spectrum.m_RepeatPeriod;
        fp.randomSeed = spectrum.m_RandomSeed;
        fp.capillaryCoefficient = 0.000074f;
        float previousCoverage = spectrum.m_MinWavelength;
        for (uint32_t cascade = 0; cascade < VansWaterFFT::MAX_CASCADE_COUNT; ++cascade)
        {
            const float coverage = spectrum.m_BaseCoverage
                * std::pow(spectrum.m_CascadeScale, float(cascade));
            fp.domainCoverage[cascade] = coverage;
            fp.minWavelength[cascade] = cascade == 0
                ? spectrum.m_MinWavelength : previousCoverage;
            fp.maxWavelength[cascade] = coverage;
            previousCoverage = coverage;
        }
        m_WaterFFT->SetParams(fp);
    }

    m_GBufParamsCache = gbufParams;
    if (frame != nullptr && frame->gbufParamsCreated)
        frame->gbufParamsBuffer.SetBufferData(&m_GBufParamsCache, 0, sizeof(WaterGBufferParamsGPU));

    if (frame != nullptr && frame->compParamsCreated)
    {
        PBRWaterParamsGPU compParams = BuildPBRWaterParams(
            config, cameraPos, viewMatrix, vpMatrix, mainLightDir, mainLightColor,
            ComputeMaxMipLevel(m_RenderWidth, m_RenderHeight));
        frame->compParamsBuffer.SetBufferData(&compParams, 0, sizeof(PBRWaterParamsGPU));
    }

    if (frame != nullptr && frame->ssrParamsCreated)
    {
        WaterSSRParamsGPU ssrParams = {};
        ssrParams.cameraPosition = glm::vec4(cameraPos, 1.0f);
        ssrParams.projection = vpMatrix * glm::inverse(viewMatrix);
        ssrParams.inverseProjection = glm::inverse(ssrParams.projection);
        ssrParams.view = viewMatrix;
        ssrParams.traceParams = glm::vec4(config.m_SSR.m_MaxDistance, 64.0f, 1.0f, 0.0f);
        ssrParams.screenParams = glm::vec4(
            float(m_RenderWidth), float(m_RenderHeight),
            ComputeMaxMipLevel(m_RenderWidth, m_RenderHeight), 0.0f);
        ssrParams.colorMipParams = glm::vec4(
            config.m_SSR.m_ColorMipConeScale,
            config.m_SSR.m_ColorMipBias,
            1.0f,
            0.0f);
        ssrParams.roughnessParams = glm::vec4(
            config.m_SSR.m_RoughnessFadeStart,
            config.m_SSR.m_MaxRoughness,
            0.0f,
            0.0f);
        ssrParams.edgeParams = glm::vec4(
            config.m_SSR.m_EdgeFadePixels,
            1.0f,
            0.0f,
            0.0f);

        frame->ssrParamsBuffer.SetBufferData(&ssrParams, 0, sizeof(WaterSSRParamsGPU));
    }


    if (frame != nullptr && frame->thicknessParamsCreated)
    {
        ThicknessParamsGPU tp = {};
        tp.maxThickness = config.m_SSS.m_MaxThicknessDistance;
        tp.deepFallback = config.m_SSS.m_DeepWaterThicknessFallback;
        frame->thicknessParamsBuffer.SetBufferData(&tp, 0, sizeof(ThicknessParamsGPU));
    }

}

// ============================================================
// ============================================================
void VansWaterSystem::UpdateWaveSimulation(VansVKCommandBuffer& cmd, float /*deltaTime*/)
{
    if (!m_Initialized || !m_DescriptorsReady)
        return;
    const FrameResources& frame = m_FrameResources[m_Device->GetFrameResourceSlot()];

    VansWaterConfig config;
    if (m_WaterMaterial)
        config = m_WaterMaterial->m_Config;
    config.Validate();
    const VansWaveMode mode = config.m_Spectrum.m_Mode;
    const int cascadeCount = config.m_Spectrum.m_CascadeCount;

    auto runFlowMap = [&]()
    {
        if (m_FlowMapShader == nullptr || frame.flowMapSet == VK_NULL_HANDLE)
            return;

        VkImageMemoryBarrier beforeCompute = {};
        beforeCompute.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        beforeCompute.srcAccessMask = m_FlowMapReady
            ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT : 0;
        beforeCompute.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        beforeCompute.oldLayout = m_FlowMapReady ? VK_IMAGE_LAYOUT_GENERAL : m_FlowMapImage.GetImageLayout();
        beforeCompute.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        beforeCompute.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        beforeCompute.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        beforeCompute.image = m_FlowMapImage.GetImage();
        beforeCompute.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        cmd.PipelineBarrier(
            m_FlowMapReady ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            {}, {}, { beforeCompute });
        m_FlowMapImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);

        cmd.EnsureComputeShader(*m_FlowMapShader, { m_FlowMapLayout });
        const uint32_t groups = (VansWaterConfig::FLOW_MAP_TEXTURE_SIZE + 7u) / 8u;
        cmd.DispatchCompute(*m_FlowMapShader, groups, groups, 1, { frame.flowMapSet });

        VkImageMemoryBarrier afterCompute = {};
        afterCompute.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        afterCompute.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        afterCompute.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        afterCompute.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        afterCompute.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        afterCompute.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        afterCompute.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        afterCompute.image = m_FlowMapImage.GetImage();
        afterCompute.subresourceRange = beforeCompute.subresourceRange;
        cmd.PipelineBarrier(
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
            {}, {}, { afterCompute });
        m_FlowMapReady = true;
    };

    auto runSurfaceCompute = [&](VansComputeShader* shader, VkDescriptorSetLayout layout, VkDescriptorSet set)
    {
        if (shader == nullptr || layout == VK_NULL_HANDLE || set == VK_NULL_HANDLE)
            return;

        const VkImageLayout currentLayout = m_WaveDisplacementReady
            ? VK_IMAGE_LAYOUT_GENERAL
            : m_WaveDisplacementImage.GetImageLayout();

        VkImageMemoryBarrier beforeCompute = {};
        beforeCompute.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        beforeCompute.srcAccessMask       = m_WaveDisplacementReady
            ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT : 0;
        beforeCompute.dstAccessMask       = VK_ACCESS_SHADER_WRITE_BIT;
        beforeCompute.oldLayout           = currentLayout;
        beforeCompute.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
        beforeCompute.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        beforeCompute.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        beforeCompute.image               = m_WaveDisplacementImage.GetImage();
        beforeCompute.subresourceRange    = {
            VK_IMAGE_ASPECT_COLOR_BIT, 0, 1,
            0, uint32_t(VansWaterConfig::MAX_SPECTRUM_CASCADES)
        };
        VkImageMemoryBarrier beforeDerivative = beforeCompute;
        beforeDerivative.srcAccessMask = m_WaveDerivativeReady ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT : 0;
        beforeDerivative.image = m_WaveDerivativeImage.GetImage();
        beforeDerivative.subresourceRange.layerCount = uint32_t(VansWaterConfig::MAX_SPECTRUM_CASCADES * 2);
        cmd.PipelineBarrier(
            (m_WaveDisplacementReady || m_WaveDerivativeReady) ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            {}, {}, { beforeCompute, beforeDerivative });
        m_WaveDisplacementImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
        m_WaveDerivativeImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);

        cmd.EnsureComputeShader(*shader, { layout });
        const uint32_t groups = (WAVE_TEXTURE_SIZE + 7u) / 8u;
        cmd.DispatchCompute(*shader, groups, groups, uint32_t(cascadeCount), { set });

        VkImageMemoryBarrier afterCompute = {};
        afterCompute.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        afterCompute.srcAccessMask       = VK_ACCESS_SHADER_WRITE_BIT;
        afterCompute.dstAccessMask       = VK_ACCESS_SHADER_READ_BIT;
        afterCompute.oldLayout           = VK_IMAGE_LAYOUT_GENERAL;
        afterCompute.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
        afterCompute.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        afterCompute.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        afterCompute.image               = m_WaveDisplacementImage.GetImage();
        afterCompute.subresourceRange    = beforeCompute.subresourceRange;
        VkImageMemoryBarrier afterDerivative = afterCompute;
        afterDerivative.image = m_WaveDerivativeImage.GetImage();
        afterDerivative.subresourceRange = beforeDerivative.subresourceRange;
        cmd.PipelineBarrier(
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            {}, {}, { afterCompute, afterDerivative });

        m_WaveDisplacementReady = true;
        m_WaveDerivativeReady = true;
    };

    auto runGerstner = [&]()
    {
        runSurfaceCompute(m_WaveSimShader, m_WaveSimLayout, frame.waveSimSet);
    };

    auto runWaveParticle = [&]()
    {
        runSurfaceCompute(m_WaveParticleShader, m_WaveParticleLayout, frame.waveParticleSet);
    };

    runFlowMap();

    bool fftReady = false;
    if (mode == VansWaveMode::FFT && m_WaterFFT && m_WaterFFT->IsReady())
    {
        m_WaterFFT->UpdateFFT(cmd, m_Time);
        m_WaveDisplacementReady = true;
        m_WaveDerivativeReady = true;
        fftReady = true;
    }

    if (mode == VansWaveMode::FFT && !fftReady)
    {
        static bool s_FFTFallbackLogged = false;
        if (!s_FFTFallbackLogged)
        {
            VANS_LOG_WARN("[VansWaterSystem] FFT requested but not ready; falling back to Gerstner");
            s_FFTFallbackLogged = true;
        }
        runGerstner();
    }
    else if (mode == VansWaveMode::Gerstner)
        runGerstner();
    else if (mode == VansWaveMode::WaveParticle)
    {
        if (m_WaveParticleShader && frame.waveParticleSet != VK_NULL_HANDLE)
            runWaveParticle();
        else
        {
            static bool s_WaveParticleFallbackLogged = false;
            if (!s_WaveParticleFallbackLogged)
            {
                VANS_LOG_WARN("[VansWaterSystem] WaveParticle requested but not ready; falling back to Gerstner");
                s_WaveParticleFallbackLogged = true;
            }
            runGerstner();
        }
    }
}

// ============================================================
// ============================================================
void VansWaterSystem::RenderWaterGBuffer(VansVKCommandBuffer& cmd, GlobalStateData& globalState)
{
    static int s_DbgFrame = 0;
    bool dbgLog = (s_DbgFrame++ % 120) == 0;

    if (!m_Initialized || !m_DescriptorsReady || !m_GeometryClipmap || m_GeometryClipmap->GetPatchCount() == 0)
    {
        if (dbgLog)
            VANS_LOG_WARN("[WaterGBuffer] EARLY RETURN: init/descReady/patches not ready");
        return;
    }
    const FrameResources& frame = m_FrameResources[m_Device->GetFrameResourceSlot()];
    if (m_WaterGBufferShader == nullptr || m_GeometryClipmap->GetVertexBuffer() == VK_NULL_HANDLE)
    {
        if (dbgLog)
            VANS_LOG_WARN("[WaterGBuffer] EARLY RETURN: shader or vertex buffer is null");
        return;
    }

    if (dbgLog)
    {
        VANS_LOG("[WaterGBuffer] Render: init=" << m_Initialized
                 << " descReady=" << m_DescriptorsReady
                 << " patches=" << m_GeometryClipmap->GetPatchCount()
                 << " shader=" << (m_WaterGBufferShader != nullptr)
                 << " waterLevel=" << m_WaterLevel);
    }

    globalState.vertexInputBindingDescriptions   = &m_GeometryClipmap->GetVertexBindings();
    globalState.vertexInputAttributeDescriptions = &m_GeometryClipmap->GetVertexAttributes();

    std::vector<VkDescriptorSetLayout> layouts = { m_GlobalLayout, m_GBufPassLayout };
    std::vector<VkDescriptorSet>       sets    = { m_GlobalSet,    frame.gbufPassSet    };
    if(m_SplineFields){layouts.push_back(m_SplineFields->Layout());sets.push_back(m_SplineFields->DescriptorSet());}

    cmd.EnsureGraphicsShader(*m_WaterGBufferShader, globalState, layouts);
    cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,
        *m_WaterGBufferShader, 0, sets, {});
    cmd.BindGraphicsPipeline(*m_WaterGBufferShader->GetGraphicsPipeline());

    // Bind shared immutable geometry clipmap mesh.
    VkDeviceSize offset = 0;
    VkBuffer vbuf = m_GeometryClipmap->GetVertexBuffer();
    VkBuffer ibuf = m_GeometryClipmap->GetIndexBuffer();
    cmd.BindVertexBuffers(0, 1, &vbuf, &offset);
    cmd.BindIndexBuffer(ibuf, 0, VK_INDEX_TYPE_UINT32);

    const std::vector<WaterGeometryPatch>& patches = m_GeometryClipmap->GetPatches();
    uint32_t indexCount = m_GeometryClipmap->GetIndexCount();

    for (auto patchIter = patches.rbegin(); patchIter != patches.rend(); ++patchIter)
    {
        const WaterGeometryPatch& patch = *patchIter;
        WaterPatchPushConstant pc = {};
        pc.patchWorldOrigin = patch.worldOrigin;
        pc.patchWorldSize   = patch.worldSize;
        pc.lodLevel         = patch.lodLevel;
        pc.waterLevel       = m_WaterLevel;
        pc.outerEdgeMask    = patch.outerEdgeMask;

        cmd.UpdatePushConstants(
            *m_WaterGBufferShader->GetGraphicsPipeline(),
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(WaterPatchPushConstant), &pc);

        cmd.DrawIndexed(indexCount, 1, 0, 0, 0);
    }
}

// ============================================================
// ============================================================
void VansWaterSystem::DispatchWaterSSR(VansVKCommandBuffer& cmd)
{
    if (!m_Initialized || !m_DescriptorsReady)
        return;

    // Inspector optimization: SSR enable guard
    if (m_WaterMaterial && !m_WaterMaterial->m_Config.m_SSR.m_Enabled)
        return;

    const FrameResources& frame = m_FrameResources[m_Device->GetFrameResourceSlot()];
    if (m_WaterSSRShader != nullptr && frame.ssrSet != VK_NULL_HANDLE)
    {
        VkImageMemoryBarrier beforeSSR = {};
        beforeSSR.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        beforeSSR.srcAccessMask = m_ReflectionOutputReady ? VK_ACCESS_SHADER_READ_BIT : 0;
        beforeSSR.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        beforeSSR.oldLayout = m_WaterReflectionImage.GetImageLayout();
        beforeSSR.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        beforeSSR.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        beforeSSR.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        beforeSSR.image = m_WaterReflectionImage.GetImage();
        beforeSSR.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        m_WaterReflectionImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
        cmd.PipelineBarrier(m_ReflectionOutputReady ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                                    : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {}, {}, { beforeSSR });

        cmd.EnsureComputeShader(*m_WaterSSRShader, { m_SSRLayout });
        cmd.DispatchCompute(*m_WaterSSRShader,
            (m_RenderWidth + 7u) / 8u,
            (m_RenderHeight + 7u) / 8u,
            1, { frame.ssrSet });

        VkImageMemoryBarrier afterSSR = {};
        afterSSR.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        afterSSR.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        afterSSR.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        afterSSR.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        afterSSR.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        afterSSR.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        afterSSR.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        afterSSR.image = m_WaterReflectionImage.GetImage();
        afterSSR.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {}, {}, { afterSSR });
    }

    m_ReflectionOutputReady = true;
}

// ============================================================
// ============================================================
void VansWaterSystem::EnsureSSRDescriptorSet(VansVKImage* hzbImage)
{
    if (m_FrameResources[0].ssrSet != VK_NULL_HANDLE) return;
    if (hzbImage == nullptr) return;
    if (!m_Initialized || !m_DescriptorsReady) return;
    if (m_WaterSSRShader == nullptr)
        return;
    for (const FrameResources& frame : m_FrameResources)
        if (!frame.ssrParamsCreated) return;

    auto* descMgr = VansVKDescriptorManager::GetInstance();
    auto* rp = VansRenderPassManager::GetInstance();
    if (descMgr == nullptr || rp == nullptr) return;

    // Create layout + allocate set
    std::vector<VkDescriptorSet> sets;
    VansDescriptorSetLayoutFactory::CreateAndAllocate_WaterSSRCompute(
        m_SSRLayout, sets, static_cast<std::uint32_t>(m_FrameResources.size()));
    bool complete = m_SSRLayout != VK_NULL_HANDLE && sets.size() == m_FrameResources.size();
    for (VkDescriptorSet set : sets)
        complete = complete && set != VK_NULL_HANDLE;
    if (!complete)
    {
        std::vector<VkDescriptorSet> allocated;
        for (VkDescriptorSet set : sets)
            if (set != VK_NULL_HANDLE) allocated.push_back(set);
        if (!allocated.empty()) descMgr->DestroyDescriptorSet(allocated);
        if (m_SSRLayout != VK_NULL_HANDLE)
        {
            descMgr->ReleaseDescriptorSetLayout(m_SSRLayout);
            m_SSRLayout = VK_NULL_HANDLE;
        }
        VANS_LOG_WARN("[VansWaterSystem] Water SSR descriptor set allocation skipped because layout/set is not ready.");
        return;
    }
    for (std::uint32_t slot = 0; slot < m_FrameResources.size(); ++slot)
        m_FrameResources[slot].ssrSet = sets[slot];

    descMgr->BeginDescriptorUpdate();
    for (std::uint32_t slot = 0; slot < m_FrameResources.size(); ++slot)
    {
        const FrameResources& frame = m_FrameResources[slot];
        const VkDescriptorSet set = frame.ssrSet;
        descMgr->WriteImageDescriptor(
            set, WATER_SSR_BINDING_GBUF_NORMAL,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { rp->GetWaterGBufNormal().GetSampler(), rp->GetWaterGBufNormal().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            set, WATER_SSR_BINDING_GBUF_DEPTH,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { rp->GetWaterGBufLinearDepth().GetSampler(), rp->GetWaterGBufLinearDepth().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            set, WATER_SSR_BINDING_SCENE_HZB,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { hzbImage->GetSampler(), hzbImage->GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
        descMgr->WriteImageDescriptor(
            set, WATER_SSR_BINDING_SCENE_GBUF2,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { rp->GetGbuffer2(frame.boundGBufferTargetSlot).GetSampler(),
                rp->GetGbuffer2(frame.boundGBufferTargetSlot).GetImageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteImageDescriptor(
            set, WATER_SSR_BINDING_SCENE_COLOR,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            { { rp->GetWaterBackgroundPyramid().GetSampler(), rp->GetWaterBackgroundPyramid().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } });
        descMgr->WriteBufferDescriptor(
            set, WATER_SSR_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            { { GetNativeBuffer(frame.ssrParamsBuffer, frame.ssrParamsCreated), 0, sizeof(WaterSSRParamsGPU) } });
        descMgr->WriteImageDescriptor(
            set, WATER_SSR_BINDING_REFLECTION_OUT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            { { m_WaterReflectionImage.GetSampler(), m_WaterReflectionImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL } });
    }

    descMgr->CommitDescriptorUpdates();
    VANS_LOG("[VansWaterSystem] SSR descriptor sets created with HZB for " << m_FrameResources.size() << " frame slots.");
}

void VansWaterSystem::DispatchRefractionCS(VansVKCommandBuffer& cmd)
{
    if (!m_Initialized || !m_DescriptorsReady)
        return;
    const FrameResources& frame = m_FrameResources[m_Device->GetFrameResourceSlot()];

    // Inspector optimization: Refraction enable guard
    if (m_WaterMaterial && !m_WaterMaterial->m_Config.m_Refraction.m_Enabled)
        return;

    if (m_WaterRefractionShader == nullptr || frame.refractionSet == VK_NULL_HANDLE)
        return;

    {
        VkImageMemoryBarrier barrier = {};
        barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask       = m_RefractionOutputReady ? VK_ACCESS_SHADER_READ_BIT : 0;
        barrier.dstAccessMask       = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.oldLayout           = m_RefractionOutputReady ? VK_IMAGE_LAYOUT_GENERAL : m_WaterRefractionImage.GetImageLayout();
        barrier.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image               = m_WaterRefractionImage.GetImage();
        barrier.subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        m_WaterRefractionImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
        cmd.PipelineBarrier(
            m_RefractionOutputReady
                ? (VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT)
                : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            {}, {}, { barrier });
    }

    cmd.EnsureComputeShader(*m_WaterRefractionShader, { m_RefractionLayout });
    cmd.DispatchCompute(*m_WaterRefractionShader,
        (m_RenderWidth + 7u) / 8u,
        (m_RenderHeight + 7u) / 8u,
        1,
        { frame.refractionSet });

    {
        VkImageMemoryBarrier barrier = {};
        barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask       = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask       = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout           = VK_IMAGE_LAYOUT_GENERAL;
        barrier.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image               = m_WaterRefractionImage.GetImage();
        barrier.subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        cmd.PipelineBarrier(
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            {}, {}, { barrier });
    }
    m_RefractionOutputReady = true;
}

// ============================================================
// ============================================================
void VansWaterSystem::DispatchWaterThicknessCS(VansVKCommandBuffer& cmd)
{
    if (!m_Initialized || !m_DescriptorsReady)
        return;
    const FrameResources& frame = m_FrameResources[m_Device->GetFrameResourceSlot()];

    if (m_WaterThicknessShader == nullptr || frame.thicknessSet == VK_NULL_HANDLE)
        return;

    {
        VkImageMemoryBarrier barrier = {};
        barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask       = m_ThicknessOutputReady ? VK_ACCESS_SHADER_READ_BIT : 0;
        barrier.dstAccessMask       = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.oldLayout           = m_ThicknessOutputReady ? VK_IMAGE_LAYOUT_GENERAL : m_WaterThicknessImage.GetImageLayout();
        barrier.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image               = m_WaterThicknessImage.GetImage();
        barrier.subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        m_WaterThicknessImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
        cmd.PipelineBarrier(
            m_ThicknessOutputReady
                ? (VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT)
                : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            {}, {}, { barrier });
    }

    cmd.EnsureComputeShader(*m_WaterThicknessShader, { m_ThicknessLayout });
    cmd.DispatchCompute(*m_WaterThicknessShader,
        (m_RenderWidth  + 7u) / 8u,
        (m_RenderHeight + 7u) / 8u,
        1, { frame.thicknessSet });

    {
        VkImageMemoryBarrier barrier = {};
        barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask       = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask       = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout           = VK_IMAGE_LAYOUT_GENERAL;
        barrier.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image               = m_WaterThicknessImage.GetImage();
        barrier.subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        cmd.PipelineBarrier(
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            {}, {}, { barrier });
    }
    m_ThicknessOutputReady = true;
}

// ============================================================
// DispatchWaterVolumeCS / DispatchWaterVolumeFilterCS
// ============================================================
void VansWaterSystem::DispatchWaterVolumeCS(VansVKCommandBuffer& cmd)
{
    if (!m_Initialized || !m_DescriptorsReady)
        return;
    const FrameResources& frame = m_FrameResources[m_Device->GetFrameResourceSlot()];
    if (m_WaterVolumeShader == nullptr || frame.volumeSet == VK_NULL_HANDLE ||
        m_GlobalLayout == VK_NULL_HANDLE || m_GlobalSet == VK_NULL_HANDLE)
        return;

    std::vector<VkImageMemoryBarrier> before;
    auto addBefore = [&](VansVKImage& image)
    {
        VkImageMemoryBarrier barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = m_VolumeOutputReady ? VK_ACCESS_SHADER_READ_BIT : 0;
        barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.oldLayout = m_VolumeOutputReady ? VK_IMAGE_LAYOUT_GENERAL : image.GetImageLayout();
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.GetImage();
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
        before.push_back(barrier);
    };
    addBefore(m_WaterVolumeRawColorImage);
    addBefore(m_WaterVolumeRawTransmittanceImage);
    addBefore(m_WaterVolumeRawDepthImage);
    cmd.PipelineBarrier(
        m_VolumeOutputReady ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        {}, {}, before);

    cmd.EnsureComputeShader(*m_WaterVolumeShader, { m_GlobalLayout, m_VolumeLayout });
    cmd.DispatchCompute(*m_WaterVolumeShader,
        (m_VolumeWidth + 7u) / 8u,
        (m_VolumeHeight + 7u) / 8u,
        1, { m_GlobalSet, frame.volumeSet });

    std::vector<VkImageMemoryBarrier> after;
    auto addAfter = [&](VansVKImage& image)
    {
        VkImageMemoryBarrier barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.GetImage();
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        after.push_back(barrier);
    };
    addAfter(m_WaterVolumeRawColorImage);
    addAfter(m_WaterVolumeRawTransmittanceImage);
    addAfter(m_WaterVolumeRawDepthImage);
    cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        {}, {}, after);
    m_VolumeOutputReady = true;
}



void VansWaterSystem::DispatchWaterVolumeFilterCS(VansVKCommandBuffer& cmd)
{
    if (!m_Initialized || !m_DescriptorsReady)
        return;
    const FrameResources& frame = m_FrameResources[m_Device->GetFrameResourceSlot()];
    if (m_WaterVolumeFilterShader == nullptr || frame.volumeFilterSet == VK_NULL_HANDLE)
        return;

    std::vector<VkImageMemoryBarrier> before;
    auto addBefore = [&](VansVKImage& image)
    {
        VkImageMemoryBarrier barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = m_VolumeFilterOutputReady ? VK_ACCESS_SHADER_READ_BIT : 0;
        barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.oldLayout = m_VolumeFilterOutputReady ? VK_IMAGE_LAYOUT_GENERAL : image.GetImageLayout();
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.GetImage();
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
        before.push_back(barrier);
    };
    addBefore(m_WaterVolumeColorImage);
    addBefore(m_WaterVolumeTransmittanceImage);
    addBefore(m_WaterVolumeDepthImage);
    cmd.PipelineBarrier(
        m_VolumeFilterOutputReady ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        {}, {}, before);

    cmd.EnsureComputeShader(*m_WaterVolumeFilterShader, { m_VolumeFilterLayout });
    cmd.DispatchCompute(*m_WaterVolumeFilterShader,
        (m_VolumeWidth + 7u) / 8u,
        (m_VolumeHeight + 7u) / 8u,
        1, { frame.volumeFilterSet });

    std::vector<VkImageMemoryBarrier> after;
    auto addAfter = [&](VansVKImage& image)
    {
        VkImageMemoryBarrier barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.GetImage();
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        after.push_back(barrier);
    };
    addAfter(m_WaterVolumeColorImage);
    addAfter(m_WaterVolumeTransmittanceImage);
    addAfter(m_WaterVolumeDepthImage);
    cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        {}, {}, after);
    m_VolumeFilterOutputReady = true;
}
// ============================================================
// ============================================================
bool VansWaterSystem::DispatchSkyReflection(VansVKCommandBuffer& cmd,
    VansVolumetricCloudSystem& clouds, const glm::vec3& cameraPosition)
{
    if (!m_Initialized || !m_DescriptorsReady) return false;
    return m_SkyReflection.Record(cmd, m_GlobalLayout, m_GlobalSet, clouds,
        glm::vec3(0.0f, m_WaterLevel - cameraPosition.y, 0.0f));
}

void VansWaterSystem::RenderWaterComposite(VansVKCommandBuffer& cmd, GlobalStateData& globalState)
{
    if (!m_Initialized || !m_DescriptorsReady)
        return;
    const FrameResources& frame = m_FrameResources[m_Device->GetFrameResourceSlot()];
    if (m_WaterCompositeShader == nullptr)
        return;

    globalState.vertexInputBindingDescriptions   = nullptr;
    globalState.vertexInputAttributeDescriptions = nullptr;

    std::vector<VkDescriptorSetLayout> layouts = { m_GlobalLayout, m_CompPassLayout };
    std::vector<VkDescriptorSet>       sets    = { m_GlobalSet,    frame.compPassSet    };

    cmd.EnsureGraphicsShader(*m_WaterCompositeShader, globalState, layouts);
    cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,
        *m_WaterCompositeShader, 0, sets, {});
    cmd.BindGraphicsPipeline(*m_WaterCompositeShader->GetGraphicsPipeline());

    cmd.Draw(3, 1, 0, 0);
}

} // namespace VansGraphics
