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
    // Two base-85 digits per normal half. The offset excludes zero and denormals.
    for(uint base=0u;base<SSGI_CLIPMAP_DIRECTION_COUNT;base+=8u)
    {
        uvec4 codes=uvec4(1024u);
        [[unroll]] for(uint i=0u;i<8u;++i)
        {
            SSGIClipmapDirection state=states[base+i];
            imageStore(outputDirections,ivec3(cache,int(base+i)),vec4(state.screen,state.coverage));
            uint digit=uint(state.observations)*SSGI_CLIPMAP_AGES+uint(state.age);
            codes[i/2u]+=digit*((i&1u)==0u?1u:SSGI_CLIPMAP_RADIX);
        }
        uvec2 pairs=codes.xz|(codes.yw<<16u);
        imageStore(outputDirections,ivec3(cache,int(SSGI_CLIPMAP_DIRECTION_COUNT+base/8u)),
            vec4(unpackHalf2x16(pairs.x),unpackHalf2x16(pairs.y)));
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
    // 全部方向共用最近的几何匹配锚点。按方向挑有效样本会引入选择偏差。
    ivec2 oldAnchor;
    for(int y=0;y<2;++y)for(int x=0;x<2;++x)
    {
        ivec2 cache=first+ivec2(x,y);
        if(any(lessThan(cache,ivec2(0))) || any(greaterThanEqual(cache,textureSize(previousDirections,0).xy)))continue;
        ivec2 candidate=min(cache*SSGI_CLIPMAP_TILE_SIZE+ivec2(SSGI_CLIPMAP_ANCHOR_OFFSET),fullSize-1);
        vec4 surface=texelFetch(inputHistorySurface,candidate,0);
        if(!SSGI_HistorySurfaceMatches(surface,position,geometry,shading,material,
            footprint*float(SSGI_CLIPMAP_TILE_SIZE)))continue;
        vec3 delta=surface.xyz-position.xyz;
        float distance=dot(delta,delta);
        if(distance<closest){closest=distance;selected=cache;oldAnchor=candidate;selectedSurface=surface;}
    }
    if(selected.x<0)return 0u;
    vec3 oldShading=SSGI_DecodeSurfaceNormal(selectedSurface);
    vec3 oldGeometry=SSGI_ClipmapHistoryGeometryNormal(oldAnchor,fullSize,selectedSurface,oldShading),tangent,bitangent;
    vec3 oldFrame=SSGI_ClipmapFrameNormal(oldGeometry,oldShading);
    BuildTBN(oldFrame,tangent,bitangent);
    if(!SSGI_ClipmapFramesAligned(basis,mat3(tangent,bitangent,oldFrame)))return 0u;
    // 年龄只计成功接受帧，保证 16 帧补样周期。
    uint known=0u;
    for(uint bin=0u;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)
    {
        SSGIClipmapDirection state=SSGI_ReadClipmapDirection(previousDirections,selected,bin);
        state.age+=1.0;
        if(state.observations==0.0 || state.age>SSGI_CLIPMAP_MAX_HISTORY_AGE)continue;
        states[bin]=state;
        ++known;
    }
    return known;
}
#endif
