void TerrainApplyInteraction(vec2 worldXZ, inout vec3 blendedAlbedo, inout vec3 geometricNormal)
{
    // 交互输出改变表面基底，原有 Terrain 材质切线法线仍在此基底上保留。
    // 当高度和法线由同一表面产生时，覆盖目标基底而非重复叠加同一高度梯度。
    if (terrainInteraction.channels.x!=0u || terrainInteraction.channels.y!=0u)
    {
        vec2 interactionUV; float coverage=TerrainInteractionCoverage(worldXZ,interactionUV);
        if (coverage>0)
        {
            if (terrainInteraction.channels.x!=0u)
            {
                vec4 albedo=textureLod(terrainInteractionAlbedo,interactionUV,0);
                float alpha=clamp(albedo.a,0,1);
                if (alpha>1e-6)
                    blendedAlbedo=mix(blendedAlbedo,albedo.rgb/alpha,alpha*coverage*terrainInteraction.response.x);
            }
            if (terrainInteraction.channels.y!=0u)
            {
                vec4 normal=textureLod(terrainInteractionNormal,interactionUV,0);
                float alpha=clamp(normal.a,0,1);
                vec3 decoded=alpha>1e-6?normal.xyz/alpha*2-1:vec3(0,0,0);
                if (dot(decoded,decoded)>1e-8)
                    geometricNormal=normalize(mix(geometricNormal,normalize(decoded),
                        alpha*coverage*terrainInteraction.response.y));
            }
        }
    }
}
