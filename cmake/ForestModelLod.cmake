# 固定源码随仓库交付，不在配置或运行时联网。依赖只属于编辑器目标。
set(MESHOPT_BUILD_DEMO OFF)
set(MESHOPT_BUILD_GLTFPACK OFF)
set(MESHOPT_BUILD_SHARED_LIBS OFF)
set(MESHOPT_INSTALL OFF)
add_subdirectory(External/meshoptimizer EXCLUDE_FROM_ALL)
set(_model_lod_fingerprint "meshoptimizer-73583c335e541c139821d0de2bf5f12960a04941")
foreach(_input IN ITEMS
    Source/EngineCore/AuthoringCore/ModelLod/VansModelLodBuilder.cpp
    Source/EngineCore/AuthoringCore/ModelLod/VansModelLodGeometry.cpp
    Source/EngineCore/AuthoringCore/ModelLod/VansModelLodGlb.cpp
    Source/EngineCore/AuthoringCore/ModelLod/VansModelLodBuildData.h)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${_input}")
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${_input}" _hash)
    string(APPEND _model_lod_fingerprint ";${_hash}")
endforeach()
string(SHA256 _model_lod_fingerprint "${_model_lod_fingerprint}")
set_property(SOURCE Source/EngineCore/AuthoringCore/ModelLod/VansModelLodBuilder.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS "VANS_MODEL_LOD_COMPILER_FINGERPRINT=\"${_model_lod_fingerprint}\"")

set(_billboard_fingerprint "")
foreach(_input IN ITEMS
    Source/EngineCore/AuthoringCore/Pcg/VansPlantBillboardBuilder.cpp
    Source/EngineCore/RenderCore/GeometryCore/VansTriangleGeometryQuery.cpp
    Source/EngineCore/RenderCore/GeometryCore/VansTriangleGeometryQuery.h
    Source/EngineCore/AuthoringCore/ModelLod/VansModelLodGeometry.cpp
    Source/EngineCore/AuthoringCore/ModelLod/VansModelLodGlb.cpp
    Source/EngineCore/MaterialCore/VansDefaultMaterialTexture.h
    Source/EngineCore/MaterialCore/VansTreeLeafMaterialParameters.cpp)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${_input}")
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${_input}" _hash)
    string(APPEND _billboard_fingerprint ";${_hash}")
endforeach()
string(SHA256 _billboard_fingerprint "${_billboard_fingerprint}")
set_property(SOURCE Source/EngineCore/AuthoringCore/Pcg/VansPlantBillboardBuilder.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS "VANS_PLANT_BILLBOARD_COMPILER_FINGERPRINT=\"${_billboard_fingerprint}\"")
