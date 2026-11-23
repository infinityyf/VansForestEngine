#define GI_LAYOUT_ACCESS
#include "../GI/GIProbeQueueRoot.glsl"
#include "GIProbeFirstSupport.glsl"
#include "GIWorldProbeDemandReceivers.glsl"
#define GI_RECEIVER_BIAS_SET 0
#define GI_RECEIVER_BIAS_BINDING 12
#include "../GIReceiverBias/GIReceiverBiasCommon.glsl"
#ifdef GI_SPARSE_DEMAND
#include "GIWorldProbeDemandList.glsl"
layout(local_size_x=64) in;
#else
layout(local_size_x=8,local_size_y=8) in;
#endif

// Hash sizes/probe limits are work bounds, never correctness limits. A full
// table or bounded collision chain executes the same operation directly.
const uint GI_DEMAND_HASH_SIZE=256u;
const uint GI_DEMAND_HASH_MASK=GI_DEMAND_HASH_SIZE-1u;
const uint GI_DEMAND_HASH_PROBES=32u;
const uint GI_DEMAND_TARGET=1u,GI_DEMAND_READ_PIN=2u,GI_DEMAND_TRANSPORT=4u;
shared uint demandNodeKeys[GI_DEMAND_HASH_SIZE];
shared uint demandNodeDesired[GI_DEMAND_HASH_SIZE];
shared uint demandNodeMaximum[GI_DEMAND_HASH_SIZE];
shared uint demandCellKeys[GI_DEMAND_HASH_SIZE];
shared uint demandCellRoles[GI_DEMAND_HASH_SIZE];

uint DemandHash(uint value)
{
    value^=value>>16u;value*=0x7feb352du;value^=value>>15u;
    value*=0x846ca68bu;return value^(value>>16u);
}

void RecordProbeDemand(uint probe,uint roles)
{
    if(probe==GI_INVALID_ADDRESS)return;
    uint directory=giLayout.words[4].x,frame=queueInput.value.frame.x;
    bool request=(roles&(GI_DEMAND_TARGET|GI_DEMAND_TRANSPORT))!=0u;
    bool pin=(roles&GI_DEMAND_READ_PIN)!=0u;
    if((roles&GI_DEMAND_TARGET)!=0u)
    {
        uint stamps=directory+giLayout.words[directory+3u].x;
        // All primary requests also pin. The first primary owns both operations
        // against the immutable mapping; transport and pin-only uses stay independent.
        if (atomicMax(giLayout.words[stamps+probe/4u][probe%4u],frame)==frame) return;
    }
    if(!request && !pin)return;

    uint physical=GI_AtlasPhysicalProbe(0u,probe);
    uvec4 pool=giLayout.words[directory+1u];
    if(physical!=GI_INVALID_ADDRESS)
    {
        uint address=directory+pool.x+physical;
        if(request)atomicMax(giLayout.words[address].z,frame);
        if(pin && physical<pool.y)
        {
            // The same immutable mapping serves both roles. Read only x/y
            // while other lanes atomically stamp z/w.
            uint logical=giLayout.words[address].x,generation=giLayout.words[address].y;
            uvec2 publication=queueStates[0].values[physical].metadata.xw;
            if(logical==probe && publication==uvec2(1u,generation))
                atomicMax(giLayout.words[address].w,frame);
        }
        return;
    }
    if(!request)return;
    uvec4 auxiliary=giLayout.words[directory+2u];
    uint old=atomicExchange(giLayout.words[directory+auxiliary.x+probe/4u][probe%4u],frame);
    if(old==frame)return;
    uint header=directory+pool.z;
    uint index=atomicAdd(giLayout.words[header].x,1u);
    if(index<pool.w)giLayout.words[directory+auxiliary.y+index/4u][index%4u]=probe;
    else atomicAdd(giLayout.words[header].w,1u);
}

