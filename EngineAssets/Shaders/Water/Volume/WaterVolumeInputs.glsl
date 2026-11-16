#ifndef WATER_VOLUME_INPUTS_GLSL
#define WATER_VOLUME_INPUTS_GLSL
#include "../../Common/CameraData.glsl"
#include "../water_screen_common.glsl"
#include "../PBRWater/pbr_water_bsdf.glsl"
#include "../PBRWater/pbr_water_volume_transport.glsl"
#define VANS_WORLD_SHADOW_RECEIVER
#include "../../Lights/LightsData.glsl"


layout(set = 1, binding = 0) uniform sampler2D waterGBufNormal;
layout(set = 1, binding = 1) uniform sampler2D waterGBufPosDepth;
layout(set = 1, binding = 2) uniform sampler2D waterGBufScatter;
layout(set = 1, binding = 3) uniform sampler2D waterGBufAbsorption;
layout(set = 1, binding = 4) uniform sampler2D thicknessMap;
layout(set = 1, binding = 5) uniform sampler2D sceneGBuf2;
layout(set = 1, binding = 6) uniform sampler2D refractionData;

#define PBR_WATER_PARAMS_SET 1
#define PBR_WATER_PARAMS_BINDING 7
#define PBR_WATER_PARAMS_INSTANCE params
#include "../PBRWater/pbr_water_params.glsl"

layout(set = 1, binding = 11) uniform sampler2D waterBackgroundPyramid;
layout(set = 1, binding = 12) uniform sampler2DArrayShadow cascadeShadowMap;


#endif
