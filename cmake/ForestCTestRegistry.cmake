set(FOREST_CONTRACT_TEST_REGISTRY
    "ForestLocalAnimatorContract|--local-animator|contract,cpu,animation|120"
    "ForestSplineIKContract|--spline-ik|contract,cpu,animation|120"
    "ForestIOCoreContract|--io-core|contract,cpu,threading,package,acceptance|30"
    "ForestProfilerContract|--profiler|contract,cpu,threading,editor,acceptance|120"
    "ForestHairPhysicsContract|--hair-physics|contract,cpu,physics|30"
    "ForestAnimationRenderBindingContract|--animation-render-binding|contract,cpu,animation,render|30"
    "ForestJobGroupContract|--job-group|contract,cpu,threading,acceptance|30"
    "ForestRetargetBakeContract|--retarget-bake|contract,cpu,animation|120"
    "ForestTerrainInteractionContract|--terrain-interaction|contract,cpu,render|120"
    "ForestMaterialShaderContract|--material-shader-contract|contract,cpu,render,package|120"
    "ForestMaterialRayBindingsContract|--material-ray-bindings-gpu|contract,gpu,render,validation|180"
    "ForestSkinInfluencesContract|--skin-influences|contract,cpu,animation,render|60"
    "ForestProjectRenderPassAssetContract|--project-render-pass-assets|architecture,contract,cpu,render,package|120"
    "ForestCharacterSubstepsContract|--character-substeps|contract,cpu,physics|120"
    "ForestCharacterFallingContract|--character-falling|contract,cpu,physics|120"
    "ForestPhysicsCapsuleQueryContract|--physics-capsule-query|contract,cpu,physics,script|120"
    "ForestPhysicsHingeDoorContract|--physics-hinge-door|contract,cpu,physics|120"
    "ForestAnimationSamplingContract|--animation-sampling|contract,cpu,animation|120"
    "ForestPrefabContract|--prefab|contract,cpu,baseline|120"
    "ForestParticleCoreContract|--particle-core|contract,cpu,baseline|120"
    "ForestParticleEditorContract|--particle-editor|contract,cpu,editor|120"
    "ForestPcgCoreContract|--pcg-core|contract,cpu,baseline|120"
    "ForestVegetationTileStreamingContract|--vegetation-tile-streaming|contract,cpu,threading,vegetation|30"
    "ForestTreeWindNeighborhoodContract|--tree-wind-neighborhood|contract,cpu,render,vegetation|30"
    "ForestPcgEditorConfigContract|--pcg-editor-configuration|contract,cpu,baseline|120"
    "ForestProjectExplicitSaveContract|--project-settings-explicit-save|contract,cpu,baseline|120"
    "ForestAssetTypeSerializationContract|--asset-type-serialization|contract,cpu,baseline|120"
    "ForestAssetRepositoryContract|--asset-object-repository|contract,cpu,baseline|120"
    "ForestAuthoringCodecContract|--authoring-codecs|contract,cpu,acceptance,baseline|120"
    "ForestSceneMemoryLoadContract|--scene-memory-load|contract,cpu,baseline|120"
    "ForestRuntimeWorldContract|--runtime-world-components|contract,cpu,baseline|120"
    "ForestGafCoreContract|--gaf-core|contract,cpu,baseline|120"
    "ForestGafEffectsContract|--gaf-effects|contract,cpu,gameplay|30"
    "ForestGafPackagingContract|--gaf-packaging|contract,cpu,baseline|120"
    "ForestGafAssetSchemaContract|--gaf-asset-schema|contract,cpu|120"
    "ForestTimelineEventContract|--timeline-event|contract,cpu|120"
    "ForestEventDispatchMutationContract|--event-dispatch-mutation|contract,cpu|120"
	"ForestUIActionEventContract|--ui-action-event|contract,cpu,acceptance|120"
    "ForestUIElementPropertyContract|--ui-element-properties|contract,cpu,ui|120"
    "ForestUIMemoryAssetsContract|--ui-memory-assets|contract,cpu,ui,asset|120"
	"ForestLuaScriptLifecycleContract|--lua-script-lifecycle|contract,cpu,script|120"
	"ForestLuaRuntimeUIContract|--lua-runtime-ui|architecture,contract,cpu,script,ui,acceptance|120"
    "ForestGafDamageContract|--gaf-damage|contract,cpu,baseline|120"
    "ForestGafPistolHitContract|--gaf-demohall-pistol-hit|contract,cpu,baseline|120"
    "ForestHitFeedbackContract|--hit-feedback|contract,cpu,baseline|120"
    "ForestDeathHitReactionContract|--death-hit-reaction|contract,cpu,baseline|120"
    "ForestWeaponDeathDropContract|--weapon-death-drop|contract,cpu,baseline|120"
    "ForestGafPistolAudioContract|--gaf-pistol-audio|contract,cpu,acceptance,baseline|120"
    "ForestPackageManifestContract|--package-manifest|architecture,contract,cpu,package,acceptance|30"
    "ForestNavigationAiContract|--navigation-ai|contract,cpu,baseline|120"
    "ForestCrowdMotionContract|--crowd-motion|contract,cpu,crowd|120"
    "ForestCrowdPlaybackContract|--crowd-playback|contract,cpu,crowd,animation|120"
    "ForestDemoHallCharacterFacingContract|--demohall-character-facing|contract,cpu,animation,scene|120"
    # Requires DemoHall Whisper AI assets in the workspace.
    "ForestDemoHallWhisperAiContract|--demohall-whisper-ai|contract,cpu,animation,physics,navigation|180"
    "ForestAudioEnvironmentContract|--audio-environment|contract,cpu,acceptance,baseline|120"
    "ForestTerrainCdlodContract|--terrain-cdlod|contract,cpu,baseline|120"
    "ForestDescriptorLayoutContract|--descriptor-layout-sharing|contract,cpu,baseline|120"
    "ForestRenderSystemContract|--render-system|contract,cpu,acceptance,baseline|120"
    "ForestPostProcessContract|--post-process|contract,cpu,render|60"
    "ForestCameraControlContract|--camera-control|contract,cpu,render|60"
    "ForestTransparencyContract|--transparency|contract,cpu,render|120"
    "ForestTransparencyGpuContract|--transparency-gpu|contract,gpu,render|60"
    "ForestGIFixedWorldLayoutCacheGpuContract|--gi-fixed-world-layout-cache-gpu|contract,gpu,render,editor,acceptance,validation|120"
    "ForestCascadeShadowGpuContract|--cascade-shadow-gpu|contract,gpu,render,debug,validation|120"
    "ForestPunctualShadowGpuContract|--punctual-shadow-gpu|contract,gpu,render,acceptance,debug,validation|120"
    "ForestUpscalerContract|--upscaler|architecture,contract,cpu,render,acceptance|120"
    "ForestFrameSubmitContract|--frame-submit|contract,cpu,acceptance,baseline|120"
    "ForestPublishedGBufferContract|--published-gbuffer|contract,cpu,rendering,acceptance|120"
    "ForestEditorSceneInteraction|--editor-scene-interaction|contract,cpu|120"
    "ForestRuntimeConfigMemoryBoundary|--runtime-config-memory-boundary|architecture,contract,cpu,acceptance|30"
    "ForestGameplayFrameOrderContract|--gameplay-frame-order|architecture,contract,cpu,acceptance|30"
    "ForestProjectAssetMemoryBootstrapContract|--project-asset-memory-bootstrap|contract,cpu,workspace,baseline|120"
    "ForestTimelineRuntimeContract|--timeline-runtime|contract,cpu,workspace,baseline|120"
    "ForestAnimationGraphSetsContract|--animation-graph-sets-integration|contract,cpu,workspace,baseline|120"
    "ForestProceduralAnimationContract|--procedural-animation-integration|contract,cpu,workspace,baseline|120"
    "ForestAnimationSceneContract|--animation-v2-scene|contract,cpu,workspace,baseline|120"
    "ForestCursorContract|--cursor|contract,cpu,input,acceptance|120"
    "ForestCursorProjectsContract|--cursor-projects|contract,cpu,input,workspace,acceptance|120"
    "ForestCursorWindowContract|--cursor-window|contract,window,input,acceptance|120"
    "ForestEditorInputWindowContract|--editor-input-window|contract,window,input,editor,acceptance|120"
    "ForestEditorInputRoutingContract|--editor-input-routing|contract,input,editor,acceptance|120"
    "ForestPackagedResourcePlanContract|--packaged-resource-plan|contract,cpu,package,acceptance|120"
    "ForestShaderStageSharingContract|--shader-stage-sharing|contract,gpu,validation,render,acceptance|120"
    "ForestPathTracingCompilerContract|--path-tracing-compiler|contract,cpu,render|120"
    "ForestPathTracingConfigContract|--path-tracing-config|contract,cpu,render,acceptance|60"
    "ForestPathTracingGpuContract|--path-tracing-gpu|contract,gpu,render,validation,acceptance|300"
    "ForestPathTracingParticleContract|--path-tracing-particles-gpu|contract,gpu,particle,render,validation|180"
    "ForestPathTracingGlassGpuContract|--path-tracing-glass-gpu|contract,gpu,render,validation,acceptance|120"
    "ForestGIProbeResourcesGpuContract|--gi-probe-resources-gpu|contract,gpu,debug,validation,render,acceptance|120"
    "ForestEditorPresentationGpuContract|--editor-presentation-gpu|contract,gpu,validation,editor,debug,acceptance|120"
    "ForestTransparencyCaptureGpuContract|--transparency-capture-gpu|contract,gpu,validation,render,debug|120"
    "ForestProfileAutomationContract|--profile-automation|contract,cpu,profiler,acceptance|120"
)

