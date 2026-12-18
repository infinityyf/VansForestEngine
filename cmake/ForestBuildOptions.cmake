include_guard(GLOBAL)

if(NOT WIN32)
    message(FATAL_ERROR "ForestEngine currently supports the Windows x64 toolchain only.")
endif()

function(forest_apply_common_settings target_name)
    target_compile_features(${target_name} PUBLIC cxx_std_17)

    if(MSVC)
        get_target_property(forest_target_type ${target_name} TYPE)
        if(FOREST_SHIPPING)
            target_compile_options(${target_name} PRIVATE "$<$<CONFIG:Release>:/Zi>")
            if(forest_target_type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY)$")
                target_link_options(${target_name} PRIVATE
                    "$<$<CONFIG:Release>:/DEBUG:FULL;/INCREMENTAL:NO;/OPT:REF;/OPT:ICF;/PDBALTPATH:${target_name}.pdb>")
            endif()
        endif()
        if(forest_target_type STREQUAL "EXECUTABLE")
            target_sources(${target_name} PRIVATE
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Application/ForestWindowsApplication.manifest")
        endif()
        target_compile_options(${target_name}
            PRIVATE
                /MP
                /GR
                /utf-8
        )
        target_compile_definitions(${target_name}
            PRIVATE
                _CRT_SECURE_NO_WARNINGS
                NOMINMAX
        )
    endif()

    set_target_properties(${target_name}
        PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF
    )
endfunction()
