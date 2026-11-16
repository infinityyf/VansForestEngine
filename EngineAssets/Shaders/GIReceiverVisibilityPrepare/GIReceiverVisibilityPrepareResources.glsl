#include "../GI/GIRegionCapacity.h"
#include "../Common/Common.glsl"
#include "../SSGI/SSGISurface.glsl"
#include "../GI/GIReceiverVisibilityData.glsl"
#include "../GI/GIProbeStateData.glsl"

layout(set=1,binding=0) uniform sampler2D inputPosition;
layout(set=1,binding=1) uniform sampler2D inputNormal;
layout(set=1,binding=2) uniform sampler2D inputMaterial;
layout(set=1,binding=3) uniform sampler2D inputMotion;
layout(set=1,binding=16) uniform sampler2D previousSurfaces[2];
struct Region { vec4 minimum; vec4 sizeBias; vec4 trace; vec4 countsPriority; };
layout(set=1,binding=4) uniform Info { vec4 screenSize; vec4 regionInfo; Region regions[GI_MAX_REGION_COUNT]; vec4 debug; };
#define GI_LAYOUT_SET 1
#define GI_LAYOUT_BINDING 6
#include "../GI/GIProbeLayoutData.glsl"
layout(set=1,binding=7,std430) readonly buffer State { GIProbeState states[]; } currentStates[GI_MAX_REGION_COUNT];
layout(set=1,binding=8,std430) readonly buffer PreviousState { GIProbeState states[]; } previousStates[GI_MAX_REGION_COUNT];
#define GI_LOAD_PROBE_STATE_AT_ADDRESS(r,p) currentStates[nonuniformEXT(r)].states[p]
#define GI_RECEIVER_BIAS_BINDING 15
#include "../GIReceiverBias/GIReceiverBiasCommon.glsl"
#define GI_RECEIVER_VISIBILITY_PREPARE
#include "../GI/GIProbeCommon.glsl"
layout(set=1,binding=9,std430) readonly buffer History { uvec4 historyHeader; GIReceiverVisibilityRecord history[]; };
layout(set=1,binding=10,std430) buffer Output { uvec4 outputHeader; GIReceiverVisibilityRecord records[]; };
layout(set=1,binding=11,std430) buffer Work { uvec4 counters; uvec2 tasks[]; };
layout(push_constant) uniform Params { uvec4 frame; vec4 jitter; };
layout(set=1,binding=12,std430) readonly buffer Anchors { uint anchors[]; };
#include "../GI/GIReceiverVisibilityReuse.glsl"
