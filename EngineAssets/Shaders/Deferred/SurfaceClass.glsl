// Keep trunks on the standard BRDF even when the same draw also contains leaves.
bool IsThinSurface(int material, float transmission)
{
    return material == MATERIAL_ID_CLOTH || material == MATERIAL_ID_GRASS ||
        ((material == MATERIAL_ID_TREE || material == MATERIAL_ID_STATIC_LEAF) && transmission > 0.0);
}
