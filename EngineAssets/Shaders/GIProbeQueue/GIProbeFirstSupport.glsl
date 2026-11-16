#ifndef GI_PROBE_FIRST_SUPPORT_GLSL
#define GI_PROBE_FIRST_SUPPORT_GLSL
const uint GI_QUEUE_FIRST_SUPPORT = 32u;

uint GI_FirstSupportHeader(uint directory)
{
    return directory + giLayout.words[directory + 3u].y;
}

uint GI_FirstSupportBit(uint probe)
{
    return 1u << (probe % 32u);
}

void GI_MarkFirstSupport(uint probe)
{
    uint header = GI_FirstSupportHeader(giLayout.words[4].x);
    uint bit = GI_FirstSupportBit(probe);
    uint previous = atomicOr(giLayout.words[header + 1u + probe / 128u][(probe / 32u) % 4u], bit);
    if ((previous & bit) == 0u) atomicAdd(giLayout.words[header].x, 1u);
}

bool GI_HasFirstSupport(uint header, uint probe)
{
    return (giLayout.words[header + 1u + probe / 128u][(probe / 32u) % 4u] & GI_FirstSupportBit(probe)) != 0u;
}
#endif
