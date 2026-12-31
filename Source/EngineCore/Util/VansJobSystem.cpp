#include "VansJobSystem.h"
#include "VansProfiler.h"
#include <exception>
#include <stdexcept>

namespace Vans
{
    VansJobSystem& VansJobSystem::Get()
    {
        static VansJobSystem instance;
        return instance;
    }

    VansJobGroup::VansJobGroup(uint32_t jobCount)
        : m_Remaining(jobCount)
    {
#if VANS_PROFILER_ENABLED
        if (VansProfiler::Get().IsCaptureEnabled()) m_ProfileFlowId = VansCpuProfiler::AllocateIdentity();
#endif
    }

    void VansJobGroup::Done()
    {
#if VANS_PROFILER_ENABLED
        if (m_ProfileFlowId) VansCpuProfiler::Get().RecordFlow("JobSystem::GroupDone", m_ProfileFlowId);
#endif
        const uint32_t previous = m_Remaining.fetch_sub(1, std::memory_order_acq_rel);
        if (previous == 1)
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Condition.notify_all();
        }
    }

    void VansJobGroup::Wait()
    {
#if VANS_PROFILER_ENABLED
        auto& cpuProfiler = VansCpuProfiler::Get();
        auto logicalFrame = cpuProfiler.GetBoundFrameIndex();
        const VansProfileTaskContext trace{logicalFrame, m_ProfileFlowId};
        VansProfileTaskScope wait(trace, "JobSystem::GroupWait", true);
#endif
        std::unique_lock<std::mutex> lock(m_Mutex);
        m_Condition.wait(lock, [this]
        {
            return m_Remaining.load(std::memory_order_acquire) == 0;
        });
    }

    void VansJobGroup::SetError(const std::string& error)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!m_HasError)
        {
            m_HasError = true;
            m_Error = error;
        }
    }

    bool VansJobGroup::HasErrors() const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_HasError;
    }

    std::string VansJobGroup::GetError() const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Error;
    }

    VansJobSystem::~VansJobSystem()
    {
        Shutdown();
    }

    void VansJobSystem::Initialize(uint32_t threadCount)
    {
        if (m_Running) return;

        m_Running = true;

        if (threadCount == 0)
        {
            threadCount = std::thread::hardware_concurrency();
            if (threadCount < 2) threadCount = 2; // At least one worker + main
            threadCount -= 1; // Reserve one for main thread
        }

        for (uint32_t i = 0; i < threadCount; ++i)
        {
            m_Workers.emplace_back(&VansJobSystem::WorkerLoop, this);
        }
    }

    void VansJobSystem::Shutdown()
    {
        if (!m_Running) return;

        {
            std::lock_guard<std::mutex> lock(m_WorkerQueueMutex);
            m_Running = false;
        }
        m_WorkerCondition.notify_all();
        for (auto& worker : m_Workers)
            if (worker.joinable()) worker.join();
        m_Workers.clear();
        // A completion for the old scene must never run in a later session.
        std::queue<PendingJob> retired;
        std::lock_guard<std::mutex> lock(m_MainThreadQueueMutex);
        retired.swap(m_MainThreadQueue);
    }

    void VansJobSystem::QueueJob(Job job)
    {
        const auto trace = CaptureProfileTask();
        {
            std::lock_guard<std::mutex> lock(m_WorkerQueueMutex);
            if (!m_Running) throw std::logic_error("Worker queue is stopped");
            m_WorkerQueue.push_back({std::move(job), trace});
        }
        m_WorkerCondition.notify_one();
    }

    namespace
    {
        void ExecuteGroupedJob(const VansJobSystem::Job& job, VansJobGroup& group)
        {
            try
            {
                if (job)
                {
                    job();
                }
            }
            catch (const std::exception& e)
            {
                group.SetError(e.what());
            }
            catch (...)
            {
                group.SetError("unknown worker exception");
            }
            group.Done();
        }
    }

    void VansJobSystem::QueueBorrowedJobGroup(const std::vector<Job>& jobs, const std::shared_ptr<VansJobGroup>& group)
    {
        if (!group || !group->IsComplete() || jobs.size() > UINT32_MAX)
            throw std::logic_error("Invalid or in-flight borrowed job group");
        {
            std::lock_guard<std::mutex> lock(group->m_Mutex);
            group->m_HasError = false;
            group->m_Error.clear();
#if VANS_PROFILER_ENABLED
            group->m_ProfileFlowId = VansProfiler::Get().IsCaptureEnabled() ? VansCpuProfiler::AllocateIdentity() : 0;
#endif
        }
        {
            std::lock_guard<std::mutex> lock(m_WorkerQueueMutex);
            if (!m_Running) throw std::logic_error("Worker queue stopped during publication");
            const auto previousSize = m_WorkerQueue.size();
            try
            {
                for (const auto& job : jobs)
                {
                    m_WorkerQueue.push_back({[item = &job, group] { ExecuteGroupedJob(*item, *group); },
                        CaptureProfileTask(group->GetProfileFlowId())});
                }
            }
            catch (...)
            {
                while (m_WorkerQueue.size() > previousSize) m_WorkerQueue.pop_back();
                throw;
            }
            // No worker can take a job until the entire batch has been published.
            group->m_Remaining.store(static_cast<uint32_t>(jobs.size()), std::memory_order_release);
        }
        if (jobs.size() == 1) m_WorkerCondition.notify_one();
        else if (!jobs.empty()) m_WorkerCondition.notify_all();
    }

    std::shared_ptr<VansJobGroup> VansJobSystem::QueueJobGroup(const std::vector<Job>& jobs)
    {
        auto group = std::make_shared<VansJobGroup>(static_cast<uint32_t>(jobs.size()));
        if (jobs.empty()) return group;

        if (!m_Running)
        {
            for (const Job& job : jobs)
            {
#if VANS_PROFILER_ENABLED
                const auto trace = CaptureProfileTask(group->GetProfileFlowId());
                VansProfileTaskScope task(trace);
#endif
                ExecuteGroupedJob(job, *group);
            }
            return group;
        }

        // Prepare owned callables before publication. Workers never contend with
        // callable copies or observe a partially constructed group.
        std::vector<PendingJob> pending;
        pending.reserve(jobs.size());
        for (const Job& job : jobs)
        {
            pending.push_back({[job, group] { ExecuteGroupedJob(job, *group); },
                               CaptureProfileTask(group->GetProfileFlowId())});
        }
        {
            std::lock_guard<std::mutex> lock(m_WorkerQueueMutex);
            if (!m_Running) throw std::logic_error("Worker queue stopped during publication");
            const auto previousSize = m_WorkerQueue.size();
            try
            {
                for (auto& job : pending) m_WorkerQueue.push_back(std::move(job));
            }
            catch (...)
            {
                // Allocation failure must not publish work whose group was not returned.
                while (m_WorkerQueue.size() > previousSize) m_WorkerQueue.pop_back();
                throw;
            }
        }
        if (pending.size() == 1) m_WorkerCondition.notify_one();
        else m_WorkerCondition.notify_all();
        return group;
    }

    void VansJobSystem::QueueMainThreadJob(Job job)
    {
        std::lock_guard<std::mutex> lock(m_MainThreadQueueMutex);
        if (m_Running) m_MainThreadQueue.push({std::move(job), CaptureProfileTask()});
    }

    void VansJobSystem::PendingJob::Run()
    {
        if (!job) return;
#if VANS_PROFILER_ENABLED
        VansProfileTaskScope task(trace);
#endif
        job();
    }

    void VansJobSystem::ProcessMainThreadJobs()
    {
        VANS_PROFILE_SCOPE("JobSystem::ProcessMainThreadJobsInternal", Vans::ProfileCategory::JobSystem);

        // Copy the queue to avoid blocking for too long
        std::queue<PendingJob> jobsToRun;
        {
            std::lock_guard<std::mutex> lock(m_MainThreadQueueMutex);
            if (m_MainThreadQueue.empty()) return;
            jobsToRun.swap(m_MainThreadQueue);
        }

        while (!jobsToRun.empty())
        {
            VANS_PROFILE_SCOPE("JobSystem::RunMainThreadJob", Vans::ProfileCategory::JobSystem);
            jobsToRun.front().Run();
            jobsToRun.pop();
        }
    }

    void VansJobSystem::WorkerLoop()
    {
        VANS_PROFILE_THREAD("Worker Thread");

        for (;;)
        {
            PendingJob next;
            {
                // 无任务的条件变量等待没有录制 scope；任务及依赖等待独立采样。
                // 轨道空白仅表示没有已录制事件，不能据此推断 OS Idle/Running。
                std::unique_lock<std::mutex> lock(m_WorkerQueueMutex);
                m_WorkerCondition.wait(lock, [this] {
                    return !m_WorkerQueue.empty() || !m_Running;
                });

                // Drain every published group before joining, including after a stop request.
                if (m_WorkerQueue.empty()) return;
                VANS_PROFILE_SCOPE("JobSystem::DequeueJob", Vans::ProfileCategory::JobSystem);
                next = std::move(m_WorkerQueue.front());
                m_WorkerQueue.pop_front();
            }

            VANS_PROFILE_SCOPE("JobSystem::RunJob", Vans::ProfileCategory::JobSystem);
            next.Run();
        }
    }
}
