#include "../Common/CameraData.glsl"
#include "../Atmosphere/AtmosphereCommon.glsl"
#include "../Particle/ParticleMedia.glsl"
layout(location=0) in vec4 fragColor;
layout(location=1) in vec2 fragUV;
layout(location=2) in vec3 fragWorldPos;
layout(set=1,binding=0) uniform sampler2D ribbonTexture;
#if VANS_RIBBON_SOFT_DEPTH
layout(set=1,binding=1) uniform sampler2D sceneDepth;
#endif
layout(push_constant) uniform RibbonParameters { vec4 parameters; } ribbon;

vec4 EvaluateParticleRibbonSurface()
{
    vec4 color = ribbon.parameters.z>0.0
        ? textureGrad(ribbonTexture,vec2(fract(fragUV.x),fragUV.y),dFdx(fragUV),dFdy(fragUV))*fragColor
        : texture(ribbonTexture,fragUV)*fragColor;
    float edge = ribbon.parameters.y>0.0 ?
        1.0-smoothstep(1.0-ribbon.parameters.y,1.0,abs(fragUV.y*2.0-1.0)) : 1.0;
    color.a *= edge;
    vec2 screenUV = gl_FragCoord.xy/max(ScreenParams.xy,vec2(1));
#if VANS_RIBBON_SOFT_DEPTH
    float depth = texture(sceneDepth,screenUV).r;
    vec4 surface = InverseProjectionMatrix*vec4(screenUV*2.0-1.0,depth,1.0);
    float surfaceZ = -surface.z/surface.w;
    float particleZ = -(ViewMatrix*vec4(fragWorldPos,1)).z;
    color.a *= clamp((surfaceZ-particleZ)/ribbon.parameters.x,0.0,1.0);
#endif
    if (color.a < 0.001) discard;
    return color;
}