void FlushCell(uint cell,uint roles)
{
    uvec4 lowerProbes,upperProbes;
    GI_LayoutCellProbes(0u,cell,lowerProbes,upperProbes);
    for(uint corner=0u;corner<8u;++corner)
        RecordProbeDemand(corner<4u?lowerProbes[corner]:upperProbes[corner-4u],roles);
}

void RegisterCell(uint cell,uint roles)
{
    if(cell==GI_INVALID_ADDRESS)return;
    uint slot=DemandHash(cell)&GI_DEMAND_HASH_MASK;
    for(uint hop=0u;hop<GI_DEMAND_HASH_PROBES;++hop)
    {
        uint old=atomicCompSwap(demandCellKeys[slot],GI_INVALID_ADDRESS,cell);
        if(old==GI_INVALID_ADDRESS || old==cell)
        {
            atomicOr(demandCellRoles[slot],roles);
            return;
        }
        slot=(slot+1u)&GI_DEMAND_HASH_MASK;
    }
    FlushCell(cell,roles);
}

void RegisterNodeCells(uint locatedNode,float minimumDesired,float maximumDesired)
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
            RegisterCell(cell,roles);
        }
        if(node==GI_INVALID_ADDRESS)break;
        uvec2 lighting=GI_LayoutNodeLighting(node);
        if(lighting.y==GI_INVALID_ADDRESS)
            RegisterCell(GI_LayoutNodeNeighborCell(node),GI_DEMAND_TARGET|GI_DEMAND_READ_PIN);
        cell=lighting.x==GI_INVALID_ADDRESS?GI_INVALID_ADDRESS:GI_PARENT_CELL_BIT|lighting.x;
        node=lighting.y;
    }
    // Preserve the existing last-resort leaf target when no path cell reaches
    // desired spacing; missing finer fallback cells otherwise stay unallocated.
    // minDesired alone would miss that fallback if one pixel has a target
    // while another sharing this node has a desired larger than every cell.
    // The traversal already pins this leaf. Retain that role if its fallback
    // executes directly after a workgroup hash collision.
    if(!maximumHasTarget && leaf!=GI_INVALID_ADDRESS)RegisterCell(leaf,GI_DEMAND_TARGET|GI_DEMAND_READ_PIN);
}

void RegisterNode(uint node,float desired)
{
    if(node==GI_INVALID_ADDRESS)return;
    uint slot=DemandHash(node)&GI_DEMAND_HASH_MASK;
    // desired is strictly positive under the fixed-world layout contract, so
    // uint ordering of these float bits is the same as numeric ordering.
    uint desiredBits=floatBitsToUint(desired);
    for(uint hop=0u;hop<GI_DEMAND_HASH_PROBES;++hop)
    {
        uint old=atomicCompSwap(demandNodeKeys[slot],GI_INVALID_ADDRESS,node);
        if(old==GI_INVALID_ADDRESS || old==node)
        {
            atomicMin(demandNodeDesired[slot],desiredBits);
            atomicMax(demandNodeMaximum[slot],desiredBits);
            return;
        }
        slot=(slot+1u)&GI_DEMAND_HASH_MASK;
    }
    RegisterNodeCells(node,desired,desired);
}

void RegisterLocatedQuery(uint node,float desired,inout uint nodes[9],inout uint count)
{
    if(node==GI_INVALID_ADDRESS)return;
    for(uint previous=0u;previous<count;++previous)if(nodes[previous]==node)return;
    nodes[count++]=node;
    RegisterNode(node,desired);
}

void RegisterQuery(vec3 position,vec3 normal,float bias,float desired,
    inout uint nodes[9],inout uint count)
{
    vec3 samplePosition;
    uint node=GI_LayoutLocateSampleNode(0u,position,normal,bias,samplePosition);
    RegisterLocatedQuery(node,desired,nodes,count);
}

