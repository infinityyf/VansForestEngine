#include "VansRenderSystem.h"
#include <exception>

#include "VansCamera.h"
#include "VansGraphicsDevice.h"
#include "../VansTimer.h"
#include "../IOCore/VansReadFile.h"
#include "../RuntimeCore/VansFramePhase.h"
#include "../RuntimeCore/VansThreadContract.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"

#include <cassert>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace
{
	enum class RenderWorkType : std::uint32_t
	{
		Frame = 0,
		Resize,
		WaitIdle,
		InitializeProfiler,
		Transaction,
		Stop
	};

	struct RenderControlCompletion final
	{
		std::mutex mutex;
		std::condition_variable condition;
		bool completed = false;
		bool succeeded = false;
		bool deviceLost = false;
		std::vector<std::function<void()>> unretired;
	};

	struct RenderWorkItem final
	{
		RenderWorkType type = RenderWorkType::Frame;
		std::unique_ptr<VansGraphics::VansRenderFrameSubmission> frame;
		std::unique_ptr<VansGraphics::IVansRenderThreadTransaction> transaction;
		std::vector<std::function<void()>> retirements;
		std::shared_ptr<RenderControlCompletion> completion;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		std::uint64_t profilerFrameIndex = Vans::VansProfiler::INVALID_FRAME_INDEX;
	};

	void CompleteControl(
		const std::shared_ptr<RenderControlCompletion>& completion,
		bool succeeded,
		bool deviceLost = false)
	{
		if (!completion)
			return;
		{
			std::lock_guard<std::mutex> lock(completion->mutex);
			completion->succeeded = succeeded;
			completion->deviceLost = deviceLost;
			completion->completed = true;
		}
		completion->condition.notify_all();
	}
}

struct VansGraphics::VansRenderSystem::RenderThreadState final
{
	std::mutex mutex;
	std::condition_variable workAvailable;
	std::deque<RenderWorkItem> workQueue;
	std::thread thread;
	bool startupCompleted = false;
	bool startupSucceeded = false;
	bool threadExited = false;
};

VansGraphics::VansRenderSystem::VansRenderSystem(
	VansGraphicsDevice& backend,
	IVansRenderFrameSource& frameSource,
	bool independentRenderThreadEnabled)
	: m_Backend(backend),
	  m_FrameSource(frameSource),
	  m_IndependentRenderThreadEnabled(independentRenderThreadEnabled),
	  m_OutcomeLedger(1)
{
}

VansGraphics::VansRenderSystem::~VansRenderSystem()
{
	// 析构必须是最终安全网：调用方即使漏掉显式 Shutdown，也不能让
	// RenderThread 永久阻塞在空队列上。显式关闭仍用于保证业务销毁顺序。
	if (m_OpenSubmission.has_value())
	{
		VANS_LOG_ERROR("[RenderSystem] Discarding an unpublished frame during destruction. frameId="
			<< m_CurrentFrameId.Value());
		m_OpenSubmission.reset();
		m_OutcomeLedger.SignalFatal(
			"RenderSystem destroyed while a frame submission was still open");
	}
	try
	{
		StopAndJoinRenderThread();
	}
	catch (...)
	{
		// 析构不能抛出；joinable 线程仍必须回收，避免 std::terminate。
		if (m_RenderThreadState && m_RenderThreadState->thread.joinable())
			m_RenderThreadState->thread.join();
	}
}

bool VansGraphics::VansRenderSystem::InitializeFrameExecution()
{
	VANS_ASSERT_MAIN_THREAD();
	if (m_State == VansRenderSystemState::Running)
		return true;
	if (m_State != VansRenderSystemState::Uninitialized)
		return false;

	m_RenderThreadState = std::make_unique<RenderThreadState>();
	m_RenderThreadState->thread = std::thread(&VansRenderSystem::RenderThreadMain, this);
	{
		std::unique_lock<std::mutex> lock(m_RenderThreadState->mutex);
		m_RenderThreadState->workAvailable.wait(lock, [this]
		{
			return m_RenderThreadState->startupCompleted;
		});
		if (!m_RenderThreadState->startupSucceeded)
		{
			lock.unlock();
			m_RenderThreadState->thread.join();
			m_RenderThreadState.reset();
			return false;
		}
	}
	m_State = VansRenderSystemState::Running;
	VANS_LOG("[RenderSystem] Dedicated render thread initialized; independentExecution="
		<< (m_IndependentRenderThreadEnabled ? "true" : "false"));
	return true;
}

