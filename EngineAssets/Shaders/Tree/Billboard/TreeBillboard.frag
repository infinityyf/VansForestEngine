#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "../../Common/CameraData.glsl"
#include "../../Common/MotionVector.glsl"
#include "../../Common/OpaqueTemporalHint.glsl"
#include "../../BRDF/BRDFData.glsl"
#include "../../Lights/LightsData.glsl"
layout(location=0) in vec2 tileUV;
layout(location=1) flat in uint tileIndex;
layout(location=2) in vec3 position_world;
layout(location=3) in vec4 current_clip;
layout(location=4) in vec4 previous_clip;
layout(location=5) flat in mat3 normalMatrix;
layout(location=8) flat in float temporalHint;
layout(set=0,binding=50) uniform sampler2D globalPBRTextures[];
layout(set=3,binding=8) uniform sampler2D visibilityPositive;
layout(set=3,binding=9) uniform sampler2D visibilityNegative;
layout(push_constant) uniform TreeDrawPC {
    int materialIndex,objectIndex;uint visibleOffset,alphaTestEnabled,windBoneCount;
    float windFullDistance,windExitDistance,windWarmupSeconds;
    vec4 windDirectionSpeed,previousWindDirectionSpeed,windPhase,previousWindPhase;
    vec4 billboardAnchorRadius,billboardLayout;
} pc;
layout(location=0) out vec4 outNormal;
layout(location=1) out vec4 outGBuffer0;
layout(location=2) out vec4 outGBuffer1;
layout(location=3) out vec4 outGBuffer2;
layout(location=4) out vec2 outMotionVector;
layout(location=5) out float outTreeLocalVisibility;
void main() {
    int materialIndex=nonuniformEXT(pc.materialIndex);
    vec2 grid=pc.billboardLayout.zw;
    vec2 tilePixels=vec2(textureSize(globalPBRTextures[materialIndex*5],0))/grid;
    vec2 tileOrigin=vec2(tileIndex%uint(grid.x),tileIndex/uint(grid.x));
    // Stop before a mip footprint can touch an adjacent atlas view.
    vec2 dx=dFdx(tileUV)*tilePixels,dy=dFdy(tileUV)*tilePixels;
    float mip=clamp(.5*log2(max(max(dot(dx,dx),dot(dy,dy)),1.e-8))+MaterialMipBias,0.,log2(min(tilePixels.x,tilePixels.y)/16.));
    float margin=exp2(mip)*.5;
    vec2 sampleUV=(tileOrigin+clamp(tileUV,vec2(margin)/tilePixels,1.-vec2(margin)/tilePixels))/grid;
    vec4 color=textureLod(globalPBRTextures[materialIndex*5],sampleUV,mip);
    if(color.a<.5)discard;
    PublishOpaqueTemporalHint(temporalHint);
    vec4 normalCoverage=textureLod(globalPBRTextures[materialIndex*5+1],sampleUV,mip);
    vec3 normalOS=normalCoverage.xyz*2.-1.;
    // 材质在烘焙时预乘原始覆盖率；不能使用经过 Alpha 阈值重标定的颜色图 A 来除。
    vec4 surface=clamp(textureLod(globalPBRTextures[materialIndex*5+2],sampleUV,mip)/max(normalCoverage.a,1./255.),0.,1.);
    vec2 visibilityTilePixels=vec2(textureSize(visibilityPositive,0))/grid;
    float visibilityMip=clamp(mip+log2(visibilityTilePixels.x/tilePixels.x),0.,log2(visibilityTilePixels.x/4.));
    float visibilityMargin=exp2(visibilityMip)*.5;
    vec2 visibilityUV=(tileOrigin+clamp(tileUV,vec2(visibilityMargin)/visibilityTilePixels,1.-vec2(visibilityMargin)/visibilityTilePixels))/grid;
    vec3 positive=textureLod(visibilityPositive,visibilityUV,visibilityMip).rgb;
    vec3 negative=textureLod(visibilityNegative,visibilityUV,visibilityMip).rgb;
    // normalMatrix=M^-T，转置后将世界光向变换到源树局部空间，包含实例的非均匀缩放。
    vec3 lightOS=normalize(transpose(normalMatrix)*uDirectionLight.direction.xyz);
    vec3 weight=lightOS*lightOS;
    outTreeLocalVisibility=clamp(dot(weight,mix(negative,positive,step(vec3(0),lightOS))),0.,1.);
    vec3 n=normalize(normalMatrix*normalOS);
    float linearDepth=(ViewMatrix*vec4(position_world,1)).z;
    outNormal=vec4(n,surface.a);
    outGBuffer0=vec4(color.rgb,surface.r);
    outGBuffer1=vec4(surface.g,surface.b,float(MATERIAL_ID_TREE),float(materialIndex));
    outGBuffer2=vec4(position_world,-linearDepth);
    outMotionVector=VansMotionVectorFromClip(current_clip,previous_clip);
}
