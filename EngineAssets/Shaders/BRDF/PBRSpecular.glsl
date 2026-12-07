#ifndef VANS_PBR_SPECULAR_INCLUDED
#define VANS_PBR_SPECULAR_INCLUDED

// PBR 材质 ID 的小数部分保存介质 specular；范围小于 0.5，现有 round(ID) 分类不变。
// ID=1 的半浮点间隔保留 8 位强度，足以无额外损失地承载 UNorm8 烘焙结果。
float VansEncodePbrSpecularId(float specular)
{
    return 1.0 + clamp(specular, 0.0, 1.0) * 0.25;
}

float VansDecodePbrSpecular(float encodedMaterialId)
{
    return clamp((encodedMaterialId - 1.0) * 4.0, 0.0, 1.0);
}

float VansResolvePbrSpecular(float encodedFactor, float metallicGreen)
{
    if (encodedFactor <= -6.0) return clamp((-encodedFactor - 6.0) * metallicGreen, 0.0, 1.0);
    if (encodedFactor <= -4.0) return clamp(-encodedFactor - 4.0, 0.0, 1.0);
    return clamp(encodedFactor < 0.0 ? (-encodedFactor - 1.0) * metallicGreen : encodedFactor, 0.0, 1.0);
}
bool VansHasSubsurfaceTexture(float encodedFactor) { return encodedFactor <= -4.0; }
// A half-float stores indices 0..2047 exactly. High bits use the ID's safe fraction.
float VansEncodeStaticLeafId(int index) { return 11.0 + float(index / 2048) * 0.0625; }
int VansDecodeStaticLeafIndex(float id, float low) { return int(round((id - 11.0) * 16.0)) * 2048 + int(round(low)); }

vec3 VansPbrDielectricF0(float specular)
{
    return vec3(clamp(specular, 0.0, 1.0) * 0.08);
}

#endif
