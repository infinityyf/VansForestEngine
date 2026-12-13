#include "VansPostProcessProfile.h"
#include <cmath>
#include <array>
#include <type_traits>
#include <algorithm>

namespace VansGraphics
{
namespace
{
    using Matrix = std::array<std::array<float, 3>, 3>;
    Matrix Multiply(const Matrix& a, const Matrix& b)
    {
        Matrix result{};
        for (int row=0; row<3; ++row) for (int col=0; col<3; ++col)
            for (int k=0; k<3; ++k) result[row][col] += a[row][k]*b[k][col];
        return result;
    }
    std::array<float, 2> IlluminantChromaticity(float kelvin)
    {
        const float inverse=1.0f/kelvin;
        const float x=kelvin<=4000.0f
            ? -0.2661239e9f*inverse*inverse*inverse-0.2343580e6f*inverse*inverse+0.8776956e3f*inverse+0.179910f
            : -3.0258469e9f*inverse*inverse*inverse+2.1070379e6f*inverse*inverse+0.2226347e3f*inverse+0.240390f;
        const float y=kelvin<=2222.0f ? -1.1063814f*x*x*x-1.34811020f*x*x+2.18555832f*x-0.20219683f
            : kelvin<=4000.0f ? -0.9549476f*x*x*x-1.37418593f*x*x+2.09137015f*x-0.16748867f
            : 3.0817580f*x*x*x-5.87338670f*x*x+3.75112997f*x-0.37001483f;
        return {x,y};
    }
    void PrepareWhiteBalance(float kelvin, float tint, VansPostProcessParamsGPU& output)
    {
        if(kelvin==6500.0f && tint==0.0f) return;
        const auto neutral=IlluminantChromaticity(6500.0f), source=IlluminantChromaticity(kelvin);
        const float x=source[0]-neutral[0]+0.3127f, y=source[1]-neutral[1]+0.3290f+tint*0.01f;
        const std::array<float,3> from{x/y,1.0f,(1.0f-x-y)/y}, to{0.3127f/0.3290f,1.0f,(1.0f-0.3127f-0.3290f)/0.3290f};
        const Matrix bradford{{{0.8951f,0.2664f,-0.1614f},{-0.7502f,1.7135f,0.0367f},{0.0389f,-0.0685f,1.0296f}}};
        const Matrix inverse{{{0.9869929f,-0.1470543f,0.1599627f},{0.4323053f,0.5183603f,0.0492912f},{-0.0085287f,0.0400428f,0.9684867f}}};
        const Matrix rgbToXYZ{{{0.4124564f,0.3575761f,0.1804375f},{0.2126729f,0.7151522f,0.0721750f},{0.0193339f,0.1191920f,0.9503041f}}};
        const Matrix xyzToRGB{{{3.2404542f,-1.5371385f,-0.4985314f},{-0.9692660f,1.8760108f,0.0415560f},{0.0556434f,-0.2040259f,1.0572252f}}};
        Matrix scale{};
        for(int row=0;row<3;++row)
        {
            float a=0,b=0;
            for(int k=0;k<3;++k){a+=bradford[row][k]*from[k];b+=bradford[row][k]*to[k];}
            scale[row][row]=b/a;
        }
        const Matrix transform=Multiply(xyzToRGB,Multiply(inverse,Multiply(scale,Multiply(bradford,rgbToXYZ))));
        for(int col=0;col<3;++col)
        { output.m_WhiteBalanceR[col]=transform[0][col];output.m_WhiteBalanceG[col]=transform[1][col];output.m_WhiteBalanceB[col]=transform[2][col]; }
    }
}

	// ============================================================
	// GPU 参数打包
	// ============================================================

