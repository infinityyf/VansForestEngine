#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansReflectionProbeStreaming.h"
#include "../VansRenderBounds.h"
#include "../VansRenderFrame.h"
#include "../../Util/VansJobSystem.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <map>
#include <set>

namespace VansGraphics
{
    namespace
    {
        using Vans::VansAssetGuid;
        using Vans::VansIOPriority;
        using ReadStatus = VansReflectionProbeReadStatus;
        enum class Demand : uint8_t { None, Prefetch, Detail, Coverage, NearCoverage };
        constexpr double DemandInterval = 0.1;

        VansRenderAABB Influence(const VansReflectionProbeDesc& p)
        {
            if (p.shape == ReflectionProbeShape::Box)
            {
                const glm::vec3 fade(std::max(p.blendDistance, 0.001f));
                return {p.boxMin - fade, p.boxMax + fade};
            }
            const glm::vec3 radius(std::max(p.radius, 0.001f));
            return {p.position - radius, p.position + radius};
        }

        float Distance(const VansRenderAABB& bounds, const glm::vec3& point)
        {
            return glm::length(point - glm::clamp(point, bounds.min, bounds.max));
        }

        Demand CurrentDemand(const VansReflectionProbeDesc& probe, const VansRenderAABB& bounds,
            const VansRenderClipFrustum& visible, float distance, float nearDistance)
        {
            const bool coverage = probe.residencyClass == Vans::VansReflectionProbeResidencyClass::Coverage;
            if (coverage && distance <= nearDistance) return Demand::NearCoverage;
            if (!visible.IntersectsAABB(bounds.min, bounds.max)) return Demand::None;
            return coverage ? Demand::Coverage : Demand::Detail;
        }

        struct ContentCommand
        {
            uint64_t ticket;
            VansAssetGuid partition;
            VansAssetGuid probe;
            VansIOPriority priority;
            bool cancel = false;
        };

        struct Content
        {
            std::shared_ptr<Vans::VansAsyncIO> io;
            VansReflectionProbeReadQueue queue;
            std::vector<VansReflectionProbeReadResult> ready;
            bool pending = false;
            Content(std::shared_ptr<Vans::VansAsyncIO> service, Vans::VansDirectoryMount mount,
                Vans::VansSceneReflectionProbeConfig config)
                : io(std::move(service)), queue(*io, std::move(mount), std::move(config)) {}

            void Pump(const std::vector<ContentCommand>& commands)
            {
                for (const auto& item : commands)
                {
                    if (item.cancel) queue.Cancel(item.ticket);
                    else if (!queue.Request(item.ticket, item.partition, item.probe, item.priority))
                    {
                        VansReflectionProbeReadResult result;
                        result.request = item.ticket;
                        result.partition = item.partition;
                        result.probe = item.probe;
                        result.error = "Reflection read admission failed";
                        ready.push_back(std::move(result));
                    }
                }
                queue.Pump();
                VansReflectionProbeReadResult result;
                while (queue.TryPop(result)) ready.push_back(std::move(result));
                pending = queue.HasPendingWork();
            }
        };
    }

    struct VansReflectionProbeStreaming::State
    {
        struct Candidate
        {
            Demand demand = Demand::None;
            float distance = 0.0f;
            uint32_t slot = UINT32_MAX;
        };
        struct PageSlot
        {
            std::shared_ptr<VansReflectionProbeStreamPage> page;
            std::shared_ptr<const VansReflectionProbePageAllocation> retiring;
            std::vector<size_t> members;
            std::vector<uint64_t> tickets;
            VansAssetGuid partition;
            uint64_t bytes = 0;
            double lastNeeded = 0.0;
            bool Reusable() const { return !page && (!retiring || retiring->released.load(std::memory_order_acquire)); }
        };
        Vans::VansSceneReflectionProbeStreamingConfig settings;
        std::shared_ptr<Content> content;
        std::shared_ptr<Vans::VansJobGroup> job;
        std::vector<ContentCommand> commands;
        std::array<PageSlot, ReflectionProbeMaxTexturePages> slots;
        Pages published;
        std::vector<Candidate> candidates;
        std::vector<size_t> order;
        std::map<uint64_t, std::pair<uint32_t, uint32_t>> reads;
        std::map<uint32_t, uint64_t> singleCubeBytes;
        std::set<VansAssetGuid> failed;
        std::set<VansAssetGuid> reopen;
        uint64_t nextTicket = 1;
        uint64_t publication = 1;
        double demandTime = -1.0;
        double predictionUntil = -1.0;
        double scratchIdleSince = -1.0;
        uint64_t lastUsage = UINT64_MAX;
        uint32_t preparingPages = 0;
        bool hasIdlePage = false;
        bool admissionDirty = true;
        bool reclaiming = false;
        VansRenderViewSnapshot previous;
        bool refresh = true;

