#include "ParticleCardSurface.glsl"
layout(location=0) out vec4 outColor;
void main()
{
    vec4 color = EvaluateParticleCardSurface();
    vec2 screenUV = gl_FragCoord.xy/max(ScreenParams.xy,vec2(1));
    if(card.material.y>0.5)
    {
        vec3 ray=fragWorldPos-cameraPosition.xyz;
        float distanceMeters=length(ray);
        vec3 scattering,opticalDepth;
        ExtractViewMediaInterval(screenUV,ray/max(distanceMeters,0.00001),distanceMeters,scattering,opticalDepth);
        color.rgb*=exp(-min(opticalDepth,vec3(80)))*color.a;
        // RGB=C*a，输出 alpha=k*a。浮点目标的 One/InvSrcAlpha 混合
        // 保留源标量：Additive k=0、HalfBlendAdd k=.5、BlendAdd k=-1。
        color.a*=card.material.y>2.5 ? -1.0 : card.material.y>1.5 ? 0.5 : 0.0;
    }
    else color.rgb=CompositeAtmosphereSurfaceRadiance(screenUV,fragWorldPos,color.rgb);
    outColor=color;
}
