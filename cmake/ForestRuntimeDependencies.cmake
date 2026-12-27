get_target_property(forest_libuv_dir uv_a SOURCE_DIR)
# 每条记录同时驱动本机部署与打包清单，目标文件名由源文件名派生。
set(FOREST_RUNTIME_DEPENDENCIES
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysX_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXCommon_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXCooking_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXFoundation_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PVDRuntime_64.dll"
    "notice|${FOREST_EXTERNAL_DIR}/assimp/LICENSE|ThirdPartyLicenses/Assimp"
    "notice|${FOREST_LUA_DIR}/LICENSE|ThirdPartyLicenses/Lua"
    "notice|${forest_libuv_dir}/LICENSE|ThirdPartyLicenses/libuv"
    "notice|${FOREST_EXTERNAL_DIR}/libuv/LICENSE-components.txt|ThirdPartyLicenses/libuv"
    "notice|${FOREST_EXTERNAL_DIR}/VMA/LICENSE.txt|ThirdPartyLicenses/VMA"
    "notice|${FOREST_EXTERNAL_DIR}/json/LICENSE.MIT|ThirdPartyLicenses/nlohmann-json"
    "notice|${FOREST_EXTERNAL_DIR}/RecastNavigation/License.txt|ThirdPartyLicenses/RecastNavigation"
    "notice|${FOREST_EXTERNAL_DIR}/GUI/glfw-3.3.9/LICENSE.md|ThirdPartyLicenses/GLFW"
    "notice|${FOREST_ROOT}/EngineAssets/Shaders/GTAO/LICENSE.XeGTAO.txt|ThirdPartyLicenses/XeGTAO"
    "notice|${FOREST_EXTERNAL_DIR}/RTXDI/LICENSE.txt|ThirdPartyLicenses/RTXDI"
    "notice|${FOREST_EXTERNAL_DIR}/NRD/LICENSE.txt|ThirdPartyLicenses/NRD"
    "notice|${FOREST_EXTERNAL_DIR}/SHARC/License.md|ThirdPartyLicenses/SHARC"
    "notice|${FOREST_EXTERNAL_DIR}/NRC/License.md|ThirdPartyLicenses/NRC"
    "dll|${FOREST_EXTERNAL_DIR}/NRD/Bin/NRD.dll"
    "notice|${FOREST_EXTERNAL_DIR}/ffmpeg/COPYING.LGPLv3|ThirdPartyLicenses/FFmpeg"
    "notice|${FOREST_EXTERNAL_DIR}/ffmpeg/COPYING.GPLv3|ThirdPartyLicenses/FFmpeg"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avutil-59.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/swresample-5.dll"
    "dll|${FOREST_EXTERNAL_DIR}/openal/bin/OpenAL32.dll"
    "dll|${FOREST_EXTERNAL_DIR}/NvCloth/bin/$<IF:$<CONFIG:Debug>,NvClothDEBUG_x64.dll,NvCloth_x64.dll>"
    "dll|${FOREST_EXTERNAL_DIR}/FidelityFX/PrebuiltSignedDLL/$<IF:$<CONFIG:Debug>,amd_fidelityfx_vkd.dll,amd_fidelityfx_vk.dll>"
    "dll|${FOREST_EXTERNAL_DIR}/assimp/build/bin/Release/assimp-vc143-mt.dll"
)

set(FOREST_FULL_MEDIA_FILES
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avcodec-61.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avformat-61.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/swscale-8.dll"
)
list(APPEND FOREST_RUNTIME_DEPENDENCIES ${FOREST_FULL_MEDIA_FILES})

