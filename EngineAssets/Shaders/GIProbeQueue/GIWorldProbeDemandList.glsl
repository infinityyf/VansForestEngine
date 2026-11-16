#ifndef GI_WORLD_PROBE_DEMAND_LIST_GLSL
#define GI_WORLD_PROBE_DEMAND_LIST_GLSL

#include "../SSGI/SSGIDirectionalSampling.glsl"
layout(set=0,binding=17,std430) buffer WorldProbeDemandList
{
    uint count;
    uint groupCountX;
    uint groupCountY;
    uint groupCountZ;
    uint pixels[];
} worldProbeDemandList;

const uint GI_DEMAND_RESOLVE_GROUP_SIZE=64u;

uvec2 GI_DemandUniformGrid(uvec2 size)
{
    return (size+SSGI_DIRECTIONAL_TILE_SIZE-1u)/SSGI_DIRECTIONAL_TILE_SIZE;
}

uvec2 GI_DemandPrepareGrid(uvec2 size)
{
    return visibleDemand.receiverView.y>0.5?(size+3u)/4u:uvec2(0);
}

uvec2 GI_DemandCentreGrid(uvec2 size)
{
    return (size+3u)/8u;
}

uint GI_DemandGridCount(uvec2 grid)
{
    return grid.x*grid.y;
}

ivec2 GI_DemandGridCoord(uint index,uvec2 grid)
{
    return ivec2(index%grid.x,index/grid.x);
}

bool GI_DemandUniformAnchor(ivec2 pixel,ivec2 size)
{
    const int tile=int(SSGI_DIRECTIONAL_TILE_SIZE);
    ivec2 last=min(((size-1)/tile)*tile+tile/2,size-1);
    return (pixel.x%tile==tile/2 || pixel.x==last.x) &&
        (pixel.y%tile==tile/2 || pixel.y==last.y);
}

ivec2 GI_SparseDemandPixel(uint index,ivec2 size)
{
    uvec2 grid=GI_DemandUniformGrid(uvec2(size));
    uint count=GI_DemandGridCount(grid);
    const int tile=int(SSGI_DIRECTIONAL_TILE_SIZE);
    if(index<count)return min(GI_DemandGridCoord(index,grid)*tile+tile/2,size-1);
    index-=count;

    grid=GI_DemandPrepareGrid(uvec2(size));
    count=GI_DemandGridCount(grid);
    if(index<count)
    {
        ivec2 pixel=min(GI_DemandGridCoord(index,grid)*4+2,size-1);
        return GI_DemandUniformAnchor(pixel,size)?size:pixel;
    }
    index-=count;

    grid=GI_DemandCentreGrid(uvec2(size));
    count=GI_DemandGridCount(grid);
    if(index<count)
    {
        ivec2 pixel=GI_DemandGridCoord(index,grid)*8+4;
        bool earlier=GI_DemandUniformAnchor(pixel,size) ||
            (visibleDemand.receiverView.y>0.5 && IsReceiverPrepareAnchor(pixel,size));
        return earlier?size:pixel;
    }
    index-=count;

    if(index>=worldProbeDemandList.count)return size;
    return GI_DemandGridCoord(worldProbeDemandList.pixels[index],uvec2(size));
}

#endif