function(forest_register_contract_tests target_name)
    foreach(registry_entry IN LISTS FOREST_CONTRACT_TEST_REGISTRY)
        string(REPLACE "|" ";" registry_fields "${registry_entry}")
        list(GET registry_fields 0 test_name)
        list(GET registry_fields 1 selector)
        list(GET registry_fields 2 labels_csv)
        list(GET registry_fields 3 timeout_seconds)
        string(REPLACE "," ";" test_labels "${labels_csv}")

        set(test_configurations)
        if("debug" IN_LIST test_labels)
            set(test_configurations CONFIGURATIONS Debug)
        endif()
        add_test(NAME ${test_name} COMMAND ${target_name} ${selector} ${test_configurations})
        set_tests_properties(${test_name} PROPERTIES
            LABELS "${test_labels}"
            TIMEOUT ${timeout_seconds}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        )
        if("validation" IN_LIST test_labels)
            set_tests_properties(${test_name} PROPERTIES ENVIRONMENT "VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation")
        endif()
        if("gpu" IN_LIST test_labels OR "window" IN_LIST test_labels)
            set_tests_properties(${test_name} PROPERTIES RUN_SERIAL TRUE)
        endif()
    endforeach()
    add_test(NAME ForestCTestRegistry COMMAND powershell -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/Tools/Refactor/CheckCTestRegistry.ps1" -StrictUnregistered)
    set_tests_properties(ForestCTestRegistry PROPERTIES LABELS "architecture;acceptance" TIMEOUT 30)
    set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/Source/Tests/Fixtures/Runtime/PackageAcceptance.cmake")
endfunction()
