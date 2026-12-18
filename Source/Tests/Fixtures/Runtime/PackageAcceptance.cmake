# Bind only the caller's isolated package at test time, never a cached build path.
if(DEFINED ENV{FOREST_TEST_PACKAGE})
    add_test(ForestPackagedRuntime python -B "${CMAKE_CURRENT_LIST_DIR}/CheckRuntimeOwnership.py" "$ENV{FOREST_TEST_PACKAGE}" --acceptance)
    set_tests_properties(ForestPackagedRuntime PROPERTIES LABELS "distribution" RUN_SERIAL TRUE TIMEOUT 600
        FAIL_REGULAR_EXPRESSION "\\[ERROR\\];VUID-;Validation Error:;Faulted")
endif()
