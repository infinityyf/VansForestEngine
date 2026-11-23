# 每条记录同时驱动本机部署与打包清单，目标文件名由源文件名派生。
set(FOREST_RUNTIME_DEPENDENCIES
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/$<IF:$<CONFIG:Debug>,freeglutd.dll,freeglut.dll>"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysX_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXCommon_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXCooking_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXFoundation_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PVDRuntime_64.dll"
    "dll|${FOREST_EXTERNAL_DIR}/NoesisGUI/Bin/windows_x86_64/Noesis.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avcodec-61.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avdevice-61.dll"
    "dll|${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avfilter-10.dll"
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
    list(APPEND FOREST_RUNTIME_DEPENDENCIES
        "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.interposer.dll"
        "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.common.dll"
        "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.dlss.dll"
        "dll|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/nvngx_dlss.dll"
        "notice|${FOREST_EXTERNAL_DIR}/Streamline/license.txt|ThirdPartyLicenses/Streamline"
        "notice|${FOREST_EXTERNAL_DIR}/Streamline/3rd-party-licenses.md|ThirdPartyLicenses/Streamline"
        "notice|${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/nvngx_dlss.license.txt|ThirdPartyLicenses/Streamline"
    )
endif()

function(forest_decode_runtime_dependency dependency kind_out source_out destination_out)
    string(REPLACE "|" ";" fields "${dependency}")
    list(GET fields 0 kind)
    list(GET fields 1 source)
    get_filename_component(destination "${source}" NAME)
    list(LENGTH fields field_count)
    if(field_count EQUAL 3)
        list(GET fields 2 destination_dir)
        set(destination "${destination_dir}/${destination}")
    endif()
    set(${kind_out} "${kind}" PARENT_SCOPE)
    set(${source_out} "${source}" PARENT_SCOPE)
    set(${destination_out} "${destination}" PARENT_SCOPE)
endfunction()

set(FOREST_RUNTIME_DEPENDENCY_MANIFEST_ENTRIES)
foreach(dependency IN LISTS FOREST_RUNTIME_DEPENDENCIES)
    forest_decode_runtime_dependency("${dependency}" kind source destination)
    list(APPEND FOREST_RUNTIME_DEPENDENCY_MANIFEST_ENTRIES "${kind}|${destination}")
endforeach()

list(JOIN FOREST_RUNTIME_DEPENDENCY_MANIFEST_ENTRIES "\n" FOREST_RUNTIME_DEPENDENCY_MANIFEST_CONTENT)
file(GENERATE
    OUTPUT "${CMAKE_BINARY_DIR}/ForestRuntimeDependencies-$<CONFIG>.txt"
    CONTENT "# ForestEngine runtime dependency manifest. Generated from cmake/ForestRuntimeDependencies.cmake.\n${FOREST_RUNTIME_DEPENDENCY_MANIFEST_CONTENT}\n"
)

function(forest_copy_runtime_dlls target_name)
    set(copy_commands)
    set(destination_dirs)
    foreach(dependency IN LISTS FOREST_RUNTIME_DEPENDENCIES)
        forest_decode_runtime_dependency("${dependency}" kind source destination)
        get_filename_component(destination_dir "${destination}" DIRECTORY)
        if(destination_dir)
            list(APPEND destination_dirs "$<TARGET_FILE_DIR:${target_name}>/${destination_dir}")
        endif()
        list(APPEND copy_commands
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${source}" "$<TARGET_FILE_DIR:${target_name}>/${destination}"
        )
    endforeach()

    list(REMOVE_DUPLICATES destination_dirs)
    set(prepare_directories)
    if(destination_dirs)
        set(prepare_directories COMMAND ${CMAKE_COMMAND} -E make_directory ${destination_dirs})
    endif()
    add_custom_command(TARGET ${target_name} POST_BUILD
        ${prepare_directories}
        ${copy_commands}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_BINARY_DIR}/ForestRuntimeDependencies-$<CONFIG>.txt"
            "$<TARGET_FILE_DIR:${target_name}>/ForestRuntimeDependencies.txt"
        COMMENT "Copying declared ForestEngine runtime dependencies"
        VERBATIM
    )
endfunction()
