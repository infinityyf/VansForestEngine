#version 450
#extension GL_GOOGLE_include_directive : require
#define HAIR_HAS_GI_PROBES 0
#include "../../../EngineAssets/Shaders/Hair/HairSurface.glsl"
#include "../../../EngineAssets/Shaders/Hair/HairMediaPrefix.glsl"
layout(location=0) in vec2 fragUV;
layout(location=0) out vec4 outHairColor;
layout(early_fragment_tests) in;
void main()
{
    float alpha=HairCoverage(fragUV);
    if (alpha<=0.0001) discard;
    vec3 radiance;
    // 只读因果控制：冻结 BSDF 输入，实际生产前缀读取/coverage/混合继续执行。
    if (!CompositeHairMediaRadiance(vec3(1.0,2.0,3.0),radiance)) discard;
    outHairColor=vec4(radiance*alpha,alpha);
#ifdef VANS_HAIR_CONTROL_EXACT_ACCUMULATION
    // 受控 fixture 的四次正贡献在此网格上可精确相加，用于隔离既有混合顺序误差。
    outHairColor=floor(outHairColor*256.0+0.5)/256.0;
#endif
}