        void PollJobs()
        {
            if (job && job->IsComplete())
            {
                if (job->HasErrors())
                {
                    VANS_LOG_ERROR("[ReflectionProbe] Content worker failed: " << job->GetError());
                    content.reset();
                }
                job.reset();
            }
        }

        void Dispatch()
        {
            auto& workers = Vans::VansJobSystem::Get();
            if (content && !job && workers.IsRunning() && (!commands.empty() || content->pending || !reopen.empty()))
            {
                auto items = std::move(commands);
                commands.clear();
                job = workers.QueueJobGroup({[source = content, items = std::move(items)] { source->Pump(items); }});
            }
        }

        bool Plan(const VansRenderViewSnapshot& view, double now, const std::vector<VansReflectionProbeDesc>& probes)
        {
            const bool cut = demandTime < 0.0 || view.cameraIdentity != previous.cameraIdentity ||
                view.cameraCutSerial != previous.cameraCutSerial;
            const float travelled = glm::length(view.position - previous.position);
            const bool predictionExpired = predictionUntil >= 0.0 && now >= predictionUntil;
            const bool changed = cut || predictionExpired || travelled >= 2.0f ||
                glm::dot(view.forward, previous.forward) < 0.98480775f ||
                view.projection != previous.projection || view.viewportWidth != previous.viewportWidth ||
                view.viewportHeight != previous.viewportHeight;
            if (!refresh && (!changed || (!cut && now - demandTime < DemandInterval))) return false;
            const auto dt = now - demandTime;
            glm::vec3 future = view.position;
            predictionUntil = -1.0;
            if (!cut && dt > 0.0 && travelled >= 0.01f && travelled < settings.releaseDistanceMeters &&
                (!predictionExpired || travelled >= 2.0f))
            {
                const float extrapolation = std::min(float(settings.prefetchSeconds / dt),
                    80.0f * settings.prefetchSeconds / std::max(travelled, 0.001f));
                future += (view.position - previous.position) * extrapolation;
                if (settings.prefetchSeconds > 0.0f) predictionUntil = now + settings.prefetchSeconds;
            }
            auto wider = view.projection;
            const float fov = std::clamp(view.fieldOfViewRadians, 0.05f, 3.0f);
            const float widen = std::tan(fov * 0.5f) / std::tan(std::min(1.5f, fov * 0.5f + 0.13089969f));
            wider[0][0] *= widen;
            wider[1][1] *= widen;
            const VansRenderClipFrustum visible(view.projection * view.view);
            const VansRenderClipFrustum prefetch(wider * view.view);
            order.clear();
            candidates.resize(probes.size());
            for (size_t i = 0; i < probes.size(); ++i)
            {
                const auto& probe = probes[i];
                auto& c = candidates[i];
                const auto old = c.demand;
                const auto bounds = Influence(probe);
                c.distance = Distance(bounds, view.position);
                c.demand = Demand::None;
                if (probe.CanSample() && !failed.count(probe.partitionId) && !reopen.count(probe.partitionId))
                {
                    c.demand = CurrentDemand(probe, bounds, visible, c.distance, settings.nearDistanceMeters);
                    if (c.demand == Demand::None && (Distance(bounds, future) <= settings.nearDistanceMeters ||
                        (c.distance <= settings.releaseDistanceMeters && prefetch.IntersectsAABB(bounds.min, bounds.max))))
                        c.demand = Demand::Prefetch;
                }
                if (c.slot < slots.size() && (old != Demand::None || c.demand != Demand::None))
                    slots[c.slot].lastNeeded = now;
                if (c.demand != Demand::None) order.push_back(i);
            }
            std::sort(order.begin(), order.end(), [&](size_t a, size_t b)
            {
                const auto& x = candidates[a]; const auto& y = candidates[b];
                if (x.demand != y.demand) return x.demand > y.demand;
                if (x.distance != y.distance) return x.distance < y.distance;
                return a < b;
            });
            previous = view;
            demandTime = now;
            refresh = false;
            admissionDirty = true;
            return true;
        }

