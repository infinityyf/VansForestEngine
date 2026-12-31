#include "../Common/CameraData.glsl"
#include "../Atmosphere/AtmosphereCommon.glsl"
#include "ParticleMedia.glsl"
layout(set=1,binding=0) uniform sampler2D decal;
layout(set=1,binding=1) uniform sampler2D depthImage;
layout(location=0) flat in vec4 centerSize;
layout(location=1) flat in vec4 color;
layout(location=2) flat in vec2 rotation;
layout(push_constant) uniform StampParams {vec4 data;} stamp;
#ifdef VANS_PARTICLE_CAPTURE
#include "../Transparency/TransparencyFragment.glsl"
#include "../Transparency/TransparencyMotionMath.glsl"
layout(early_fragment_tests) in;
layout(location=3) flat in vec4 oldCenter;
layout(location=4) flat in vec3 oldRotation;
layout(location=15) flat in uint fragCapturePrimitiveBase;
#else
layout(location=0) out vec4 outColor;
#endif
void main()
{
    vec2 uv=gl_FragCoord.xy/max(ScreenParams.xy,vec2(1));
    float depth=texelFetch(depthImage,ivec2(gl_FragCoord.xy),0).r;
    if (depth>=1.0 || centerSize.w<1e-6) discard;
    vec4 surface=InverseProjectionMatrix*vec4(uv*2.0-1.0,depth,1);
    if (abs(surface.w)<1e-7) discard;
    vec3 world=(InverseViewMatrix*vec4(surface.xyz/surface.w,1)).xyz;
    vec3 delta=(world-centerSize.xyz)/centerSize.w;
    int axis=int(stamp.data.y);
    vec3 local=axis==0 ? delta : axis==1 ? delta.xzy : delta.yzx;
    local.xy=mat2(rotation.x,-rotation.y,rotation.y,rotation.x)*local.xy;
    vec2 coord=vec2(local.x,-local.y)+.5;
    vec4 value=texture(decal,coord)*color;
    if (any(greaterThan(abs(local),vec3(.5,.5,stamp.data.x*.5))) || value.a<.004) discard;
    value.a=clamp(value.a,0.0,1.0);
#ifdef VANS_PARTICLE_CAPTURE
    local.xy=mat2(oldRotation.x,oldRotation.y,-oldRotation.y,oldRotation.x)*local.xy;
    vec3 offset=axis==0 ? local : axis==1 ? local.xzy : local.zxy;
    vec3 previous=oldCenter.xyz+offset*oldCenter.w;
    vec4 now=UnjitteredVPMatrix*vec4(world,1), old=LastUnjitteredVPMatrix*vec4(previous,1);
    uint policy=uint(oldRotation.z);
    vec2 confidence=vec2((policy&VANS_TRANSPARENCY_MOTION_VALID)!=0u ? 1:0,1);
    uint token=fragCapturePrimitiveBase+uint(gl_PrimitiveID);
    TransparencyRecordFragment(depth,token,VANS_TRANSPARENCY_KIND_PARTICLE|VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND,0u,
        TransparencyTransport(value.rgb*value.a,vec3(1.0-value.a)),value.a,value.a,
        TransparencyMotionFromClips(now,old,confidence),length(world-cameraPosition.xyz),
        TransparencyMotionPolicyFromClips(now,old,confidence));
#else
    outColor=vec4(CompositeAtmosphereSurfaceRadiance(uv,world,value.rgb),value.a);
#endif
}
