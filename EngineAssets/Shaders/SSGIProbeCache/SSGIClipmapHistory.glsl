#ifndef SSGI_CLIPMAP_HISTORY_INCLUDED
#define SSGI_CLIPMAP_HISTORY_INCLUDED
#include "../SSGI/SSGIClipmapDirections.glsl"
#include "../SSGI/SSGIProbeImportanceSampling.glsl"

layout(set=1,binding=SSGI_CLIPMAP_STATE_OUTPUT_BINDING,rgba16f) writeonly uniform image2DArray outputDirections;
layout(set=1,binding=SSGI_CLIPMAP_STATE_HISTORY_BINDING) uniform sampler2DArray previousDirections;

vec3 SSGI_ClipmapHistoryGeometryNormal(ivec2 pixel,ivec2 size,vec4 center,vec3 shading)
{
    ivec2 offsets[4]=ivec2[4](ivec2(-1,0),ivec2(1,0),ivec2(0,-1),ivec2(0,1));
    vec4 positions[4];vec3 normals[4];
    for(int tap=0;tap<4;++tap)
    {
        vec4 source=texelFetch(inputHistorySurface,clamp(pixel+offsets[tap],ivec2(0),size-1),0);
        bool valid=source.w>=65536.0 && source.w<=16777215.0 &&
            !any(isnan(source.xyz)) && !any(isinf(source.xyz));
        positions[tap]=vec4(valid?source.xyz:center.xyz,valid?1.0:0.0);
        normals[tap]=valid?SSGI_DecodeSurfaceNormal(source):shading;
    }
    // 相邻历史像素可能属于已经移动的命中物体，不是接收面。没有同向
    // 表面支持的轴不能用这些位置恢复接收面的角域坐标。
    bool horizontal=max(dot(shading,normals[0])*positions[0].w,
        dot(shading,normals[1])*positions[1].w)>=.82;
    bool vertical=max(dot(shading,normals[2])*positions[2].w,
        dot(shading,normals[3])*positions[3].w)>=.82;
    if(!horizontal || !vertical)return shading;
    vec4 position=vec4(center.xyz,1.0);
    vec3 dx=SSGI_SurfaceDerivative(position,positions[0],positions[1],shading,normals[0],normals[1]);
    vec3 dy=SSGI_SurfaceDerivative(position,positions[2],positions[3],shading,normals[2],normals[3]);
    return SSGI_NormalFromDerivatives(dx,dy,shading);
}

void SSGI_StoreClipmapDirections(ivec2 cache,
    SSGIClipmapDirection states[SSGI_CLIPMAP_DIRECTION_COUNT])
{
    for(uint bin=0u;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)
    {
        SSGIClipmapDirection state=states[bin];
        imageStore(outputDirections,ivec3(cache,int(bin)),vec4(state.screen,state.coverage));
        imageStore(outputDirections,ivec3(cache,int(bin+SSGI_CLIPMAP_DIRECTION_COUNT)),
            vec4(0,state.observations,state.age,0));
    }
}

uint SSGI_LoadClipmapDirections(ivec2 anchor,ivec2 fullSize,vec4 position,vec3 geometry,
    vec3 shading,float material,float footprint,mat3 basis,
    out SSGIClipmapDirection states[SSGI_CLIPMAP_DIRECTION_COUNT])
{
    for(uint bin=0u;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)states[bin]=SSGI_EmptyClipmapDirection();
    if(historyFrameParams.x<.5)return 0u;
    vec2 uv=(vec2(anchor)+.5)/vec2(fullSize)-texelFetch(inputMotionVector,anchor,0).xy+historyFrameParams.yz;
    if((LastVPMatrix*vec4(position.xyz,1)).w<=0.0 ||
        any(lessThan(uv,vec2(0))) || any(greaterThanEqual(uv,vec2(1))))return 0u;
    ivec2 previousPixel=ivec2(floor(uv*vec2(fullSize)));
    if(!SSGI_HistorySurfaceMatches(texelFetch(inputHistorySurface,previousPixel,0),
        position,geometry,shading,material,footprint))return 0u;
    vec2 cachePosition=(uv*vec2(fullSize)-.5-float(SSGI_CLIPMAP_ANCHOR_OFFSET))/float(SSGI_CLIPMAP_TILE_SIZE);
    ivec2 first=ivec2(floor(cachePosition)),selected=ivec2(-1);
    vec4 selectedSurface=vec4(0);
    float closest=3.402823e38;
    // 先仅按几何选择一个历史锚点，全部方向共用同一来源。若要求四个tap
    // 每个方向都已观测，jitter会持续侵蚀稀疏历史；按方向挑有值tap又会引入选择偏差。
    // 空间混合由后续方向滤波唯一负责，这里不再重复混合和量化M/C。
    for(int y=0;y<2;++y)for(int x=0;x<2;++x)
    {
        ivec2 cache=first+ivec2(x,y);
        if(any(lessThan(cache,ivec2(0))) || any(greaterThanEqual(cache,textureSize(previousDirections,0).xy)))continue;
        ivec2 oldAnchor=min(cache*SSGI_CLIPMAP_TILE_SIZE+ivec2(SSGI_CLIPMAP_ANCHOR_OFFSET),fullSize-1);
        vec4 surface=texelFetch(inputHistorySurface,oldAnchor,0);
        if(!SSGI_HistorySurfaceMatches(surface,position,geometry,shading,material,
            footprint*float(SSGI_CLIPMAP_TILE_SIZE)))continue;
        vec3 delta=surface.xyz-position.xyz;
        float distance=dot(delta,delta);
        if(distance<closest){closest=distance;selected=cache;selectedSurface=surface;}
    }
    if(selected.x<0)return 0u;
    // 仅对已按几何选中的共同锚点恢复一次旧几何法线；不为每个bin重复查询。
    ivec2 oldAnchor=min(selected*SSGI_CLIPMAP_TILE_SIZE+ivec2(SSGI_CLIPMAP_ANCHOR_OFFSET),fullSize-1);
    vec3 oldShading=SSGI_DecodeSurfaceNormal(selectedSurface);
    vec3 oldGeometry=SSGI_ClipmapHistoryGeometryNormal(oldAnchor,fullSize,selectedSurface,oldShading),tangent,bitangent;
    vec3 oldFrame=SSGI_ClipmapFrameNormal(oldGeometry,oldShading);
    BuildTBN(oldFrame,tangent,bitangent);
    if(!SSGI_ClipmapFramesAligned(basis,mat3(tangent,bitangent,oldFrame)))return 0u;
    // 年龄只计成功接受帧；光照变化已由补样及观测更新权重处理。
    // 加速这个时钟会让16帧补样保证失效，反复制造高方差的首个观测。
    uint known=0u;
    for(uint bin=0u;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)
    {
        SSGIClipmapDirection state=SSGI_ReadClipmapDirection(previousDirections,selected,bin);
        // 读取时非法方向已清零，只有年龄发生变化。
        state.age+=1.0;
        if(state.observations==0.0 || state.age>SSGI_CLIPMAP_MAX_HISTORY_AGE)continue;
        states[bin]=state;
        ++known;
    }
    return known;
}
#endif
