# 直接使用生成器内容作为缓存依赖；没有人工格式版本或历史读取分支。
set(_spline_inputs
    Source/EngineCore/PcgCore/VansPcgSplineAsset.h
    Source/EngineCore/PcgCore/VansPcgSplineAsset.cpp
    Source/EngineCore/PcgCore/VansPcgSplineEvaluator.h
    Source/EngineCore/PcgCore/VansPcgSplineEvaluator.cpp
    Source/EngineCore/PcgCore/VansPcgSplineField.h
    Source/EngineCore/PcgCore/VansPcgSplineField.cpp
    Source/EngineCore/PcgCore/VansPcgRoadJunction.cpp
    Source/EngineCore/PcgCore/VansPcgRoadJunction.h
    Source/EngineCore/PcgCore/Storage/VansPcgSplineFieldStorage.cpp
    Source/EngineCore/RenderCore/PcgCore/VansPcgSplineFieldResources.cpp
    EngineAssets/Shaders/Common/PcgSplineFields.glsl
    EngineAssets/Shaders/Water/WaterGBuffer/water_prepass.frag
    EngineAssets/Shaders/Water/WaterGBuffer/water_prepass.vert)
set(_spline_content "${CMAKE_CXX_COMPILER_ID};${CMAKE_CXX_COMPILER_VERSION};${CMAKE_SYSTEM_PROCESSOR}")
foreach(_input IN LISTS _spline_inputs)
    set(_path "${CMAKE_CURRENT_SOURCE_DIR}/${_input}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_path}")
    file(SHA256 "${_path}" _hash)
    string(APPEND _spline_content "${_input}:${_hash};")
endforeach()
string(SHA256 _spline_fingerprint "${_spline_content}")
set_property(SOURCE Source/EngineCore/PcgCore/Storage/VansPcgSplineFieldStorage.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS "VANS_PCG_SPLINE_COMPILER_FINGERPRINT=\"${_spline_fingerprint}\"")