        uint64_t Bytes() const
        {
            uint64_t bytes = 0;
            for (const auto& slot : slots) if (!slot.Reusable()) bytes += slot.bytes;
            return bytes;
        }

        uint64_t RetiringBytes() const
        {
            uint64_t bytes = 0;
            for (const auto& slot : slots)
                if (!slot.page && !slot.Reusable()) bytes += slot.bytes;
            return bytes;
        }

        uint32_t FindVictim(Demand weakest, float farthest, const VansRenderViewSnapshot& view,
            const std::vector<VansReflectionProbeDesc>& probes) const
        {
            const VansRenderClipFrustum visible(view.projection * view.view);
            uint32_t victim = UINT32_MAX;
            for (uint32_t id = 0; id < slots.size(); ++id)
            {
                const auto& slot = slots[id];
                if (!slot.page) continue;
                Demand demand = Demand::None;
                float distance = std::numeric_limits<float>::max();
                for (auto i : slot.members)
                {
                    if (!probes[i].CanSample()) continue;
                    const auto bounds = Influence(probes[i]);
                    const auto memberDistance = Distance(bounds, view.position);
                    auto memberDemand = CurrentDemand(probes[i], bounds, visible, memberDistance, settings.nearDistanceMeters);
                    if (memberDemand == Demand::None && candidates[i].demand == Demand::Prefetch)
                        memberDemand = Demand::Prefetch;
                    if (memberDemand > demand) distance = memberDistance;
                    else if (memberDemand == demand) distance = std::min(distance, memberDistance);
                    demand = std::max(demand, memberDemand);
                }
                if (demand == Demand::NearCoverage) continue;
                if (demand < weakest || (demand == weakest && (distance > farthest ||
                    (distance == farthest && victim < slots.size() && slot.lastNeeded < slots[victim].lastNeeded))))
                {
                    victim = id;
                    weakest = demand;
                    farthest = distance;
                }
            }
            return victim;
        }

        void Retire(uint32_t id, std::vector<ReflectionProbeBakeResult>& results, const char* status)
        {
            auto& slot = slots[id];
            if (!slot.page) return;
            if (published[id])
            {
                published[id].reset();
                ++publication;
            }
            for (auto ticket : slot.tickets)
                if (reads.erase(ticket)) commands.push_back({ticket, {}, {}, VansIOPriority::Normal, true});
            for (auto index : slot.members)
            {
                candidates[index].slot = UINT32_MAX;
                auto& result = results[index];
                result.valid = false;
                result.texturePage = UINT32_MAX;
                result.status = status;
            }
            slot.page->Cancel();
            slot.retiring = slot.page->AllocationLifetime();
            slot.page.reset();
            slot.members.clear();
            slot.tickets.clear();
        }

        bool Harvest(const std::vector<VansReflectionProbeDesc>& probes,
            std::vector<ReflectionProbeBakeResult>& results)
        {
            if (job || !content) return false;
            bool changed = false;
            for (auto& item : content->ready)
            {
                const auto it = reads.find(item.request);
                if (it == reads.end()) continue;
                const auto [id, layer] = it->second;
                reads.erase(it);
                auto& slot = slots[id];
                if (!slot.page || item.partition != slot.partition) continue;
                if (item.probe != probes[slot.members[layer]].id || item.status != ReadStatus::Ready ||
                    !slot.page->AcceptCube(layer, std::move(item)))
                {
                    failed.insert(slot.partition);
                    const auto status = item.status == ReadStatus::Missing ? "Missing partition cache" :
                        item.status == ReadStatus::ConfigMismatch ? "Capture mismatch" : "Invalid partition cache";
                    VANS_LOG_WARN("[ReflectionProbe] Partition " << item.partition.ToString() << ' ' << status << ": " << item.error);
                    for (uint32_t i = 0; i < slots.size(); ++i)
                        if (slots[i].partition == item.partition) Retire(i, results, status);
                    for (size_t i = 0; i < probes.size(); ++i)
                        if (probes[i].partitionId == item.partition && probes[i].CanSample())
                        {
                            results[i].status = status;
                        }
                    refresh = true;
                }
                else
                {
                    results[slot.members[layer]].status = "Uploading";
                }
                changed = true;
            }
            content->ready.clear();
            return changed;
        }
    };

