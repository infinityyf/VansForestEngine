#ifndef PBR_WATER_VOLUME_TRANSPORT_GLSL
#define PBR_WATER_VOLUME_TRANSPORT_GLSL
#include "pbr_water_common.glsl"

// 同一原始 march cell 内的入射源按原 jitter 样本冻结；切分只改变物理区间长度。
// 水内区间直接重新积分，不通过相机或水体前缀求逆。
struct PBRW_WaterVolumeCell
{
    vec3 scatteredFraction;
    vec3 transmittance;
};

PBRW_WaterVolumeCell PBRW_IntegrateWaterVolumeCell(
    vec3 scatteringAlbedo, vec3 sigmaT, float beginMeters, float endMeters)
{
    vec3 segmentT = PBRW_BeerLambert(sigmaT, endMeters-beginMeters);
    return PBRW_WaterVolumeCell(scatteringAlbedo*(vec3(1.0)-segmentT), segmentT);
}

// 分开保留两类源，出射前沿用原 Gentry*Tentry 与 volumeStrength 的乘法次序。
struct PBRW_WaterVolumeAccumulation
{
    vec3 directRadiance;
    vec3 backgroundRadiance;
    vec3 transmittance;
};

PBRW_WaterVolumeAccumulation PBRW_BeginWaterVolume()
{
    return PBRW_WaterVolumeAccumulation(vec3(0.0), vec3(0.0), vec3(1.0));
}

void PBRW_AccumulateWaterVolumeCell(inout PBRW_WaterVolumeAccumulation value,
    PBRW_WaterVolumeCell cell, vec3 directIncoming, vec3 backgroundIncoming)
{
    // 保持生产积分器的 (throughput*scatteredFraction)*incoming 求值顺序。
    value.directRadiance += value.transmittance*cell.scatteredFraction*directIncoming;
    value.backgroundRadiance += value.transmittance*cell.scatteredFraction*backgroundIncoming;
    value.transmittance *= cell.transmittance;
}

vec3 PBRW_WaterVolumeRadiance(PBRW_WaterVolumeAccumulation value,
    float directEntryWeight, float volumeStrength, vec3 thinSSS, vec3 backlit)
{
    return (directEntryWeight*value.directRadiance+value.backgroundRadiance)*volumeStrength+
        thinSSS+backlit;
}
#endif
