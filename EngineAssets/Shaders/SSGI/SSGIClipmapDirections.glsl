#ifndef SSGI_CLIPMAP_DIRECTIONS_INCLUDED
#define SSGI_CLIPMAP_DIRECTIONS_INCLUDED
#include "SSGIClipmapLayout.h"

// screen=E[vL|bin]、coverage=E[v|bin]，不把接收面E/pi解释为世界方向L。
struct SSGIClipmapDirection
{
    vec3 screen;
    float coverage;
    float observations;
    float age;
};

vec3 SSGI_ClipmapFrameNormal(vec3 geometry,vec3 shading)
{
    float lengthSquared=dot(geometry,geometry);
    if(!(lengthSquared>1e-8) || isinf(lengthSquared))return shading;
    geometry*=inversesqrt(lengthSquared);
    // 连续表面以几何坐标保存方向，避免法线贴图/jitter反复重置角域。
    // 孤立像素的屏幕位置导数可能跨越别的表面；强烈不一致时保留材质
    // 半球支持。平滑过渡避免再产生一个硬坐标系切换边界。
    float reliable=smoothstep(.5,.82,dot(geometry,shading));
    return normalize(mix(shading,geometry,reliable));
}

SSGIClipmapDirection SSGI_EmptyClipmapDirection()
{
    return SSGIClipmapDirection(vec3(0), 0.0, 0.0, 0.0);
}

bool SSGI_ClipmapFramesAligned(mat3 left,mat3 right)
{
    return dot(left[0],right[0])>=.999 && dot(left[1],right[1])>=.999 && dot(left[2],right[2])>=.999;
}

float SSGI_ClipmapObservationWeight(float oldCount,float inverseProbabilitySum,float response)
{
    // p=1/层内bin数。固定刷新时间步乘1/p，避免亮方向采样更频繁后
    // 改变缓存值的驻留时间分布。最大层面积限制保证更新仍为凸组合。
    float timeWeight=min(inverseProbabilitySum/float(SSGI_CLIPMAP_RAY_COUNT),1.0);
    // 首个观测独立初始化，之后一直保持固定期望时间步；不能在自适应PDF下
    // 按观测次数切换权重，否则低采样方向的启动期驻留时间也依赖照明值。
    float weight=oldCount>0.0?timeWeight:1.0;
    return max(weight,clamp(response,0.0,1.0));
}

bool SSGI_ClipmapDirectionKnown(SSGIClipmapDirection state)
{
    return state.observations >= 1.0 && state.observations <= SSGI_CLIPMAP_MAX_OBSERVATIONS &&
        state.age >= 0.0 && state.age <= SSGI_CLIPMAP_MAX_HISTORY_AGE &&
        state.coverage >= 0.0 && state.coverage <= 1.0 &&
        all(greaterThanEqual(state.screen,vec3(0))) &&
        !any(isnan(state.screen)) && !any(isinf(state.screen)) &&
        !isnan(state.coverage) && !isinf(state.coverage) &&
        !isnan(state.age) && !isinf(state.age);
}

SSGIClipmapDirection SSGI_ReadClipmapDirection(sampler2DArray source, ivec2 cache, uint bin)
{
    vec4 measured = texelFetch(source, ivec3(cache, int(bin)), 0);
    vec4 metadata = texelFetch(source, ivec3(cache, int(bin + SSGI_CLIPMAP_DIRECTION_COUNT)), 0);
    SSGIClipmapDirection state = SSGIClipmapDirection(measured.rgb, measured.a,
        metadata.y, metadata.z);
    return SSGI_ClipmapDirectionKnown(state) ? state : SSGI_EmptyClipmapDirection();
}

vec3 SSGI_ClipmapConditionalLighting(vec3 baseline, SSGIClipmapDirection state)
{
    return SSGI_ClipmapDirectionKnown(state) ?
        baseline * (1.0 - state.coverage) + state.screen : baseline;
}

float SSGI_ClipmapGuideValue(SSGIClipmapDirection state,vec3 baseline)
{
    // 引导屏幕替换带来的变化，明亮命中和遮挡世界基线的有效黑色都需要采样。
    // 这个非负权重只生成PDF，不存储或过滤带符号的照明残差。
    return SSGI_ClipmapDirectionKnown(state) ?
        dot(abs(state.screen-state.coverage*baseline),vec3(.2126,.7152,.0722)):-1.0;
}
#endif
