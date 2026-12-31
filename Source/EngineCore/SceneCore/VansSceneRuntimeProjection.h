#pragma once

#include "VansSceneProjectContext.h"

#include <array>
#include <string>
#include <vector>

namespace Vans
{
	// Converts scene XYZW quaternions to the renderer's Euler representation.
	// Yaw-only projection is opt-in per configured AI agent; the default path
	// preserves model-axis corrections on X/Z.
	std::array<float, 3> ProjectSceneQuaternionToEulerDegrees(
		const std::array<float, 4>& rotationXYZW,
		bool yawOnly);

	struct VansSerializedValue;
	class VansValidatedSceneSnapshot;
	struct VansSceneContentBuildPlan;
	struct VansSceneMaterialConfig;
    struct VansMaterialValues;
	struct VansMaterialAuthoringAsset;
	struct VansSceneAuthoringEntityProjection;
	struct VansSceneRenderNodeConfig;
	struct VansSceneLocalVolumetricFogComponentConfig;
	struct VansSceneSparseVolumeConfig;

	class VansSceneRuntimeProjection
	{
	public:
		// 使用与完整场景投影相同的当前 schema 读取器，为编辑器实时预览生成运行时配置。
		static bool ProjectLocalVolumetricFogComponent(
			const VansSerializedValue& component,
			VansSceneLocalVolumetricFogComponentConfig& outConfig);
		static bool ProjectSparseVolumeComponent(
			const VansSerializedValue& component,
			VansSceneSparseVolumeConfig& outConfig, std::string& outError);

		static bool ProjectMaterial(VansAssetGuid guid, const VansMaterialAuthoringAsset& asset,
            const VansAssetObjectRepository& repository, VansSceneMaterialConfig& output,
            std::string& error, const VansMaterialValues* session = nullptr);

		static bool ProjectModelRenderer(const VansSerializedValue& sceneRoot,
			const std::string& entityGuid, VansSceneRenderNodeConfig& outRender);
		static std::vector<VansSceneRenderNodeConfig> ProjectModelRenderers(const VansSerializedValue& sceneRoot);
		static bool ProjectAuthoringEntity(
			const VansSerializedValue& entity,
			VansSceneAuthoringEntityProjection& outProjection);
		static bool ProjectAuthoringEntityFromSceneRoot(
			const VansSerializedValue& sceneRoot,
			const std::string& entityGuid,
			VansSceneAuthoringEntityProjection& outProjection);

		// Projects an in-memory array of current-schema entities without requiring or
		// synthesizing a complete Scene document. Used by editor/runtime entity creation.
		static bool BuildRuntimeSceneEntityPlan(
			const VansSerializedValue& entities,
			const VansSceneAssetRecordResolver& resolveAssetRecord,
			VansSceneContentBuildPlan& outPlan,
			std::string& outError);

		static bool BuildRuntimeSceneContentPlan(
			const VansValidatedSceneSnapshot& document,
			const VansSceneProjectContext& project,
			VansSceneContentBuildPlan& outPlan,
			std::string& outError,
			const std::vector<std::string>& materialGuids = {});
	};
}