if(FOREST_SHIPPING AND MSVC)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
    include(InstallRequiredSystemLibraries)
    if(NOT CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
        message(FATAL_ERROR "Shipping needs the Visual C++ x64 redistributable files")
    endif()
    foreach(runtime IN LISTS CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
        list(APPEND FOREST_RUNTIME_DEPENDENCIES "dll|${runtime}")
    endforeach()
endif()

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
    # Keep SR-only installations usable. RR is available only with both SDK files.
    if(EXISTS "${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.dlss_d.dll" AND
       EXISTS "${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/nvngx_dlssd.dll")
        list(APPEND FOREST_STREAMLINE_FILES
            "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.dlss_d.dll"
            "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/nvngx_dlssd.dll")
    endif()
    # DLSS-G consumes Reflex + PCL even when the scene is reconstructed via RR.
    # Package the complete production set, never an incomplete feature.
    set(fg_dir "${FOREST_EXTERNAL_DIR}/Streamline/bin/x64")
    set(fg_modules sl.dlss_g.dll sl.reflex.dll sl.pcl.dll nvngx_dlssg.dll NvLowLatencyVk.dll)
    set(fg_complete TRUE)
    foreach(file IN LISTS fg_modules ITEMS reflex.license.txt)
        if(NOT EXISTS "${fg_dir}/${file}")
            set(fg_complete FALSE)
        endif()
    endforeach()
    if(fg_complete)
        foreach(file IN LISTS fg_modules)
            list(APPEND FOREST_STREAMLINE_FILES "dll|${fg_dir}/${file}")
        endforeach()
        list(APPEND FOREST_STREAMLINE_FILES "notice|${fg_dir}/reflex.license.txt|ThirdPartyLicenses/Streamline")
    else()
        message(STATUS "Streamline Frame Generation runtime incomplete, deploying without DLSS-G")
    endif()
    list(APPEND FOREST_RUNTIME_DEPENDENCIES ${FOREST_STREAMLINE_FILES})
endif()

# 所有 Windows 目标共用配置目录，每个部署文件只有一个生产者。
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
get_target_property(forest_zstd_includes ForestZstd INTERFACE_INCLUDE_DIRECTORIES)
forest_stage_runtime_file("${forest_zstd_includes}/../LICENSE" "Zstd-LICENSE.txt")
set(full_entries)
set(compact_entries)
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
    list(APPEND full_entries "${kind}|${destination}")
    if(NOT dependency IN_LIST FOREST_FULL_MEDIA_FILES AND NOT dependency IN_LIST FOREST_STREAMLINE_FILES)
        list(APPEND compact_entries "${kind}|${destination}")
    elseif(kind STREQUAL "dll")
        list(APPEND compact_entries "exclude|${destination}")
    endif()
endforeach()

# Only the opt-in target deploys CUDA. Pin both package lists to the same files.
file(READ "${FOREST_EXTERNAL_DIR}/NRC/ForestDependency.json" nrc_manifest)
string(JSON nrc_count LENGTH "${nrc_manifest}" files)
math(EXPR nrc_last "${nrc_count}-1")
foreach(index RANGE 0 ${nrc_last})
    string(JSON relative GET "${nrc_manifest}" files ${index} path)
    if(relative MATCHES "^Bin/x64/([A-Za-z0-9_.-]+[.]dll)$")
        list(APPEND nrc_sources "${FOREST_EXTERNAL_DIR}/NRC/${relative}")
        list(APPEND full_entries "nrc|NRC/${CMAKE_MATCH_1}")
        list(APPEND compact_entries "nrc|NRC/${CMAKE_MATCH_1}")
    endif()
endforeach()
add_custom_target(ForestNRCRuntime
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/NRC"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${nrc_sources} "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/NRC"
    VERBATIM)

function(forest_runtime_manifest name entries)
    list(JOIN ${entries} "\n" content)
    set(source "${CMAKE_BINARY_DIR}/${name}-$<CONFIG>.txt")
    set(flavor "$<$<AND:$<BOOL:${FOREST_SHIPPING}>,$<CONFIG:Release>>: Shipping>")
    file(GENERATE OUTPUT "${source}"
        CONTENT "# ${name} generated by ForestRuntimeDependencies.cmake${flavor}\n${content}\n")
    # 将同一份清单绑定至具体播放器，打包时拒绝混用过期的清单。
    string(SHA256 identity "${flavor}${content}")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${name}-$<CONFIG>.rc"
        CONTENT "// ${identity}\nFOREST_DEPENDENCIES RCDATA \"${source}\"\n")
    forest_stage_runtime_file("${source}" "${name}.txt")
    set(FOREST_RUNTIME_OUTPUTS "${FOREST_RUNTIME_OUTPUTS}" PARENT_SCOPE)
endfunction()
forest_runtime_manifest(ForestRuntimeDependencies full_entries)
forest_runtime_manifest(ForestRuntimeCompactDependencies compact_entries)
add_custom_target(ForestRuntimeFiles DEPENDS ${FOREST_RUNTIME_OUTPUTS})
