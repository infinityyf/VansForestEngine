set(FOREST_RUNTIME_DEPENDENCY_SOURCES
    "${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/$<IF:$<CONFIG:Debug>,freeglutd.dll,freeglut.dll>"
    "${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysX_64.dll"
    "${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXCommon_64.dll"
    "${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXCooking_64.dll"
    "${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PhysXFoundation_64.dll"
    "${FOREST_EXTERNAL_DIR}/PhysX/bin/$<IF:$<CONFIG:Debug>,debug,release>/PVDRuntime_64.dll"
    "${FOREST_EXTERNAL_DIR}/NoesisGUI/Bin/windows_x86_64/Noesis.dll"
    "${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avcodec-61.dll"
    "${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avdevice-61.dll"
    "${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avfilter-10.dll"
    "${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avformat-61.dll"
    "${FOREST_EXTERNAL_DIR}/ffmpeg/bin/avutil-59.dll"
    "${FOREST_EXTERNAL_DIR}/ffmpeg/bin/swresample-5.dll"
    "${FOREST_EXTERNAL_DIR}/ffmpeg/bin/swscale-8.dll"
    "${FOREST_EXTERNAL_DIR}/openal/bin/OpenAL32.dll"
    "${FOREST_EXTERNAL_DIR}/NvCloth/bin/$<IF:$<CONFIG:Debug>,NvClothDEBUG_x64.dll,NvCloth_x64.dll>"
    "${FOREST_EXTERNAL_DIR}/FidelityFX/PrebuiltSignedDLL/$<IF:$<CONFIG:Debug>,amd_fidelityfx_vkd.dll,amd_fidelityfx_vk.dll>"
    "${FOREST_EXTERNAL_DIR}/assimp/build/bin/Release/assimp-vc143-mt.dll"
)

if(FOREST_ENABLE_STREAMLINE_DLSS)
    list(APPEND FOREST_RUNTIME_DEPENDENCY_SOURCES
        "${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.interposer.dll"
        "${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.common.dll"
        "${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/sl.dlss.dll"
        "${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/nvngx_dlss.dll"
    )
endif()

set(FOREST_RUNTIME_DEPENDENCY_MANIFEST_ENTRIES
    "dll|$<IF:$<CONFIG:Debug>,freeglutd.dll,freeglut.dll>"
    "dll|PhysX_64.dll"
    "dll|PhysXCommon_64.dll"
    "dll|PhysXCooking_64.dll"
    "dll|PhysXFoundation_64.dll"
    "dll|PVDRuntime_64.dll"
    "dll|Noesis.dll"
    "dll|avcodec-61.dll"
    "dll|avdevice-61.dll"
    "dll|avfilter-10.dll"
    "dll|avformat-61.dll"
    "dll|avutil-59.dll"
    "dll|swresample-5.dll"
    "dll|swscale-8.dll"
    "dll|OpenAL32.dll"
    "dll|$<IF:$<CONFIG:Debug>,NvClothDEBUG_x64.dll,NvCloth_x64.dll>"
    "dll|$<IF:$<CONFIG:Debug>,amd_fidelityfx_vkd.dll,amd_fidelityfx_vk.dll>"
    "dll|assimp-vc143-mt.dll"
)

if(FOREST_ENABLE_STREAMLINE_DLSS)
    list(APPEND FOREST_RUNTIME_DEPENDENCY_MANIFEST_ENTRIES
        "dll|sl.interposer.dll"
        "dll|sl.common.dll"
        "dll|sl.dlss.dll"
        "dll|nvngx_dlss.dll"
        "notice|ThirdPartyLicenses/Streamline/license.txt"
        "notice|ThirdPartyLicenses/Streamline/3rd-party-licenses.md"
        "notice|ThirdPartyLicenses/Streamline/nvngx_dlss.license.txt"
    )
endif()

list(JOIN FOREST_RUNTIME_DEPENDENCY_MANIFEST_ENTRIES "\n" FOREST_RUNTIME_DEPENDENCY_MANIFEST_CONTENT)
file(GENERATE
    OUTPUT "${CMAKE_BINARY_DIR}/ForestRuntimeDependencies-$<CONFIG>.txt"
    CONTENT "# ForestEngine runtime dependency manifest. Generated from cmake/ForestRuntimeDependencies.cmake.\n${FOREST_RUNTIME_DEPENDENCY_MANIFEST_CONTENT}\n"
)

function(forest_copy_runtime_dlls target_name)
    set(copy_commands)
    foreach(runtime_dependency IN LISTS FOREST_RUNTIME_DEPENDENCY_SOURCES)
        list(APPEND copy_commands
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${runtime_dependency}"
                "$<TARGET_FILE_DIR:${target_name}>"
        )
    endforeach()

    set(streamline_notice_copy_commands)
    if(FOREST_ENABLE_STREAMLINE_DLSS)
        list(APPEND streamline_notice_copy_commands
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${target_name}>/ThirdPartyLicenses/Streamline"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${FOREST_EXTERNAL_DIR}/Streamline/license.txt"
                "${FOREST_EXTERNAL_DIR}/Streamline/3rd-party-licenses.md"
                "${FOREST_EXTERNAL_DIR}/Streamline/bin/x64/nvngx_dlss.license.txt"
                "$<TARGET_FILE_DIR:${target_name}>/ThirdPartyLicenses/Streamline"
        )
    endif()

    add_custom_command(TARGET ${target_name} POST_BUILD
        ${copy_commands}
        ${streamline_notice_copy_commands}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_BINARY_DIR}/ForestRuntimeDependencies-$<CONFIG>.txt"
            "$<TARGET_FILE_DIR:${target_name}>/ForestRuntimeDependencies.txt"
        COMMENT "Copying declared ForestEngine runtime DLL dependencies"
        VERBATIM
    )
endfunction()
