cmake_minimum_required(VERSION 3.24)

project(ForestEngine LANGUAGES CXX)

option(
    FOREST_ENABLE_STREAMLINE_DLSS
    "Build and package the NVIDIA Streamline DLSS backend"
    ON
)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

option(FOREST_SHIPPING "Restrict player automation in Release builds" OFF)
option(FOREST_CLOTH_ENABLE_SIMD "Compile optional CPU cloth vector kernels" ON)
set_property(SOURCE Source/EngineCore/PhysicsCore/Cloth/VansClothCollision.cpp APPEND
    PROPERTY COMPILE_DEFINITIONS "FOREST_CLOTH_ENABLE_SIMD=$<BOOL:${FOREST_CLOTH_ENABLE_SIMD}>")
include(ForestBuildOptions)
include(ForestThirdParty)
include(ForestSourceGroups)

forest_collect_engine_sources()
# Keep CPU detection in the baseline translation unit. The vector kernel must
# never enable an extended ISA on the rest of the runtime or on Scalar builds.
set(forest_cloth_batch "${CMAKE_CURRENT_SOURCE_DIR}/Source/EngineCore/PhysicsCore/Cloth/VansClothContactAvx2.cpp")
if(FOREST_CLOTH_ENABLE_SIMD AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND
   MSVC_VERSION GREATER_EQUAL 1940 AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    set_property(SOURCE Source/EngineCore/PhysicsCore/Cloth/VansClothCollision.cpp
        Source/EngineCore/PhysicsCore/Cloth/VansClothMaterial.cpp
        Source/EngineCore/PhysicsCore/Cloth/VansClothWorld.cpp
        Source/Tests/ClothKernelContractTests.cpp APPEND PROPERTY COMPILE_DEFINITIONS FOREST_CLOTH_AVX2=1)
    set_property(SOURCE "${forest_cloth_batch}" APPEND PROPERTY COMPILE_OPTIONS /arch:AVX2 /fp:precise)
else()
    list(REMOVE_ITEM FOREST_RUNTIME_CORE_SOURCES "${forest_cloth_batch}")
endif()
unset(forest_cloth_batch)
add_subdirectory(Source/EngineCore/IOCore)
include(ForestRuntimeDependencies)
include(ForestPcgSplineCompiler)
include(ForestModelLod)

include(ForestEngineAssets)

include(ForestUI)

add_library(ForestRuntimeCommon STATIC
    ${FOREST_RUNTIME_CORE_SOURCES}
    External/RTXDI/Source/ReGIR.cpp
    External/RTXDI/Source/RISBufferSegmentAllocator.cpp
)
set_property(SOURCE External/RTXDI/Source/ReGIR.cpp External/RTXDI/Source/RISBufferSegmentAllocator.cpp
    Source/EngineCore/RenderCore/PathTracingCore/VansPathTracingLights.cpp
    Source/EngineCore/RenderCore/PathTracingCore/VansPathTracer.cpp Source/Tests/ShaderStageContractTests.cpp
    APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/External/RTXDI/Include")

forest_apply_common_settings(ForestRuntimeCommon)
forest_apply_source_groups(ForestRuntimeCommon)
if(MSVC)
    target_link_options(ForestRuntimeCommon INTERFACE "$<$<NOT:$<CONFIG:Debug>>:/DELAYLOAD:amd_fidelityfx_vk.dll>")
    target_link_libraries(ForestRuntimeCommon INTERFACE delayimp "${FOREST_EXTERNAL_DIR}/NRD/Lib/NRD.lib"
        "${FOREST_EXTERNAL_DIR}/NRC/Lib/x64/NRC_Vulkan.lib")
endif()

target_link_libraries(ForestRuntimeCommon
    PRIVATE ForestZstd
    PUBLIC
        Forest::IOCore
        ForestUICore
        imm32
        comctl32
        ForestThirdParty
        "$<$<CONFIG:Debug>:${FOREST_EXTERNAL_DIR}/Graphics/Vulkan/1.4.321.1/Lib/spirv-cross-cored.lib>"
        "$<$<NOT:$<CONFIG:Debug>>:${FOREST_EXTERNAL_DIR}/Graphics/Vulkan/1.4.321.1/Lib/spirv-cross-core.lib>"
)

# 完整工具链与精简播放器共用同一份引擎代码。只在最终链接时选择后端。
add_library(ForestRuntimeCore STATIC ${FOREST_UPSCALER_BACKEND_SOURCES} ${FOREST_MEDIA_FULL_SOURCES})
add_library(Forest::RuntimeCore ALIAS ForestRuntimeCore)
forest_apply_common_settings(ForestRuntimeCore)
forest_apply_source_groups(ForestRuntimeCore)
target_link_libraries(ForestRuntimeCore PUBLIC ForestRuntimeCommon ForestStreamline avformat avcodec swscale)

add_library(ForestUIAuthoring STATIC ${FOREST_UI_AUTHORING_SOURCES})
forest_apply_common_settings(ForestUIAuthoring)
target_link_libraries(ForestUIAuthoring PUBLIC ForestUICompiler ForestRuntimeCore)

add_library(ForestPackagingCore STATIC
    ${FOREST_PACKAGING_CORE_SOURCES}
)
add_library(Forest::PackagingCore ALIAS ForestPackagingCore)

forest_apply_common_settings(ForestPackagingCore)
forest_apply_source_groups(ForestPackagingCore)
target_include_directories(ForestPackagingCore PRIVATE "${FOREST_ENGINE_ASSET_GENERATED_DIR}")

target_link_libraries(ForestPackagingCore
    PRIVATE ForestZstd Version Dbghelp Ole32
    PUBLIC
        ForestUIAuthoring
        ForestRuntimeCore
)

add_library(ForestAssetAuthoring STATIC
    ${FOREST_ASSET_AUTHORING_SOURCES}
)
forest_apply_common_settings(ForestAssetAuthoring)
forest_apply_source_groups(ForestAssetAuthoring)
target_link_libraries(ForestAssetAuthoring
    PUBLIC
        ForestUIAuthoring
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

target_link_libraries(ForestEditor
    PRIVATE
        ForestEditorCore
)

add_dependencies(ForestEditor ForestEngineBuiltInAssets)

add_executable(ForestPackageTool
    Source/Application/ForestPackageToolEntry.cpp
)

forest_apply_common_settings(ForestPackageTool)

target_compile_definitions(ForestPackageTool
    PRIVATE
        FOREST_ENGINE_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(ForestPackageTool
    PRIVATE
        ForestPackagingCore
)

add_executable(ForestAssetTool
    Source/Application/ForestAssetToolEntry.cpp
)

forest_apply_common_settings(ForestAssetTool)

target_link_libraries(ForestAssetTool
    PRIVATE
        ForestAssetAuthoring
)

add_dependencies(ForestAssetTool ForestRuntimeFiles)

add_executable(ForestGameLauncher
    Source/Application/ForestGameLauncherEntry.cpp
    Source/Application/ForestGameLauncher.manifest
)

forest_apply_common_settings(ForestGameLauncher)

add_dependencies(ForestGameLauncher ForestRuntimeFiles)

# dr_flac 0.13.5, mackron/dr_libs dfbebc36e7a17a0f9511798c1bd77d96f0e74413 (MIT-0).
file(SHA256 "${FOREST_EXTERNAL_DIR}/dr_flac/dr_flac.h" dr_flac_hash)
if(NOT dr_flac_hash STREQUAL "bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546")
    message(FATAL_ERROR "Unexpected dr_flac source checksum")
endif()

add_library(ForestRuntime SHARED ${FOREST_RUNTIME_EXPORT_SOURCES})
target_link_libraries(ForestRuntime PRIVATE ForestRuntimeCore)
add_library(ForestCookedAudio STATIC ${FOREST_MEDIA_FLAC_SOURCES})
forest_apply_common_settings(ForestCookedAudio)
target_include_directories(ForestCookedAudio PRIVATE "${FOREST_EXTERNAL_DIR}/dr_flac")
target_link_libraries(ForestCookedAudio PRIVATE ForestThirdParty Forest::IOCore)
add_library(ForestRuntimeCompact SHARED ${FOREST_RUNTIME_EXPORT_SOURCES} ${FOREST_UPSCALER_BACKEND_SOURCES})
target_link_libraries(ForestRuntimeCompact PRIVATE ForestRuntimeCommon ForestCookedAudio)
foreach(runtime ForestRuntime ForestRuntimeCompact)
    target_sources(${runtime} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/${runtime}Dependencies-$<CONFIG>.rc")
    forest_apply_common_settings(${runtime})
    target_compile_definitions(${runtime} PRIVATE FOREST_RUNTIME_EXPORTS=1)
    add_dependencies(${runtime} ForestRuntimeFiles)
endforeach()

enable_testing()
foreach(mode Full Compact)
    add_executable(ForestCookedAudio${mode}Test ${FOREST_COOKED_AUDIO_TEST_SOURCES})
    forest_apply_common_settings(ForestCookedAudio${mode}Test)
    add_dependencies(ForestCookedAudio${mode}Test ForestRuntimeFiles)
endforeach()
target_link_libraries(ForestCookedAudioFullTest PRIVATE ForestRuntimeCore)
target_link_libraries(ForestCookedAudioCompactTest PRIVATE ForestRuntimeCommon ForestCookedAudio)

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
    # Authoring tools pull renderer objects into the link before dead-code elimination.
    foreach(target ForestEditor ForestRuntime ForestRuntimeCompact ForestContractTests ForestAssetTool ForestPackageTool)
        target_link_options(${target} PRIVATE /DELAYLOAD:NRD.dll /DELAYLOAD:NRC_Vulkan.dll)
    endforeach()
endif()
add_dependencies(ForestContractTests ForestRuntimeFiles ForestEngineBuiltInAssets)
include(cmake/ForestCTestRegistry.cmake)
forest_register_contract_tests(ForestContractTests)
include(ForestPlugins)
add_executable(ForestPluginContractTests ${FOREST_PLUGIN_TEST_SOURCES})
forest_apply_common_settings(ForestPluginContractTests)
target_link_libraries(ForestPluginContractTests PRIVATE ForestRuntimeCore)
add_dependencies(ForestPluginContractTests ForestPlugins)
add_dependencies(ForestContractTests ForestPluginContractTests ForestCookedAudioFullTest ForestCookedAudioCompactTest)
add_test(NAME ForestPluginContractTests COMMAND python
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/Tests/Fixtures/Plugins/loopback.py"
    "$<TARGET_FILE:ForestPluginContractTests>")
set_tests_properties(ForestPluginContractTests PROPERTIES LABELS "contract;cpu;plugins;acceptance" TIMEOUT 60)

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

if(FOREST_SHIPPING)
    target_link_options(ForestGameLauncher PRIVATE "$<$<CONFIG:Release>:/SUBSYSTEM:WINDOWS;/ENTRY:mainCRTStartup>")
    # Shipping starts at the package root, before the app-local CRT directory is available.
    set_property(TARGET ForestGameLauncher PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    set(product "ForestGame")
    set(launcher_filename "ForestGameLauncher.exe")
    set(engine "0.1.0")
    set(icon "")
    if(FOREST_PRODUCT_PROJECT)
        set(config "${FOREST_PRODUCT_PROJECT}/ForestProject.json")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${config}")
        file(READ "${config}" json)
        string(JSON product GET "${json}" projectName)
        if(product STREQUAL "" OR product MATCHES "[\"\\\\\r\n]")
            message(FATAL_ERROR "Invalid projectName for Windows resources")
        endif()
        set(launcher_filename "${product}.exe")
        string(JSON version ERROR_VARIABLE missing GET "${json}" engineVersion)
        if(NOT missing AND NOT version STREQUAL "" AND NOT version MATCHES "[\"\\\\\r\n]")
            set(engine "${version}")
        endif()
    endif()
    if(FOREST_PRODUCT_ICON)
        if(FOREST_PRODUCT_PROJECT)
            file(REAL_PATH "${FOREST_PRODUCT_ICON}" path BASE_DIRECTORY "${FOREST_PRODUCT_PROJECT}")
            cmake_path(IS_PREFIX FOREST_PRODUCT_PROJECT "${path}" NORMALIZE inside)
            if(NOT inside)
                message(FATAL_ERROR "Product icon must be inside the project")
            endif()
        else()
            file(REAL_PATH "${FOREST_PRODUCT_ICON}" path)
        endif()
        if(NOT EXISTS "${path}" OR IS_DIRECTORY "${path}" OR NOT path MATCHES "\\.[iI][cC][oO]$")
            message(FATAL_ERROR "Product icon must be an existing .ico file")
        endif()
        set(icon "GLFW_ICON ICON \"${path}\"")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    endif()
    configure_file(Source/Application/ForestGameLauncher.rc.in ForestGameLauncher.rc @ONLY)
    target_sources(ForestGameLauncher PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/ForestGameLauncher.rc")
    foreach(player ForestGameLauncher ForestRuntime ForestRuntimeCompact ForestRuntimeCommon ForestRuntimeCore ForestPackagingCore)
        target_compile_definitions(${player} PRIVATE "$<$<CONFIG:Release>:FOREST_SHIPPING;VANS_PROFILER_ENABLED=0>")
    endforeach()
endif()

add_custom_target(ForestGamePackageBinaries
    DEPENDS
        ForestRuntime
        ForestRuntimeCompact
        ForestGameLauncher
)

# CLI 和编辑器均可直接发起项目打包，单独构建任一入口时也要提供匹配的播放器。
add_dependencies(ForestPackageTool ForestGamePackageBinaries)
add_dependencies(ForestEditor ForestGamePackageBinaries)

add_custom_target(ForestEngineComplete ALL
    DEPENDS
        ForestEditor
        ForestPackageTool
        ForestAssetTool
        ForestContractTests
        ForestUIContractTests
        ForestProfilerDisabledContract
)
