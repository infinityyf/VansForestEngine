#ifndef GI_PROBE_DEMAND_NODES_GLSL
#define GI_PROBE_DEMAND_NODES_GLSL
#include "GIProbeDemandPrecision.glsl"
#ifndef GI_DEMAND_NODE_BINDING
#define GI_DEMAND_NODE_BINDING 19
#endif
// Transient queue-owned union, reset before each dispatch; never part of topology.
layout(set=0,binding=GI_DEMAND_NODE_BINDING,std430) buffer DemandNodeLevels
{ uint levels[]; } globalNodeDemand;
const uint GI_DEMAND_TARGET=1u,GI_DEMAND_READ_PIN=2u,GI_DEMAND_TRANSPORT=4u;
// Production coalesces cells in workgroup memory; the contract observes probe roles.
void GI_RegisterDemandCell(uint cell,uint roles);

void GI_RegisterDemandNodeCells(uint locatedNode,float minimumDesired,float maximumDesired)
{
    uint node=locatedNode,leaf=GI_LayoutNodeLeaf(node),cell=leaf;
    uint maximumDepth=min(GI_LayoutRegionWord(0u,3u).x,24u);
    bool maximumHasTarget=false;
    // Match the consumer's complete leaf/lighting-parent traversal, including
    // the final lighting cell supplied by the root. Do not freeze early ready
    // choices: publication/dirty handling still happens after this dispatch.
    for(uint depth=0u;depth<=maximumDepth+1u;++depth)
    {
        if(cell!=GI_INVALID_ADDRESS)
        {
            uint roles=GI_DEMAND_READ_PIN;
            if(GI_LayoutCellMinimum(cell).w+1e-6>=minimumDesired)
            {
                roles|=GI_DEMAND_TARGET;
            }
            if(GI_LayoutCellMinimum(cell).w+1e-6>=maximumDesired)maximumHasTarget=true;
            GI_RegisterDemandCell(cell,roles);
        }
        if(node==GI_INVALID_ADDRESS)break;
        uvec2 lighting=GI_LayoutNodeLighting(node);
        if(lighting.y==GI_INVALID_ADDRESS)
            GI_RegisterDemandCell(GI_LayoutNodeNeighborCell(node),GI_DEMAND_TARGET|GI_DEMAND_READ_PIN);
        cell=lighting.x==GI_INVALID_ADDRESS?GI_INVALID_ADDRESS:GI_PARENT_CELL_BIT|lighting.x;
        node=lighting.y;
    }
    // Preserve the existing last-resort leaf target when no path cell reaches
    // desired spacing; missing finer fallback cells otherwise stay unallocated.
    // minDesired alone would miss that fallback if one pixel has a target
    // while another sharing this node has a desired larger than every cell.
    // The traversal already pins this leaf. Retain that role if its fallback
    // executes directly after a workgroup hash collision.
    if(!maximumHasTarget && leaf!=GI_INVALID_ADDRESS)GI_RegisterDemandCell(leaf,GI_DEMAND_TARGET|GI_DEMAND_READ_PIN);
}

void GI_RegisterMergedDemandNode(uint node,uint levels,float minimumSpacing)
{
    uint introduced=levels & ~atomicOr(globalNodeDemand.levels[node],levels);
    if(introduced==0u)return;
    vec2 spacing=GI_DemandPrecisionRange(introduced,minimumSpacing);
    GI_RegisterDemandNodeCells(node,spacing.x,spacing.y);
}

#endif
