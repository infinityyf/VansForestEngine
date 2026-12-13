# 每条记录同时驱动本机部署与打包清单，目标文件名由源文件名派生。
set(FOREST_RUNTIME_DEPENDENCIES
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysX_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXCommon_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXCooking_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXFoundation_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PVDRuntime_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/NoesisGUI/Bin/windows_x86_64/Noesis.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avcodec-61.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avformat-61.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avutil-59.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/swresample-5.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/swscale-8.dll"
    "dll|${FOREST_EXTERNAL_DIR}/openal/bin/OpenAL32.dll"
    "dll|${FOREST_EXTERNAL_DIR}/NvCloth/bin/$<IF:$<CONFIG:Debug>,NvClothDEBUG_x64.dll,NvCloth_x64.dll>"
    "dll|${FOREST_EXTERNAL_DIR}/FidelityFX/PrebuiltSignedDLL/$<IF:$<CONFIG:Debug>,amd_fidelityfx_vkd.dll,amd_fidelityfx_vk.dll>"
    "dll|${FOREST_EXTERNAL_DIR}/assimp/build/bin/Release/assimp-vc143-mt.dll"
)

if(FOREST_ENABLE_STREAMLINE_DLSS)
    set(FOREST_STREAMLINE_FILES
        "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.interposer.dll"
        "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.common.dll"
        "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.dlss.dll"
        "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/nvngx_dlss.dll"
        "notice|${FOREST_EXTERNAL_DIR}/Streamline/license.txt|ThirdPartyLicenses/Streamline"
        "notice|${FOREST_EXTERNAL_DIR}/Streamline/3rd-party-licenses.md|ThirdPartyLicenses/Streamline"
        "notice|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/nvngx_dlss.license.txt|ThirdPartyLicenses/Streamline"
    )
    list(APPEND FOREST_RUNTIME_DEPENDENCIES ${FOREST_STREAMLINE_FILES})
endif()

# All six Windows targets share one directory per configuration. Give each output one producer.
function(forest_stage_runtime_file source destination)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/${destination}")
    add_custom_command(
        OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${source}" "${output}"
        DEPENDS "${source}"
        COMMENT "Deploying ${destination}"
        VERBATIM
    )
    list(APPEND FOREST_RUNTIME_OUTPUTS "${output}")
    set(FOREST_RUNTIME_OUTPUTS "${FOREST_RUNTIME_OUTPUTS}" PARENT_SCOPE)
endfunction()

set(FOREST_RUNTIME_OUTPUTS)
set(FOREST_RUNTIME_DEPENDENCY_MANIFEST_ENTRIES)
foreach(dependency IN LISTS FOREST_RUNTIME_DEPENDENCIES)
    string(REPLACE "|" ";" fields "${dependency}")
    list(GET fields 0 kind)
    list(GET fields 1 source)
    if(dependency IN_LIST FOREST_STREAMLINE_FILES AND NOT EXISTS "${source}")
        message(FATAL_ERROR "FOREST_ENABLE_STREAMLINE_DLSS=ON requires the fixed Streamline SDK file: ${source}")
    endif()
    get_filename_component(destination "${source}" NAME)
    list(LENGTH fields field_count)
    if(field_count EQUAL 3)
        list(GET fields 2 destination_dir)
        set(destination "${destination_dir}/${destination}")
    endif()
    forest_stage_runtime_file("${source}" "${destination}")
    list(APPEND FOREST_RUNTIME_DEPENDENCY_MANIFEST_ENTRIES "${kind}|${destination}")
endforeach()

list(JOIN FOREST_RUNTIME_DEPENDENCY_MANIFEST_ENTRIES "\n" FOREST_RUNTIME_DEPENDENCY_MANIFEST_CONTENT)
set(FOREST_RUNTIME_MANIFEST "${CMAKE_BINARY_DIR}/ForestRuntimeDependencies-$<CONFIG>.txt")
file(GENERATE
    OUTPUT "${FOREST_RUNTIME_MANIFEST}"
    CONTENT "# ForestEngine runtime dependency manifest. Generated from cmake/ForestRuntimeDependencies.cmake.\n${FOREST_RUNTIME_DEPENDENCY_MANIFEST_CONTENT}\n"
)
forest_stage_runtime_file("${FOREST_RUNTIME_MANIFEST}" "ForestRuntimeDependencies.txt")
add_custom_target(ForestRuntimeFiles DEPENDS ${FOREST_RUNTIME_OUTPUTS})
