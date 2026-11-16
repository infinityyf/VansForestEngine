#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace VansGraphics
{
    struct VansTerrainRvtPairDemand
    {
        uint32_t detailKey;
        uint32_t parentKey;
        uint64_t score;
        uint64_t pixels;
        uint32_t mip;
    };

    // Admit complete GPU filter pairs by marginal screen demand per new slot.
    // Parent sharing changes both benefit and cost after each allocation. A
    // virtual key belongs to its own pair and at most four child pairs, keeping
    // the marginal-benefit lookup local rather than scanning every other pair.
    inline std::vector<size_t> VansSelectTerrainRvtPairs(const std::vector<VansTerrainRvtPairDemand>& demand,
        const std::vector<uint32_t>& coverage, size_t capacity)
    {
        std::vector<uint32_t> keys(coverage);
        keys.reserve(coverage.size() + demand.size() * 2);
        for (const auto& pair : demand)
        {
            keys.push_back(pair.detailKey);
            keys.push_back(pair.parentKey);
        }
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        const auto indexOf = [&](uint32_t key)
        {
            return static_cast<size_t>(std::lower_bound(keys.begin(), keys.end(), key) - keys.begin());
        };
        std::vector<uint8_t> selected(keys.size());
        size_t selectedCount = 0;
        for (const auto key : coverage)
        {
            auto& entry = selected[indexOf(key)];
            selectedCount += entry == 0;
            entry = 1;
        }
        if (selectedCount >= capacity || demand.empty())
            return {};

        struct PairIndices { size_t detail, parent; };
        std::vector<PairIndices> pairs;
        pairs.reserve(demand.size());
        std::vector<size_t> offsets(keys.size() + 1);
        std::vector<uint8_t> complete(demand.size());
        for (size_t i = 0; i < demand.size(); ++i)
        {
            const PairIndices pair{indexOf(demand[i].detailKey), indexOf(demand[i].parentKey)};
            pairs.push_back(pair);
            ++offsets[pair.detail + 1];
            if (pair.parent != pair.detail)
                ++offsets[pair.parent + 1];
            complete[i] = selected[pair.detail] && selected[pair.parent];
        }
        for (size_t i = 1; i < offsets.size(); ++i)
            offsets[i] += offsets[i - 1];
        std::vector<size_t> affected(offsets.back());
        std::vector<size_t> cursor(offsets.begin(), offsets.end() - 1);
        for (size_t i = 0; i < pairs.size(); ++i)
        {
            const auto pair = pairs[i];
            affected[cursor[pair.detail]++] = i;
            if (pair.parent != pair.detail)
                affected[cursor[pair.parent]++] = i;
        }
        std::vector<size_t> admitted;
        admitted.reserve(std::min(demand.size(), capacity - selectedCount));
        while (selectedCount < capacity)
        {
            size_t best = demand.size(), bestCost = 0;
            uint64_t bestBenefit = 0;
            for (size_t i = 0; i < demand.size(); ++i)
            {
                const auto& pair = demand[i];
                const auto indices = pairs[i];
                const size_t cost = (selected[indices.detail] ? 0 : 1) +
                    (indices.parent != indices.detail && !selected[indices.parent] ? 1 : 0);
                if (!cost || selectedCount + cost > capacity)
                    continue;
                const auto available = [&](size_t key)
                {
                    return key == indices.detail || key == indices.parent || selected[key] != 0;
                };
                uint64_t benefit = 0;
                const auto accumulate = [&](size_t key, bool skipShared)
                {
                    for (size_t entry = offsets[key]; entry < offsets[key + 1]; ++entry)
                    {
                        const size_t index = affected[entry];
                        const auto other = pairs[index];
                        if (skipShared && (other.detail == indices.detail || other.parent == indices.detail))
                            continue;
                        if (!complete[index] && available(other.detail) && available(other.parent))
                            benefit += demand[index].score;
                    }
                };
                accumulate(indices.detail, false);
                if (indices.parent != indices.detail)
                    accumulate(indices.parent, true);
                if (!benefit)
                    continue;
                bool better = best == demand.size();
                if (!better)
                {
                    const auto& previous = demand[best];
                    if (benefit * bestCost != bestBenefit * cost)
                        better = benefit * bestCost > bestBenefit * cost;
                    else if (benefit != bestBenefit)
                        better = benefit > bestBenefit;
                    else if (pair.score != previous.score)
                        better = pair.score > previous.score;
                    else if (pair.pixels != previous.pixels)
                        better = pair.pixels > previous.pixels;
                    else if (pair.mip != previous.mip)
                        better = pair.mip > previous.mip;
                    else
                        better = pair.detailKey < previous.detailKey;
                }
                if (better)
                {
                    best = i;
                    bestCost = cost;
                    bestBenefit = benefit;
                }
            }
            if (best == demand.size())
                break;
            const auto pair = pairs[best];
            selectedCount += selected[pair.detail] == 0;
            selected[pair.detail] = 1;
            selectedCount += selected[pair.parent] == 0;
            selected[pair.parent] = 1;
            const auto update = [&](size_t key)
            {
                for (size_t entry = offsets[key]; entry < offsets[key + 1]; ++entry)
                {
                    const size_t index = affected[entry];
                    complete[index] = selected[pairs[index].detail] && selected[pairs[index].parent];
                }
            };
            update(pair.detail);
            if (pair.parent != pair.detail)
                update(pair.parent);
            admitted.push_back(best);
        }
        return admitted;
    }
}
