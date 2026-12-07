#pragma once

#include "EngineDTOs.h"
#include "../../SceneCore/VansSceneRenderSettingsConfig.h"

namespace Vans::EditorAPI
{
	class ISceneSettingsEditorAPI
	{
	public:
		virtual ~ISceneSettingsEditorAPI() = default;
		virtual LightingSettingsSnapshot GetLightingSettings() const = 0;
		virtual void ApplyLightingSettings(const LightingSettingsSnapshot& settings) = 0;
        virtual WindWeatherSettingsSnapshot GetWindWeatherSettings() const = 0;
        virtual WindWeatherApplyResult ApplyWindWeatherSettings(const WindWeatherSettingsSnapshot& settings) = 0;
        virtual bool CommitWindWeatherSettings() = 0;
		virtual RainWeatherSettingsSnapshot GetRainWeatherSettings() const = 0;
		virtual RainWeatherApplyResult ApplyRainWeatherSettings(
			const RainWeatherSettingsSnapshot& settings) = 0;
		virtual bool CommitRainWeatherSettings() = 0;
		virtual PostProcessSettingsSnapshot GetPostProcessSettings() const = 0;
		virtual void ApplyPostProcessSettings(const PostProcessSettingsSnapshot& settings) = 0;
		virtual void ResetPostProcessSettings() = 0;
		virtual void CommitPostProcessSettings() = 0;
        virtual bool RefreshPostProcessPreviewFromDocument() = 0;
		virtual Vans::VansSceneEnvironmentSettingsConfig GetEnvironmentSettings() const = 0;
		virtual void ApplyEnvironmentSettings(const Vans::VansSceneEnvironmentSettingsConfig& settings) = 0;
		virtual void CommitEnvironmentSettings() = 0;
		virtual bool RequestSkyLightingRebuild() = 0;
		virtual Vans::VansSkyLightingRebuildState GetSkyLightingRebuildState() const = 0;
	};
}