    VansReflectionProbeStreaming::VansReflectionProbeStreaming(std::shared_ptr<Vans::VansAsyncIO> io,
        Vans::VansDirectoryMount mount, Vans::VansSceneReflectionProbeConfig config)
        : m_State(std::make_unique<State>())
    {
        m_State->settings = config.streaming;
        if (io && mount) m_State->content = std::make_shared<Content>(std::move(io), std::move(mount), std::move(config));
    }

    VansReflectionProbeStreaming::~VansReflectionProbeStreaming()
    {
        for (auto& slot : m_State->slots) if (slot.page) slot.page->Cancel();
    }

    bool VansReflectionProbeStreaming::Tick(VansReflectionProbePageUpload& upload,
        const VansRenderViewSnapshot& view, double now, const std::vector<VansReflectionProbeDesc>& probes,
        std::vector<ReflectionProbeBakeResult>& results)
    {
        auto& s = *m_State;
        if (!s.content || probes.empty()) return false;
        s.PollJobs();
        if (!s.content)
        {
            for (uint32_t id = 0; id < s.slots.size(); ++id)
                if (!s.published[id]) s.Retire(id, results, "Reflection content worker failed");
            s.preparingPages = 0;
            return true;
        }
        bool changed = s.Harvest(probes, results);
        if (!s.job)
        {
            for (auto it = s.reopen.begin(); it != s.reopen.end();)
            {
                if (!s.content->queue.ReopenPartition(*it)) { ++it; continue; }
                it = s.reopen.erase(it);
                s.refresh = true;
            }
        }
        const bool demandChanged = s.Plan(view, now, probes);
        const auto usage = upload.AllocatedPageBytes();
        const bool usageChanged = usage != s.lastUsage;
        if (!changed && !demandChanged && !usageChanged && !s.admissionDirty &&
            !s.preparingPages && !s.hasIdlePage && !upload.StagingAllocationBytes())
        {
            s.Dispatch();
            return false;
        }
        const uint64_t budget = uint64_t(s.settings.gpuBudgetMiB) * 1024u * 1024u;
        const uint64_t lowWater = budget / 2;
        const uint64_t highWater = 3 * budget / 4;
        if (usage >= highWater) s.reclaiming = true;
        else if (usage <= lowWater) s.reclaiming = false;
        uint32_t preparing = 0;
        bool retiredThisTick = false;
        s.hasIdlePage = false;
        for (uint32_t id = 0; id < s.slots.size(); ++id)
        {
            auto& slot = s.slots[id];
            if (!slot.page) continue;
            const bool needed = std::any_of(slot.members.begin(), slot.members.end(),
                [&](size_t i) { return s.candidates[i].demand != Demand::None; });
            if (needed) slot.lastNeeded = now;
            if (slot.page->IsCancelled() || (!needed && !s.published[id]) ||
                (!retiredThisTick && !needed && now - slot.lastNeeded >= s.settings.idleReleaseSeconds &&
                std::none_of(slot.members.begin(), slot.members.end(), [&](size_t i) {
                    return Distance(Influence(probes[i]), view.position) <= s.settings.releaseDistanceMeters; })))
            {
                s.Retire(id, results, "Cold");
                retiredThisTick = changed = true;
                continue;
            }
            s.hasIdlePage |= !needed;
            if (!s.published[id] && slot.page->IsReady())
            {
                s.published[id] = slot.page;
                ++s.publication;
                for (uint32_t layer = 0; layer < slot.members.size(); ++layer)
                {
                    auto& r = results[slot.members[layer]];
                    r.valid = true;
                    r.texturePage = id;
                    r.arrayLayer = layer;
                    r.status = "Resident";
                }
                changed = true;
            }
            preparing += s.published[id] == nullptr;
        }
        if (changed || usageChanged) s.admissionDirty = true;
        s.lastUsage = usage;

        // 已撤销但被帧槽或预览持有的页仍占硬预算。只在主动回收时用预计释放量避免多淘汰。
        if (s.reclaiming && s.admissionDirty && !retiredThisTick && usage > lowWater + s.RetiringBytes())
        {
            const auto victim = s.FindVictim(Demand::Detail, std::numeric_limits<float>::max(), view, probes);
            if (victim < s.slots.size())
            {
                preparing -= s.published[victim] == nullptr;
                s.Retire(victim, results, "Evicted by high water");
                retiredThisTick = changed = true;
            }
        }
        if ((!retiredThisTick || !s.reclaiming) && s.admissionDirty && preparing < 2 &&
            s.reads.size() < VansReflectionProbeReadQueue::MaximumRequests &&
            Vans::VansJobSystem::Get().IsRunning())
        {
            s.admissionDirty = false;
            const auto wanted = std::find_if(s.order.begin(), s.order.end(), [&](size_t i)
            {
                const auto& candidate = s.candidates[i];
                if (candidate.slot != UINT32_MAX) return false;
                const auto known = s.singleCubeBytes.find(probes[i].resolution);
                const uint64_t minimumBytes = known == s.singleCubeBytes.end() ? 0 : known->second;
                if (minimumBytes > budget)
                {
                    if (results[i].status != "Page exceeds budget")
                    {
                        results[i].status = "Page exceeds budget";
                        changed = true;
                    }
                    return false;
                }
                if (candidate.demand != Demand::Prefetch) return true;
                return !s.reclaiming && !preparing && usage < lowWater && minimumBytes <= lowWater - usage;
            });
            if (wanted != s.order.end())
            {
                const auto& anchor = probes[*wanted];
                const auto demand = s.candidates[*wanted].demand;
                const uint64_t limit = demand == Demand::Prefetch ? lowWater : budget;
                const uint64_t available = limit > usage ? limit - usage : 0;
                const auto free = std::find_if(s.slots.begin(), s.slots.end(), [](const auto& slot)
                    { return slot.Reusable(); });
                std::vector<size_t> members{*wanted};
                const uint32_t maximum = std::min<uint32_t>(VansReflectionProbePageUpload::MaximumCubes,
                    std::min<uint32_t>(VansReflectionProbeReadQueue::MaximumRequests - s.reads.size(),
                        anchor.resolution <= 64 ? 8 : (anchor.resolution == 128 ? 2 : 1)));
                for (auto it = std::next(wanted); it != s.order.end() && members.size() < maximum; ++it)
                {
                    const auto& p = probes[*it];
                    if (s.candidates[*it].slot == UINT32_MAX && s.candidates[*it].demand == demand &&
                        p.partitionId == anchor.partitionId &&
                        p.resolution == anchor.resolution && p.residencyClass == anchor.residencyClass &&
                        glm::length(p.position - anchor.position) <= 2.0f * s.settings.nearDistanceMeters)
                        members.push_back(*it);
                }
                VkDeviceSize required = 0;
                if (free != s.slots.end() && available)
                {
                    for (;;)
                    {
                        free->page = upload.Allocate(anchor.resolution, uint32_t(members.size()), available, required);
                        if (free->page || required <= available || members.size() == 1) break;
                        members.pop_back();
                    }
                }
                const bool measuredSingle = members.size() == 1 && required != 0;
                if (measuredSingle) s.singleCubeBytes[anchor.resolution] = required;
                if (free != s.slots.end() && free->page)
                {
                    const uint32_t id = uint32_t(std::distance(s.slots.begin(), free));
                    free->partition = anchor.partitionId;
                    free->members = std::move(members);
                    free->lastNeeded = now;
                    free->bytes = free->page->AllocationBytes();
                    for (uint32_t layer = 0; layer < free->members.size(); ++layer)
                    {
                        const auto i = free->members[layer];
                        const auto ticket = s.nextTicket++;
                        s.candidates[i].slot = id;
                        free->tickets.push_back(ticket);
                        s.reads.emplace(ticket, std::make_pair(id, layer));
                        s.commands.push_back({ticket, anchor.partitionId, probes[i].id,
                            demand >= Demand::Coverage ? VansIOPriority::High : VansIOPriority::Normal});
                        results[i].status = "Reading";
                    }
                    ++preparing;
                    s.admissionDirty = true;
                    changed = true;
                }
                else if (measuredSingle && required > budget)
                {
                    results[*wanted].status = "Page exceeds budget";
                    changed = s.admissionDirty = true;
                }
                else if (demand == Demand::Prefetch)
                {
                    // 预取不驱逐其他页。单 cube 无法放进剩余额度时，下一帧可以尝试较小的预取。
                    s.admissionDirty = measuredSingle && required > available;
                }
                else
                {
                    const bool budgetBlocked = free == s.slots.end() || !available || required > available;
                    if (budgetBlocked && !retiredThisTick && !s.RetiringBytes())
                    {
                        const auto victim = s.FindVictim(demand, s.candidates[*wanted].distance, view, probes);
                        if (victim < s.slots.size())
                        {
                            preparing -= s.published[victim] == nullptr;
                            s.Retire(victim, results, "Evicted by demand");
                            changed = s.admissionDirty = true;
                        }
                    }
                    const char* status = budgetBlocked ? "Budget blocked" : "Page allocation failed";
                    if (results[*wanted].status != status)
                    {
                        results[*wanted].status = status;
                        changed = true;
                    }
                }
            }
        }
        if (preparing || upload.HasInFlightWork()) s.scratchIdleSince = -1.0;
        else if (s.scratchIdleSince < 0.0) s.scratchIdleSince = now;
        else if (now - s.scratchIdleSince >= s.settings.idleReleaseSeconds && upload.StagingAllocationBytes())
            upload.ReleaseScratch();
        s.preparingPages = preparing;
        s.Dispatch();
        return changed || usageChanged;
    }

