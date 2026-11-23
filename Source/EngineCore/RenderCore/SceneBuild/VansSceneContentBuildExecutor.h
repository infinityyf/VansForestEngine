#pragma once

#include "../VansScene.h"

#include "../../SceneCore/VansSceneContentBuildPlan.h"
#include "../../SceneCore/VansSceneRenderSettingsConfig.h"

namespace Vans
{
	struct VansProjectMainCameraHiZCullSettings;
}

namespace VansGraphics
{
	class VansVKDevice;

	enum class VansSceneContentBuildFailure
	{
		None,
		MaterialBuildFailed,
		ObjectBuildFailed,
		ConfiguredRenderNodeBuildFailed,
		ProjectCameraSettingsFailed,
		SplineFieldBuildFailed,
		TerrainBuildFailed,
		VegetationBuildFailed,
		WaterBuildFailed,
		ScreenPassBuildFailed,
		DomainInitializationFailed,
	};

	struct VansSceneContentBuildResult
	{
		bool m_Built = false;
		VansSceneContentBuildFailure m_Failure = VansSceneContentBuildFailure::None;
		std::string m_Error;
	};

	class VansSceneContentBuildExecutor
	{
	public:
		static VansSceneContentBuildResult BuildFromPlan(
			VansScene& scene,
			VkDevice& nativeDevice,
			VansVKDevice& device,
			const Vans::VansSceneContentBuildPlan& buildPlan,
			const std::filesystem::path& sceneSourcePath,
			const Vans::VansSceneProjectContext& project);

	private:
		static void ApplyPostProcessSettings(
			VansMaterialManager& materialManager,
			const std::optional<Vans::VansScenePostProcessSettingsConfig>& config);
		static void ApplyMainCameraHiZCullSettings(
			VansScene& scene,
			const std::optional<Vans::VansSceneMainCameraHiZCullSettingsConfig>& config);
		static void ApplyProjectMainCameraHiZCullSettings(
			VansScene& scene,
			const Vans::VansProjectMainCameraHiZCullSettings& projectSettings);
		static void ApplyGISettings(
			VansScene& scene,
			const std::optional<Vans::VansSceneGISettingsConfig>& config);
	};
}