	VansPostProcessParamsGPU VansPostProcessProfile::ToGPUParams() const
	{
		VansPostProcessParamsGPU p;
		p.m_ExposureCompensation = m_EnablePostProcess ? m_ExposureCompensation : 0.0f;
		p.m_BloomIntensity       = m_EnablePostProcess && m_EnableBloom ? m_BloomIntensity : 0.0f;
		p.m_BloomScatter         = m_BloomScatter;
		p.m_ToneMapperType       = m_ToneMapperType;
		p.m_WhitePoint           = m_WhitePoint;
		p.m_EnableColorGrading   = m_EnablePostProcess && m_EnableColorGrading;
		p.m_Contrast             = m_Contrast;
		p.m_Saturation           = m_Saturation;
		p.m_HueShift             = m_HueShift;
		p.m_EnablePostProcess    = m_EnablePostProcess ? 1 : 0;
		p.m_ColorGainR = m_ColorGainR;
        p.m_ColorGainG = m_ColorGainG;
        p.m_ColorGainB = m_ColorGainB;
        p.m_EnableMotionBlur = m_EnablePostProcess && m_EnableMotionBlur;
        p.m_ShutterFraction = m_ShutterAngleDegrees / 360.0f;
        p.m_MotionBlurSamples = m_MotionBlurSamples;
        p.m_MotionBlurMaxRadius = m_MotionBlurMaxRadius;
        p.m_EnableChromaticAberration = m_EnablePostProcess && m_EnableChromaticAberration;
        p.m_ChromaticAberrationPixels = m_ChromaticAberrationPixels;
        p.m_EnableVignette = m_EnablePostProcess && m_EnableVignette;
        p.m_VignetteIntensity = m_VignetteIntensity;
        p.m_VignetteSmoothness = m_VignetteSmoothness;
        p.m_EnableFilmGrain = m_EnablePostProcess && m_EnableFilmGrain;
        p.m_FilmGrainIntensity = m_FilmGrainIntensity;
        PrepareWhiteBalance(m_TemperatureKelvin, m_Tint, p);
        p.m_GradingSettings[0]=static_cast<float>(m_ColorGradingDomain);
        p.m_GradingSettings[1]=m_ShadowsMax; p.m_GradingSettings[2]=m_HighlightsMin;
        p.m_GradingSettings[3]=m_EnablePostProcess && m_EnableColorGrading && m_EnableTonalGrading ? 1.0f : 0.0f;
        p.m_GlobalGamma[0]=m_ColorGammaR; p.m_GlobalOffset[0]=m_ColorOffsetR;
        p.m_GlobalGamma[1]=m_ColorGammaG; p.m_GlobalOffset[1]=m_ColorOffsetG;
        p.m_GlobalGamma[2]=m_ColorGammaB; p.m_GlobalOffset[2]=m_ColorOffsetB;
        p.m_TonalGrading[0][0][0]=m_ShadowsSaturation;
        p.m_TonalGrading[0][0][1]=m_ShadowsSaturation;
        p.m_TonalGrading[0][0][2]=m_ShadowsSaturation;
        p.m_TonalGrading[0][1][0]=m_ShadowsContrastR;
        p.m_TonalGrading[0][1][1]=m_ShadowsContrastG;
        p.m_TonalGrading[0][1][2]=m_ShadowsContrastB;
        p.m_TonalGrading[0][2][0]=m_ShadowsGammaR;
        p.m_TonalGrading[0][2][1]=m_ShadowsGammaG;
        p.m_TonalGrading[0][2][2]=m_ShadowsGammaB;
        p.m_TonalGrading[0][3][0]=m_ShadowsGainR;
        p.m_TonalGrading[0][3][1]=m_ShadowsGainG;
        p.m_TonalGrading[0][3][2]=m_ShadowsGainB;
        p.m_TonalGrading[0][4][0]=m_ShadowsOffsetR;
        p.m_TonalGrading[0][4][1]=m_ShadowsOffsetG;
        p.m_TonalGrading[0][4][2]=m_ShadowsOffsetB;
        p.m_TonalGrading[1][0][0]=m_MidtonesSaturation;
        p.m_TonalGrading[1][0][1]=m_MidtonesSaturation;
        p.m_TonalGrading[1][0][2]=m_MidtonesSaturation;
        p.m_TonalGrading[1][1][0]=m_MidtonesContrastR;
        p.m_TonalGrading[1][1][1]=m_MidtonesContrastG;
        p.m_TonalGrading[1][1][2]=m_MidtonesContrastB;
        p.m_TonalGrading[1][2][0]=m_MidtonesGammaR;
        p.m_TonalGrading[1][2][1]=m_MidtonesGammaG;
        p.m_TonalGrading[1][2][2]=m_MidtonesGammaB;
        p.m_TonalGrading[1][3][0]=m_MidtonesGainR;
        p.m_TonalGrading[1][3][1]=m_MidtonesGainG;
        p.m_TonalGrading[1][3][2]=m_MidtonesGainB;
        p.m_TonalGrading[1][4][0]=m_MidtonesOffsetR;
        p.m_TonalGrading[1][4][1]=m_MidtonesOffsetG;
        p.m_TonalGrading[1][4][2]=m_MidtonesOffsetB;
        p.m_TonalGrading[2][0][0]=m_HighlightsSaturation;
        p.m_TonalGrading[2][0][1]=m_HighlightsSaturation;
        p.m_TonalGrading[2][0][2]=m_HighlightsSaturation;
        p.m_TonalGrading[2][1][0]=m_HighlightsContrastR;
        p.m_TonalGrading[2][1][1]=m_HighlightsContrastG;
        p.m_TonalGrading[2][1][2]=m_HighlightsContrastB;
        p.m_TonalGrading[2][2][0]=m_HighlightsGammaR;
        p.m_TonalGrading[2][2][1]=m_HighlightsGammaG;
        p.m_TonalGrading[2][2][2]=m_HighlightsGammaB;
        p.m_TonalGrading[2][3][0]=m_HighlightsGainR;
        p.m_TonalGrading[2][3][1]=m_HighlightsGainG;
        p.m_TonalGrading[2][3][2]=m_HighlightsGainB;
        p.m_TonalGrading[2][4][0]=m_HighlightsOffsetR;
        p.m_TonalGrading[2][4][1]=m_HighlightsOffsetG;
        p.m_TonalGrading[2][4][2]=m_HighlightsOffsetB;
        p.m_FilmCurve[0]=m_FilmSlope; p.m_FilmCurve[1]=m_FilmToe; p.m_FilmCurve[2]=m_FilmShoulder;
        p.m_FilmCurve[3]=m_FilmBlackClip; p.m_FilmCurve[4]=m_FilmWhiteClip;
        p.m_LocalExposure[0]=m_EnablePostProcess && m_EnableLocalExposure ? 1.0f : 0.0f;
        p.m_LocalExposure[1]=m_LocalHighlightContrast; p.m_LocalExposure[2]=m_LocalShadowContrast;
        p.m_LocalExposure[3]=m_LocalDetailStrength; p.m_LocalExposure[4]=m_LocalExposureRadius;
        p.m_LocalExposure[5]=m_LocalExposureLimitStops; p.m_LocalExposure[6]=m_LocalExposureEdgeStopping;
        p.m_LensFlare[0]=m_EnablePostProcess && m_EnableLensFlare ? 1.0f : 0.0f;
        p.m_LensFlare[1]=m_LensFlareIntensity; p.m_LensFlare[2]=m_LensFlareThreshold;
        p.m_LensFlare[3]=static_cast<float>(m_LensFlareGhostCount); p.m_LensFlare[4]=m_LensFlareGhostSpacing;
        p.m_LensFlare[5]=m_LensFlareHaloRadius; p.m_LensFlare[6]=m_LensFlareHaloWidth; p.m_LensFlare[7]=m_LensFlareDispersion;
		p.m_TimelineFadeColorR   = m_TimelineFadeColorR;
		p.m_TimelineFadeColorG   = m_TimelineFadeColorG;
		p.m_TimelineFadeColorB   = m_TimelineFadeColorB;
		p.m_TimelineFadeOpacity  = m_TimelineFadeOpacity;
		p.m_EnableDOF            = m_EnableDOF ? 1 : 0;
		p.m_EnableAutoExposure   = m_EnablePostProcess && m_EnableAutoExposure;
		return p;
	}