    void VansReflectionProbeStreaming::SubmitTail(VansReflectionProbePageUpload& upload)
    {
        auto& s = *m_State;
        if (!s.preparingPages || upload.HasInFlightWork()) return;
        // 需求顺序由相机提供，已发布页和缺少字节的页不会提交。
        for (auto i : s.order)
        {
            const auto id = s.candidates[i].slot;
            if (id >= s.slots.size() || s.published[id]) continue;
            const auto status = upload.SubmitNext(s.slots[id].page);
            if (status != VansReflectionProbePageUpload::SubmitStatus::NoWork) return;
        }
    }

    bool VansReflectionProbeStreaming::PauseForBake(VansAssetGuid partition, std::vector<ReflectionProbeBakeResult>& results)
    {
        auto& s = *m_State;
        if (!s.content) return true;
        if (s.job) s.job->Wait();
        s.PollJobs();
        if (!s.content) return true;
        auto& content = *s.content;
        for (uint32_t i = 0; i < s.slots.size(); ++i)
            if (s.slots[i].partition == partition && !s.published[i]) s.Retire(i, results, "Cold");
        s.commands.erase(std::remove_if(s.commands.begin(), s.commands.end(),
            [&](const auto& item) { return item.partition == partition; }), s.commands.end());
        content.queue.ClosePartition(partition);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do
        {
            content.Pump({});
            content.ready.erase(std::remove_if(content.ready.begin(), content.ready.end(),
                [&](const auto& item) { return item.partition == partition; }), content.ready.end());
            if (content.queue.IsPartitionDrained(partition)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (std::chrono::steady_clock::now() < deadline);
        s.reopen.insert(partition);
        return false;
    }

    void VansReflectionProbeStreaming::ResumeAfterBake(VansAssetGuid partition, bool invalidated,
        const std::vector<VansReflectionProbeDesc>& probes, std::vector<ReflectionProbeBakeResult>& results)
    {
        auto& s = *m_State;
        for (uint32_t i = 0; i < s.slots.size(); ++i)
            if (s.slots[i].partition == partition && (invalidated || !s.published[i]))
                s.Retire(i, results, "Cold");
        if (invalidated)
            for (size_t i = 0; i < probes.size(); ++i)
                if (probes[i].partitionId == partition && probes[i].CanSample()) results[i].status = "Cold";
        if (s.content) s.reopen.insert(partition);
        s.failed.erase(partition);
        s.refresh = true;
    }

    const VansReflectionProbeStreaming::Pages& VansReflectionProbeStreaming::Published() const { return m_State->published; }
    uint64_t VansReflectionProbeStreaming::PhysicalBytes() const { return m_State->Bytes(); }
    uint64_t VansReflectionProbeStreaming::Publication() const { return m_State->publication; }
    void VansReflectionProbeStreaming::InvalidateDemand() { m_State->refresh = true; }
}
