#include "VansHairGuideBinding.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <map>

namespace Vans
{
namespace
{
bool Finite(const glm::vec3& p)
{ return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
struct DisjointSet
{
    explicit DisjointSet(std::size_t size) : parent(size) { std::iota(parent.begin(), parent.end(), 0u); }
    std::uint32_t Find(std::uint32_t index)
    {
        while (parent[index] != index) { parent[index] = parent[parent[index]]; index = parent[index]; }
        return index;
    }
    void Join(std::uint32_t a, std::uint32_t b) { a = Find(a); b = Find(b); parent[std::max(a,b)] = std::min(a,b); }
    std::vector<std::uint32_t> parent;
};
std::vector<std::uint32_t> ConnectCards(const VansHairSurface& surface, DisjointSet& sets)
{
    // Imported render vertices may be split at normal/tangent seams or expanded
    // per triangle. Reconstruct physical topology using position AND UV, without
    // joining coincident cards across distinct UV seams or changing render data.
    std::map<std::array<float, 5>, std::uint32_t> vertices;
    std::vector<std::uint32_t> canonical(surface.positions.size(), std::numeric_limits<std::uint32_t>::max());
    for (const auto index : surface.triangles)
    {
        const auto& p = surface.positions[index];
        const auto& uv = surface.uvs[index];
        const auto inserted = vertices.emplace(std::array<float, 5>{p.x, p.y, p.z, uv.x, uv.y}, index);
        canonical[index] = inserted.first->second;
        if (!inserted.second) sets.Join(index, inserted.first->second);
    }
    for (std::size_t i = 0; i < surface.triangles.size(); i += 3)
    {
        sets.Join(surface.triangles[i], surface.triangles[i + 1]);
        sets.Join(surface.triangles[i], surface.triangles[i + 2]);
    }
    return canonical;
}
}

bool VansHairGuideBinding::CreateAttachment(const VansHairSurface& surface, const std::vector<VansHairGuide>& guides,
    std::uint32_t guideIndex, VansHairAttachmentRegion& region, std::string& error)
{
    VansHairSimulation validation;
    if (!validation.Initialize(guides, {}, error)) return false;
    if (guideIndex >= guides.size() || surface.positions.empty() || surface.positions.size() > 1000000 ||
        surface.uvs.size() != surface.positions.size())
    { error = "Hair attachment authoring requires a valid guide and bounded model geometry"; return false; }
    const auto center = guides[guideIndex].points.front();
    std::size_t nearest = 0;
    float distance = std::numeric_limits<float>::max();
    for (std::size_t v = 0; v < surface.positions.size(); ++v)
    {
        if (!Finite(surface.positions[v]) || !std::isfinite(surface.uvs[v].x) || !std::isfinite(surface.uvs[v].y))
        { error = "Hair attachment source contains nonfinite model positions or UVs"; return false; }
        const auto delta = surface.positions[v] - center;
        if (glm::dot(delta,delta) < distance) { distance = glm::dot(delta,delta); nearest = v; }
    }
    if (distance == std::numeric_limits<float>::max())
    { error = "Hair attachment source has no finite landmark distance"; return false; }
    VansHairAttachmentRegion draft;
    draft.center = center; draft.cardAnchor = surface.positions[nearest]; draft.cardUV = surface.uvs[nearest];
    draft.guides = {guideIndex}; region = std::move(draft);
    return true;
}

bool VansHairGuideBinding::Generate(const VansHairSurface& surface, std::uint32_t maximumGuides,
    std::uint32_t pointsPerGuide, bool rootAtMinimumV,
    std::vector<VansHairGuide>& guides, std::string& error)
{
    error.clear();
    if (surface.positions.empty() || surface.positions.size() > 1000000 ||
        surface.uvs.size() != surface.positions.size() || surface.triangles.empty() ||
        surface.triangles.size() % 3 != 0 || surface.triangles.size() > 6000000 ||
        maximumGuides == 0 || maximumGuides > 256 || pointsPerGuide < 3 || pointsPerGuide > 64)
    { error = "Hair guide generation requires indexed cards with UVs and bounded guide/point counts"; return false; }
    DisjointSet sets(surface.positions.size());
    for (std::size_t i = 0; i < surface.positions.size(); ++i)
        if (!Finite(surface.positions[i]) || !std::isfinite(surface.uvs[i].x) || !std::isfinite(surface.uvs[i].y))
        { error = "Hair source contains nonfinite positions or UVs"; return false; }
    for (auto index : surface.triangles)
        if (index >= surface.positions.size())
        { error = "Hair triangle index is outside the source mesh"; return false; }
    const auto canonical = ConnectCards(surface, sets);
    std::vector<std::vector<std::uint32_t>> cards(surface.positions.size());
    for (std::uint32_t i = 0; i < surface.positions.size(); ++i)
        if (canonical[i] == i) cards[sets.Find(i)].push_back(i);
    std::vector<VansHairGuide> candidates;
    for (auto& card : cards)
    {
        if (card.size() < 3) continue;
        std::sort(card.begin(), card.end(), [&](auto a, auto b)
        { return surface.uvs[a].y == surface.uvs[b].y ? a < b : surface.uvs[a].y < surface.uvs[b].y; });
        const float minimum = surface.uvs[card.front()].y, maximum = surface.uvs[card.back()].y;
        if (maximum - minimum < 0.0001f)
        { error = "Hair card has no root-to-tip V range; author guides explicitly for this mesh"; return false; }
        // Average each V row into a centerline. This preserves a curved card's
        // authored shape instead of replacing it with a straight root-tip line.
        std::vector<std::pair<float, glm::vec3>> rows;
        std::size_t cursor = 0;
        while (cursor < card.size())
        {
            const float v = surface.uvs[card[cursor]].y;
            glm::vec3 center(0);
            std::size_t end = cursor;
            while (end < card.size() && std::abs(surface.uvs[card[end]].y - v) < 0.00001f)
                center += surface.positions[card[end++]];
            rows.push_back({v, center / static_cast<float>(end - cursor)});
            cursor = end;
        }
        VansHairGuide guide;
        for (std::uint32_t i = 0; i < pointsPerGuide; ++i)
        {
            float t = static_cast<float>(i) / (pointsPerGuide - 1);
            if (!rootAtMinimumV) t = 1.0f - t;
            const float v = glm::mix(minimum, maximum, t);
            auto upper = std::upper_bound(rows.begin(), rows.end(), v,
                [](float value, const auto& row) { return value < row.first; });
            if (upper == rows.begin()) guide.points.push_back(rows.front().second);
            else if (upper == rows.end()) guide.points.push_back(rows.back().second);
            else
            {
                const auto& lower = *(upper - 1);
                guide.points.push_back(glm::mix(lower.second, upper->second, (v - lower.first) / (upper->first - lower.first)));
            }
        }
        candidates.push_back(std::move(guide));
    }
    if (candidates.empty()) { error = "Hair source has no usable cards"; return false; }
    // Deterministic farthest-point selection in complete curve space retains
    // both separate root regions and different locks sharing the same root.
    std::vector<VansHairGuide> result;
    const auto count = std::min<std::size_t>(maximumGuides, candidates.size());
    std::vector<float> distances(candidates.size(), std::numeric_limits<float>::max());
    std::vector<bool> chosen(candidates.size(), false);
    std::size_t selected = 0;
    while (result.size() < count)
    {
        chosen[selected] = true;
        result.push_back(candidates[selected]);
        std::size_t next = selected;
        float farthest = -1.0f;
        for (std::size_t c = 0; c < candidates.size(); ++c)
        {
            if (chosen[c]) continue;
            float distance = 0.0f;
            for (std::size_t p = 0; p < pointsPerGuide; ++p)
            { auto d = candidates[c].points[p] - candidates[selected].points[p]; distance += glm::dot(d,d); }
            distances[c] = std::min(distances[c], distance);
            if (distances[c] > farthest) { farthest = distances[c]; next = c; }
        }
        selected = next;
    }
    VansHairSimulation validation;
    if (!validation.Initialize(result, {}, error)) return false;
    guides = std::move(result);
    return true;
}

bool VansHairGuideBinding::Bind(const VansHairSurface& surface, const std::vector<VansHairGuide>& guides, bool rootAtMinimumV,
    std::vector<VansHairVertexInfluence>& influences, std::string& error,
    const std::vector<VansHairAttachmentRegion>& regions, float rootAttachmentFalloff)
{
    VansHairSimulation validation;
    VansHairSimulationSettings settings;
    settings.rootAttachmentFalloff = rootAttachmentFalloff;
    if (!validation.Initialize(guides, settings, error, regions)) return false;
    const auto& vertices = surface.positions;
    if (vertices.empty() || vertices.size() > 1000000 || surface.uvs.size() != vertices.size() ||
        surface.triangles.empty() || surface.triangles.size() % 3 != 0 || surface.triangles.size() > 6000000)
    { error = "Hair binding requires bounded indexed cards with root-to-tip UVs"; return false; }
    DisjointSet sets(vertices.size());
    for (const auto index : surface.triangles)
        if (index >= vertices.size()) { error = "Hair triangle index is outside the source mesh"; return false; }
    for (std::size_t v = 0; v < vertices.size(); ++v)
        if (!Finite(vertices[v]) || !std::isfinite(surface.uvs[v].x) || !std::isfinite(surface.uvs[v].y))
        { error = "Hair binding contains nonfinite positions or UVs"; return false; }
    ConnectCards(surface, sets);
    std::vector<std::uint32_t> attachmentCards;
    std::vector<std::int64_t> guideAttachmentCards(guides.size(), -1);
    for (const auto& region : regions)
    {
        std::uint32_t nearest = 0;
        float distance = std::numeric_limits<float>::max();
        for (std::uint32_t v = 0; v < vertices.size(); ++v)
        {
            if (glm::length(surface.uvs[v] - region.cardUV) > .002f) continue;
            const auto delta = vertices[v] - region.cardAnchor;
            if (glm::dot(delta,delta) < distance) { distance = glm::dot(delta,delta); nearest = v; }
        }
        if (distance > .002f * .002f)
        { error = "Hair attachment card landmark no longer matches the model; regenerate scalp attachments"; return false; }
        const auto owner = sets.Find(nearest);
        attachmentCards.push_back(owner);
        for (const auto guide : region.guides)
        {
            if (guideAttachmentCards[guide] >= 0 && guideAttachmentCards[guide] != owner)
            { error = "A scalp-attached guide cannot belong to different cards"; return false; }
            guideAttachmentCards[guide] = owner;
        }
    }
    std::vector<float> minimum(vertices.size(), std::numeric_limits<float>::max());
    std::vector<float> maximum(vertices.size(), std::numeric_limits<float>::lowest());
    for (std::uint32_t v = 0; v < vertices.size(); ++v)
    {
        const auto card = sets.Find(v);
        minimum[card] = std::min(minimum[card], surface.uvs[v].y);
        maximum[card] = std::max(maximum[card], surface.uvs[v].y);
    }
    std::vector<VansHairVertexInfluence> result;
    result.reserve(vertices.size());
    for (std::uint32_t v = 0; v < vertices.size(); ++v)
    {
        const auto& vertex = vertices[v];
        const auto card = sets.Find(v);
        if (maximum[card] - minimum[card] < 0.0001f)
        { error = "Hair card has no root-to-tip V range"; return false; }
        float longitudinal = (surface.uvs[v].y - minimum[card]) / (maximum[card] - minimum[card]);
        if (!rootAtMinimumV) longitudinal = 1.0f - longitudinal;
        struct Candidate { float distance; std::uint32_t first, second; float blend, rootWeight; };
        std::array<Candidate, 2> nearest;
        for (auto& candidate : nearest) candidate = {std::numeric_limits<float>::max(), 0, 0, 0, 0};
        std::uint32_t segment = 0;
        for (std::size_t g = 0; g < guides.size(); ++g)
        {
            const auto& guide = guides[g];
            const auto count = static_cast<std::uint32_t>(guide.points.size() - 1);
            // Outer hair must not inherit a hidden pin through a nearby inner
            // guide. Its entire deformation binding uses free guides instead.
            if (guideAttachmentCards[g] >= 0 && guideAttachmentCards[g] != card)
            { segment += count; continue; }
            const float coordinate = longitudinal * count;
            const auto p = std::min(static_cast<std::uint32_t>(coordinate), count - 1);
            const float t = coordinate - p;
            const auto d = vertex - glm::mix(guide.points[p], guide.points[p + 1], t);
            Candidate candidate{glm::dot(d,d), segment + p, segment + p, 0.0f,
                HairRootAttachmentWeight(longitudinal, count, rootAttachmentFalloff)};
            // Compare equivalent longitudinal locations, never a neighbouring
            // lock's tip against a scalp vertex. Both root influences are fixed.
            if (t > 0.5f && p + 1 < count)
            { candidate.second += 1; candidate.blend = t - 0.5f; }
            else if (t < 0.5f && p > 0)
            { candidate.second -= 1; candidate.blend = 0.5f - t; }
            segment += count;
            for (auto& entry : nearest)
                if (candidate.distance < entry.distance) std::swap(entry, candidate);
        }
        VansHairVertexInfluence influence;
        if (nearest.front().distance == std::numeric_limits<float>::max())
        { error = "Hair cards require a free guide or their own attached guide; regenerate guides and attachments"; return false; }
        double sum = 0.0;
        double rootSum = 0;
        for (std::size_t i = 0; i < nearest.size(); ++i)
        {
            influence.segments[i * 2] = nearest[i].first;
            influence.segments[i * 2 + 1] = nearest[i].second;
            const float weight = nearest[i].distance == std::numeric_limits<float>::max() ? 0.0f :
                1.0f / (nearest[i].distance + 0.000001f);
            influence.weights[i * 2] = weight * (1.0f - nearest[i].blend);
            influence.weights[i * 2 + 1] = weight * nearest[i].blend;
            sum += weight;
            rootSum += double(weight) * nearest[i].rootWeight;
        }
        for (auto& weight : influence.weights) weight = static_cast<float>(weight / sum);
        const float root = static_cast<float>(rootSum / sum);
        float attached = 0;
        for (std::size_t r = 0; r < regions.size(); ++r)
            if (attachmentCards[r] == card)
                attached = std::max(attached, HairAttachmentWeight(vertex, regions[r]));
        const float combined = CombineHairAttachmentWeights(root, attached);
        {
            // A guide's first segment already provides its kinematic scalp
            // transform. Reuse that palette entry for arbitrary scalp vertices;
            // this needs no additional renderer matrices, attributes or passes.
            std::uint32_t rootSegment = 0, cursor = 0;
            float rootDistance = std::numeric_limits<float>::max();
            for (std::size_t g = 0; g < guides.size(); ++g)
            {
                const auto& guide = guides[g];
                if (guideAttachmentCards[g] >= 0 && guideAttachmentCards[g] != card)
                { cursor += static_cast<std::uint32_t>(guide.points.size() - 1); continue; }
                const auto delta = vertex - guide.points.front();
                if (glm::dot(delta,delta) < rootDistance)
                { rootDistance = glm::dot(delta,delta); rootSegment = cursor; }
                cursor += static_cast<std::uint32_t>(guide.points.size() - 1);
            }
            // 所有顶点均保留三路动态影响和一路头部刚性影响；权重归零时
            // 不切换槽位布局，避免固定区与自由区之间出现绑定突变。
            std::array<std::size_t, 4> order{0,1,2,3};
            std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return influence.weights[a] > influence.weights[b]; });
            VansHairVertexInfluence bound;
            const float retained = influence.weights[order[0]] + influence.weights[order[1]] + influence.weights[order[2]];
            for (std::size_t i = 0; i < 3; ++i)
            {
                bound.segments[i] = influence.segments[order[i]];
                bound.weights[i] = (1 - combined) * influence.weights[order[i]] / retained;
            }
            bound.segments[3] = rootSegment;
            bound.weights[3] = combined;
            bound.attachmentWeight = attached;
            bound.rootAttachmentWeight = root;
            influence = bound;
        }
        result.push_back(influence);
    }
    influences = std::move(result);
    return true;
}
}