bool VansGraphics::VansRenderSystem::BeginFrame(VansCamera& camera)
{
	VANS_ASSERT_MAIN_THREAD();
	if (m_State != VansRenderSystemState::Running || m_OpenSubmission.has_value())
		return false;

	m_CurrentFrameId = VansRenderFrameId(m_NextRenderFrameValue++);
	const VansLogicFrameId logicFrameId(m_NextLogicFrameValue++);
	const std::uint32_t width = GetRenderWidth();
	const std::uint32_t height = GetRenderHeight();
	if (width == 0 || height == 0)
		return false;
	VansRenderViewSnapshot view = camera.BuildRenderViewSnapshot(width, height);
    const auto cameraSource = std::make_pair(view.cameraIdentity, view.cameraCutSerial);
    if (!m_LastPreparedCamera)
		view.historyReset = view.historyReset | VansRenderViewHistoryReset::FirstFrame;
    else if (cameraSource != *m_LastPreparedCamera)
        view.historyReset = view.historyReset | VansRenderViewHistoryReset::CameraCut;
	VansRenderFrameTimingSnapshot timing;
	timing.elapsedSeconds = VansTimer::GetFrameTime();
	timing.deltaSeconds = VansTimer::GetDeltaTime();
	timing.renderDeltaSeconds = VansTimer::GetRealDeltaTime();
	VansRenderFramePreparationContext preparationContext;
	preparationContext.frameId = m_CurrentFrameId;
	preparationContext.logicFrameId = logicFrameId;
	preparationContext.surfaceEpoch = m_SurfaceEpoch;
	preparationContext.view = view;
	preparationContext.timing = timing;

	VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
	auto sourceOutput = m_FrameSource.PrepareMainThreadRenderFrame(preparationContext);
	if (!sourceOutput.has_value())
	{
		VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
		return false;
	}

	// Build only after scene preparation returns. In Debug these two snapshot-sized
	// temporaries otherwise stay on the stack throughout the scene callbacks.
	auto packet = [&]() -> std::optional<VansRenderFramePacket>
	{
		VansRenderFrameBuilder builder(m_CurrentFrameId, logicFrameId, m_SurfaceEpoch);
		if (!builder.SetView(std::move(view)) || !builder.SetTiming(timing) ||
			!builder.SetScene(std::move(sourceOutput->scene)))
			return std::nullopt;
		return std::move(builder).Finalize();
	}();
	if (!packet.has_value())
	{
		VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
		return false;
	}
	m_CurrentWorkSerial = VansRenderWorkSerial(m_NextWorkSerialValue++);
    m_LastPreparedCamera = cameraSource;
	m_OpenSubmission.emplace(
		m_CurrentWorkSerial,
		std::move(sourceOutput->mutationsBeforeFrame),
		std::move(*packet));

	VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
	return true;
}

