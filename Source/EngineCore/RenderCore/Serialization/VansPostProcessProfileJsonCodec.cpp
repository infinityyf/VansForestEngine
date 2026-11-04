#include "VansPostProcessProfileJsonCodec.h"

#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"

#include <nlohmann/json.hpp>

#include <exception>
#include <utility>

namespace VansGraphics
{
namespace
{
using PostProcessProfileJson = nlohmann::ordered_json;

using Vans::VansSerializedValue;

VansSerializedValue EncodeExposure(const VansPostProcessProfile& profile)
{
	return VansSerializedValue::Object({
		{ "enableAutoExposure", VansSerializedValue::Bool(profile.m_EnableAutoExposure) },
		{ "exposureCompensation", VansSerializedValue::Float(profile.m_ExposureCompensation) },
		{ "minEV100", VansSerializedValue::Float(profile.m_MinEV100) },
		{ "maxEV100", VansSerializedValue::Float(profile.m_MaxEV100) },
		{ "adaptationSpeedUp", VansSerializedValue::Float(profile.m_AdaptationSpeedUp) },
		{ "adaptationSpeedDown", VansSerializedValue::Float(profile.m_AdaptationSpeedDown) }
	});
}

VansSerializedValue EncodeBloom(const VansPostProcessProfile& profile)
{
	return VansSerializedValue::Object({
		{ "enable", VansSerializedValue::Bool(profile.m_EnableBloom) },
		{ "threshold", VansSerializedValue::Float(profile.m_BloomThreshold) },
		{ "knee", VansSerializedValue::Float(profile.m_BloomKnee) },
		{ "intensity", VansSerializedValue::Float(profile.m_BloomIntensity) },
		{ "scatter", VansSerializedValue::Float(profile.m_BloomScatter) },
		{ "clamp", VansSerializedValue::Float(profile.m_BloomClamp) },
		{ "tintR", VansSerializedValue::Float(profile.m_BloomTintR) },
		{ "tintG", VansSerializedValue::Float(profile.m_BloomTintG) },
		{ "tintB", VansSerializedValue::Float(profile.m_BloomTintB) },
		{ "shapeMode", VansSerializedValue::Int(profile.m_BloomShapeMode) },
		{ "shapeIntensity", VansSerializedValue::Float(profile.m_BloomShapeIntensity) },
		{ "shapeBlend", VansSerializedValue::Float(profile.m_BloomShapeBlend) },
		{ "shapeAngleDeg", VansSerializedValue::Float(profile.m_BloomShapeAngleDeg) },
		{ "anamorphicStretch", VansSerializedValue::Float(profile.m_BloomAnamorphicStretch) },
		{ "streakCount", VansSerializedValue::Int(profile.m_BloomStreakCount) },
		{ "streakLength", VansSerializedValue::Float(profile.m_BloomStreakLength) },
		{ "streakAttenuation", VansSerializedValue::Float(profile.m_BloomStreakAttenuation) }
	});
}

VansSerializedValue EncodeDepthOfField(const VansPostProcessProfile& profile)
{
	return VansSerializedValue::Object({
		{ "enable", VansSerializedValue::Bool(profile.m_EnableDOF) },
		{ "focusDistance", VansSerializedValue::Float(profile.m_FocusDistance) },
		{ "focalLengthMm", VansSerializedValue::Float(profile.m_FocalLengthMm) },
		{ "fStop", VansSerializedValue::Float(profile.m_FStop) },
		{ "sensorHeightMm", VansSerializedValue::Float(profile.m_SensorHeightMm) },
		{ "maxCoC", VansSerializedValue::Float(profile.m_MaxCoC) },
		{ "blurTransmissionBackground", VansSerializedValue::Bool(profile.m_DOFBlurTransmissionBackground) }
	});
}

VansSerializedValue EncodeToneMapping(const VansPostProcessProfile& profile)
{
	return VansSerializedValue::Object({
		{ "type", VansSerializedValue::Int(profile.m_ToneMapperType) },
		{ "whitePoint", VansSerializedValue::Float(profile.m_WhitePoint) }
	});
}

VansSerializedValue EncodeColorGrading(const VansPostProcessProfile& profile)
{
	return VansSerializedValue::Object({
		{ "enable", VansSerializedValue::Bool(profile.m_EnableColorGrading) },
		{ "contrast", VansSerializedValue::Float(profile.m_Contrast) },
		{ "saturation", VansSerializedValue::Float(profile.m_Saturation) },
		{ "hueShift", VansSerializedValue::Float(profile.m_HueShift) },
		{ "temperature", VansSerializedValue::Float(profile.m_Temperature) },
		{ "tint", VansSerializedValue::Float(profile.m_Tint) }
	});
}

const PostProcessProfileJson& SectionOrEmpty(const PostProcessProfileJson& root, const char* key)
{
	static const PostProcessProfileJson empty = PostProcessProfileJson::object();
	const auto it = root.find(key);
	return it != root.end() && it->is_object() ? *it : empty;
}
}

Vans::VansSerializedValue VansPostProcessProfileJsonCodec::Encode(
	const VansPostProcessProfile& profile)
{
	return VansSerializedValue::Object({
		{ "general", VansSerializedValue::Object({
			{ "enablePostProcess", VansSerializedValue::Bool(profile.m_EnablePostProcess) },
			{ "enableHDR", VansSerializedValue::Bool(profile.m_EnableHDR) }
		}) },
		{ "exposure", EncodeExposure(profile) },
		{ "bloom", EncodeBloom(profile) },
		{ "toneMapping", EncodeToneMapping(profile) },
		{ "colorGrading", EncodeColorGrading(profile) },
		{ "dof", EncodeDepthOfField(profile) },
		{ "motionBlur", VansSerializedValue::Object({
			{ "enable", VansSerializedValue::Bool(profile.m_EnableMotionBlur) },
			{ "shutter", VansSerializedValue::Float(profile.m_ShutterScale) },
			{ "samples", VansSerializedValue::Int(profile.m_MotionBlurSamples) }
		}) },
		{ "chromaticAberration", VansSerializedValue::Object({
			{ "enable", VansSerializedValue::Bool(profile.m_EnableChromaticAberration) },
			{ "intensity", VansSerializedValue::Float(profile.m_ChromaticAberrationIntensity) }
		}) },
		{ "aa", VansSerializedValue::Object({
			{ "enableSharpen", VansSerializedValue::Bool(profile.m_EnableSharpen) },
			{ "sharpenIntensity", VansSerializedValue::Float(profile.m_SharpenIntensity) }
		}) }
	});
}

Vans::VansSerializedValue VansPostProcessProfileJsonCodec::EncodeSceneSettings(
	const VansPostProcessProfile& profile)
{
	return VansSerializedValue::Object({
		{ "exposure", EncodeExposure(profile) },
		{ "bloom", EncodeBloom(profile) },
		{ "dof", EncodeDepthOfField(profile) },
		{ "toneMapping", EncodeToneMapping(profile) },
		{ "colorGrading", EncodeColorGrading(profile) }
	});
}

bool VansPostProcessProfileJsonCodec::Decode(
	const Vans::VansSerializedValue& serializedRoot,
	const std::filesystem::path& filePath,
	VansPostProcessProfile& profile,
	std::string& error)
{
	try
	{
		const PostProcessProfileJson root =
			Vans::EncodeSerializedValueJson<PostProcessProfileJson>(serializedRoot);
		VansPostProcessProfile decoded;
		const PostProcessProfileJson& general = SectionOrEmpty(root, "general");
		const PostProcessProfileJson& exposure = SectionOrEmpty(root, "exposure");
		const PostProcessProfileJson& bloom = SectionOrEmpty(root, "bloom");
		const PostProcessProfileJson& toneMapping = SectionOrEmpty(root, "toneMapping");
		const PostProcessProfileJson& colorGrading = SectionOrEmpty(root, "colorGrading");
		const PostProcessProfileJson& dof = SectionOrEmpty(root, "dof");
		const PostProcessProfileJson& motionBlur = SectionOrEmpty(root, "motionBlur");
		const PostProcessProfileJson& chromaticAberration =
			SectionOrEmpty(root, "chromaticAberration");
		const PostProcessProfileJson& aa = SectionOrEmpty(root, "aa");

		decoded.m_EnablePostProcess = general.value("enablePostProcess", true);
		decoded.m_EnableHDR = general.value("enableHDR", true);

		decoded.m_EnableAutoExposure = exposure.value("enableAutoExposure", false);
		decoded.m_ExposureCompensation = exposure.value("exposureCompensation", 0.0f);
		decoded.m_MinEV100 = exposure.value("minEV100", -6.0f);
		decoded.m_MaxEV100 = exposure.value("maxEV100", 16.0f);
		decoded.m_AdaptationSpeedUp = exposure.value("adaptationSpeedUp", 3.0f);
		decoded.m_AdaptationSpeedDown = exposure.value("adaptationSpeedDown", 1.0f);

		decoded.m_EnableBloom = bloom.value("enable", true);
		decoded.m_BloomThreshold = bloom.value("threshold", 1.0f);
		decoded.m_BloomKnee = bloom.value("knee", 0.5f);
		decoded.m_BloomIntensity = bloom.value("intensity", 0.12f);
		decoded.m_BloomScatter = bloom.value("scatter", 0.7f);
		decoded.m_BloomClamp = bloom.value("clamp", 64.0f);
		decoded.m_BloomTintR = bloom.value("tintR", 1.0f);
		decoded.m_BloomTintG = bloom.value("tintG", 1.0f);
		decoded.m_BloomTintB = bloom.value("tintB", 1.0f);
		decoded.m_BloomShapeMode = bloom.value("shapeMode", 0);
		decoded.m_BloomShapeIntensity = bloom.value("shapeIntensity", 0.35f);
		decoded.m_BloomShapeBlend = bloom.value("shapeBlend", 1.0f);
		decoded.m_BloomShapeAngleDeg = bloom.value("shapeAngleDeg", 0.0f);
		decoded.m_BloomAnamorphicStretch = bloom.value("anamorphicStretch", 4.0f);
		decoded.m_BloomStreakCount = bloom.value("streakCount", 4);
		decoded.m_BloomStreakLength = bloom.value("streakLength", 24.0f);
		decoded.m_BloomStreakAttenuation = bloom.value("streakAttenuation", 0.72f);

		decoded.m_ToneMapperType = toneMapping.value("type", 1);
		decoded.m_WhitePoint = toneMapping.value("whitePoint", 11.2f);

		decoded.m_EnableColorGrading = colorGrading.value("enable", true);
		decoded.m_Contrast = colorGrading.value("contrast", 1.0f);
		decoded.m_Saturation = colorGrading.value("saturation", 1.0f);
		decoded.m_HueShift = colorGrading.value("hueShift", 0.0f);
		decoded.m_Temperature = colorGrading.value("temperature", 0.0f);
		decoded.m_Tint = colorGrading.value("tint", 0.0f);

		decoded.m_EnableDOF = dof.value("enable", false);
		decoded.m_FocusDistance = dof.value("focusDistance", 5.0f);
		decoded.m_FocalLengthMm = dof.value("focalLengthMm", 50.0f);
		decoded.m_FStop = dof.value("fStop", dof.value("aperture", 2.8f));
		decoded.m_SensorHeightMm = dof.value("sensorHeightMm", 24.0f);
		decoded.m_MaxCoC = dof.value("maxCoC", 16.0f);
		decoded.m_DOFBlurTransmissionBackground = dof.value("blurTransmissionBackground", true);

		decoded.m_EnableMotionBlur = motionBlur.value("enable", false);
		decoded.m_ShutterScale = motionBlur.value("shutter", 0.5f);
		decoded.m_MotionBlurSamples = motionBlur.value("samples", 12);

		decoded.m_EnableChromaticAberration = chromaticAberration.value("enable", false);
		decoded.m_ChromaticAberrationIntensity =
			chromaticAberration.value("intensity", 0.02f);

		decoded.m_EnableSharpen = aa.value("enableSharpen", true);
		decoded.m_SharpenIntensity = aa.value("sharpenIntensity", 0.15f);
		decoded.m_IsDirty = true;

		profile = std::move(decoded);
		return true;
	}
	catch (const std::exception& exception)
	{
		error = "Invalid post-process profile JSON " + filePath.string() + ": " + exception.what();
		return false;
	}
}
}
