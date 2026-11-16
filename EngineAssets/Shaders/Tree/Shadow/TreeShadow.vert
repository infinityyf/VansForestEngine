#version 450
#extension GL_GOOGLE_include_directive : require

#include "../../Lights/LightsData.glsl"
#include "../../Common/CameraData.glsl"
#include "../TreeWind.glsl"

layout(location = 0) in vec4 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec3 normal;
layout(location = 3) in vec4 tangentFrame;

layout(location = 0) out float shadowDepth;
layout(location = 1) out vec2 frag_uv;

#include "../TreeInstance.glsl"

layout(std430, set = 3, binding = 0) readonly buffer TreeInstances
{
    TreeInstanceGPU instances[];
};

layout(std430, set = 3, binding = 1) readonly buffer TreeVisibleIndices
{
    uint visibleIndices[];
};

layout(push_constant) uniform TreeShadowPC
{
    int materialIndex;
    int objectIndex;
    uint visibleOffset;
    int cascadeIndex;
    uint alphaTestEnabled;
    uint windBoneCount;
    float windFullDistance;
    float windExitDistance;
    float windWarmupSeconds;
    float alphaFootprintScale;
    uint padding1;
    uint padding2;
    vec4 windDirectionSpeed;
    vec4 previousWindDirectionSpeed;
    vec4 windPhase;
    vec4 previousWindPhase;
} pc;

void main()
{
    // 每级阴影独立的可见实例列表，不受主相机视锥和遮挡剔除影响。
    uint treeIndex = visibleIndices[pc.visibleOffset + gl_InstanceIndex];
    mat4 model = instances[treeIndex].modelMatrix;

    vec3 p=position.xyz,n=normal,t=tangentFrame.xyz;
    float phase=float(instances[treeIndex].randomSeed&0xffffu)/65536.;
    TreeWindDeform(p,n,t,uint(gl_VertexIndex),treeIndex,pc.windBoneCount,
        model,pc.windDirectionSpeed,pc.windPhase,phase,false,
        TreeWindDistanceGain(model[3].xyz,cameraPosition.xyz,pc.windFullDistance,pc.windExitDistance),
        pc.windWarmupSeconds);
    vec4 clipCoord = uDirectionLight.shadowMatrix[pc.cascadeIndex] * model * vec4(p,1);
    clipCoord.z = clipCoord.z * 0.5 + 0.5;
    gl_Position = clipCoord;
    shadowDepth = clipCoord.z;
    frag_uv = uv;
}
