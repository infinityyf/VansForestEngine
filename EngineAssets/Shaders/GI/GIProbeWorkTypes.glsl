#ifndef GI_PROBE_WORK_TYPES_GLSL
#define GI_PROBE_WORK_TYPES_GLSL
const uint GI_WORK_RESET_GEOMETRY=1u,GI_WORK_REUSE_GEOMETRY=2u,GI_WORK_DEFERRED=4u;
const uint GI_WORK_STARTUP=8u;
// Set by queue admission after residency and the support envelope are final.
// The mapped slot, input serial, frustum and target offset stay fixed through atlas update.
const uint GI_WORK_SUPPORT_VALIDATED=16u;
// Keep the much larger candidate list compact. Only admitted work carries light samples.
struct GIProbeSchedule { uvec4 scheduling;uvec4 service; };
struct GIProbeWorkEntry { uvec4 scheduling;uvec4 service;uvec4 emitters[2]; };
#endif