// 仅在这份真实接收点的普通查询链没有驻留来源时，从最粗的目标 stencil 选一个正权重探针。
// 该提示只重排已有主请求，分配、发布、可见性与屏幕空间积分仍走原流程。
void MarkFirstReceiverSupport(uint node, vec3 samplePosition, float desired)
{
    uint leaf = GI_LayoutNodeLeaf(node);
    uint cell = leaf;
    uint chosen = GI_INVALID_ADDRESS;
    float chosenSpacing = 0.0;
    uint maximumDepth = min(GI_LayoutRegionWord(0u,3u).x,24u);
    for (uint depth = 0u; depth <= maximumDepth + 1u; ++depth)
    {
        if (cell != GI_INVALID_ADDRESS)
        {
            vec4 bounds = GI_LayoutCellMinimum(cell);
            vec3 fraction = clamp((samplePosition - bounds.xyz) / bounds.w, vec3(0.0), vec3(1.0));
            if (giLayout.words[GI_LayoutCellAddress(cell) + 3u].w == GI_INVALID_ADDRESS)
            {
                // 每轴取较大的因子，直连角点的乘积至少为 1/8，已驻留即可确认正权重。
                uvec3 side = uvec3(greaterThanEqual(fraction, vec3(0.5)));
                uint corner = side.x + side.y * 2u + side.z * 4u;
                uint nearest = GI_LayoutCellProbe(0u, cell, corner);
                if (nearest != GI_INVALID_ADDRESS && GI_AtlasPhysicalProbe(0u, nearest) != GI_INVALID_ADDRESS)
                    return;
            }
            vec4 lower, upper;
            GI_LayoutCellWeights(cell, fraction, lower, upper);
            uint strongest = GI_INVALID_ADDRESS;
            float bestWeight = 0.0;
            for (uint tap = 0u; tap < 8u; ++tap)
            {
                float weight = tap < 4u ? lower[tap] : upper[tap - 4u];
                if (weight <= 0.0) continue;
                uint probe = GI_LayoutCellProbe(0u, cell, tap);
                if (probe == GI_INVALID_ADDRESS) continue;
                if (GI_AtlasPhysicalProbe(0u, probe) != GI_INVALID_ADDRESS) return;
                if (weight > bestWeight)
                {
                    strongest = probe;
                    bestWeight = weight;
                }
            }
            if (strongest != GI_INVALID_ADDRESS && bounds.w > chosenSpacing &&
                (bounds.w + 1e-6 >= desired || cell == leaf))
            {
                chosen = strongest;
                chosenSpacing = bounds.w;
            }
        }
        if (node == GI_INVALID_ADDRESS) break;
        uvec2 lighting = GI_LayoutNodeLighting(node);
        cell = lighting.x == GI_INVALID_ADDRESS ? GI_INVALID_ADDRESS : GI_PARENT_CELL_BIT | lighting.x;
        node = lighting.y;
    }
    if (chosen != GI_INVALID_ADDRESS) GI_MarkFirstSupport(chosen);
}

// A valid first node proves the original world/bias/domain guards. Only the
// independently computed second normal still needs a finite check for reuse.
void RegisterQueryPair(vec3 position,vec3 firstNormal,vec3 secondNormal,float bias,float desired,
    bool firstSupport,inout uint nodes[9],inout uint count)
{
    vec3 firstPosition;
    uint firstNode=GI_LayoutLocateSampleNode(0u,position,firstNormal,bias,firstPosition);
    RegisterLocatedQuery(firstNode,desired,nodes,count);
    if(firstSupport && firstNode!=GI_INVALID_ADDRESS)MarkFirstReceiverSupport(firstNode,firstPosition,desired);
    if(firstNode!=GI_INVALID_ADDRESS && !any(isnan(secondNormal)) && !any(isinf(secondNormal)))
    {
        vec3 minimum=GI_LayoutRegionMin(0u).xyz;
        vec3 maximum=minimum+GI_LayoutRegionSize(0u).xyz;
        vec3 secondPosition=GI_LayoutOffsetSamplePosition(position,secondNormal,bias,minimum,maximum);
        if(all(equal(floatBitsToUint(firstPosition),floatBitsToUint(secondPosition))))return;
    }
    // Invalid first lookup and bit-different positions keep the original second
    // validated query, including any topology failure and valid-zero position.
    RegisterQuery(position,secondNormal,bias,desired,nodes,count);
}

