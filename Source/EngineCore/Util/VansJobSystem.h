#pragma once
#include <thread>
#include <vector>
#include <queue>
#include <deque>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <memory>
#include <memory_resource>
#include <string>
#include "VansProfiler.h"

namespace Vans
{
    class VansJobGroup
    {
    public:
        explicit VansJobGroup(uint32_t jobCount);

        void Done();
        void Wait();
        // 只轮询完成状态；主线程无需等待尚未完成的工作组。
        bool IsComplete() const { return m_Remaining.load(std::memory_order_acquire)==0; }
        void SetError(const std::string& error);
        bool HasErrors() const;
        std::string GetError() const;
        uint64_t GetProfileFlowId() const { return m_ProfileFlowId; }

    private:
        friend class VansJobSystem;
        std::atomic<uint32_t> m_Remaining;
        mutable std::mutex m_Mutex;
        std::condition_variable m_Condition;
        bool m_HasError = false;
        std::string m_Error;
        uint64_t m_ProfileFlowId = 0;
    };

    class VansJobSystem
    {
    public:
        using Job = std::function<void()>;

        VansJobSystem() = default;
        ~VansJobSystem();

        // Initialize the worker threads
        void Initialize(uint32_t threadCount = 0);
        void Shutdown();
        bool IsRunning() const { return m_Running.load(std::memory_order_acquire); }

        // Add a job to run on a background worker thread
        void QueueJob(Job job);
        std::shared_ptr<VansJobGroup> QueueJobGroup(const std::vector<Job>& jobs);

        // 主线程逐批复用。调用方独占 group，保留 jobs 及其捕获对象至 Wait 返回。
        // 通用 QueueJobGroup 仍持有作业副本，适合提交后立即释放输入的调用方。
        void QueueBorrowedJobGroup(const std::vector<Job>& jobs, const std::shared_ptr<VansJobGroup>& group);

        // Add a job to run on the main thread (thread safe)
        void QueueMainThreadJob(Job job);

        // Process all currently queued main thread jobs. Call this in your main loop.
        void ProcessMainThreadJobs();

        static VansJobSystem& Get();

    private:
        void WorkerLoop();
        struct PendingJob
        {
            Job job;
            VansProfileTaskContext trace;
            void Run();
        };

        std::vector<std::thread> m_Workers;
        
        // 入队、取出和回滚均持有 m_WorkerQueueMutex。队列节点按峰值复用，分配器不需额外加锁。
        std::pmr::unsynchronized_pool_resource m_WorkerQueueStorage;
        std::pmr::deque<PendingJob> m_WorkerQueue{&m_WorkerQueueStorage};
        std::mutex m_WorkerQueueMutex;
        std::condition_variable m_WorkerCondition;

        std::queue<PendingJob> m_MainThreadQueue;
        std::mutex m_MainThreadQueueMutex;

        std::atomic<bool> m_Running{false};
    };
}
