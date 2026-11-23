#include "VansRenderSettings.h"

#include "VansRenderThreadTransaction.h"
#include "VulkanCore/VansVKDevice.h"
#include "../RuntimeCore/VansThreadContract.h"

#include <exception>
#include <utility>

namespace VansGraphics
{
	namespace
	{
		VansRenderSettingsResult ApplyToBackend(VansGraphicsDevice& backend,
			const VansRenderSettingsChange& change)
		{
			VansRenderSettingsResult result;
			auto* device = dynamic_cast<VansVKDevice*>(&backend);
			if (!device)
			{
				result.error = "Render settings are unavailable on this backend";
				return result;
			}
			try
			{
				return device->ApplyRenderSettingsAtSafePoint(change);
			}
			catch (const std::exception& failure)
			{
				result.error = failure.what();
				return result;
			}
		}

		class RenderSettingsTransaction final : public IVansRenderThreadTransaction
		{
		public:
			RenderSettingsTransaction(VansRenderSettingsChange change,
				VansRenderSettingsResult& result)
				: m_Change(std::move(change)), m_Result(result) {}

			bool Execute(VansGraphicsDevice& backend) override
			{
				VANS_ASSERT_RENDER_THREAD();
				m_Result = ApplyToBackend(backend, m_Change);
				return m_Result.accepted;
			}

		private:
			VansRenderSettingsChange m_Change;
			VansRenderSettingsResult& m_Result;
		};
	}

	VansRenderSettingsResult ApplyRenderSettings(VansGraphicsDevice& backend,
		IVansRenderThreadTransactionExecutor* executor, VansRenderSettingsChange change)
	{
		VANS_ASSERT_MAIN_THREAD();
		if (!executor)
			return ApplyToBackend(backend, change);

		VansRenderSettingsResult result;
		const bool completed = executor->ExecuteRenderThreadTransaction(
			std::make_unique<RenderSettingsTransaction>(std::move(change), result));
		if (!completed && result.error.empty())
			result.error = "Render settings transaction could not reach its safe point";
		return result;
	}
}