void RegisterOriginalPosition(vec3 position,float desired,inout uint nodes[9],inout uint count)
{
    // Preserve the original centre pass's authored queries and arithmetic,
    // including p-N*B subtraction. Resolved normal-mode bias is not a reason
    // to remove this existing demand support used by other/debug consumers.
    position=clamp(position,GI_LayoutRegionMin(0u).xyz,
        GI_LayoutRegionMin(0u).xyz+GI_LayoutRegionSize(0u).xyz);
    RegisterLocatedQuery(GI_LayoutLocateNode(0u,position),desired,nodes,count);
}

void RegisterPixel(ivec2 pixel,ivec2 size)
{
    if(any(greaterThanEqual(pixel,size)))return;
    vec4 surface=texelFetch(currentPosition,pixel,0);
    if(!(surface.w>0.0) || any(isnan(surface.xyz)) || any(isinf(surface.xyz)))return;
    if(any(lessThan(surface.xyz,GI_LayoutRegionMin(0u).xyz)) ||
        any(greaterThan(surface.xyz,GI_LayoutRegionMin(0u).xyz+GI_LayoutRegionSize(0u).xyz)))return;

    bool lightingValid=surface.w<visibleDemand.receiverView.x;
    bool originalCentre=IsOriginalCentre(pixel);
    bool prepareAnchor=visibleDemand.receiverView.y>0.5 && IsReceiverPrepareAnchor(pixel,size);
    // Prepare and the old centre pass only check position.w>0, not FarPlane.
    // They must not disappear behind the stricter SSGI reconstruction gate.
    if(!lightingValid && !originalCentre && !prepareAnchor)return;

    vec4 normalData=texelFetch(currentNormal,pixel,0);
    vec3 shading=normalize(normalData.xyz);
    float footprint;
    vec3 geometry=SSGI_DirectionalGeometricNormal(currentPosition,currentNormal,pixel,size,surface,shading,footprint);
    float material=round(texelFetch(currentMaterial,pixel,0).z);
    vec4 view=GI_FixedWorldView();
    float minimum=view.w>0.0?view.w:GI_LayoutRegionMin(0u).w/exp2(float(GI_LayoutRegionWord(0u,3u).x));
    float desired=minimum*exp2(floor(GI_FixedWorldQueryLevel(surface.xyz)));
    float authorBias=GI_LayoutRegionSize(0u).w;
    // Four normal-mode queries, optional zero/Prepare-back queries and the
    // original centre's three authored positions have at most nine unique nodes.
    uint nodes[9];uint count=0u;
    float frontBias=authorBias;
    if(lightingValid || prepareAnchor)
    {
        // Both consumers match using the original geometry. E/pi Visible then
        // normalizes it internally; cover that ULP-sensitive boundary as well.
        GI_SetReceiverBias(pixel,surface,geometry,material,footprint);
        frontBias=GI_ReceiverNormalBias(0u,authorBias);
    }
    if(lightingValid)
    {
        bool firstSupport=originalCentre && (queueInput.value.regions[0].shape.y & GI_QUEUE_FIRST_SUPPORT)!=0u;
        RegisterQueryPair(surface.xyz,geometry,normalize(geometry),frontBias,desired,firstSupport,nodes,count);
        GI_SetReceiverBias(pixel,surface,-geometry,material,footprint);
        float backBias=GI_ReceiverNormalBias(0u,authorBias);
        RegisterQueryPair(surface.xyz,-geometry,normalize(-geometry),backBias,desired,false,nodes,count);
        // All cloth pixels conservatively retain the zero-bias transmission
        // position: this pass does not bind the per-material transmittance table.
        if(material==float(MATERIAL_ID_CLOTH) || material==float(MATERIAL_ID_GRASS))
            RegisterQuery(surface.xyz,vec3(0.0),0.0,desired,nodes,count);
    }
    if(prepareAnchor)
    {
        // The lighting front already used these same explicit arguments/desired.
        if(!lightingValid)RegisterQuery(surface.xyz,geometry,frontBias,desired,nodes,count);
        // Prepare sets front bias once before its two-sided loop. Preserve that
        // existing -N/frontBias query; SSGI instead rematches the back surface.
        bool twoSided=(int(material)==MATERIAL_ID_GRASS || int(material)==MATERIAL_ID_TREE) && normalData.w>0.001;
        if(twoSided)RegisterQuery(surface.xyz,-geometry,frontBias,desired,nodes,count);
    }
    if(originalCentre)
    {
        float bias=max(authorBias,0.0);
        RegisterOriginalPosition(surface.xyz,desired,nodes,count);
        RegisterOriginalPosition(surface.xyz+geometry*bias,desired,nodes,count);
        RegisterOriginalPosition(surface.xyz-geometry*bias,desired,nodes,count);
    }
    // New full-pixel coverage is for normal GBuffer lighting only. The authored
    // centre queries above retain the old debug demand support; they do not
    // claim full derivative-based debug, Hair or reflection receiver coverage.
}

