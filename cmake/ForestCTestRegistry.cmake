set(FOREST_CONTRACT_TEST_REGISTRY
    "ForestLocalAnimatorContract|--local-animator|contract,cpu,animation|120"
    "ForestSplineIKContract|--spline-ik|contract,cpu,animation|120"
    "ForestIOCoreContract|--io-core|contract,cpu,threading,package|30"
    "ForestProfilerContract|--profiler|contract,cpu,threading,editor|120"
    "ForestHairPhysicsContract|--hair-physics|contract,cpu,physics|30"
    "ForestAnimationRenderBindingContract|--animation-render-binding|contract,cpu,animation,render|30"
    "ForestJobGroupContract|--job-group|contract,cpu,threading|30"
    "ForestRetargetBakeContract|--retarget-bake|contract,cpu,animation|120"
    "ForestTerrainInteractionContract|--terrain-interaction|contract,cpu,render|120"
    "ForestProjectRenderPassAssetContract|--project-render-pass-assets|architecture,contract,cpu,render,package|120"
    "ForestCharacterSubstepsContract|--character-substeps|contract,cpu,physics|120"
    "ForestCharacterFallingContract|--character-falling|contract,cpu,physics|120"
    "ForestPhysicsCapsuleQueryContract|--physics-capsule-query|contract,cpu,physics,script|120"
    "ForestPhysicsHingeDoorContract|--physics-hinge-door|contract,cpu,physics|120"
    "ForestAnimationSamplingContract|--animation-sampling|contract,cpu,animation|120"
    "ForestPrefabContract|--prefab|contract,cpu|120"
    "ForestParticleCoreContract|--particle-core|contract,cpu|120"
    "ForestPcgCoreContract|--pcg-core|contract,cpu|120"
    "ForestVegetationTileStreamingContract|--vegetation-tile-streaming|contract,cpu,threading,vegetation|30"
    "ForestTreeWindNeighborhoodContract|--tree-wind-neighborhood|contract,cpu,render,vegetation|30"
    "ForestPcgEditorConfigContract|--pcg-editor-configuration|contract,cpu|120"
    "ForestProjectExplicitSaveContract|--project-settings-explicit-save|contract,cpu|120"
    "ForestAssetTypeSerializationContract|--asset-type-serialization|contract,cpu|120"
    "ForestAssetRepositoryContract|--asset-object-repository|contract,cpu|120"
    "ForestAuthoringCodecContract|--authoring-codecs|contract,cpu|120"
    "ForestSceneMemoryLoadContract|--scene-memory-load|contract,cpu|120"
    "ForestRuntimeWorldContract|--runtime-world-components|contract,cpu|120"
    "ForestGafCoreContract|--gaf-core|contract,cpu|120"
    "ForestGafEffectsContract|--gaf-effects|contract,cpu,gameplay|30"
    "ForestGafPackagingContract|--gaf-packaging|contract,cpu|120"
    "ForestGafAssetSchemaContract|--gaf-asset-schema|contract,cpu|120"
    "ForestTimelineEventContract|--timeline-event|contract,cpu|120"
    "ForestEventDispatchMutationContract|--event-dispatch-mutation|contract,cpu|120"
	"ForestUIActionEventContract|--ui-action-event|contract,cpu|120"
	"ForestLuaRuntimeUIContract|--lua-runtime-ui|architecture,contract,cpu,script,ui|120"
    "ForestGafDamageContract|--gaf-damage|contract,cpu|120"
    "ForestGafPistolHitContract|--gaf-demohall-pistol-hit|contract,cpu|120"
    "ForestHitFeedbackContract|--hit-feedback|contract,cpu|120"
    "ForestDeathHitReactionContract|--death-hit-reaction|contract,cpu|120"
    "ForestWeaponDeathDropContract|--weapon-death-drop|contract,cpu|120"
    "ForestGafPistolAudioContract|--gaf-pistol-audio|contract,cpu|120"
    "ForestPackageManifestContract|--package-manifest|architecture,contract,cpu,package|30"
    "ForestNavigationAiContract|--navigation-ai|contract,cpu|120"
    "ForestCrowdMotionContract|--crowd-motion|contract,cpu,crowd|120"
    "ForestCrowdPlaybackContract|--crowd-playback|contract,cpu,crowd,animation|120"
    "ForestDemoHallCharacterFacingContract|--demohall-character-facing|contract,cpu,animation,scene|120"
    # Requires DemoHall Whisper AI assets in the workspace.
    "ForestDemoHallWhisperAiContract|--demohall-whisper-ai|contract,cpu,animation,physics,navigation|180"
    "ForestAudioEnvironmentContract|--audio-environment|contract,cpu|120"
    "ForestTerrainCdlodContract|--terrain-cdlod|contract,cpu|120"
    "ForestDescriptorLayoutContract|--descriptor-layout-sharing|contract,cpu|120"
    "ForestRenderSystemContract|--render-system|contract,cpu|120"
    "ForestPostProcessContract|--post-process|contract,cpu,render|60"
    "ForestCameraControlContract|--camera-control|contract,cpu,render|60"
    "ForestTransparencyContract|--transparency|contract,cpu,render|120"
    "ForestTransparencyGpuContract|--transparency-gpu|contract,gpu,render|60"
    "ForestGIFixedWorldLayoutCacheGpuContract|--gi-fixed-world-layout-cache-gpu|contract,gpu,render,editor|120"
    "ForestCascadeShadowGpuContract|--cascade-shadow-gpu|contract,gpu,render|120"
    "ForestPunctualShadowGpuContract|--punctual-shadow-gpu|contract,gpu,render|120"
    "ForestUpscalerContract|--upscaler|architecture,contract,cpu,render|120"
    "ForestFrameSubmitContract|--frame-submit|contract,cpu|120"
    "ForestPublishedGBufferContract|--published-gbuffer|contract,cpu,rendering|120"
    "ForestEditorSceneInteraction|--editor-scene-interaction|contract,cpu|120"
    "ForestRuntimeConfigMemoryBoundary|--runtime-config-memory-boundary|architecture,contract,cpu|30"
    "ForestGameplayFrameOrderContract|--gameplay-frame-order|architecture,contract,cpu|30"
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
        if(selector STREQUAL "--cascade-shadow-gpu" OR selector STREQUAL "--punctual-shadow-gpu")
            set(test_configurations CONFIGURATIONS Debug)
        endif()
        add_test(NAME ${test_name} COMMAND ${target_name} ${selector} ${test_configurations})
        set_tests_properties(${test_name} PROPERTIES
            LABELS "${test_labels}"
            TIMEOUT ${timeout_seconds}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        )
        if(selector STREQUAL "--cascade-shadow-gpu" OR selector STREQUAL "--punctual-shadow-gpu" OR selector STREQUAL "--gi-fixed-world-layout-cache-gpu")
            set_tests_properties(${test_name} PROPERTIES ENVIRONMENT "VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation")
        endif()
    endforeach()
    # 复用现行引擎原生设备 fixture；该 fixture 明确要求 Debug 和 validation layer。
    add_test(NAME ForestTransparencyCaptureGpuContract COMMAND ${target_name} --transparency-capture-gpu CONFIGURATIONS Debug)
    set_tests_properties(ForestTransparencyCaptureGpuContract PROPERTIES
        LABELS "contract;gpu;render"
        TIMEOUT 120
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        ENVIRONMENT "VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation"
    )
endfunction()
