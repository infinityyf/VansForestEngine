#pragma once

#include "EditorMathDTOs.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	struct ReflectionProbeEditorSettings
	{
		int selectedProbeIndex = -1;
		bool showProbeGizmos = false;
		bool showInfluenceVolumes = true;
		bool showBlendVolumes = true;
		bool showPlacementGrid = false;
		bool showRegions = false;
		bool previewCubemap = false;
		int previewFace = 0;
		float previewRoughness = 0.0f;
		int debugView = 0;
		float debugRoughness = 0.0f;
		float debugExposureEV = 0.0f;
	};

	struct ReflectionProbePlacementSettingsSnapshot
	{
		float refinementThreshold = 0.05f;
		bool enabled = false;
		float cellSize = 4.0f;
		float minCaptureClearance = 0.25f;
		float indoorSpacing = 8.0f;
		float corridorSpacing = 8.0f;
		float outdoorSpacing = 28.0f;
		Vec3 volumeMin = { -20.0f, -14.0f, -20.0f };
		Vec3 volumeMax = { 20.0f, 26.0f, 20.0f };
		float uniformSpacing = 7.0f;
		float uniformBoxSizeScale = 1.0f;
		std::uint32_t uniformProbeResolution = 64;
		std::uint32_t maxProbeCount = 256;
	};

	struct ReflectionProbeLightingSettingsSnapshot
	{
		std::uint32_t maxBlendCount = 4;
		float ssrRoughnessFadeStart = 0.35f;
		float ssrRoughnessFadeEnd = 0.75f;

	};

	struct ReflectionProbeEntrySnapshot
	{
		std::string name;
		std::string partitionName;
		std::string partitionGuid;
		int shape = 1;
		Vec3 position;
		Vec3 capturePosition;
		float nearPlane = 0.1f;
		float farPlane = 32.0f;
		Vec3 boxMin = { -5.0f, -5.0f, -5.0f };
		Vec3 boxMax = { 5.0f, 5.0f, 5.0f };
		float radius = 10.0f;
		float blendDistance = 1.0f;
		float priority = 1.0f;
		float intensity = 1.0f;
		float specularIntensity = 1.0f;
		bool enabled = true;
		bool boxProjection = false;
		bool pinned = false;
		bool partitionEnabled = true;
		std::uint32_t textureResolution = 0;
		std::uint32_t mipCount = 0;
		std::string bakeStatus;
		bool textureReady = false;
	};

	struct ReflectionProbeSettingsSnapshot
	{
		bool available = false;
		std::string scenePath;
		std::uint32_t receiverCount = 0;
		std::uint32_t coveredReceiverCount = 0;
		float coveredSurfaceFraction = 0.0f;
		float reachableSurfaceFraction = 0.0f;
		std::string placementError;
		std::uint32_t texturePageCount = 0;
		bool hasPlacementPreview = false;
		std::uint64_t residentTextureBytes = 0;
		ReflectionProbeEditorSettings editor;
		ReflectionProbePlacementSettingsSnapshot placement;
		ReflectionProbeLightingSettingsSnapshot lighting;
		std::vector<ReflectionProbeEntrySnapshot> probes;
		std::vector<std::string> validationErrors;
	};

}
