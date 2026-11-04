#ifndef VANS_TRANSPARENCY_SUFFIX_GLSL
#define VANS_TRANSPARENCY_SUFFIX_GLSL
uint TransparencySuffixParameters()
{
    return transparencyFrame.suffixPageTableOffsetWords-VANS_TRANSPARENCY_SUFFIX_PARAMETER_WORDS;
}
uint TransparencySuffixPixel(uvec2 pixel)
{
    if(pixel.x>=transparencyFrame.width || pixel.y>=transparencyFrame.height ||
        transparencyFrame.suffixPageTableOffsetWords<VANS_TRANSPARENCY_SUFFIX_PARAMETER_WORDS)return VANS_TRANSPARENCY_EMPTY_KEY;
    uint pixels=transparencyMetadata[TransparencySuffixParameters()+1u];
    uint tile=(pixel.y/VANS_TRANSPARENCY_TILE_SIZE)*transparencyFrame.tileColumns+pixel.x/VANS_TRANSPARENCY_TILE_SIZE;
    uint page=transparencyMetadata[transparencyFrame.suffixPageTableOffsetWords+tile];
    uint pixelsPerTile=VANS_TRANSPARENCY_TILE_SIZE*VANS_TRANSPARENCY_TILE_SIZE;
    if(page>=pixels/pixelsPerTile)return VANS_TRANSPARENCY_EMPTY_KEY;
    return page*pixelsPerTile+(pixel.y%VANS_TRANSPARENCY_TILE_SIZE)*VANS_TRANSPARENCY_TILE_SIZE+pixel.x%VANS_TRANSPARENCY_TILE_SIZE;
}
struct TransparencySuffixRange { uint first;uint capacity;uint head;uint count; };
uint TransparencySuffixHeads()
{
    uint rows=(transparencyFrame.height+VANS_TRANSPARENCY_TILE_SIZE-1u)/VANS_TRANSPARENCY_TILE_SIZE;
    return transparencyFrame.suffixPageTableOffsetWords+transparencyFrame.tileColumns*rows;
}
uvec2 TransparencySuffixKey(uint entry)
{
    if(entry>=transparencyFrame.suffixEntryCount)return uvec2(VANS_TRANSPARENCY_EMPTY_KEY);
    uint offset=transparencyFrame.suffixOffsetWords+entry*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS;
    return uvec2(transparencyMetadata[offset],transparencyMetadata[offset+1u]);
}
uint TransparencySuffixNextEntry(uint entry)
{
    if(entry>=transparencyFrame.suffixEntryCount)return VANS_TRANSPARENCY_EMPTY_KEY;
    return transparencyMetadata[transparencyFrame.suffixOffsetWords+entry*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS+5u];
}
TransparencySuffixRange TransparencyGetSuffixRange(uvec2 pixel)
{
    TransparencySuffixRange value=TransparencySuffixRange(0u,transparencyFrame.suffixEntryCount,VANS_TRANSPARENCY_EMPTY_KEY,0u);
    uint index=TransparencySuffixPixel(pixel);
    if(index==VANS_TRANSPARENCY_EMPTY_KEY || transparencyFrame.suffixOffsetWords<=TransparencySuffixHeads())return value;
    uint allocated=transparencyMetadata[TransparencySuffixParameters()];
    if(allocated>value.capacity)return value;
    value.first=TransparencySuffixHeads()+index*VANS_TRANSPARENCY_SUFFIX_HEAD_WORDS;
    value.head=transparencyMetadata[value.first];
    if(value.head>=allocated){value.head=VANS_TRANSPARENCY_EMPTY_KEY;return value;}
    value.count=transparencyMetadata[value.first+1u];
    if(value.count>allocated){value.head=VANS_TRANSPARENCY_EMPTY_KEY;value.count=0u;}
    return value;
}
// 随机层访问仅供诊断；生产查询沿 next 前进，每个完整候选只读一次。
uint TransparencySuffixEntry(TransparencySuffixRange range,uint layer)
{
    if(layer>=range.count)return VANS_TRANSPARENCY_EMPTY_KEY;
    uint entry=range.head;
    for(uint i=0u;i<layer && entry<range.capacity;++i)entry=TransparencySuffixNextEntry(entry);
    return entry<range.capacity?entry:VANS_TRANSPARENCY_EMPTY_KEY;
}
uint TransparencySuffixEntry(uvec2 pixel,uint layer){return TransparencySuffixEntry(TransparencyGetSuffixRange(pixel),layer);}
bool TransparencyReadSuffix(uint entry,out uvec2 key,out vec3 color)
{
    key=uvec2(VANS_TRANSPARENCY_EMPTY_KEY);color=vec3(0.0);
    if(transparencyFrame.suffixOffsetWords==0u || entry>=transparencyFrame.suffixEntryCount)return false;
    uint offset=transparencyFrame.suffixOffsetWords+entry*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS;
    key=uvec2(transparencyMetadata[offset],transparencyMetadata[offset+1u]);
    if(any(equal(key,uvec2(VANS_TRANSPARENCY_EMPTY_KEY))))return false;
    color=uintBitsToFloat(uvec3(transparencyMetadata[offset+2u],transparencyMetadata[offset+3u],transparencyMetadata[offset+4u]));
    return !any(isnan(color)) && !any(isinf(color));
}
void TransparencyInsertSuffix(uvec2 pixel,uvec2 key,vec3 color,TransparencyTransport prefix)
{
    if(any(equal(key,uvec2(VANS_TRANSPARENCY_EMPTY_KEY))))return;
    uint index=TransparencySuffixPixel(pixel);
    if(index==VANS_TRANSPARENCY_EMPTY_KEY)return;
    TransparencySuffixRange range=TransparencyGetSuffixRange(pixel);
    uint address=TransparencySuffixHeads()+index*VANS_TRANSPARENCY_SUFFIX_HEAD_WORDS;
    uint previous=VANS_TRANSPARENCY_EMPTY_KEY,next=range.head;
    for(uint i=0u;i<range.count;++i)
    {
        uvec2 existing=TransparencySuffixKey(next);
        if(all(equal(key,existing)))return;
        if(TransparencyKeyLess(key,existing))break;
        previous=next;next=TransparencySuffixNextEntry(next);
    }
    // 节点池按总预算准入；耗尽使整帧失败，有效帧必须保留全部位置。
    uint entry=atomicAdd(transparencyMetadata[TransparencySuffixParameters()],1u);
    if(entry>=transparencyFrame.suffixEntryCount)
    {
        atomicOr(transparencyMetadata[transparencyFrame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS],1u);
        return;
    }
    uint offset=transparencyFrame.suffixOffsetWords+entry*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS;
    transparencyMetadata[offset]=key.x;transparencyMetadata[offset+1u]=key.y;
    bool invertible=all(greaterThan(prefix.transmittance,vec3(VANS_TRANSPARENCY_MIN_PREFIX_TRANSMITTANCE)));
    vec3 local=invertible?(color-prefix.radiance)/prefix.transmittance:vec3(0.0);
    uvec3 bits=invertible && !any(isnan(local)) && !any(isinf(local))?floatBitsToUint(local):uvec3(VANS_TRANSPARENCY_EMPTY_KEY);
    for(uint c=0u;c<3u;++c)transparencyMetadata[offset+2u+c]=bits[c];
    transparencyMetadata[offset+5u]=next;
    if(previous==VANS_TRANSPARENCY_EMPTY_KEY)transparencyMetadata[address]=entry;
    else transparencyMetadata[transparencyFrame.suffixOffsetWords+previous*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS+5u]=entry;
    transparencyMetadata[address+1u]=range.count+1u;
}
// 完整驻留只保存一份背景，不分配链表头，不将背景冒充表面。
void TransparencyStoreResidentBackground(uvec2 pixel,vec3 background)
{
    uint dense=TransparencyDensePixel(pixel, transparencyFrame);
    if(dense>=transparencyFrame.suffixEntryCount)return;
    uint offset=transparencyFrame.suffixOffsetWords+dense*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS;
    transparencyMetadata[offset]=VANS_TRANSPARENCY_EMPTY_KEY;transparencyMetadata[offset+1u]=VANS_TRANSPARENCY_EMPTY_KEY;
    uvec3 bits=floatBitsToUint(background);
    for(uint c=0u;c<3u;++c)transparencyMetadata[offset+2u+c]=bits[c];
    transparencyMetadata[offset+5u]=VANS_TRANSPARENCY_EMPTY_KEY;
}
bool TransparencyReadResidentBackground(uvec2 pixel,out vec3 background)
{
    background=vec3(0.0);uint dense=TransparencyDensePixel(pixel, transparencyFrame);
    if(dense>=transparencyFrame.suffixEntryCount)return false;
    uint offset=transparencyFrame.suffixOffsetWords+dense*VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS;
    if(any(notEqual(uvec2(transparencyMetadata[offset],transparencyMetadata[offset+1u]),uvec2(VANS_TRANSPARENCY_EMPTY_KEY))))return false;
    background=uintBitsToFloat(uvec3(transparencyMetadata[offset+2u],transparencyMetadata[offset+3u],transparencyMetadata[offset+4u]));
    return !any(isnan(background)) && !any(isinf(background));
}
#endif
