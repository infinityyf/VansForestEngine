#include "VansRuntimeServices.h"
#include "VansRuntimePhaseGuard.h"

#include "../AudioCore/VansAudioSystem.h"
#include "../PhysicsCore/VansPhysics.h"
#include "../Util/VansJobSystem.h"
#include "../IOCore/VansAsyncIO.h"

namespace Vans
{
	VansRuntimeServices::~VansRuntimeServices()
	{
		Shutdown();
	}

	bool VansRuntimeServices::Start(
		const VansEngine::VansAudioDeviceConfig& audioConfig,
		std::string& error)
	{
		if (IsStarted())
			return true;
		if (m_State != VansRuntimeServiceState::Stopped)
		{
			error = "Runtime services are not stopped";
			return false;
		}

		VansRuntimePhaseGuard rollback([this] { Shutdown(); });
		m_State = VansRuntimeServiceState::Starting;
		try
		{
			m_JobSystemStarted = true;
			VansJobSystem::Get().Initialize();
			VansAsyncIOLimits limits;
			limits.requests = 12;
			limits.requestsPerChannel = 8;
			limits.openFiles = 10;
			limits.openFilesPerChannel = 8;
			limits.bufferBytes = 36 * 1024 * 1024;
			limits.bufferBytesPerChannel = 32 * 1024 * 1024;
			m_ContentIO = std::make_shared<VansAsyncIO>(limits);
		}
		catch (const std::exception& e)
		{
			error = e.what();
			return false;
		}

		m_PhysicsInitializationAttempted = true;
		m_PhysicsInitialized = VansEngine::VansPhysicsSystem::GetInstance().Initialize();
		if (!m_PhysicsInitialized)
		{
			error = "Physics system initialization failed";
			return false;
		}

		m_AudioInitializationAttempted = true;
		m_AudioAvailable = VansEngine::VansAudioSystem::GetInstance().Initialize(audioConfig);
		if (!m_AudioAvailable && audioConfig.m_HrtfMode == VansEngine::VansAudioHrtfMode::Required)
		{
			error = "Required HRTF audio configuration could not be initialized";
			return false;
		}
		rollback.Commit();
		m_State = VansRuntimeServiceState::Ready;
		error.clear();
		return true;
	}

	void VansRuntimeServices::StartSimulation()
	{
		if (!m_PhysicsInitialized)
			return;
		auto& physics = VansEngine::VansPhysicsSystem::GetInstance();
		if (m_State == VansRuntimeServiceState::Quiesced && physics.IsSimulationRunning())
			physics.ResumeSimulation();
		else
			physics.StartSimulation();
		m_State = VansRuntimeServiceState::Simulating;
	}

	void VansRuntimeServices::PauseSimulation()
	{
		if (!m_PhysicsInitialized)
			return;
		VansEngine::VansPhysicsSystem::GetInstance().PauseSimulation();
		m_State = VansRuntimeServiceState::Quiesced;
	}

	void VansRuntimeServices::StopSimulation()
	{
		if (!m_PhysicsInitialized)
			return;
		VansEngine::VansPhysicsSystem::GetInstance().StopSimulation();
		m_State = VansRuntimeServiceState::Quiesced;
	}

	void VansRuntimeServices::ShutdownServices()
	{
		if (m_PhysicsInitializationAttempted)
		{
			VansEngine::VansPhysicsSystem::GetInstance().StopSimulation();
			VansEngine::VansPhysicsSystem::GetInstance().Shutdown();
			m_PhysicsInitializationAttempted = false;
			m_PhysicsInitialized = false;
		}

		if (m_AudioInitializationAttempted)
		{
			VansEngine::VansAudioSystem::GetInstance().Shutdown();
			m_AudioInitializationAttempted = false;
			m_AudioAvailable = false;
		}

		m_State = m_JobSystemStarted ? VansRuntimeServiceState::ServicesStopped : VansRuntimeServiceState::Stopped;
	}

	void VansRuntimeServices::ShutdownJobs()
	{
		if (m_JobSystemStarted)
		{
			VansJobSystem::Get().Shutdown();
			m_JobSystemStarted = false;
		}
		if (m_ContentIO) m_ContentIO->Shutdown();
		m_ContentIO.reset();
		m_State = VansRuntimeServiceState::Stopped;
	}

	void VansRuntimeServices::Shutdown()
	{
		if (m_State == VansRuntimeServiceState::Simulating) PauseSimulation();
		ShutdownServices();
		ShutdownJobs();
	}

	bool VansRuntimeServices::IsStarted() const
	{
		return m_State == VansRuntimeServiceState::Ready ||
			m_State == VansRuntimeServiceState::Simulating ||
			m_State == VansRuntimeServiceState::Quiesced;
	}

	bool VansRuntimeServices::HasActiveResources() const
	{
		return m_JobSystemStarted || m_PhysicsInitializationAttempted ||
			m_AudioInitializationAttempted;
	}

	bool VansRuntimeServices::IsSimulationRunning() const
	{
		return m_State == VansRuntimeServiceState::Simulating && m_PhysicsInitialized &&
			VansEngine::VansPhysicsSystem::GetInstance().IsSimulationRunning();
	}
}
