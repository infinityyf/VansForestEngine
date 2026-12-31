// 地形也使用 PBR 编码，金属度所在通道存的是地形阴影高度偏移。
float GrassGroundFade(vec4 material, vec3 normal, float depth)
{
    if (int(round(material.z)) != MATERIAL_ID_PBR || SurfaceMetallic(material) >= 0.5) return 0.0;
    return smoothstep(0.5, 0.8, normal.y) * (1.0 - smoothstep(7.0, 12.0, depth));
}

// 相机前景的叶片可能与地面投影重合，只接受接收平面上方、世界距离 25 cm 内的草。
float GrassGroundWeight(vec3 delta, vec3 normal)
{
    return smoothstep(0.0, 0.015, dot(delta, normal)) *
           (1.0 - smoothstep(0.10 * 0.10, 0.25 * 0.25, dot(delta, delta)));
}
