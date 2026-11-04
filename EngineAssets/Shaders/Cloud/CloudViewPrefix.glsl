#ifndef VANS_CLOUD_VIEW_PREFIX_GLSL
#define VANS_CLOUD_VIEW_PREFIX_GLSL
// 低八位为已发布占用区间的实际采样数；bit8 为原积分的不透明闭合。
// 数值是精确 FP32 整数，不量化深度、颜色或介质系数。
uint CloudViewSourceStepCount(float state)
{
    if (isnan(state) || isinf(state) || state<1.0 || state>384.0 || floor(state)!=state) return 0u;
    uint count=uint(state)&255u;
    return count>=1u && count<=128u ? count : 0u;
}
// 原 RGBA16F 总量只产生舍入校正。大于 80 的真实 tau 不能被摊薄成 80，
// 提前终止的吸收闭合仅在区间出口应用。切分使用冻结步进中的实际系数。
void ReconstructCloudViewPrefix(vec3 partialS,vec3 partialTau,
    vec3 fullS,vec3 fullTau,vec3 storedS,vec3 storedTau,bool atEnd,
    out vec3 scattering,out vec3 transmittance)
{
    if (atEnd)
    {
        scattering = storedS;
        transmittance = exp(-min(storedTau,vec3(80.0)));
        return;
    }
    vec3 sourceScale = vec3(1.0);
    vec3 tauScale = vec3(1.0);
    for (int c=0;c<3;++c)
    {
        if (fullS[c] > 0.0) sourceScale[c] = storedS[c]/fullS[c];
        if (fullTau[c] > 0.0 && fullTau[c] <= 80.0) tauScale[c] = storedTau[c]/fullTau[c];
    }
    scattering = partialS*sourceScale;
    transmittance = exp(-min(partialTau*tauScale,vec3(80.0)));
}
#endif
