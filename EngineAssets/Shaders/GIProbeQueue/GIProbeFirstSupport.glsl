#ifndef GI_PROBE_FIRST_SUPPORT_GLSL
#define GI_PROBE_FIRST_SUPPORT_GLSL
const uint GI_QUEUE_FIRST_SUPPORT = 32u;

uint GI_FirstSupportHeader(uint directory)
{
    return directory + giLayout[GI_PROBE_LAYOUT_STATE].words[directory + 3u].y;
}

uint GI_FirstSupportBit(uint probe)
{
    return 1u << (probe % 32u);
}

void GI_MarkFirstSupport(uint probe)
{
    uint header = GI_FirstSupportHeader(giLayout[GI_PROBE_LAYOUT_STATE].words[4].x);
    uint bit = GI_FirstSupportBit(probe);
    uint previous = atomicOr(giLayout[GI_PROBE_LAYOUT_STATE].words[header + 1u + probe / 128u][(probe / 32u) % 4u], bit);
    if ((previous & bit) == 0u) atomicAdd(giLayout[GI_PROBE_LAYOUT_STATE].words[header].x, 1u);
}

bool GI_HasFirstSupport(uint header, uint probe)
{
    return (giLayout[GI_PROBE_LAYOUT_STATE].words[header + 1u + probe / 128u][(probe / 32u) % 4u] & GI_FirstSupportBit(probe)) != 0u;
}
#endif