VansGraphics::VansRenderFrameSubmitResult VansGraphics::VansRenderSystem::SubmitFrame(
	std::unique_ptr<IVansRenderFrameOverlay> overlay)
{
	VANS_ASSERT_MAIN_THREAD();
	VansRenderFrameSubmitResult result;
	result.frameId = m_CurrentFrameId;

	if (m_State != VansRenderSystemState::Running)
	{
		result.status = VansRenderFrameSubmitStatus::InvalidState;
		return result;
	}
	if (!m_OpenSubmission.has_value())
	{
		result.status = VansRenderFrameSubmitStatus::InvalidOrder;
		return result;
	}
	if (overlay && !m_OpenSubmission->AttachOverlay(std::move(overlay)))
	{
		result.status = VansRenderFrameSubmitStatus::InvalidOrder;
		return result;
	}
	// 一帧领先额度由上一条已接收帧的终态释放。等待固定放在当前帧发布前，
	// 因此 Main 构建 N 时，RenderThread 可以完整执行 N-1。
	if (m_IndependentRenderThreadEnabled && m_LastAcceptedFrameId.has_value())
	{
		const bool previousFramePending =
			!m_OutcomeLedger.LeadCreditReleasedFor(*m_LastAcceptedFrameId);
		VansRenderOutcomeWaitResult previous;
		if (previousFramePending)
		{
			VANS_PROFILE_WAIT("Render::WaitPreviousFrameOutcome");
			previous = m_OutcomeLedger.WaitForOutcome(*m_LastAcceptedFrameId);
		}
		else
		{
			previous = m_OutcomeLedger.WaitForOutcome(*m_LastAcceptedFrameId);
		}
		if (previous.status != VansRenderOutcomeWaitStatus::OutcomeAvailable ||
			!previous.outcome.has_value() ||
			previous.outcome->status == VansRenderFrameStatus::FatalProtocolViolation ||
			previous.outcome->status == VansRenderFrameStatus::FatalDeviceLost)
		{
			m_OpenSubmission.reset();
			m_State = VansRenderSystemState::Fatal;
			result.status = VansRenderFrameSubmitStatus::BackendFrameFailed;
			return result;
		}
		result.surfaceResizeRequired =
			previous.outcome->status == VansRenderFrameStatus::SkippedSurfaceUnavailable &&
			previous.outcome->surfaceEpoch == m_SurfaceEpoch;
	}

	if (!m_OutcomeLedger.TryAcceptFrame(m_CurrentWorkSerial, m_CurrentFrameId))
	{
		VANS_LOG_ERROR("[RenderSystem] Frame rejected by the ordered outcome ledger. frameId="
			<< m_CurrentFrameId.Value());
		m_OpenSubmission.reset();
		result.status = VansRenderFrameSubmitStatus::InvalidOrder;
		return result;
	}
	m_LastAcceptedFrameId = m_CurrentFrameId;

	auto frameWork = std::make_unique<VansRenderFrameSubmission>(std::move(*m_OpenSubmission));
	m_OpenSubmission.reset();
	const std::uint64_t profilerFrameIndex =
		Vans::VansProfiler::Get().GetActiveFrameIndex();
	if (profilerFrameIndex != Vans::VansProfiler::INVALID_FRAME_INDEX)
		Vans::VansProfiler::Get().MarkCurrentFrameHasRender();
	{
		std::lock_guard<std::mutex> lock(m_RenderThreadState->mutex);
		RenderWorkItem item;
		item.type = RenderWorkType::Frame;
		item.frame = std::move(frameWork);
		item.retirements = std::move(m_PendingFrameRetirements);
		item.profilerFrameIndex = profilerFrameIndex;
		m_RenderThreadState->workQueue.emplace_back(std::move(item));
		++m_QueuedGpuWorkGeneration;
	}
	m_RenderThreadState->workAvailable.notify_one();
	if (m_IndependentRenderThreadEnabled)
	{
		result.status = VansRenderFrameSubmitStatus::Accepted;
		VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
		return result;
	}

	// 关闭独立执行仅用于确定性协议测试或显式同步诊断；即使在该模式下，
	// backend 仍只在 RenderThread 执行，不存在 Main inline 渲染旁路。
	const VansRenderOutcomeWaitResult waitResult =
		m_OutcomeLedger.WaitForOutcome(m_CurrentFrameId);
	if (waitResult.status != VansRenderOutcomeWaitStatus::OutcomeAvailable ||
		!waitResult.outcome.has_value())
	{
		m_State = VansRenderSystemState::Fatal;
		result.status = VansRenderFrameSubmitStatus::BackendFrameFailed;
		VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
		return result;
	}

	const VansRenderFrameStatus outcomeStatus = waitResult.outcome->status;
	result.surfaceResizeRequired =
		outcomeStatus == VansRenderFrameStatus::SkippedSurfaceUnavailable &&
		waitResult.outcome->surfaceEpoch == m_SurfaceEpoch;
	if (outcomeStatus == VansRenderFrameStatus::FatalProtocolViolation ||
		outcomeStatus == VansRenderFrameStatus::FatalDeviceLost)
	{
		m_State = VansRenderSystemState::Fatal;
		result.status = VansRenderFrameSubmitStatus::BackendFrameFailed;
	}
	else if (outcomeStatus == VansRenderFrameStatus::RecoverableFailure)
	{
		result.status = VansRenderFrameSubmitStatus::BackendFrameFailed;
	}
	else
	{
		result.status = VansRenderFrameSubmitStatus::Accepted;
	}
	VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
	return result;
}

