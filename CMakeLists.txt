cmake_minimum_required(VERSION 3.24)

project(ForestEngine LANGUAGES CXX)

option(
    FOREST_ENABLE_STREAMLINE_DLSS
    "Build and package the NVIDIA Streamline DLSS backend"
    ON
)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(ForestBuildOptions)
include(ForestThirdParty)
include(ForestSourceGroups)

forest_collect_engine_sources()
add_subdirectory(Source/EngineCore/IOCore)
include(ForestPcgSplineCompiler)
include(ForestModelLod)

include(ForestEngineAssets)

add_library(ForestRuntimeCore STATIC
    ${FOREST_RUNTIME_CORE_SOURCES}
)
add_library(Forest::RuntimeCore ALIAS ForestRuntimeCore)

forest_apply_common_settings(ForestRuntimeCore)
forest_apply_source_groups(ForestRuntimeCore)

target_link_libraries(ForestRuntimeCore
    PUBLIC
        Forest::IOCore
        ForestThirdParty
        ForestExternalNoesisVk
        "$<$<CONFIG:Debug>:${FOREST_EXTERNAL_DIR}/Graphics/Vulkan/1.4.321.1/Lib/spirv-cross-cored.lib>"
        "$<$<NOT:$<CONFIG:Debug>>:${FOREST_EXTERNAL_DIR}/Graphics/Vulkan/1.4.321.1/Lib/spirv-cross-core.lib>"
)

add_library(ForestPackagingCore STATIC
    ${FOREST_PACKAGING_CORE_SOURCES}
)
add_library(Forest::PackagingCore ALIAS ForestPackagingCore)

forest_apply_common_settings(ForestPackagingCore)
forest_apply_source_groups(ForestPackagingCore)
target_include_directories(ForestPackagingCore PRIVATE "${FOREST_ENGINE_ASSET_GENERATED_DIR}")

target_link_libraries(ForestPackagingCore
    PUBLIC
        ForestRuntimeCore
)

add_library(ForestAssetAuthoring STATIC
    ${FOREST_ASSET_AUTHORING_SOURCES}
)
forest_apply_common_settings(ForestAssetAuthoring)
forest_apply_source_groups(ForestAssetAuthoring)
target_link_libraries(ForestAssetAuthoring
    PUBLIC
        ForestRuntimeCore
    PRIVATE
        meshoptimizer
)
if(MSVC)
    target_compile_options(ForestAssetAuthoring PRIVATE /bigobj)
endif()

add_library(ForestEditorCore STATIC
    ${FOREST_EDITOR_CORE_SOURCES}
)
add_library(Forest::EditorCore ALIAS ForestEditorCore)

forest_apply_common_settings(ForestEditorCore)
forest_apply_source_groups(ForestEditorCore)

if(MSVC)
    target_compile_options(ForestEditorCore PRIVATE /bigobj)
endif()

