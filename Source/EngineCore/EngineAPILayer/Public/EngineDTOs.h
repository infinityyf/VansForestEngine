#pragma once
#include "../../RenderCore/VansRenderTexturePreviewView.h"
#include "../../RenderCore/PathTracingCore/VansPathTracingConfig.h"

#include "AnimationAuthoringDTOs.h"
#include "RuntimeTransformDTOs.h"
#include "AnimationDTOs.h"
#include "MotionMatchingDTOs.h"
#include "AIEditorDTOs.h"
#include "ParticleDTOs.h"
#include "TimelineDTOs.h"
#include "AssetCatalogDTOs.h"
#include "AssetAuthoringDTOs.h"
#include "AssetTypes.h"
#include "AudioDTOs.h"
#include "EditorMathDTOs.h"
#include "GAFEditorDTOs.h"
#include "PcgEditorDTOs.h"
#include "ReflectionProbeDTOs.h"
#include "ShaderDTOs.h"
#include "WaterDTOs.h"

#include "EngineIds.h"
#include "../../AssetCore/Serialization/VansSerializedValue.h"
#include "../../AssetCore/VansTextureStreamingPolicy.h"
#include "../../RenderCore/BRDFData/VansLightCookieSettings.h"
#include "../../RenderCore/GICore/VansGIMode.h"
#include "../../RenderCore/GICore/VansGIFixedWorldSettings.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace Vans::EditorAPI
{
	using UIDocumentId = std::uint64_t;
	using UIPreviewId = std::uint64_t;

	struct EditorCommandHistorySnapshot
	{
		std::uint64_t undoSequence = 0;
		std::uint64_t redoSequence = 0;
	};

	struct UIDocumentOpenResult
	{
		bool success = false;
		UIDocumentId documentId = 0;
		std::string sourcePath;
		std::string error;
	};

	struct UIEventBindingSummary
	{
		std::string source;
		std::string eventName;
		std::string action;
	};

	struct UIComponentPropertySummary
	{
		std::string name;
		std::string type;
		std::string binding;
	};

	struct UIScreenPerformanceBudgetSummary
	{
		std::uint32_t maxDrawCalls = 0;
		std::uint32_t maxTextureMemoryMB = 0;
		double maxLayoutMs = 0.0;
		std::uint32_t maxBindingUpdatesPerFrame = 0;
		std::uint32_t maxAnimations = 0;
	};

	struct UIDocumentSnapshot
	{
		bool valid = false;
		UIDocumentId documentId = 0;
		std::string sourcePath;
		bool visible = false;
		std::string assetKind;
		std::string name;
		std::string xamlAssetGuid;
		std::string layer;
		std::int32_t zOrder = 0;
		std::vector<std::string> themeAssetGuids;
		std::vector<std::string> tokenAssetGuids;
		std::vector<std::string> localizationAssetGuids;
		std::vector<std::string> dependencies;
		std::vector<UIEventBindingSummary> events;
		std::string defaultState;
		std::vector<UIComponentPropertySummary> componentProperties;
		UIScreenPerformanceBudgetSummary performanceBudget;
	};

	struct UIDiagnosticsSnapshot
	{
		bool available = false;
		std::vector<std::string> messages;
	};

	struct UIPreviewRequest
	{
		UIDocumentId documentId = 0;
		std::uint32_t width = 1280;
		std::uint32_t height = 720;
	};

	struct UIPreviewResult
	{
		bool success = false;
		UIPreviewId previewId = 0;
		EditorTextureHandle texture = nullptr;
		std::string message;
	};

	struct Ray
	{
		Vec3 origin;
		Vec3 direction;
	};

	struct EditorScenePickRequest
	{
		Ray ray;
		float maxDistance = 0.0f;
		// 只允许命中文档中可定位的实体；运行时内部节点映射到最近的文档祖先。
		std::vector<std::string> selectableEntities;
	};

	struct EditorScenePickResult
	{
		bool success = false;
		std::string entityGuid;
		std::string message;
	};

	struct EditorSceneBounds
	{
		bool available = false;
		Vec3 minimum;
		Vec3 maximum;
	};

	enum class RuntimePreviewLightType
	{
		Directional,
		Point,
		Spot,
		Rect
	};

	struct RuntimeLightEdit
	{
        bool writeCookie = false;
        VansGraphics::VansLightCookieSettings cookie;
		RuntimePreviewLightType type = RuntimePreviewLightType::Directional;
		std::string entityGuid;
		bool writeColor = false;
		bool writeIntensity = false;
		bool writeSceneDirectScale = false;
		bool writeLuminousFluxLumens = false;
		bool writeRadius = false;
		bool writeInnerCutoff = false;
		bool writeOuterCutoff = false;
		bool writeRectWidth = false;
		bool writeRectHeight = false;
		bool writeRectRange = false;
		bool writeRectTwoSided = false;
		bool writeRectShadow = false;
		Vec3 color;
		float intensity = 0.0f;
		float sceneDirectScale = 1.0f;
		float luminousFluxLumens = 0.0f;
		float radius = 0.0f;
		float innerCutoffRadians = 0.0f;
		float outerCutoffRadians = 0.0f;
		float rectWidth = 0.0f;
		float rectHeight = 0.0f;
		float rectRange = 0.0f;
		float rectTwoSided = 0.0f;
		float rectShadowIndex = -1.0f;
	};

	struct RuntimeComponentEnabledEdit
	{
		std::string entityGuid;
		std::string componentGuid;
		std::string componentType;
		bool enabled = true;
	};

	struct RuntimeEntityParentEdit
	{
		std::string entityGuid;
		RuntimeParentReference parent;
		RuntimeReparentTransformPolicy transformPolicy =
			RuntimeReparentTransformPolicy::KeepWorld;
	};

	struct RuntimeEntityNameEdit
	{
		std::string entityGuid;
		std::string name;
	};

	struct RuntimeEntityActiveEdit
	{
		std::string entityGuid;
		bool active = true;
	};

	// Reuse the scene readers for both local fog and animated sparse volumes.
	struct RuntimeVolumeComponentEdit
	{
		std::string entityGuid;
		std::string componentGuid;
		VansSerializedValue component;
	};

	struct RuntimeNavigationComponentEdit
	{
		std::string entityGuid,componentGuid,componentType;
		VansSerializedValue data;
	};
    // Desired component state for one entity; no data explicitly removes it.
    struct RuntimeClothComponentEdit
    {
        std::string entityGuid,componentGuid;
        std::optional<VansSerializedValue> data;
        bool enabled=true;
    };
	struct RuntimeEntityPreviewChange
	{
		bool hasTransform = false;
		RuntimeTransformEdit transform;
		std::vector<RuntimeEntityNameEdit> nameEdits;
		std::vector<RuntimeEntityActiveEdit> activeEdits;
		std::vector<RuntimeEntityParentEdit> parentEdits;
		std::vector<RuntimeLightEdit> lights;
		std::vector<RuntimeComponentEnabledEdit> componentEnabled;
		std::vector<RuntimeVolumeComponentEdit> localVolumetricFogEdits, sparseVolumeEdits;
		std::vector<RuntimeNavigationComponentEdit> navigationEdits;
        std::vector<RuntimeClothComponentEdit> clothComponentEdits;

		bool Empty() const
		{
			return !hasTransform &&
				nameEdits.empty() &&
				activeEdits.empty() &&
				parentEdits.empty() &&
				lights.empty() &&
				componentEnabled.empty() &&
				localVolumetricFogEdits.empty() && sparseVolumeEdits.empty() &&
				navigationEdits.empty() && clothComponentEdits.empty();
		}
	};

	struct RuntimeMultiMeshChildSnapshot
	{
		bool enabled = false, rayTracingRequested = false, meshSupportsRayTracing = false;
		bool blasAvailable = false, rayTracingGeometryMember = false;
		std::uint32_t submeshIndex = 0;
		std::string sourceNode;
		std::string sourceMaterial;
		std::string materialGuid;
		bool materialRequiresSave = false;
		std::string materialSourcePath;
		std::string materialSourceCanonicalJson;
		std::string materialMetaCanonicalJson;
	};

	struct RuntimeMultiMeshGroupSnapshot
	{
		std::string parentName;
        std::string parentEntityGuid;
		std::vector<RuntimeMultiMeshChildSnapshot> children;
	};

	enum class PropertyType
	{
		Unknown,
		Bool,
		Int,
		UInt,
		Float,
		Vec2,
		Vec3,
		Vec4,
		String,
		Guid,
		Enum
	};

	enum class RuntimeSceneLoadMode
	{
		Editor,
		Runtime
	};

	enum class RuntimeSceneLoadFinalState
	{
		Unchanged,
		Empty,
		Ready
	};

	struct RuntimeSceneLoadDiagnostic
	{
		std::string code;
		std::string message;
	};

	struct RuntimeSceneLoadResult
	{
		bool success = false;
		RuntimeSceneLoadMode requestedMode = RuntimeSceneLoadMode::Editor;
		RuntimeSceneLoadFinalState finalState = RuntimeSceneLoadFinalState::Unchanged;
		std::uint64_t contentRevision = 0;
		std::vector<RuntimeSceneLoadDiagnostic> diagnostics;

		explicit operator bool() const { return success; }
	};

	using PropertyValue = std::variant<
		std::monostate,
		bool,
		std::int32_t,
		std::uint32_t,
		float,
		Vec2,
		Vec3,
		Vec4,
		std::string>;

	struct PropertyEntry
	{
		std::string name;
		PropertyType type = PropertyType::Unknown;
		PropertyValue value;
		bool isReadOnly = false;
		std::vector<std::string> enumOptions;
	};

	struct RuntimeMaterialParameterEdit
	{
		std::string parameterPath;
		PropertyValue value;
	};

	struct RuntimeMaterialTextureEdit
	{
		std::string slot;
		std::string textureGuid;
	};

	struct RuntimeMaterialPreviewChange
	{
		std::string assetPath;
		std::vector<RuntimeMaterialParameterEdit> parameters;
		std::vector<RuntimeMaterialTextureEdit> textures;

		bool Empty() const { return assetPath.empty() || (parameters.empty() && textures.empty()); }
	};

    struct EditorViewportCameraState
    {
        bool available = false;
        Vec3 position, rotationDegrees;
        float fieldOfView = 45, nearClip = 0.1f, farClip = 10000;
    };

	struct ProjectOpenRequest
	{
		std::string projectPath;
		std::string projectName;
		bool createNew = false;
	};

	struct ProjectOpenResult
	{
		bool success = false;
		std::string projectRootPath;
		std::string defaultSceneRelativePath;
		std::string defaultScenePath;
		std::string message;
	};

	struct KeyValueString
	{
		std::string key;
		std::string value;
	};

	enum class ProjectConfigDiagnosticSeverity
	{
		Info,
		Warning,
		Error
	};

	struct ProjectConfigDiagnostic
	{
		ProjectConfigDiagnosticSeverity severity = ProjectConfigDiagnosticSeverity::Info;
		std::string propertyPointer;
		std::string message;
	};

	enum class ProjectPathField
	{
		DefaultScene,
		AssetsRoot,
		ImportedArtifactRoot,
		RenderSettings,
		PhysicsSettings,
		CollisionLayerSettings
	};

	struct ProjectConfigSnapshot
	{
		bool projectLoaded = false;
		bool dirty = false;
		std::uint64_t stateId = 0;
		std::uint64_t savedStateId = 0;
		std::string projectRootPath;
		std::string projectName;
		std::string engineVersion;
		std::string createdAt;
		std::string defaultScene;
		std::string assetsRoot;
		std::string importedArtifactRoot;
		std::vector<KeyValueString> runtimeAssetBindings;
		std::vector<KeyValueString> assetDirectories;
		std::vector<std::string> scriptSearchPaths;
		std::string renderSettingsPath;
		std::string physicsSettingsPath;
		std::string collisionLayerSettingsPath;
		std::vector<ProjectConfigDiagnostic> diagnostics;
	};

	struct ProjectConfigEditResult
	{
		bool success = false;
		std::string message;
		std::vector<ProjectConfigDiagnostic> diagnostics;
	};

	struct RecentProjectEntry
	{
		std::string name;
		std::string path;
		std::string lastOpened;
	};

    using RenderTextureDiagnosticGroup = VansGraphics::VansRenderTextureDiagnosticGroup;
    struct RenderTextureSearch
    {
        std::string name;
    };
    struct ReflectionProbePreviewRequest
    {
        std::uint32_t probeIndex = 0, face = 0;
        float roughness = 0.0f;
    };

    struct ProjectRenderPassFrameDiagnostic
    {
        std::string passId;
        std::vector<std::string> shaders;
        bool enabled=false,submitted=false;
        std::uint32_t commandSlot=UINT32_MAX,targetSlot=UINT32_MAX,batches=0,instances=0,imageBarriers=0;
        std::uint32_t candidates=0,inactive=0,unmatchedShader=0,excludedLayer=0;
        std::uint32_t missingProxy=0,unsupportedDynamic=0,capacityExceeded=0,cameraCulled=0;
        std::uint64_t uploadedBytes=0,payloadBytes=0;
    };
    enum class ProjectRenderResourceApplyState { Idle, Preparing, Applied, Failed };
    struct ProjectRenderResourceSettingsSnapshot
    {
        bool available=false;
        VansTextureStreamingMode textureStreaming = VansTextureStreamingMode::Disabled;
        std::vector<std::string> assetGuids;
        std::uint64_t configuredRevision=0,generation=0,allocatedBytes=0;
        std::uint32_t passCount=0,draws=0;
        std::vector<ProjectRenderPassFrameDiagnostic> passes;
        std::string runtimeError;
        ProjectRenderResourceApplyState applyState = ProjectRenderResourceApplyState::Idle;
        std::string applyError;
    };

	struct RenderTexturePreview
	{
		RenderTextureId id = 0;
		std::string name;
		EditorTextureHandle texture = nullptr;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		std::uint64_t registration = 0, generation = 0, frameSerial = 0;
		std::string resourceKey, status;
		std::string format;
	};
	using RenderTexturePreviewChannel = VansGraphics::VansRenderTexturePreviewChannel;
	using RenderTexturePreviewViewSpec = VansGraphics::VansRenderTexturePreviewViewSpec;
	struct RenderTextureSourceInfo
	{
		std::string resourceKey,name,category,owner,format,status;
		std::uint64_t generation = 0;
		std::uint32_t width = 0,height = 0,layers = 0,mips = 0,samples = 0,frameSlots = 0;
		bool previewable = false,previousAvailable = false;
	};
	struct RenderTexturePreviewRegistrationResult
	{
		bool accepted = false;
		std::uint64_t registration = 0;
		std::string error;
	};

	enum class PunctualShadowLightKind : std::uint8_t
	{
		Point,
		Spot,
		Rect
	};

	enum class PunctualShadowDisplayMode : std::uint8_t
	{
		Disabled,
		HeroAtlas,
		CachedAtlas,
		AtlasTransition,
		ScreenSpaceFallback,
		Unshadowed
	};

	struct PunctualShadowAtlasViewSnapshot
	{
		std::uint32_t faceIndex = 0;
		std::uint32_t atlasIndex = 0;
		std::uint32_t x = 0;
		std::uint32_t y = 0;
		std::uint32_t resolution = 0;
		std::uint32_t gutter = 0;
		std::uint32_t generation = 0;
	};

	struct PunctualShadowLightDebugSnapshot
	{
		std::uint32_t stableLightId = 0;
		std::uint32_t gpuLightIndex = 0;
		PunctualShadowLightKind lightKind = PunctualShadowLightKind::Point;
		PunctualShadowDisplayMode displayMode = PunctualShadowDisplayMode::Disabled;
		std::string runtimeState;
		std::string policy;
		std::uint32_t priority = 0;
		std::uint32_t activeResolution = 0;
		std::uint32_t targetResolution = 0;
		std::uint32_t dirtyFaceMask = 0;
		std::uint32_t validFaceMask = 0;
		float importance = 0.0f;
		float coverage = 0.0f;
		float cameraDistance = 0.0f;
		float distancePriority = 0.0f;
		float atlasWeight = 0.0f;
		std::uint32_t residencyFrames = 0;
		std::uint32_t staleFrames = 0;
		std::uint64_t lastRenderedFrame = 0;
		bool affectsFog = false;
		bool affectsGI = false;
		std::vector<PunctualShadowAtlasViewSnapshot> atlasViews;
	};

	struct PunctualScreenSpaceShadowSettingsSnapshot
	{
		float maxTraceDistance = 12.0f;
		float thickness = 0.10f;
		float normalBias = 0.020f;
		std::uint32_t maxSteps = 64;
		float strength = 0.95f;
	};

	struct PunctualShadowDebugSnapshot
	{
		bool available = false;
		std::uint64_t frameIndex = 0;
		std::uint32_t atlasSize = 0;
		std::uint32_t atlasCount = 0;
		std::uint32_t basePageSize = 0;
		std::uint32_t gutter = 0;
		std::uint32_t totalPages = 0;
		std::uint32_t usedPages = 0;
		std::uint32_t residentLights = 0;
		std::uint32_t residentViews = 0;
		std::uint32_t renderedViewsThisFrame = 0;
		std::uint32_t fallbackLights = 0;
		std::uint32_t allocationFailures = 0;
		std::uint64_t dirtyTexelsThisFrame = 0;
		RenderTexturePreview atlasPreview;
		RenderTexturePreview screenSpacePreview;
		PunctualScreenSpaceShadowSettingsSnapshot screenSpaceSettings;
		std::vector<PunctualShadowLightDebugSnapshot> lights;
	};

	struct RenderBackendDiagnostics
	{
		bool available = false;
		bool compiledGraphValid = false;
		bool featureAuditPassed = false;
		bool frameSubmitSucceeded = false;
		bool shadowMapsSubmitted = false;
		bool gbufferSubmitted = false;
		bool vegetationSubmitted = false;
		std::uint32_t framePlanPassCount = 0;
		std::uint32_t compiledResourceCount = 0;
		std::uint32_t barrierDependencyCount = 0;
		std::uint64_t renderGraphTopologyRevision = 0;
		std::uint64_t renderGraphTopologyHash = 0;
		std::uint64_t renderGraphCompiledFrameNumber = 0;
		std::uint32_t descriptorStandardPoolCount = 0;
		std::uint32_t descriptorUpdateAfterBindPoolCount = 0;
		std::uint32_t descriptorTrackedSetCount = 0;
		std::uint32_t descriptorUpdateAfterBindLayoutCount = 0;
		std::uint32_t descriptorGlobalPersistentSetCount = 0;
		std::uint32_t descriptorScenePersistentSetCount = 0;
		std::uint32_t descriptorFrameTransientSetCount = 0;
		std::uint32_t descriptorPassPersistentSetCount = 0;
		std::uint32_t descriptorUploadScratchSetCount = 0;
		std::uint32_t descriptorRayTracingPersistentSetCount = 0;
		std::uint64_t deferredDeleteLastFlushCount = 0;
		std::uint64_t deferredDeletePendingCount = 0;
		std::uint64_t renderNodeDescriptorValidationFailureCount = 0;
		std::uint64_t textureUploadFailureCount = 0;
		std::uint64_t frameNumber = 0;
		std::uint32_t swapchainImageIndex = 0;
		std::string renderGraphSummary;
	};

	struct PipelineRegistryMapStatsSnapshot
	{
		std::uint64_t bucketCount = 0;
		std::uint64_t activeCount = 0;
		std::uint64_t expiredCount = 0;
	};

	struct PipelineRegistryStatsSnapshot
	{
		PipelineRegistryMapStatsSnapshot graphics;
		PipelineRegistryMapStatsSnapshot compute;
		PipelineRegistryMapStatsSnapshot rayTracing;
		std::uint64_t totalActiveCount = 0;
		std::uint64_t totalExpiredCount = 0;
	};

	struct RenderDocStatusSnapshot
	{
		bool available = false;
		bool targetControlConnected = false;
		bool frameCapturing = false;
		bool apiValidationEnabled = false;
		bool referenceAllResources = false;
		int apiMajor = 0;
		int apiMinor = 0;
		int apiPatch = 0;
		std::uint32_t captureCount = 0;
		std::string capturePathTemplate;
		std::string lastCapturePath;
		std::string message;
	};

	enum class UpscalerBackend : std::uint32_t
	{
		Off = 0,
		FSR = 1,
		DLSS = 2
	};

	enum class UpscaleQualityMode : std::uint32_t
	{
		NativeAA = 0,
		Quality = 1,
		Balanced = 2,
		Performance = 3,
		UltraPerformance = 4
	};

	struct UpscalerCapabilitiesSnapshot
	{
		UpscalerBackend backend = UpscalerBackend::Off;
		bool compiledIn = false;
		bool runtimeAvailable = false;
		bool deviceSupported = false;
		std::uint32_t supportedQualityMask = 0;
		std::string featureVersion;
		std::string unavailableReason;
	};

	struct UpscalerSettingsSnapshot
	{
		UpscalerBackend desiredBackend = UpscalerBackend::FSR;
		UpscaleQualityMode desiredQuality = UpscaleQualityMode::Quality;
		UpscalerBackend effectiveBackend = UpscalerBackend::FSR;
		UpscaleQualityMode effectiveQuality = UpscaleQualityMode::Quality;
		float fsrSharpness = 0.35f;
		bool fsrDebugView = false;
		std::string fallbackReason;
		std::string fallbackMessage;
		float mipBias = 0.0f;
		std::uint32_t renderWidth = 0;
		std::uint32_t renderHeight = 0;
		std::uint32_t outputWidth = 0;
		std::uint32_t outputHeight = 0;
		bool contextReady = false;
		bool lastDispatchSucceeded = false;
		bool lastDispatchReset = false;
		std::uint32_t pendingResetReasons = 0;
		std::uint32_t lastConsumedResetReasons = 0;
		std::uint32_t backendCreateCode = 0;
		std::uint32_t backendQueryCode = 0;
		std::uint32_t backendDispatchCode = 0;
		std::uint32_t backendAuxiliaryCode = 0;
		std::uint64_t successfulDispatchCount = 0;
		std::uint64_t failedDispatchCount = 0;
		std::uint64_t auxiliaryDispatchCount = 0;
		std::uint64_t gpuMemoryUsageBytes = 0;
		std::uint64_t gpuMemoryAliasableBytes = 0;
		std::int32_t jitterPhaseCount = 0;
		std::string lastError;
	};

	struct ApplyUpscalerSettingsResult
	{
		bool accepted = false;
		std::string message;
	};

	struct CommandRecordingSettingsSnapshot
	{
		bool parallelEnabled = true;
		std::uint32_t framesInFlight = 1;
		std::uint32_t effectiveFramesInFlight = 1;
		std::uint32_t observedSubmittedFramePeak = 0;
		bool asyncComputeRequested = false;
		bool asyncComputeEnabled = false;
		bool hasDedicatedAsyncComputeQueue = false;
	};

	struct ApplyCommandRecordingSettingsResult
	{
		bool accepted = false;
		std::string message;
	};

	struct TransparencySettingsSnapshot
	{
		bool available = false;
		bool enabled = false;
		std::uint32_t captureBudgetMiB = 256u;
	};

	struct ApplyTransparencySettingsResult
	{
		bool accepted = false;
		std::string message;
	};

    struct PathTracingSettingsSnapshot
    {
        bool available = false;
        VansGraphics::VansPathTracingConfig settings;
        VansGraphics::VansPathTracingCapabilities capabilities;
        VansGraphics::VansRenderMode effectiveMode = VansGraphics::VansRenderMode::Raster;
        VansGraphics::VansPathTracingSamplingStatus sampling;
    };
    struct ApplyPathTracingSettingsResult
    {
        bool accepted = false;
        std::string message;
    };

	enum class GIRegionPlacementMode { Uniform, Adaptive };

    struct GITraceSettingsSnapshot
    {
        float maxDistance = 100.0f;
        float minVoxelSize = 0.0f;
        float scatterMinVoxelSize = 0.0f;
    };

	struct GIRegionSettingsSnapshot
	{
		GIRegionPlacementMode mode = GIRegionPlacementMode::Uniform;
		bool worldOnly = false;
        bool followView = false;
		std::uint32_t stableId = 0;
		std::string name;
		bool enabled = true;
		Vec3 regionCenter = { 0.0f, 6.0f, 0.0f };
		Vec3 size;
		Vec3 volumeMin;
		Vec3 volumeMax;
		Vec3 gridDimensions;
		float probeSpacing = 0.5f;
		bool overrideGridDimensions = false;
		float normalBias = 0.0f;
		GITraceSettingsSnapshot trace;
		float volumeFadeDistance = 0.0f;
		float priority = 0.0f;
		std::uint32_t raysPerProbe = 0;
		std::uint32_t totalProbeCount = 0;
		std::uint64_t rayCacheEntries = 0;
	};

	struct GIProbePlacementSettingsSnapshot
	{
		float minProbeSpacing = 0.5f;
		float maxProbeSpacing = 4.0f;
		float parentProbeMaxSize = 5.0f;
		std::uint32_t residentAtlasMiB = 512u;
		std::uint32_t maxProbeUpdatesPerFrame = 4096u;
		std::uint32_t maxRaysPerFrame = 65536u;
	};

	struct GIWorldSettingsSnapshot
	{
		bool enabled = false;
		float voxelSize = 0.25f, coverageDistance = 256.0f, extinctionScale = 1.0f;
		std::uint32_t levelCount = 5, maxBricks = 6144, bricksPerFrame = 64, maxTraceSteps = 256;
	};

	struct GIAmbientSkyCacheSettingsSnapshot
	{
		bool enabled = false;
		float gridSpacing = 4.0f;
		std::uint32_t cellUpdatesPerFrame = 22u;
	};

	struct GIInspectorSettingsSnapshot
	{
		VansGraphics::VansGIMode mode = VansGraphics::VansGIMode::ClipmapDDGI;
		VansGraphics::VansGIFixedWorldSettings fixedWorld;
		bool available = false;
		std::uint32_t maximumRegionCount = 0;
		std::uint32_t maximumAmbientSkyCellUpdatesPerFrame = 0;
		GIProbePlacementSettingsSnapshot placement;
		GIWorldSettingsSnapshot world;
		GIAmbientSkyCacheSettingsSnapshot ambientSkyCache;

		float maxIndirectRadiance = 0.0f;
		float maxProbeRadiance = 0.0f;
		float screenProbeHardwareTraceDistance = 0.0f;
		float distanceSharpness = 12.0f;
		bool showProbeGizmos = false;
		bool showProbeVolume = false;
		int debugView = 0;
		float debugExposure = 1.0f;
		bool probeOnlyDeferredOutput = false;
        bool fullAngularWorldFallbackReference = false;
        bool fullAngularScreenReference = false;
		float probeOnlyDeferredExposure = 1.0f;
		std::uint32_t gizmoStride = 8;
		std::uint32_t totalProbeCount = 0;
		std::uint64_t totalRayCacheEntries = 0;
		std::uint32_t selectedRegionIndex = 0;
		std::vector<GIRegionSettingsSnapshot> regions;
	};

	struct GIProbeDebugEntrySnapshot
	{
		Vec3 position;
	};

	struct GIProbeDebugSnapshot
	{
		bool available = false;
		std::uint32_t regionStableId = 0;
		std::uint32_t physicalProbeCount = 0;
		std::uint32_t stride = 1;
		std::vector<GIProbeDebugEntrySnapshot> probes;
	};

	struct MainCameraHiZCulledNodeSnapshot
	{
		std::string name;
		std::string cullClass;
		Vec3 center;
		Vec3 axisXHalf;
		Vec3 axisYHalf;
		Vec3 axisZHalf;
	};

	struct MainCameraHiZCullDebugSnapshot
	{
		bool available = false;
		bool enabled = false;
		bool historyValid = false;
		std::uint32_t candidateCount = 0;
		std::uint32_t frustumVisibleCount = 0;
		std::uint32_t hizCulledCount = 0;
		std::uint32_t forcedVisibleCount = 0;
		std::uint32_t preCullDrawCallCount = 0;
		std::uint32_t culledDrawCallCount = 0;
		std::uint32_t drawnDrawCallCount = 0;
		std::vector<MainCameraHiZCulledNodeSnapshot> culledNodes;
		bool periodicRefreshResult = false;
	};

	struct ModelAssetPlacementRequest
	{
		std::string assetGuid;
		Vec3 worldPosition;
	};

	struct ModelAssetPlacementPayload
	{
		bool prepared = false;
		std::string message;
		std::vector<Vans::VansSerializedValue> sceneEntities;
		std::string runtimeEntityGuid;
	};

	struct VehicleChassisDebugSnapshot
	{
		Vec3 center;
		Vec3 axisX = { 1.0f, 0.0f, 0.0f };
		Vec3 axisY = { 0.0f, 1.0f, 0.0f };
		Vec3 axisZ = { 0.0f, 0.0f, 1.0f };
		Vec3 halfExtents;
	};

	struct VehicleWheelDebugSnapshot
	{
		Vec3 center;
		Vec3 lateralAxis = { 1.0f, 0.0f, 0.0f };
		Vec3 verticalAxis = { 0.0f, 1.0f, 0.0f };
		Vec3 longitudinalAxis = { 0.0f, 0.0f, 1.0f };
		Vec3 suspensionAttach;
		Vec3 suspensionRayEnd;
		float radius = 0.0f;
		float halfWidth = 0.0f;
	};

	struct VehicleDebugSnapshot
	{
		bool available = false;
		VehicleChassisDebugSnapshot chassis;
		std::vector<VehicleWheelDebugSnapshot> wheels;
	};

	struct RuntimeSceneEntitiesCreateRequest
	{
		std::vector<Vans::VansSerializedValue> sceneEntities;
	};

	struct RuntimeSceneEntitiesCreateResult
	{
		bool created = false;
		std::vector<std::string> entityGuids;
		std::string message;
	};

	struct RuntimeEntityDestroyRequest
	{
		std::string entityGuid;
	};

	struct RuntimeEntityDestroyResult
	{
		bool destroyed = false;
	};

	struct RuntimeEntityReparentRequest
	{
		std::string childEntityGuid;
		RuntimeParentReference newParent;
		RuntimeReparentTransformPolicy transformPolicy =
			RuntimeReparentTransformPolicy::KeepWorld;
	};

	struct RuntimeEntityReparentResult
	{
		bool applied = false;
		std::string message;
		RuntimeTransformSnapshot localTransform;
	};

	struct TerrainSettingsSnapshot
	{
		bool available = false;
		bool tessellationEnabled = false;
		float tessellationDistance = 0.0f;
		float maxTessellationLevel = 0.0f;
		float tessellationTargetPixels = 0.0f;
		bool heightDetailEnabled = false;
		float heightDetailStrength = 0.0f;
		float heightDetailFadeStart = 0.0f;
		float ambientOcclusionFloor = 0.0f;
		float terrainSize = 0.0f;
		float lodBaseDistance = 0.0f;
		float lodRangeRatio = 0.0f;
		float morphStartRatio = 0.0f;
		float wetAlbedoScale = 0.0f;
		float wetRoughness = 0.0f;
		float puddleNoiseScaleMeters = 0.0f;
		float puddleNoiseDetailScale = 0.0f;
		float puddleNoiseThreshold = 0.0f;
		float puddleNoiseSoftness = 0.0f;
		float puddleNoiseStrength = 0.0f;
		float puddleNoiseSeed = 0.0f;
		bool rvtEnabled = false;
		float rvtTexelsPerMeter = 16.0f;
	};

	enum class TerrainRvtPageState
	{
		Absent,
		Queued,
		Ready
	};

	struct TerrainRvtPageInfo
	{
		std::uint32_t mip = 0;
		std::uint32_t x = 0;
		std::uint32_t z = 0;
		std::uint32_t physicalSlot = 0;
		TerrainRvtPageState state = TerrainRvtPageState::Absent;
		bool requested = false;
		bool mapped = false;
		std::uint32_t contributorCount = 0;
		std::uint32_t demandPixels = 0;
	};

	struct TerrainRvtDiagnosticsSnapshot
	{
		bool available = false;
		bool requested = false;
		bool effective = false;
		std::uint64_t generation = 0;
		std::uint64_t frameIndex = 0;
		std::uint64_t feedbackFrame = 0;
		std::uint32_t feedbackBaseRequests = 0;
		std::uint32_t feedbackPcgRequests = 0;
		std::uint32_t feedbackBaseDropped = 0;
		std::uint32_t feedbackPcgDropped = 0;
		float worldSize = 0.0f;
		std::uint32_t basePagesPerAxis = 0;
		std::uint32_t mipCount = 0;
		std::uint32_t capacity = 0;
		std::uint32_t baseResidentPages = 0;
		std::uint32_t decalResidentPages = 0;
		std::uint32_t decalRoutedPages = 0;
		std::uint32_t decalBasePagesPerAxis = 0;
		std::uint32_t decalMipCount = 0;
		std::uint32_t decalCapacity = 0;
		std::uint32_t decalPageExtent = 0;
		std::uint32_t decalAtlasColumns = 0;
		std::uint32_t decalEvicted = 0;
		std::uint32_t queued = 0;
		std::uint32_t built = 0;
		std::uint32_t evicted = 0;
		std::uint32_t routedSplineDecals = 0;
		std::uint64_t allocatedBytes = 0;
		std::string message;
		std::vector<TerrainRvtPageInfo> pages;
		std::vector<TerrainRvtPageInfo> decalPages;
	};

	enum class TerrainBrushTool
	{
		Raise,
		Lower,
		SmoothHeight,
		Flatten,
		Noise,
		PaintLayer,
		EraseLayer,
		SmoothWeights
	};

	enum class TerrainBrushPattern
	{
		SmoothCircle,
		LinearCircle,
		Sphere,
		Tip,
		SoftSquare,
		Ridge,
		Crater,
		Rocky
	};

	struct TerrainLayerSnapshot
	{
		std::uint32_t index = 0;
		std::string id;
		std::string name;
	};

	struct TerrainEditorSnapshot
	{
		bool available = false;
		bool editable = false;
		bool brushEnabled = false;
		bool dirty = false;
		bool canUndo = false;
		bool canRedo = false;
		std::uint64_t undoSequence = 0;
		std::uint64_t redoSequence = 0;
		std::string assetGuid;
		std::string sourcePath;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		TerrainBrushTool tool = TerrainBrushTool::Raise;
		float radius = 4.0f;
		float strength = 0.02f;
		float hardness = 0.5f;
		TerrainBrushPattern pattern = TerrainBrushPattern::SmoothCircle;
		float rotationRadians = 0.0f;
		float flattenHeight = 0.5f;
		std::uint32_t selectedLayer = 0;
		std::vector<TerrainLayerSnapshot> layers;
		std::string message;
	};

	struct TerrainBrushConfiguration
	{
		bool enabled = false;
		TerrainBrushTool tool = TerrainBrushTool::Raise;
		float radius = 4.0f;
		float strength = 0.02f;
		float hardness = 0.5f;
		TerrainBrushPattern pattern = TerrainBrushPattern::SmoothCircle;
		float rotationRadians = 0.0f;
		float flattenHeight = 0.5f;
		std::uint32_t selectedLayer = 0;
	};

	enum class TerrainBrushInputPhase
	{
		Hover,
		Begin,
		Update,
		End,
		Cancel
	};

	struct TerrainBrushInput
	{
		TerrainBrushInputPhase phase = TerrainBrushInputPhase::Hover;
		Ray ray;
		bool invert = false;
		float deltaTimeSeconds = 1.0f / 60.0f;
	};

	struct TerrainBrushInputResult
	{
		bool success = false;
		bool hit = false;
		bool changed = false;
		Vec3 worldPosition;
		std::string message;
	};

	struct TerrainEditorOperationResult
	{
		bool success = false;
		std::string message;
		bool reloadScene = false;
	};

	struct DirectionalLightSettings
	{
        VansGraphics::VansLightCookieSettings cookie;
		Vec3 direction = { 0.0f, -1.0f, 0.0f };
		Vec3 color = { 1.0f, 1.0f, 1.0f };
		float intensity = 1.0f;
		float sceneDirectScale = 1.0f;
	};

	struct PointLightSettings
	{
        VansGraphics::VansLightCookieSettings cookie;
		struct PunctualShadowSettings
		{
			bool castShadows = true;
			int policy = 1;       // Disabled=0, Auto=1, Hero=2, DistanceDynamic=3
			int priority = 128;
			int resolution = 0;   // Auto=0, otherwise 128/256/512/1024
			int updateMode = 1;   // EveryFrame=0, OnChange=1, Budgeted=2
			int fallback = 1;     // None=0, ScreenSpace=1
			float maxDistance = 30.0f;
			float nearPlane = 0.0f;
			float depthBiasTexels = 1.0f;
			float normalBiasTexels = 1.0f;
			float sourceRadius = 0.02f;
			bool affectsFog = true;
			bool affectsGI = true;
			std::uint32_t shadowCasterMask = 0xffffffffu;
		};

		Vec3 position;
		Vec3 color = { 1.0f, 1.0f, 1.0f };
		float intensity = 1.0f;
		float radius = 1.0f;
		PunctualShadowSettings shadow;
	};

	struct SpotLightSettings
	{
        VansGraphics::VansLightCookieSettings cookie;
		Vec3 position;
		Vec3 direction = { 0.0f, -1.0f, 0.0f };
		Vec3 color = { 1.0f, 1.0f, 1.0f };
		float intensity = 1.0f;
		float radius = 1.0f;
		float innerCutoffRadians = 0.0f;
		float outerCutoffRadians = 0.0f;
		PointLightSettings::PunctualShadowSettings shadow;
	};

	struct RectLightSettings
	{
        VansGraphics::VansLightCookieSettings cookie;
		Vec3 position;
		Vec3 normal = { 0.0f, 0.0f, 1.0f };
		Vec3 color = { 1.0f, 1.0f, 1.0f };
		float luminousFluxLumens = 1000.0f;
		float width = 1.0f;
		float height = 1.0f;
		float range = 10.0f;
		bool twoSided = false;
		PointLightSettings::PunctualShadowSettings shadow;
	};

	struct LightingSettingsSnapshot
	{
		bool available = false;
		std::vector<DirectionalLightSettings> directionalLights;
		std::vector<PointLightSettings> pointLights;
		std::vector<SpotLightSettings> spotLights;
		std::vector<RectLightSettings> rectLights;
	};

    struct WindWeatherSettingsSnapshot
    {
        bool available = false;
        float directionX = 1.0f;
        float directionZ = 0.0f;
        float speedMetersPerSecond = 0.0f;
        float turbulenceIntensity = 0.0f;
        float turbulenceLengthMeters = 0.5f;
    };
    struct WindWeatherApplyResult
    {
        bool accepted = false;
        std::string message;
    };
	struct RainWeatherSettingsSnapshot
	{
		bool available = false;
		bool enabled = false;
		float rainRateMmPerHour = 0.0f;
		float fullIntensityRateMmPerHour = 25.0f;
		float wettingHalfLifeSeconds = 4.0f;
		float dryingHalfLifeSeconds = 120.0f;
		float puddleFillHalfLifeSeconds = 45.0f;
		float puddleDrainHalfLifeSeconds = 360.0f;
		float fallSpeedMetersPerSecond = 8.0f;
		float maximumVisibleDistanceMeters = 45.0f;
		float splashLifetimeSeconds = 0.12f;
		float splashRadiusMeters = 0.09f;
		float rippleScaleMeters = 20.0f;
		float rippleStrength = 1.0f;

		float normalizedIntensity = 0.0f;
		float filmWetness = 0.0f;
		float puddleFill = 0.0f;
		// 仅用于一次运行时预览写入；不属于 Scene weather/rain 作者配置。
		bool applyPuddleFillPreview = false;
		std::uint32_t rainLayerCount = 0;
		std::uint32_t maximumSplashCount = 0;
	};

	struct RainWeatherApplyResult
	{
		bool accepted = false;
		std::string message;
	};

    struct PostProcessField
    {
        std::string id,section,label,enableField;
        std::variant<bool,float,int32_t> value=false;
        float minimum=0.0f,maximum=1.0f,step=0.01f;
        std::vector<std::string> choices;
    };
    struct PostProcessSettingsSnapshot
    {
        bool available=false;
        std::vector<PostProcessField> fields;
    };
    inline PostProcessField* FindPostProcessField(PostProcessSettingsSnapshot& settings,const std::string& id)
    {
        for(auto& field:settings.fields)if(field.id==id)return &field;
        return nullptr;
    }
    inline const PostProcessField* FindPostProcessField(const PostProcessSettingsSnapshot& settings,const std::string& id)
    {
        for(const auto& field:settings.fields)if(field.id==id)return &field;
        return nullptr;
    }

	struct ScenePropertyEdit
	{
		std::string propertyPointer;
		Vans::VansSerializedValue value;
	};

	enum class EnginePlayState
	{
		Edit,
		Play,
		Pause
	};
}
