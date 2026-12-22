// 地形金属度恒为 0，Material.r 复用为有符号半精度阴影高度差。w 保留贴花与 GI 的接收组。
const float TerrainReceiverTag = -1024.0;
vec4 PackTerrainMaterial(float ao, float shadowHeight)
{
    return vec4(shadowHeight, ao, float(MATERIAL_ID_PBR), TerrainReceiverTag);
}
bool IsTerrainReceiver(vec4 material)
{
#ifdef VANS_NO_TERRAIN
    return false;
#else
    return material.w == TerrainReceiverTag;
#endif
}
float SurfaceMetallic(vec4 material) { return IsTerrainReceiver(material) ? 0.0 : material.x; }
float SurfaceShadowOffset(vec4 material) { return IsTerrainReceiver(material) ? material.x : 0.0; }

// Keep trunks on the standard BRDF even when the same draw also contains leaves.
bool IsThinSurface(int material, float transmission)
{
    return material == MATERIAL_ID_CLOTH || material == MATERIAL_ID_GRASS ||
        ((material == MATERIAL_ID_TREE || material == MATERIAL_ID_STATIC_LEAF) && transmission > 0.0);
}