target_compile_definitions(ForestEditorCore
    PRIVATE
        FOREST_ENGINE_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(ForestEditorCore
    PUBLIC
        ForestRuntimeCore
        ForestExternalImGui
    PRIVATE
        ForestPackagingCore
        ForestAssetAuthoring
        meshoptimizer
)
add_executable(ForestEditor
    Source/Application/ForestEngineEntry.cpp
    Source/Application/VansEditorRuntimeHost.cpp
)

forest_apply_common_settings(ForestEditor)
set_target_properties(ForestEditor PROPERTIES OUTPUT_NAME "ForestEditor")

target_link_libraries(ForestEditor
    PRIVATE
        ForestEditorCore
)

add_dependencies(ForestEditor ForestRuntimeFiles ForestEngineBuiltInAssets)

add_executable(ForestPackageTool
    Source/Application/ForestPackageToolEntry.cpp
)

forest_apply_common_settings(ForestPackageTool)
set_target_properties(ForestPackageTool PROPERTIES OUTPUT_NAME "ForestPackageTool")

target_compile_definitions(ForestPackageTool
    PRIVATE
        FOREST_ENGINE_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(ForestPackageTool
    PRIVATE
        ForestPackagingCore
)

add_dependencies(ForestPackageTool ForestRuntimeFiles)

add_executable(ForestAssetTool
    Source/Application/ForestAssetToolEntry.cpp
)

forest_apply_common_settings(ForestAssetTool)
set_target_properties(ForestAssetTool PROPERTIES OUTPUT_NAME "ForestAssetTool")

target_link_libraries(ForestAssetTool
    PRIVATE
        ForestAssetAuthoring
)

add_dependencies(ForestAssetTool ForestRuntimeFiles)

add_executable(ForestGameLauncher
    Source/Application/ForestGameLauncherEntry.cpp
)

forest_apply_common_settings(ForestGameLauncher)
set_target_properties(ForestGameLauncher PROPERTIES OUTPUT_NAME "ForestGameLauncher")

add_dependencies(ForestGameLauncher ForestRuntimeFiles)

add_library(ForestRuntime SHARED
    ${FOREST_RUNTIME_EXPORT_SOURCES}
)

forest_apply_common_settings(ForestRuntime)
set_target_properties(ForestRuntime PROPERTIES OUTPUT_NAME "ForestRuntime")

target_compile_definitions(ForestRuntime
    PRIVATE
        FOREST_RUNTIME_EXPORTS=1
)

target_link_libraries(ForestRuntime
    PRIVATE
        ForestRuntimeCore
)

add_dependencies(ForestRuntime ForestRuntimeFiles)

enable_testing()

add_executable(ForestContractTests
    ${FOREST_CONTRACT_TEST_SOURCES}
)
forest_apply_common_settings(ForestContractTests)
forest_apply_source_groups(ForestContractTests)
target_link_libraries(ForestContractTests
    PRIVATE
        ForestRuntimeCore
		ForestEditorCore
)
if(MSVC)
    target_compile_options(ForestContractTests PRIVATE /bigobj)
endif()
add_dependencies(ForestContractTests ForestRuntimeFiles ForestEngineBuiltInAssets)
include(cmake/ForestCTestRegistry.cmake)
forest_register_contract_tests(ForestContractTests)
include(ForestPlugins)
add_executable(ForestPluginContractTests ${FOREST_PLUGIN_TEST_SOURCES})
forest_apply_common_settings(ForestPluginContractTests)
target_link_libraries(ForestPluginContractTests PRIVATE ForestRuntimeCore)
add_dependencies(ForestPluginContractTests ForestPlugins)
add_dependencies(ForestContractTests ForestPluginContractTests)
add_test(NAME ForestPluginContractTests COMMAND python
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/Tests/Fixtures/Plugins/loopback.py"
    "$<TARGET_FILE:ForestPluginContractTests>")
set_tests_properties(ForestPluginContractTests PROPERTIES LABELS "contract;cpu;plugins" TIMEOUT 60)

# 同一生产实现按关闭宏独立编译、链接；不以 enabled RuntimeCore 冒充关闭路径。
add_executable(ForestProfilerDisabledContract
    ${FOREST_PROFILER_DISABLED_TEST_SOURCES}
    Source/EngineCore/Util/VansProfiler.cpp
    Source/EngineCore/Util/VansProfiler.Export.cpp
    Source/EngineCore/RenderCore/VulkanCore/VansGpuProfiler.cpp
    Source/EngineCore/EditorCore/Windows/VansProfilerWindow.cpp
)
forest_apply_common_settings(ForestProfilerDisabledContract)
target_compile_definitions(ForestProfilerDisabledContract PRIVATE VANS_PROFILER_ENABLED=0)
target_include_directories(ForestProfilerDisabledContract PRIVATE "$<TARGET_PROPERTY:ForestExternalImGui,INTERFACE_INCLUDE_DIRECTORIES>")
add_test(NAME ForestProfilerDisabledContract COMMAND ForestProfilerDisabledContract)
set_tests_properties(ForestProfilerDisabledContract PROPERTIES LABELS "contract;cpu;profiler" TIMEOUT 30)

add_custom_target(ForestGamePackageBinaries
    DEPENDS
        ForestRuntime
        ForestGameLauncher
)

add_custom_target(ForestEngineComplete ALL
    DEPENDS
        ForestEditor
        ForestPackageTool
        ForestAssetTool
        ForestGamePackageBinaries
        ForestContractTests
        ForestProfilerDisabledContract
)
