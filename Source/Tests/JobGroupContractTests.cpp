#include "JobGroupContractTests.h"
#include "../EngineCore/Util/VansJobSystem.h"

#include <array>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>

namespace
{
using Job = Vans::VansJobSystem::Job;

void Require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

struct CallableCounts
{
    std::atomic<int> copies{0};
    std::atomic<int> calls{0};
    bool rejectCopy = false;
};

struct StatefulJob
{
    std::shared_ptr<CallableCounts> counts;
    int calls = 0;

    explicit StatefulJob(std::shared_ptr<CallableCounts> value) : counts(std::move(value)) {}
    StatefulJob(const StatefulJob& other) : counts(other.counts), calls(other.calls)
    {
        if (counts->rejectCopy) throw std::runtime_error("callable copy failed");
        ++counts->copies;
    }
    void operator()() { ++calls; ++counts->calls; }
};

void CheckCallable(Vans::VansJobSystem& system, bool synchronous)
{
    auto counts = std::make_shared<CallableCounts>();
    std::vector<Job> jobs{StatefulJob(counts)};
    counts->copies = 0;
    for (int i = 0; i < 2; ++i)
    {
        const auto group = system.QueueJobGroup(jobs);
        group->Wait();
        Require(group->IsComplete() && !group->HasErrors(), "Callable group did not finish exactly once");
    }
    Require(counts->calls == 2, "Callable execution count changed");
    Require(jobs[0].target<StatefulJob>()->calls == (synchronous ? 2 : 0),
        "Synchronous input mutation or worker value capture changed");
    Require(synchronous ? counts->copies == 0 : counts->copies > 0, "Callable copy boundary changed");
    std::cout << "[JobGroup] " << (synchronous ? "sync" : "worker")
        << " copies=" << counts->copies << " calls=" << counts->calls << '\n';

    counts->rejectCopy = true;
    bool threw = false;
    try { system.QueueJobGroup(jobs)->Wait(); }
    catch (const std::runtime_error& error) { threw = std::string(error.what()) == "callable copy failed"; }
    counts->rejectCopy = false;
    Require(threw != synchronous, "Callable copy failure moved into the execution error channel");
}

void CheckErrors(Vans::VansJobSystem& system)
{
    const auto empty = system.QueueJobGroup({});
    empty->Wait();
    Require(empty->IsComplete() && !empty->HasErrors() && empty->GetError().empty(), "Empty group changed");
    for (bool unknownFirst : {false, true})
    {
        std::atomic<int> completed{0};
        const Job standard = [] { throw std::runtime_error("first standard error"); };
        const Job unknown = [] { throw 17; };
        const auto group = system.QueueJobGroup({{}, unknownFirst ? unknown : standard,
            [&] { ++completed; }, unknownFirst ? standard : unknown, {}});
        group->Wait();
        Require(group->IsComplete() && completed == 1 && group->HasErrors(),
            "An empty or throwing job lost Done, or prevented later jobs from running");
        Require(group->GetError() == (unknownFirst ? "unknown worker exception" : "first standard error"),
            "First error or exception text changed");
        group->SetError("later error");
        Require(group->GetError() == (unknownFirst ? "unknown worker exception" : "first standard error"),
            "A later error replaced the first error");
    }
    const auto emptyMessage = system.QueueJobGroup({[] { throw std::runtime_error(""); },
        [] { throw std::runtime_error("later"); }});
    emptyMessage->Wait();
    Require(emptyMessage->IsComplete() && emptyMessage->HasErrors() && emptyMessage->GetError().empty(),
        "An empty first error was treated as no error");
}

void CheckBorrowedJobs()
{
    Vans::VansJobSystem system;
    auto group=std::make_shared<Vans::VansJobGroup>(0);
    auto counts=std::make_shared<CallableCounts>();
    std::vector<Job> jobs{StatefulJob(counts),{},[]{throw std::runtime_error("batch failed");}};
    counts->rejectCopy=true;
    system.Initialize(3);
    system.QueueBorrowedJobGroup(jobs,group);
    group->Wait();
    Require(group->HasErrors() && group->GetError()=="batch failed" && counts->calls==1,
        "Borrowed callable was copied, lost or did not forward its exception");
    jobs.clear();
    system.QueueBorrowedJobGroup(jobs,group);
    group->Wait();
    Require(!group->HasErrors() && group->GetError().empty(),"A previous batch error survived reuse");
    std::atomic<unsigned> completed{0};
    for(unsigned pass=0;pass<120;++pass)
    {
        jobs.assign(45,[&]{++completed;});
        system.QueueBorrowedJobGroup(jobs,group);
        group->Wait();
        jobs.clear();
        Require(completed==45*(pass+1) && !group->HasErrors(),"Borrowed group lost a completion");
    }
    std::promise<void> release;
    const auto gate=release.get_future().share();
    jobs.emplace_back([gate]{gate.wait();});
    system.QueueBorrowedJobGroup(jobs,group);
    bool rejected=false;
    try {system.QueueBorrowedJobGroup(jobs,group);}
    catch (const std::logic_error&){rejected=true;}
    release.set_value();
    system.Shutdown();
    Require(rejected && group->IsComplete(),"An active group was reset or shutdown did not drain the batch");
}

void CheckParallelWaiters()
{
    Vans::VansJobSystem system;
    system.Initialize(4);
    std::array<std::atomic<int>, 128> calls{};
    std::promise<void> release;
    const auto gate = release.get_future().share();
    auto payload = std::make_shared<int>(42);
    std::weak_ptr<int> lifetime = payload;
    std::vector<Job> jobs;
    std::atomic<int> started{0};
    for (size_t i = 0; i < calls.size(); ++i)
        jobs.push_back([&, i, gate, payload] { ++started; gate.wait(); if (*payload == 42) ++calls[i]; });
    const auto group = system.QueueJobGroup(jobs);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (started < 4 && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    const bool allWorkersAwake = started == 4;
    jobs.clear();
    payload.reset();
    const bool retained = !lifetime.expired();
    std::atomic<int> waiting{0}, finished{0};
    std::vector<std::thread> waiters;
    for (int i = 0; i < 3; ++i)
        waiters.emplace_back([&] { ++waiting; group->Wait(); ++finished; });
    while (waiting != 3) std::this_thread::yield();
    const bool pending = !group->IsComplete() && finished == 0;
    release.set_value();
    for (auto& waiter : waiters) waiter.join();
    system.Shutdown();
    Require(allWorkersAwake, "Bulk submission did not wake all available workers");
    Require(retained && lifetime.expired(), "Queued callable ownership escaped its worker lifetime");
    Require(pending && finished == 3 && group->IsComplete() && !group->HasErrors(),
        "Group completion or multiple waiter notification changed");
    for (const auto& count : calls) Require(count == 1, "Parallel job did not execute exactly once");
    CheckCallable(system, true);
}

void CheckFailedPublication()
{
    Vans::VansJobSystem system;
    system.Initialize(1);
    std::atomic<int> calls{0};
    auto counts = std::make_shared<CallableCounts>();
    std::vector<Job> jobs{[&] { ++calls; }, StatefulJob(counts)};
    counts->rejectCopy = true;
    bool threw = false;
    try { system.QueueJobGroup(jobs); }
    catch (const std::runtime_error&) { threw = true; }
    // A FIFO sentinel ensures any incorrectly published prefix has completed.
    system.QueueJobGroup({[] {}})->Wait();
    system.Shutdown();
    Require(threw && calls == 0 && counts->calls == 0,
        "A failed callable copy published a partial group");
}
}

bool RunJobGroupContractTests()
{
    try
    {
        Vans::VansJobSystem system;
        CheckCallable(system, true);
        CheckErrors(system);
        system.Initialize(1); // 单 worker 固定错误到达次序，避免把调度时序当作合同。
        CheckCallable(system, false);
        CheckErrors(system);
        std::atomic<int> finished{0};
        auto pending = system.QueueJobGroup(std::vector<Job>(128, [&] { ++finished; }));
        system.QueueMainThreadJob([&] { ++finished; });
        system.Shutdown();
        system.Shutdown();
        system.Initialize(1);
        system.ProcessMainThreadJobs();
        Require(pending->IsComplete() && finished == 128, "Shutdown lost work or replayed an old completion");
        system.Shutdown();
        CheckParallelWaiters();
        CheckBorrowedJobs();
        CheckFailedPublication();
        std::cout << "JOB_GROUP_CONTRACT_PASS: callable ownership, empty jobs, first error, Done and waiters\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "[JobGroup] " << error.what() << '\n';
        return false;
    }
}
