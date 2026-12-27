# Shared distribution inputs. Scene-indexed built-ins are copied by the package builder.
set(FOREST_ENGINE_COMMON_ASSET_DIRECTORIES
    EngineAssets/GAF
    EngineAssets/Textures/VolumeCloud
)
set(FOREST_ENGINE_COMMON_ASSET_FILES
    EngineAssets/Textures/BRDFIntegralLUT.png
    EngineAssets/Textures/ClothBRDFLUT.png
    EngineAssets/Textures/SkinBSDFLUT.png
)

# The Editor also needs shader sources, its UI, and built-in scene asset inputs.
set(FOREST_EDITOR_ASSETS
    EngineAssets/UI
    ${FOREST_ENGINE_COMMON_ASSET_DIRECTORIES}
    ${FOREST_ENGINE_COMMON_ASSET_FILES}
    EngineAssets/Editor
    EngineAssets/Models/fullscreen.obj
    EngineAssets/Models/fullscreen.obj.meta
    EngineAssets/Models/plane.obj
    EngineAssets/Models/plane.obj.meta
    EngineAssets/Models/plane.mtl
    EngineAssets/Shaders
    External/RTXDI/Include
    External/NRD/Shaders
    External/NRC/Include
    External/SHARC/Include
    EngineAssets/Textures/Default
    EngineAssets/Textures/Water
    EngineAssets/Textures/Weather
)

set(FOREST_ENGINE_ASSET_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated")
set(runtime_asset_header "#pragma once\n\nnamespace Vans\n{\n")
foreach(kind IN ITEMS Directories Files)
    string(TOUPPER "${kind}" list_suffix)
    string(APPEND runtime_asset_header "inline constexpr const char* EngineCommonAsset${kind}[] = {\n")
    foreach(relative IN LISTS FOREST_ENGINE_COMMON_ASSET_${list_suffix})
        string(APPEND runtime_asset_header "    \"${relative}\",\n")
    endforeach()
    string(APPEND runtime_asset_header "};\n")
endforeach()
string(APPEND runtime_asset_header "}\n")
file(CONFIGURE
    OUTPUT "${FOREST_ENGINE_ASSET_GENERATED_DIR}/ForestEngineRuntimeAssets.h"
    CONTENT "${runtime_asset_header}"
    @ONLY
)

add_custom_target(ForestEngineBuiltInAssets
    COMMAND "${CMAKE_COMMAND}"
        "-DENGINE_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DENGINE_DESTINATION=${CMAKE_CURRENT_BINARY_DIR}"
        "-DENGINE_ASSETS=${FOREST_EDITOR_ASSETS}"
        -P "${CMAKE_CURRENT_LIST_DIR}/ForestStageEngineAssets.cmake"
    COMMENT "Staging ForestEngine built-in assets"
    VERBATIM
)
