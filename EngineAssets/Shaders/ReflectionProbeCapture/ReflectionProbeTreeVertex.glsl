#include "ReflectionProbeCaptureCamera.glsl"
#include "ReflectionProbeTreeDraw.glsl"
#include "../Tree/TreeInstance.glsl"

layout(std430, set = 2, binding = 0) readonly buffer TreeInstances
{
    TreeInstanceGPU instances[];
};
