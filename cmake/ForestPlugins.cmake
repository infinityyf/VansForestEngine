# Explicit build-time catalogue. A project selects a subset to load and package.
function(forest_add_plugin id)
    string(LENGTH "${id}" length)
    if(NOT id MATCHES "^[a-z][a-z0-9_]*$" OR length GREATER 48)
        message(FATAL_ERROR "Invalid Forest plugin ID: ${id}")
    endif()
    set(target "ForestPlugin_${id}")
    add_library(${target} MODULE ${ARGN})
    forest_apply_common_settings(${target})
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source/EngineCore/PluginCore")
    target_compile_definitions(${target} PRIVATE FOREST_PLUGIN_BUILD=1)
    set_target_properties(${target} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Plugins"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Plugins")
    add_dependencies(ForestPlugins ${target})
endfunction()

add_custom_target(ForestPlugins)
forest_add_plugin(websocket Source/Plugins/WebSocket/ForestWebSocket.cpp)
target_link_libraries(ForestPlugin_websocket PRIVATE winhttp)
foreach(consumer ForestRuntime ForestRuntimeCompact)
    add_dependencies(${consumer} ForestPlugins)
endforeach()