bool VansGraphics::VansRenderSystem::QueueFrameRetirement(std::function<void()> destroy)
{
	VANS_ASSERT_MAIN_THREAD();
	if (!destroy || m_State != VansRenderSystemState::Running)
		return false;
	m_PendingFrameRetirements.emplace_back(std::move(destroy));
	return true;
}

void VansGraphics::VansRenderSystem::RetireAfterFrame(std::function<void()> destroy)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!destroy || QueueFrameRetirement(destroy))
        return;
    if (WaitForIdle())
    {
        destroy();
        return;
    }

    // A rejected wait cannot release the captured GPU owner on Main.
    class RetirementTransaction final : public IVansRenderThreadTransaction
    {
    public:
        explicit RetirementTransaction(std::function<void()> release) : m_Release(std::move(release)) {}
        bool CanExecuteAfterFatal() const override { return true; }
        bool Execute(VansGraphicsDevice& backend) override
        {
            if (!backend.WaitForIdle() && !backend.HasDeviceLost())
                return false;
            m_Release();
            return true;
        }

    private:
        std::function<void()> m_Release;
    };

    if (ExecuteRenderThreadTransaction(std::make_unique<RetirementTransaction>(destroy)))
        return;
    VANS_LOG_ERROR("[RenderSystem] Resource retirement could not establish a GPU completion boundary.");
    std::terminate();
}

bool VansGraphics::VansRenderSystem::RequestSurfaceResize(
	std::uint32_t width,
	std::uint32_t height)
{
	VANS_ASSERT_MAIN_THREAD();
	if (m_State != VansRenderSystemState::Running || m_OpenSubmission.has_value() || width == 0 || height == 0)
		return false;

	if (!EnqueueAndWait(
		static_cast<std::uint32_t>(RenderWorkType::Resize), width, height))
	{
		return false;
	}
	m_SurfaceEpoch = VansSurfaceEpoch(m_SurfaceEpoch.Value() + 1);
	return true;
}

bool VansGraphics::VansRenderSystem::WaitForIdle()
{
	VANS_ASSERT_MAIN_THREAD();
	if (m_State == VansRenderSystemState::Uninitialized ||
		m_State == VansRenderSystemState::Stopped)
		return true;
	if (m_OpenSubmission.has_value())
		return false;
	if (m_PendingFrameRetirements.empty() && m_LastGpuIdleGeneration.has_value() &&
		*m_LastGpuIdleGeneration == m_QueuedGpuWorkGeneration)
	{
		return true;
	}
	const bool succeeded = EnqueueAndWait(
		static_cast<std::uint32_t>(RenderWorkType::WaitIdle));
	if (succeeded)
		m_LastGpuIdleGeneration = m_QueuedGpuWorkGeneration;
	return succeeded;
}

bool VansGraphics::VansRenderSystem::Quiesce()
{
	VANS_ASSERT_MAIN_THREAD();
	if (m_State == VansRenderSystemState::Quiesced)
		return true;
	if (m_State != VansRenderSystemState::Running || m_OpenSubmission.has_value())
		return false;
	if (!WaitForIdle())
		return false;

	m_State = VansRenderSystemState::Quiesced;
	return true;
}

bool VansGraphics::VansRenderSystem::ExecuteRenderThreadTransaction(
	std::unique_ptr<IVansRenderThreadTransaction> transaction)
{
	VANS_ASSERT_MAIN_THREAD();
	const bool fatalCleanup = transaction &&
		m_State == VansRenderSystemState::Fatal && transaction->CanExecuteAfterFatal();
	if (!transaction || !m_RenderThreadState ||
		(m_State != VansRenderSystemState::Running &&
		 m_State != VansRenderSystemState::Quiesced && !fatalCleanup) ||
		m_OpenSubmission.has_value())
	{
		return false;
	}

	return EnqueueAndWait(
		static_cast<std::uint32_t>(RenderWorkType::Transaction),
		0,
		0,
		std::move(transaction));
}