	VansExposureAdaptParamsGPU VansPostProcessProfile::ToExposureAdaptParams(float deltaTime) const
	{
		VansExposureAdaptParamsGPU p;
		p.m_MinExposureStops = m_MinExposureStops;
		p.m_MaxExposureStops = m_MaxExposureStops;
		p.m_AdaptationSpeedUp = m_AdaptationSpeedUp;
		p.m_AdaptationSpeedDown = m_AdaptationSpeedDown;
		p.m_DeltaTime = std::clamp(deltaTime, 0.0f, 0.25f);
		p.m_ExposureCompensation = m_EnablePostProcess ? m_ExposureCompensation : 0.0f;
		p.m_EnableAutoExposure = m_EnablePostProcess && m_EnableAutoExposure;
        p.m_EnableLocalExposure = m_EnablePostProcess && m_EnableLocalExposure;
        p.m_LowPercentile = m_MeteringLowPercentile;
        p.m_HighPercentile = m_MeteringHighPercentile;
		return p;
	}

	VansBloomParamsGPU VansPostProcessProfile::ToBloomParams() const
	{
		VansBloomParamsGPU p;
		p.m_Threshold = m_BloomThreshold;
		p.m_Knee      = m_BloomKnee;
		p.m_Scatter   = m_BloomScatter;
		p.m_Clamp     = m_BloomClamp;
		p.m_TintR     = m_BloomTintR;
		p.m_TintG     = m_BloomTintG;
		p.m_TintB     = m_BloomTintB;
		return p;
	}

