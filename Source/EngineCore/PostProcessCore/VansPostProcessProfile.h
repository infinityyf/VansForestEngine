#pragma once

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace VansGraphics
{
	enum class VansBloomShapeMode : int32_t
	{
		Standard = 0,
		Anamorphic = 1,
		Star = 2,
		Convolution = 3,
	};

	struct alignas(16) VansPostProcessParamsGPU
	{
		float   m_ExposureCompensation = 0.0f;
		int32_t m_EnablePostProcess = 1;
		float   m_RefractionTime = 0.0f;
		float   m_RefractionFocalScale = 0.0f;

		float   m_BloomIntensity = 0.12f;
		float   m_BloomScatter = 0.7f;
		float   m_RefractionLeft = 0.0f;
		float   m_RefractionTop = 0.0f;

		int32_t m_ToneMapperType = 1;
		float   m_WhitePoint = 11.2f;
		float   m_RefractionRight = 0.0f;
		float   m_RefractionBottom = 0.0f;

		int32_t m_EnableColorGrading = 1;
		float   m_Contrast = 1.0f;
		float   m_Saturation = 1.0f;
		float   m_HueShift = 0.0f;

		float   _padTemperature = 0.0f;
		float   _padTint = 0.0f;
		float   _pad7 = 0.0f;
		float   m_DebugPassthrough = 0.0f;

		float   m_TimelineFadeColorR = 0.0f;
		float   m_TimelineFadeColorG = 0.0f;
		float   m_TimelineFadeColorB = 0.0f;
		float   m_TimelineFadeOpacity = 0.0f;

		int32_t m_EnableDOF = 0;
		int32_t m_EnableAutoExposure = 0;
		float   _pad9 = 0.0f;
		float   _pad10 = 0.0f;
        float m_WhiteBalanceR[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        float m_WhiteBalanceG[4] = {0.0f, 1.0f, 0.0f, 0.0f};
        float m_WhiteBalanceB[4] = {0.0f, 0.0f, 1.0f, 0.0f};
        float m_ColorGainR = 1.0f, m_ColorGainG = 1.0f, m_ColorGainB = 1.0f, _padGain = 0.0f;
        int32_t m_EnableMotionBlur = 0;
        float m_ShutterFraction = 0.5f;
        int32_t m_MotionBlurSamples = 12;
        float m_MotionBlurMaxRadius = 24.0f;
        int32_t m_EnableChromaticAberration = 0;
        float m_ChromaticAberrationPixels = 0.5f;
        int32_t m_EnableVignette = 0;
        float m_VignetteIntensity = 0.15f;
        float m_VignetteSmoothness = 0.5f;
        int32_t m_EnableFilmGrain = 0;
        float m_FilmGrainIntensity = 0.004f;
        float m_FilmGrainSeed = 0.0f;
        float m_DepthUnproject[4] = {0.0f,0.0f,0.0f,1.0f};
        float m_GradingSettings[4] = {0.0f, 0.25f, 0.75f, 0.0f};
        float m_GlobalGamma[4] = {1.0f,1.0f,1.0f,0.0f};
        float m_GlobalOffset[4] = {};
        float m_TonalGrading[3][5][4] = {};
        float m_FilmCurve[8] = {0.88f,0.55f,0.26f,0.0f,0.04f,0.0f,0.0f,0.0f};
        float m_LocalExposure[8] = {};
        float m_LensFlare[8] = {};
	};
	static_assert(sizeof(VansPostProcessParamsGPU) == 624,
		"Post-process CPU UBO layout must match PostProcess.frag");

	struct alignas(16) VansExposureAdaptParamsGPU
	{
		float   m_MinExposureStops = -6.0f;
		float   m_MaxExposureStops = 16.0f;
		float   m_AdaptationSpeedUp = 3.0f;
		float   m_AdaptationSpeedDown = 1.0f;

		float   m_DeltaTime = 0.016f;
		float   m_ExposureCompensation = 0.0f;
		int32_t m_EnableAutoExposure = 0;
		int32_t m_EnableLocalExposure = 0;
        float m_LowPercentile = 0.02f;
        float m_HighPercentile = 0.98f;
        int32_t m_ResetHistory = 0;
        float _padHistogram = 0.0f;
	};
	static_assert(sizeof(VansExposureAdaptParamsGPU) == 48,
		"Exposure adaptation CPU UBO layout must match ExposureAdapt.comp");

	struct alignas(16) VansBloomParamsGPU
	{
		float   m_Threshold = 1.0f;
		float   m_Knee = 0.5f;
		float   m_Scatter = 0.7f;
		float   _pad0 = 0.0f;

		float   m_Clamp = 64.0f;
		float   m_TintR = 1.0f;
		float   m_TintG = 1.0f;
		float   m_TintB = 1.0f;
	};
	static_assert(sizeof(VansBloomParamsGPU) == 32,
		"Bloom CPU UBO layout must match BloomPrefilter.comp and BloomUpsample.comp");

	struct alignas(16) VansBloomShapeParamsGPU
	{
		int32_t m_Mode = static_cast<int32_t>(VansBloomShapeMode::Standard);
		float   m_ShapeIntensity = 0.35f;
		float   m_ShapeBlend = 1.0f;
		float   m_ShapeAngleRadians = 0.0f;

		float   m_AnamorphicStretch = 4.0f;
		float   m_StreakLength = 24.0f;
		float   m_StreakAttenuation = 0.72f;
		int32_t m_StreakCount = 4;
        float m_PSFRadius = 32.0f;
        float m_PSFAnamorphism = 1.0f;
        float m_PSFDiffraction = 0.25f;
        int32_t m_PSFBlades = 6;
        int32_t m_PSFSamples = 32;
        float _psfPadding[3] = {};
	};
	static_assert(sizeof(VansBloomShapeParamsGPU) == 64,
		"Bloom shape CPU UBO layout must match BloomShape.comp");

	struct alignas(16) VansDepthOfFieldParamsGPU
	{
		int32_t m_EnableDOF = 0;
		float   m_FocusDistance = 5.0f;
		float   m_FocalLengthMm = 50.0f;
		float   m_FStop = 2.8f;

		float   m_SensorHeightMm = 24.0f;
		float   m_MaxCoC = 16.0f;
		float   m_InvRenderWidth = 0.0f;
		float   m_InvRenderHeight = 0.0f;
        int32_t m_Samples = 32;
        int32_t m_ApertureBlades = 6;
        float m_ApertureRoundness = 1.0f;
        float m_Anamorphism = 1.0f;
	};
	static_assert(sizeof(VansDepthOfFieldParamsGPU) == 48,
		"Depth-of-field CPU UBO layout must match DepthOfField.comp");

	class VansPostProcessProfile
	{
	public:
#define VANS_PP_FIELD(type, member, section, key, label, initial, minimum, maximum, step, gate, choices) type m_##member = initial;
#include "VansPostProcessFields.inl"
#undef VANS_PP_FIELD
        // Timeline 的临时叠加不持久化到作者 Profile。
        float m_TimelineFadeColorR = 0.0f;
        float m_TimelineFadeColorG = 0.0f;
        float m_TimelineFadeColorB = 0.0f;
        float m_TimelineFadeOpacity = 0.0f;
        VansPostProcessParamsGPU ToGPUParams() const;
        VansExposureAdaptParamsGPU ToExposureAdaptParams(float deltaTime) const;
        VansBloomParamsGPU ToBloomParams() const;
        VansBloomShapeParamsGPU ToBloomShapeParams() const;
        VansDepthOfFieldParamsGPU ToDepthOfFieldParams(uint32_t width, uint32_t height) const;
        void ResetToDefaults();
    };
    using VansPostProcessValue = std::variant<bool, float, int32_t>;
    struct VansPostProcessField
    {
        const char* section;
        const char* key;
        const char* label;
        float minimum, maximum, step;
        const char* enableField;
        const char* choices;
        std::variant<bool VansPostProcessProfile::*, float VansPostProcessProfile::*, int32_t VansPostProcessProfile::*> member;
        VansPostProcessValue Read(const VansPostProcessProfile& profile) const;
        bool Write(VansPostProcessProfile& profile, const VansPostProcessValue& value) const;
    };
    const std::vector<VansPostProcessField>& VansPostProcessFields();
    bool VansValidatePostProcessProfile(const VansPostProcessProfile& profile, std::string& error);
}
