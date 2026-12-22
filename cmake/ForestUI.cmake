include_guard(GLOBAL)

add_library(ForestUIFormat STATIC ${FOREST_UI_FORMAT_SOURCES})
forest_apply_common_settings(ForestUIFormat)

add_library(ForestUICompiler STATIC ${FOREST_UI_COMPILER_SOURCES})
forest_apply_common_settings(ForestUICompiler)
target_link_libraries(ForestUICompiler PUBLIC ForestUIFormat PRIVATE xmllite shlwapi)

add_library(ForestUICore STATIC ${FOREST_UI_CORE_SOURCES})
forest_apply_common_settings(ForestUICore)
forest_apply_source_groups(ForestUICore)
target_link_libraries(ForestUICore PUBLIC ForestUIFormat PRIVATE dwrite windowscodecs ole32)

add_executable(ForestUIContractTests ${FOREST_UI_TEST_SOURCES})
forest_apply_common_settings(ForestUIContractTests)
target_link_libraries(ForestUIContractTests PRIVATE ForestUICompiler ForestUICore)
add_test(NAME ForestUIContractTests COMMAND ForestUIContractTests)
set_tests_properties(ForestUIContractTests PROPERTIES LABELS "contract;cpu;ui;acceptance" TIMEOUT 60)

if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    add_test(NAME ForestUIBuildBoundary
        COMMAND "${CMAKE_COMMAND}" "-DbuildRoot=${CMAKE_BINARY_DIR}" "-DtargetRoot=${CMAKE_CURRENT_BINARY_DIR}"
                "-Dconfiguration=$<CONFIG>" "-Doutput=$<TARGET_FILE_DIR:ForestRuntime>" "-Dlinker=${CMAKE_LINKER}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/Source/Tests/CheckForestUIBoundary.cmake")
    set_tests_properties(ForestUIBuildBoundary PROPERTIES LABELS "architecture;contract;cpu;ui" TIMEOUT 60)
endif()
