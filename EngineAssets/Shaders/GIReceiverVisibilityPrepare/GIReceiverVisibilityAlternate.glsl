#include "../SSGI/SSGIDirectionalGeometry.glsl"

bool GI_HasPrimaryReceiver(ivec2 pixel, vec4 position, vec3 normal, float material, float footprint)
{
    ivec2 base = ivec2(floor((vec2(pixel) - 2.0) * 0.25));
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x)
    {
        ivec2 tap = base + ivec2(x, y);
        if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, ivec2(frame.xy)))) continue;
        vec4 surface = records[tap.y * int(frame.x) + tap.x].surface;
        if (GI_ReceiverSurfaceMatches(surface, position, normal, material, footprint * 2.0)) return true;
    }
    return false;
}

uint GI_AlternateProbeKeys(vec4 position, vec3 normal, bool twoSided, inout GIReceiverVisibilityRecord record)
{
    Region region = regions[0];
    uint count = 0u;
    for (uint side = 0u; side < (twoSided ? 2u : 1u); ++side)
    {
        GIProbeCandidateLayers layers = GI_GatherProbeCandidateLayers(0u, ivec3(region.countsPriority.xyz),
            position.xyz, side == 0u ? normal : -normal, region.minimum.xyz, region.sizeBias.xyz, region.sizeBias.w);
        if (!layers.fine.neighbor) continue;
        for (uint tap = 0u; tap < 8u; ++tap)
        {
            uint probe = layers.fine.probes[tap];
            if (probe == GI_INVALID_ADDRESS || layers.fine.weights[tap] <= 0.0) continue;
            uint address = GI_ProbeStateAddress(0u, probe);
            if (address == GI_INVALID_ADDRESS) continue;
            GIProbeState state = currentStates[0].states[address];
            if (!GI_ProbeContributes(state) || state.metadata.w != GI_ProbeSlotGeneration(0u, probe)) continue;
            uint key = GI_ReceiverProbeKey(0u, probe);
            if (any(equal(record.probes[0], uvec4(key))) || any(equal(record.probes[1], uvec4(key))) ||
                any(equal(record.probes[2], uvec4(key))) || any(equal(record.probes[3], uvec4(key)))) continue;
            record.probes[count >> 2u][count & 3u] = key;
            ++count;
        }
    }
    return count;
}

const uint GI_RECEIVER_ALTERNATE_WORK = GI_RECEIVER_RAY_BUDGET + GI_RECEIVER_URGENT_RAYS;
const uint GI_RECEIVER_ALTERNATE_RAYS = 2048u;

uint GI_ReserveAlternateRay()
{
    if (atomicAdd(tasks[GI_RECEIVER_ALTERNATE_WORK].y, 1u) >= GI_RECEIVER_ALTERNATE_RAYS)
        return GI_INVALID_ADDRESS;
    // 主 Prepare 已结束。每次领取一个尚未检查的公平槽，只写原来的空哨兵。
    for (uint slot = atomicAdd(tasks[GI_RECEIVER_ALTERNATE_WORK].x, 1u);
         slot < GI_RECEIVER_FAIR_RAYS; slot = atomicAdd(tasks[GI_RECEIVER_ALTERNATE_WORK].x, 1u))
    {
        if (tasks[slot].x == GI_INVALID_ADDRESS) return slot;
    }
    return GI_INVALID_ADDRESS;
}