void VansGraphics::VansRenderSystem::ShutdownFrameExecution()
{
	VANS_ASSERT_MAIN_THREAD();
	if (m_State == VansRenderSystemState::Stopped)
		return;
	if (m_State == VansRenderSystemState::Uninitialized)
	{
		m_State = VansRenderSystemState::Stopped;
		m_OutcomeLedger.SignalStopped();
		return;
	}
	if (m_OpenSubmission.has_value())
	{
		VANS_LOG_ERROR("[RenderSystem] Cannot shut down while a frame is open. frameId="
			<< m_CurrentFrameId.Value());
		m_State = VansRenderSystemState::Fatal;
		m_OutcomeLedger.SignalFatal("RenderSystem shutdown requested while a frame is open");
		m_OpenSubmission.reset();
	}

	StopAndJoinRenderThread();
	m_State = VansRenderSystemState::Stopped;
	m_OutcomeLedger.SignalStopped();
}

const VansGraphics::VansRenderFramePacket*
VansGraphics::VansRenderSystem::GetOpenFrameForDiagnostics() const
{
	return m_OpenSubmission.has_value() ? &m_OpenSubmission->Frame() : nullptr;
}

std::optional<VansGraphics::VansRenderFrameOutcome>
VansGraphics::VansRenderSystem::GetFrameOutcome(VansRenderFrameId frameId) const
{
	return m_OutcomeLedger.FindOutcome(frameId);
}

void VansGraphics::VansRenderSystem::InitializeGpuProfiler()
{
	VANS_ASSERT_MAIN_THREAD();
	if (m_State == VansRenderSystemState::Running)
		EnqueueAndWait(
			static_cast<std::uint32_t>(RenderWorkType::InitializeProfiler));
}

bool VansGraphics::VansRenderSystem::EnqueueAndWait(
	std::uint32_t type,
	std::uint32_t width,
	std::uint32_t height,
	std::unique_ptr<IVansRenderThreadTransaction> transaction)
{
	if (!m_RenderThreadState || !m_RenderThreadState->thread.joinable())
		return false;

	const RenderWorkType workType = static_cast<RenderWorkType>(type);
	if ((workType == RenderWorkType::Transaction) != static_cast<bool>(transaction))
		return false;

	auto completion = std::make_shared<RenderControlCompletion>();
	{
		std::lock_guard<std::mutex> lock(m_RenderThreadState->mutex);
		if (m_RenderThreadState->threadExited)
			return false;
		RenderWorkItem item;
		item.type = workType;
		if (!transaction || transaction->RequiresIdle())
			item.retirements = std::move(m_PendingFrameRetirements);
		item.transaction = std::move(transaction);
		item.completion = completion;
		item.width = width;
		item.height = height;
		m_RenderThreadState->workQueue.emplace_back(std::move(item));
		if (workType != RenderWorkType::WaitIdle && workType != RenderWorkType::Stop)
			++m_QueuedGpuWorkGeneration;
	}
	m_RenderThreadState->workAvailable.notify_one();

	std::unique_lock<std::mutex> lock(completion->mutex);
	completion->condition.wait(lock, [&completion]
	{
		return completion->completed;
	});
	// Only Main owns the public state and pending list. While it was blocked,
	// the render thread could observe loss for the first time in a control wait.
	if (!completion->unretired.empty())
		m_PendingFrameRetirements = std::move(completion->unretired);
	if (completion->deviceLost && m_State != VansRenderSystemState::Fatal)
	{
		m_LastGpuIdleGeneration.reset();
		m_State = VansRenderSystemState::Fatal;
	}
	return completion->succeeded;
}

