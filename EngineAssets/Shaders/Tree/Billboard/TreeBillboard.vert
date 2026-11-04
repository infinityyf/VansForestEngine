#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../Common/CameraData.glsl"
#include "../TreeLodState.glsl"
#include "../TreeBillboardViews.glsl"
layout(location=0) in vec4 position;
layout(location=1) in vec2 uv;
layout(location=0) out vec2 tileUV;
layout(location=1) flat out uint tileIndex;
layout(location=2) out vec3 position_world;
layout(location=3) out vec4 current_clip;
layout(location=4) out vec4 previous_clip;
layout(location=5) flat out mat3 normalMatrix;
layout(location=8) flat out float temporalHint;
layout(std430,set=3,binding=7) readonly buffer TreeLodStates {TreeLodState lodStates[];};
#include "../TreeInstance.glsl"
layout(std430,set=3,binding=0) readonly buffer TreeInstances {TreeInstanceGPU instances[];};
layout(std430,set=3,binding=1) readonly buffer TreeVisibleIndices {uint visibleIndices[];};
layout(push_constant) uniform TreeDrawPC {
    int materialIndex,objectIndex;uint visibleOffset,alphaTestEnabled,windBoneCount;
    float windFullDistance,windExitDistance,windWarmupSeconds;
    vec4 windDirectionSpeed,previousWindDirectionSpeed,windPhase,previousWindPhase;
    vec4 billboardAnchorRadius,billboardLayout;
} pc;
vec4 PlanePosition(mat4 model,vec3 camera,uint tile) {
    vec3 anchor=pc.billboardAnchorRadius.xyz;
    vec3 center=(model*vec4(anchor,1)).xyz;
    vec3 delta=camera-center;
    vec3 view=dot(delta,delta)>1.e-12?normalize(delta):vec3(0,0,1);
    mat3 captureBasis=TreeBillboardBasis(TreeBillboardDirection(tile));
    vec3 right=mat3(model)*captureBasis[0],up=mat3(model)*captureBasis[1];
    right-=view*dot(right,view);up-=view*dot(up,view);
    vec3 rootOffset=-mat3(model)*anchor;rootOffset-=view*dot(rootOffset,view);
    vec3 rootOnImage=right*dot(-anchor,captureBasis[0])+up*dot(-anchor,captureBasis[1]);
    // Root alignment is independent of the selected atlas view and instance calibration.
    return vec4(center+right*position.x+up*position.y+rootOffset-rootOnImage,1);
}
void main() {
    uint tree=visibleIndices[pc.visibleOffset+gl_InstanceIndex];
    mat4 model=instances[tree].modelMatrix;
    TreeLodState state=lodStates[tree];tileIndex=state.quality.z;
    uint previousTile=state.quality.w<TreeBillboardViewCount?state.quality.w:tileIndex;
    temporalHint=clamp(state.temporal.x/TreeLodTransitionSeconds,0.,1.);
    vec4 world=PlanePosition(model,cameraPosition.xyz,tileIndex);
    vec3 previousCamera=FrameIndex<1.?cameraPosition.xyz:inverse(LastViewMatrix)[3].xyz;
    vec4 previousWorld=PlanePosition(model,previousCamera,previousTile);
    normalMatrix=transpose(inverse(mat3(model)));
    tileUV=uv;position_world=world.xyz;
    current_clip=UnjitteredVPMatrix*world;previous_clip=LastUnjitteredVPMatrix*previousWorld;
    gl_Position=VPMatrix*world;
}
