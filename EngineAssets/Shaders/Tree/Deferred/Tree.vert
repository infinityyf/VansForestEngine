#version 450
#extension GL_GOOGLE_include_directive : require

#include "../../Common/CameraData.glsl"
#include "../TreeWind.glsl"
#include "../TreeLodState.glsl"

layout(location = 0) in vec4 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec3 normal;
layout(location = 3) in vec4 tangentFrame;

layout(location = 0) out vec2 frag_uv;
layout(location = 1) out vec3 normal_ws;
layout(location = 2) out vec3 tangent_ws;
layout(location = 3) out vec3 bitangent_ws;
layout(location = 4) out vec3 position_world;
layout(location=5) out vec4 current_clip;
layout(location=6) out vec4 previous_clip;
layout(location=7) flat out float temporalHint;
layout(std430,set=3,binding=7) readonly buffer TreeLodStates {TreeLodState lodStates[];};

#include "../TreeInstance.glsl"

layout(std430, set = 3, binding = 0) readonly buffer TreeInstances
{
    TreeInstanceGPU instances[];
};

layout(std430, set = 3, binding = 1) readonly buffer TreeVisibleIndices
{
    uint visibleIndices[];
};

layout(push_constant) uniform TreeDrawPC
{
    int materialIndex;
    int objectIndex;
    uint visibleOffset;
    uint alphaTestEnabled;
    uint windBoneCount;
    float windFullDistance;
    float windExitDistance;
    float windWarmupSeconds;
    vec4 windDirectionSpeed;
    vec4 previousWindDirectionSpeed;
    vec4 windPhase;
    vec4 previousWindPhase;
} pc;

void main()
{
    uint visibleIndex = pc.visibleOffset + gl_InstanceIndex;
    uint treeIndex = visibleIndices[visibleIndex];
    mat4 model = instances[treeIndex].modelMatrix;
    temporalHint=clamp(lodStates[treeIndex].temporal.x/TreeLodTransitionSeconds,0.,1.);

    float phase=float(instances[treeIndex].randomSeed&0xffffu)/65536.;
    vec3 localPosition=position.xyz,localNormal=normal,localTangent=tangentFrame.xyz;
    float amplitude=TreeWindDistanceGain(model[3].xyz,cameraPosition.xyz,pc.windFullDistance,pc.windExitDistance);
    float previousDistance=FrameIndex<1.?distance(model[3].xyz,cameraPosition.xyz):length((LastViewMatrix*model[3]).xyz);
    float previousAmplitude=1.-smoothstep(pc.windFullDistance,pc.windExitDistance,previousDistance);
    TreeWindDeform(localPosition,localNormal,localTangent,uint(gl_VertexIndex),treeIndex,pc.windBoneCount,
        model,pc.windDirectionSpeed,pc.windPhase,phase,false,amplitude,pc.windWarmupSeconds);
    vec4 worldPos=model*vec4(localPosition,1);
    vec3 previousPosition=position.xyz,previousNormal=normal,previousTangent=tangentFrame.xyz;
    TreeWindDeform(previousPosition,previousNormal,previousTangent,uint(gl_VertexIndex),treeIndex,pc.windBoneCount,
        model,pc.previousWindDirectionSpeed,pc.previousWindPhase,phase,true,previousAmplitude,pc.windWarmupSeconds);
    current_clip=UnjitteredVPMatrix*worldPos;
    previous_clip=LastUnjitteredVPMatrix*model*vec4(previousPosition,1);
    mat3 normalMatrix=transpose(inverse(mat3(model)));
    vec3 n=normalMatrix*localNormal;
    vec3 t=mat3(model)*localTangent;
    vec3 b=normalMatrix*cross(localNormal,localTangent)*(tangentFrame.w<0.?-1.:1.);
    normal_ws = dot(n, n) > 1e-8 ? normalize(n) : vec3(0.0, 1.0, 0.0);
    tangent_ws = dot(t, t) > 1e-8 ? normalize(t) : vec3(1.0, 0.0, 0.0);
    bitangent_ws = dot(b, b) > 1e-8 ? normalize(b) : normalize(cross(normal_ws, tangent_ws));

    frag_uv = uv;
    position_world = worldPos.xyz;
    gl_Position = VPMatrix * worldPos;
}
