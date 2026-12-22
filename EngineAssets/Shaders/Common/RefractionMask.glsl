#ifndef VANS_REFRACTION_MASK
#define VANS_REFRACTION_MASK
// Normal.a 为地表积水量或负的无积水标记。仅标准非地表 PBR 使用以下精确值。
const float REFRACTION_TAG = -8.0;
const float GLITCH_TAG = -9.0;
const float FEATHERED_GLITCH_TAG = -10.0;
// -11..-265 在半精度法线缓冲中均可精确表示。与地表值、门和材质标记分开。
const float INSTANCE_GLITCH_BASE = -10.0;
bool IsInstanceGlitch(float tag)
{
    return tag <= INSTANCE_GLITCH_BASE - 1.0 && tag >= INSTANCE_GLITCH_BASE - 255.0;
}
float EncodeRefractionMask(int passUser0, float surface)
{
    if (passUser0 <= -4 && passUser0 >= -258) return INSTANCE_GLITCH_BASE + float(passUser0 + 3);
    if (passUser0 == -3) return FEATHERED_GLITCH_TAG;
    if (passUser0 == -2) return GLITCH_TAG;
    if (passUser0 == -1) return REFRACTION_TAG;
    return surface;
}
bool IsRefractive(float tag)
{
    return tag == REFRACTION_TAG || tag == GLITCH_TAG || tag == FEATHERED_GLITCH_TAG || IsInstanceGlitch(tag);
}
#endif
