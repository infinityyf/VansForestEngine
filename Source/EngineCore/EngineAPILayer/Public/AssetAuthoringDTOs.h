#pragma once

#include "EditorMathDTOs.h"
#include <cstdint>
#include <memory>

namespace Vans { struct VansShaderAuthoringAsset; }
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	struct ProjectBrowserRootSnapshot
	{
        std::string assetsRootPath;
		bool projectLoaded = false;
		std::string rootPath;
		std::string rootLabel;
	};

	enum class ProjectAssetCreationKind
	{
		Timeline,
		AnimatorController,
		BoneMask,
		ActionDefinition,
		ActionSet,
		GameplayEffect,
		GameplayCue,
		AttributeSet,
		TargetingPolicy,
		GameplayTagTree,
		PayloadSchema,
		ActionGraph,
		CameraRigProfile,
		CameraShakeProfile,
		SkinProfile,
		AudioReverbPreset,
		AudioBusSnapshot,
		AudioDuckingRules,
		ClothMaterial,
		GAFEditorLayout,
		Particle
	};

	struct ProjectAssetCreateRequest
	{
		std::string directoryPath;
		ProjectAssetCreationKind kind = ProjectAssetCreationKind::Timeline;
		std::string name;
		std::string animationRigGuid;
	};

	struct ProjectAssetCreateResult
	{
		bool success = false;
		std::string message;
		std::string assetPath;
		std::string assetGuid;
	};

	enum class LocalFogFieldPreviewKind : std::uint8_t
	{
		Scalar,
		FlowVector
	};

	struct LocalFogFieldPreviewRequest
	{
		std::string assetGuid;
		std::string channels;
		LocalFogFieldPreviewKind kind = LocalFogFieldPreviewKind::Scalar;
		std::uint32_t sampleColumns = 16;
		std::uint32_t sampleRows = 16;
	};

	// CPU-only authoring preview。EditorCore 不接触源文件解码或渲染资源。
	struct LocalFogFieldPreviewSnapshot
	{
		bool available = false;
		std::uint32_t sourceWidth = 0;
		std::uint32_t sourceHeight = 0;
		std::uint32_t sampleColumns = 0;
		std::uint32_t sampleRows = 0;
		std::vector<float> scalarSamples;
		std::vector<Vec2> flowSamples;
		std::string message;
	};

	struct AssetRefreshResult
	{
		bool success = false;
		std::string message;
		std::string previewError;
	};

	struct AssetWorkingCopyPublishRequest
	{
		std::string sourcePath;
		bool sourceLoaded = false;
		std::string sourceCanonicalJson;
		bool metaLoaded = false;
		std::string metaCanonicalJson;
	};

	struct AssetWorkingCopyPublishResult
	{
		bool success = false;
		std::uint64_t generation = 0;
		std::string message;
	};

	struct ShaderAuthoringSchemaSnapshot
	{
		bool available = false;
		std::uint64_t generation = 0;
		std::shared_ptr<const VansShaderAuthoringAsset> definition;
		std::string message;
	};
}