	VansBloomShapeParamsGPU VansPostProcessProfile::ToBloomShapeParams() const
	{
		constexpr float kPi = 3.14159265358979323846f;
		VansBloomShapeParamsGPU p;
		p.m_Mode = m_BloomShapeMode;
		p.m_ShapeIntensity = m_BloomShapeIntensity;
		p.m_ShapeBlend = m_BloomShapeBlend;
		p.m_ShapeAngleRadians = m_BloomShapeAngleDeg * (kPi / 180.0f);
		p.m_AnamorphicStretch = m_BloomAnamorphicStretch;
		p.m_StreakLength = m_BloomStreakLength;
		p.m_StreakAttenuation = m_BloomStreakAttenuation;
		p.m_StreakCount = m_BloomStreakCount;
        p.m_PSFRadius=m_BloomPSFRadius; p.m_PSFAnamorphism=m_BloomPSFAnamorphism;
        p.m_PSFDiffraction=m_BloomPSFDiffraction; p.m_PSFBlades=m_BloomPSFBlades;
        p.m_PSFSamples=m_BloomPSFSamples;
		return p;
	}

	VansDepthOfFieldParamsGPU VansPostProcessProfile::ToDepthOfFieldParams(uint32_t renderWidth, uint32_t renderHeight) const
	{
		VansDepthOfFieldParamsGPU p;
		p.m_EnableDOF = m_EnablePostProcess && m_EnableDOF;
		p.m_FocusDistance = m_FocusDistance;
		p.m_FocalLengthMm = m_FocalLengthMm;
		p.m_FStop = m_FStop;
		p.m_SensorHeightMm = m_SensorHeightMm;
		p.m_MaxCoC = m_MaxCoC*static_cast<float>(renderHeight)/1080.0f;
        p.m_Samples=m_DOFSamples;p.m_ApertureBlades=m_DOFApertureBlades;
        p.m_ApertureRoundness=m_DOFApertureRoundness;p.m_Anamorphism=m_DOFAnamorphism;
		p.m_InvRenderWidth = renderWidth > 0 ? 1.0f / static_cast<float>(renderWidth) : 0.0f;
		p.m_InvRenderHeight = renderHeight > 0 ? 1.0f / static_cast<float>(renderHeight) : 0.0f;
		return p;
	}

	void VansPostProcessProfile::ResetToDefaults()
	{
		*this = VansPostProcessProfile{};
	}
}

namespace VansGraphics
{
    const std::vector<VansPostProcessField>& VansPostProcessFields()
    {
        static const std::vector<VansPostProcessField> fields{
#define VANS_PP_FIELD(type, member, section, key, label, initial, minimum, maximum, step, gate, choices) \
            {section, key, label, minimum, maximum, step, gate, choices, &VansPostProcessProfile::m_##member},
#include "VansPostProcessFields.inl"
#undef VANS_PP_FIELD
        };
        return fields;
    }
    VansPostProcessValue VansPostProcessField::Read(const VansPostProcessProfile& profile) const
    { return std::visit([&](auto pointer)->VansPostProcessValue{return profile.*pointer;},member); }
    bool VansPostProcessField::Write(VansPostProcessProfile& profile, const VansPostProcessValue& value) const
    {
        return std::visit([&](auto pointer)
        {
            using Type=std::decay_t<decltype(profile.*pointer)>;
            if(const auto* typed=std::get_if<Type>(&value)){profile.*pointer=*typed;return true;}
            return false;
        },member);
    }
    bool VansValidatePostProcessProfile(const VansPostProcessProfile& profile, std::string& error)
    {
        error.clear();
        for(const auto& field:VansPostProcessFields())
        {
            const auto value=field.Read(profile);
            const double scalar=std::visit([](auto number){return static_cast<double>(number);},value);
            if(!std::isfinite(scalar) || scalar<field.minimum || scalar>field.maximum)
            {error=std::string(field.section)+"/"+field.key+" is outside its finite authoring range";return false;}
        }
        if(profile.m_MinExposureStops>profile.m_MaxExposureStops)
        {error="exposure/minOffsetStops must not exceed maxOffsetStops";return false;}
        if(profile.m_MeteringLowPercentile>=profile.m_MeteringHighPercentile)
        {error="exposure/lowPercentile must be below highPercentile";return false;}
        if(profile.m_ShadowsMax>=profile.m_HighlightsMin)
        {error="tonalGrading/shadowsMax must be below highlightsMin";return false;}
        return true;
    }
}