void VansGraphics::VansRenderSystem::StopAndJoinRenderThread()
{
	if (!m_RenderThreadState || !m_RenderThreadState->thread.joinable())
		return;

	bool alreadyExited = false;
	{
		std::lock_guard<std::mutex> lock(m_RenderThreadState->mutex);
		alreadyExited = m_RenderThreadState->threadExited;
	}
	if (!alreadyExited)
		EnqueueAndWait(static_cast<std::uint32_t>(RenderWorkType::Stop));
	m_RenderThreadState->thread.join();
}

void VansGraphics::VansRenderSystem::PublishRenderExtentFromBackend()
{
	m_PublishedRenderWidth.store(
		static_cast<std::uint32_t>(m_Backend.GetNativeRenderWidth()),
		std::memory_order_release);
	m_PublishedRenderHeight.store(
		static_cast<std::uint32_t>(m_Backend.GetNativeRenderHeight()),
		std::memory_order_release);
}

void VansGraphics::VansRenderSystem::RenderThreadMain()
{
	VANS_INIT_RENDER_THREAD();
	VANS_PROFILE_THREAD("Render Thread");
	bool startupSucceeded = false;
	try
	{
		startupSucceeded = m_Backend.BeforeRendering();
	}
	catch (...)
	{
		startupSucceeded = false;
	}
	if (startupSucceeded)
		PublishRenderExtentFromBackend();
	{
		std::lock_guard<std::mutex> lock(m_RenderThreadState->mutex);
		m_RenderThreadState->startupSucceeded = startupSucceeded;
		m_RenderThreadState->startupCompleted = true;
	}
	m_RenderThreadState->workAvailable.notify_all();
	if (!startupSucceeded)
	{
		// BeforeRendering 允许在部分资源创建后报告失败；统一在同一条
		// RenderThread 上回滚，不能把半初始化 backend 暴露为 Running。
		try
		{
			m_Backend.AfterRendering();
		}
		catch (...)
		{
		}
		{
			std::lock_guard<std::mutex> lock(m_RenderThreadState->mutex);
			m_RenderThreadState->threadExited = true;
		}
		m_RenderThreadState->workAvailable.notify_all();
		VANS_CLEAR_THREAD_ROLE();
		return;
	}

	Vans::VansBlockingIOStats framePreparationIO;
	Vans::VansBlockingIOStats frameSubmissionIO;
	std::string lastFrameFailure;
	bool lostDuringControlWait = false;
	bool running = true;
	while (running)
	{
		RenderWorkItem item;
		{
			std::unique_lock<std::mutex> lock(m_RenderThreadState->mutex);
			m_RenderThreadState->workAvailable.wait(lock, [this]
			{
				return !m_RenderThreadState->workQueue.empty();
			});
			item = std::move(m_RenderThreadState->workQueue.front());
			m_RenderThreadState->workQueue.pop_front();
		}

		try
		{
			auto releaseRetirements = [&item]()
			{
				for (auto& destroy : item.retirements)
					destroy();
				item.retirements.clear();
			};
			// As on failed frames, only a completed wait or confirmed loss can
			// release these owners. Return them intact if the wait is retryable.
			auto waitForControlIdle = [&]()
			{
				const bool idle = !lostDuringControlWait && m_Backend.WaitForIdle();
				lostDuringControlWait = lostDuringControlWait || (!idle && m_Backend.HasDeviceLost());
				if (idle || lostDuringControlWait)
					releaseRetirements();
				else
					item.completion->unretired = std::move(item.retirements);
				return idle;
			};
			auto finishControl = [&](bool succeeded)
			{
				CompleteControl(item.completion, succeeded, m_Backend.HasDeviceLost());
			};
		switch (item.type)
		{
		case RenderWorkType::Frame:
		{
			if (!item.frame)
				break;
			VansRenderFrameOutcome outcome;
			outcome.workSerial = item.frame->WorkSerial();
			outcome.frameId = item.frame->Frame().FrameId();
			outcome.surfaceEpoch = item.frame->Frame().SurfaceEpoch();
			VansRenderSubmissionPrepareResult prepareResult;
			bool overlaySucceeded = true;
			bool frameSubmitted = false;
			Vans::VansProfiler::Get().BeginRenderFrame(item.profilerFrameIndex);
			try
			{
				VANS_PROFILE_SCOPE("Render::ExecuteFrame", Vans::ProfileCategory::Frame);
				{
					VANS_PROFILE_SCOPE("Render::PrepareBackendFrame", Vans::ProfileCategory::RenderPrepare);
					Vans::VansScopedBlockingIOObservation observe(framePreparationIO);
					m_Backend.PrepareRenderingFrame();
				}
				Vans::VansScopedBlockingIOObservation observe(frameSubmissionIO);
				VANS_SET_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
				prepareResult = m_Backend.PrepareRenderSubmission(*item.frame);
				if (prepareResult)
				{
					m_Backend.Rendering();
					if (IVansRenderFrameOverlay* overlay = item.frame->Overlay())
						overlaySucceeded = overlay->Record(m_Backend);
					if (m_Backend.CanRecordCurrentFrame())
					{
						m_Backend.Present();
						frameSubmitted = m_Backend.CanRecordCurrentFrame() &&
							!m_Backend.HasDeviceLost();
					}
				}
			}
			catch (const std::exception& failure)
			{
				prepareResult = {
					VansRenderSubmissionPrepareStatus::FatalProtocolViolation,
					failure.what()
				};
				VANS_LOG_ERROR("[RenderSystem] Frame execution failed: " << failure.what());
			}
			catch (...)
			{
				prepareResult = {
					VansRenderSubmissionPrepareStatus::FatalProtocolViolation,
					"Unhandled exception escaped render-thread frame execution"
				};
				VANS_LOG_ERROR("[RenderSystem] Frame execution failed with an unknown exception.");
			}
            // 帧拥有型消费者自行管理后续提交与同步；核心不认识窗口、UI 或 WSI owner。
            try
            {
                if (auto* overlay = item.frame->Overlay())
                    overlaySucceeded = overlay->AfterSubmit(m_Backend, frameSubmitted) && overlaySucceeded;
            }
            catch (const std::exception& failure)
            {
                prepareResult = {VansRenderSubmissionPrepareStatus::FatalProtocolViolation, failure.what()};
                overlaySucceeded = false;
                VANS_LOG_ERROR("[RenderSystem] Frame consumer failed: " << failure.what());
            }
            catch (...)
            {
                prepareResult = {VansRenderSubmissionPrepareStatus::FatalProtocolViolation, "Frame consumer threw an unknown exception"};
                overlaySucceeded = false;
            }
			Vans::VansProfiler::Get().EndRenderFrame(item.profilerFrameIndex, frameSubmitted && overlaySucceeded);

			if (prepareResult && overlaySucceeded && m_Backend.CanRecordCurrentFrame() &&
				!m_Backend.HasDeviceLost())
			{
				for (auto& destroy : item.retirements)
					m_Backend.RetireAfterCurrentFrame(std::move(destroy));
				item.retirements.clear();
				outcome.status = m_Backend.HasWindowPresentation()
					? VansRenderFrameStatus::PresentQueued : VansRenderFrameStatus::SubmittedWithoutPresent;
			}
			else if (prepareResult.status ==
				VansRenderSubmissionPrepareStatus::FatalProtocolViolation)
			{
				outcome.status = VansRenderFrameStatus::FatalProtocolViolation;
				outcome.error = prepareResult.error;
			}
			else if (prepareResult && m_Backend.CurrentFrameRequiresSurfaceResize())
			{
				outcome.status = VansRenderFrameStatus::SkippedSurfaceUnavailable;
				outcome.error = "Swapchain is out of date";
			}
			else
			{
				outcome.status = VansRenderFrameStatus::RecoverableFailure;
				outcome.error = !overlaySucceeded
					? "Render-thread overlay recording failed"
					: (prepareResult.error.empty()
						? "Render backend failed before present was queued"
						: prepareResult.error);
			}
			if (!item.retirements.empty())
			{
				// A failed frame cannot be used as a retirement fence. All earlier
				// queued work is ordered before this item; wait for it before release.
				if (m_Backend.WaitForIdle() || m_Backend.HasDeviceLost())
					releaseRetirements();
				else
					VANS_LOG_ERROR("[RenderSystem] Could not retire resources after a failed frame.");
			}
			if (m_Backend.HasDeviceLost())
			{
				outcome.status = VansRenderFrameStatus::FatalDeviceLost;
				outcome.error = "Render device was lost";
				VANS_LOG_ERROR("[RenderSystem] Device lost; frame execution is terminal.");
			}
			if (outcome.status == VansRenderFrameStatus::PresentQueued ||
				outcome.status == VansRenderFrameStatus::SubmittedWithoutPresent)
				lastFrameFailure.clear();
			else if (!outcome.error.empty() && outcome.error != lastFrameFailure)
			{
				lastFrameFailure = outcome.error;
				VANS_LOG_WARN("[RenderSystem] Frame could not be presented: " << lastFrameFailure);
			}
			if (!m_OutcomeLedger.PublishOutcome(std::move(outcome)))
				m_OutcomeLedger.SignalFatal(
					"Render frame outcome violated ordered ledger state");
			VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
			break;
		}
		case RenderWorkType::Resize:
		{
			if (!item.retirements.empty() && !waitForControlIdle())
			{
				finishControl(false);
				break;
			}
			bool resized = false;
			try
			{
				resized = m_Backend.OnWindowResize(item.width, item.height);
			}
			catch (...)
			{
				VANS_LOG_ERROR("[RenderSystem] Surface resize threw an exception.");
			}
			finishControl(resized);
			break;
		}
		case RenderWorkType::WaitIdle:
		{
			finishControl(waitForControlIdle());
			break;
		}
		case RenderWorkType::InitializeProfiler:
			if (!item.retirements.empty() && !waitForControlIdle())
			{
				finishControl(false);
				break;
			}
			m_Backend.InitializeGpuProfiler();
			finishControl(true);
			break;
		case RenderWorkType::Transaction:
		{
			bool succeeded = false;
			try
			{
				// 维护事务可替换 GPU 资源；已排队的 Present 不代表这些资源已空闲。
				const bool ready = item.transaction && (!item.transaction->RequiresIdle() || waitForControlIdle());
				succeeded = item.transaction && (m_Backend.HasDeviceLost()
					? item.transaction->CanExecuteAfterFatal() : ready);
				if (succeeded)
				{
					succeeded = item.transaction->Execute(m_Backend);
				}
			}
			catch (...)
			{
				succeeded = false;
			}
			PublishRenderExtentFromBackend();
			finishControl(succeeded);
			break;
		}
		case RenderWorkType::Stop:
			// 呈现记录由渲染线程写入，在后端退出前提交最后一批。
			Vans::VansProfiler::Get().FlushPresentIntervals();
			if (!item.retirements.empty() &&
				(m_Backend.WaitForIdle() || m_Backend.HasDeviceLost()))
				releaseRetirements();
			m_Backend.AfterRendering();
			CompleteControl(item.completion, true);
			running = false;
			break;
		}
		}
		catch (...)
		{
			CompleteControl(item.completion, false);
			m_OutcomeLedger.SignalFatal(
				"Unhandled exception escaped render-thread control execution");
			running = false;
		}
		if (item.type != RenderWorkType::Stop && item.type != RenderWorkType::Transaction)
			PublishRenderExtentFromBackend();
	}

	VANS_LOG("[IOCore] Render frame blocking I/O: prepareOps=" << framePreparationIO.operations
		<< " prepareNs=" << framePreparationIO.nanoseconds
		<< " submitOps=" << frameSubmissionIO.operations
		<< " submitNs=" << frameSubmissionIO.nanoseconds);
	std::deque<RenderWorkItem> abandonedWork;
	{
		std::lock_guard<std::mutex> lock(m_RenderThreadState->mutex);
		m_RenderThreadState->threadExited = true;
		abandonedWork.swap(m_RenderThreadState->workQueue);
	}
	for (RenderWorkItem& abandoned : abandonedWork)
		CompleteControl(abandoned.completion, false);
	m_RenderThreadState->workAvailable.notify_all();
	VANS_CLEAR_THREAD_ROLE();
}