void main()
{
    uint lane=gl_LocalInvocationIndex;
    for(uint index=lane;index<GI_DEMAND_HASH_SIZE;index+=64u)
    {
        demandNodeKeys[index]=GI_INVALID_ADDRESS;
        demandNodeDesired[index]=0x7f800000u;
        demandNodeMaximum[index]=0u;
        demandCellKeys[index]=GI_INVALID_ADDRESS;
        demandCellRoles[index]=0u;
    }
    barrier();

    uint directory=giLayout.words[4].x,dependencies=directory+giLayout.words[directory+2u].w;
    uvec4 registered=giLayout.words[dependencies];
#ifdef GI_SPARSE_DEMAND
    uint linear=(gl_WorkGroupID.y*gl_NumWorkGroups.x+gl_WorkGroupID.x)*64u+lane;
#else
    uint linear=gl_GlobalInvocationID.y*(gl_NumWorkGroups.x*8u)+gl_GlobalInvocationID.x;
#endif
    uint stride=gl_NumWorkGroups.x*gl_NumWorkGroups.y*64u;
    if(linear==0u)
    {
        atomicExchange(queueStats.regions[0].transport.x,registered.x);
        atomicExchange(queueStats.regions[0].transport.z,registered.w);
    }
    for(uint index=linear;index<min(registered.x,registered.y);index+=stride)
    {
        uint probe=giLayout.words[dependencies+1u+index/4u][index%4u];
        if(probe>=GI_LayoutProbeCount(0u))continue;
        uint slot=GI_AtlasPhysicalProbe(0u,probe);
        vec3 offset=slot==GI_INVALID_ADDRESS?vec3(0):queueStates[0].values[slot].relocationAndConfidence.xyz;
        if(!GI_ProbeWithinSupportEnvelope(0u,probe,offset))
        {atomicAdd(queueStats.regions[0].transport.w,1u);continue;}
        RecordProbeDemand(probe,GI_DEMAND_TRANSPORT);atomicAdd(queueStats.regions[0].transport.y,1u);
    }

    ivec2 size=textureSize(currentPosition,0);
#ifdef GI_SPARSE_DEMAND
    RegisterPixel(GI_SparseDemandPixel(linear,size),size);
#else
    RegisterPixel(ivec2(gl_GlobalInvocationID.xy),size);
#endif
    barrier();
    for(uint index=lane;index<GI_DEMAND_HASH_SIZE;index+=64u)
        if(demandNodeKeys[index]!=GI_INVALID_ADDRESS)
            RegisterNodeCells(demandNodeKeys[index],uintBitsToFloat(demandNodeDesired[index]),
                uintBitsToFloat(demandNodeMaximum[index]));
    barrier();
    for(uint index=lane;index<GI_DEMAND_HASH_SIZE;index+=64u)
        if(demandCellKeys[index]!=GI_INVALID_ADDRESS)
            FlushCell(demandCellKeys[index],demandCellRoles[index]);
}