void GI_PrepareAlternateReceiver(uvec2 coord, uint index, uint total, uint maximumAge)
{
    if (!GI_LayoutIsFixedWorld() || GI_LayoutRegionCount() != 1u ||
        uint(tasks.length()) <= GI_RECEIVER_ALTERNATE_WORK + 1u) return;

    ivec2 size = ivec2(screenSize.xy);
    ivec2 origin = ivec2(coord) * 4;
    ivec2 end = min(origin + 4, size);
    float material = float(MATERIAL_ID_TREE);
    GIReceiverVisibilityRecord best;
    vec4 bestPosition;
    vec3 bestNormal;
    ivec2 bestPixel;
    uint bestCount = 0u, bestScore = 0u;
    int bestDistance = 32;
    // 保留原格中心。只对当前表面无原锚点、且需要邻域探针遮挡证据的树叶选取备用位置。
    for (int y = origin.y; y < end.y; ++y) for (int x = origin.x; x < end.x; ++x)
    {
        ivec2 pixel = ivec2(x, y);
        if (round(texelFetch(inputMaterial, pixel, 0).z) != material) continue;
        vec4 position = texelFetch(inputPosition, pixel, 0);
        if (!(position.w > 0.0)) continue;
        uint root = GI_LayoutLocateRoot(0u, position.xyz);
        if (root == GI_INVALID_ADDRESS || GI_LayoutNodeNeighborCell(root) == GI_INVALID_ADDRESS) continue;
        vec4 shading = texelFetch(inputNormal, pixel, 0);
        if (!(dot(shading.xyz, shading.xyz) > 0.0)) continue;
        float footprint;
        vec3 normal = SSGI_DirectionalGeometricNormal(inputPosition, inputNormal, pixel, size,
            position, normalize(shading.xyz), footprint);
        if (any(isnan(normal)) || any(isinf(normal))) continue;
        if (GI_HasPrimaryReceiver(pixel, position, normal, material, footprint)) continue;
        vec4 surface = SSGI_EncodeSurface(position.xyz, normal, material);
        uint score = 1u;
        // 用同表面匹配给格内叶片排序；最终消费者仍以自身法线和世界足迹严格匹配。
        for (int sy = origin.y; sy < end.y; ++sy) for (int sx = origin.x; sx < end.x; ++sx)
        {
            ivec2 samplePixel = ivec2(sx, sy);
            if (all(equal(samplePixel, pixel)) || round(texelFetch(inputMaterial, samplePixel, 0).z) != material) continue;
            vec4 other = texelFetch(inputPosition, samplePixel, 0);
            if (other.w > 0.0 && GI_ReceiverSurfaceMatches(surface, other, normal, material, footprint * 2.0)) ++score;
        }
        ivec2 centerDelta = pixel - (origin + 2);
        int distance = centerDelta.x * centerDelta.x + centerDelta.y * centerDelta.y;
        if (score < bestScore || (score == bestScore && distance >= bestDistance)) continue;
        GIReceiverVisibilityRecord candidate;
        candidate.surface = surface;
        candidate.metadata = uvec4(0u, frame.z, 0u, 0u);
        candidate.anchor = vec4(footprint, 0.0, 0.0, 0.0);
        for (uint i = 0u; i < 4u; ++i) candidate.probes[i] = uvec4(GI_INVALID_ADDRESS);
        GI_SetReceiverBias(pixel, position, normal, material, footprint);
        uint count = GI_AlternateProbeKeys(position, normal, shading.w > 0.001, candidate);
        if (count == 0u) continue;
        best = candidate;
        bestPosition = position;
        bestNormal = normal;
        bestPixel = pixel;
        bestCount = count;
        bestScore = score;
        bestDistance = distance;
    }
    if (bestCount == 0u) return;

    float footprint = best.anchor.x;
    if (frame.z != 0u && historyHeader.x != 0u && historyHeader.w != 0u)
    {
        float nearest = 3.402823e38;
        vec2 uv = (vec2(bestPixel) + 0.5) / vec2(size) - texelFetch(inputMotion, bestPixel, 0).xy + jitter.xy;
        if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0))))
        {
            ivec2 base = ivec2(round((uv * vec2(size) - 2.5) * 0.25)) - 1;
            for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x)
            {
                ivec2 tap = base + ivec2(x, y);
                if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, ivec2(frame.xy)))) continue;
                uint link = uint(history[tap.y * int(frame.x) + tap.x].anchor.z);
                if (link == 0u || link > min(historyHeader.w, GI_RECEIVER_ALTERNATE_RECORDS)) continue;
                uint address = total + link - 1u;
                if (address < uint(history.length()))
                    GI_ConsiderReceiverHistory(history[address], bestPosition, bestNormal, material, footprint,
                        bestCount, maximumAge, best, nearest);
            }
        }
    }
    uint recordIndex = atomicAdd(outputHeader.w, 1u);
    if (recordIndex >= GI_RECEIVER_ALTERNATE_RECORDS || total + recordIndex >= uint(records.length())) return;
    uint destination = total + recordIndex;
    uint mask = (1u << bestCount) - 1u;
    uint traceMask = mask & ~best.metadata.z;
    if (best.metadata.z != 0u && frame.z - best.metadata.y >= GI_RECEIVER_REFRESH_FRAMES)
        traceMask = mask;
    best.anchor.w = uintBitsToFloat(best.metadata.z | (best.metadata.w << 16u));
    uint scheduled = 0u;
    for (uint i = 0u; i < bestCount; ++i)
    {
        uint bit = 1u << i;
        if ((traceMask & bit) == 0u) continue;
        uint slot = GI_ReserveAlternateRay();
        if (slot == GI_INVALID_ADDRESS) break;
        tasks[slot] = uvec2(destination, i);
        scheduled |= bit;
    }
    // 未完整补测时继续使用旧原点，保留其余确认为有效的遮挡位。
    if (scheduled == mask)
    {
        best.surface = SSGI_EncodeSurface(bestPosition.xyz, bestNormal, material);
        best.anchor.x = footprint;
        best.metadata.y = frame.z;
    }
    best.metadata.zw &= uvec2(~scheduled);
    if (scheduled != 0u) atomicAdd(tasks[GI_RECEIVER_ALTERNATE_WORK + 1u].x, uint(bitCount(scheduled)));
    records[destination] = best;
    if (best.metadata.z != 0u || scheduled != 0u)
        records[index].anchor.z = float(recordIndex + 1u);
}
