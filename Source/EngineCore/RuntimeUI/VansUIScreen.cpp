#include "Public/VansUIScreen.h"

#include "Public/VansUIElementHandle.h"
#include "Public/VansUIViewModel.h"

#include <utility>

namespace VansRuntime
{
	VansUIScreen::VansUIScreen(
		VansUIHandleId handle,
		VansUIScreenConfig config,
		std::shared_ptr<VansUIDocument> document,
		std::shared_ptr<VansUIViewModel> viewModel)
		: m_Handle(handle)
		, m_Config(std::move(config))
		, m_Document(std::move(document))
		, m_ViewModel(std::move(viewModel))
	{
		if (m_Document && m_ViewModel)
			m_Document->SetDataContext(m_ViewModel.get());
	}

	void VansUIScreen::Show()
	{
		if (m_Document)
			m_Document->Show();
	}

	VansUIScreen::~VansUIScreen()
	{
		Close();
	}

	void VansUIScreen::Hide()
	{
		if (m_Document)
			m_Document->Hide();
	}

	void VansUIScreen::Close()
	{
		m_Open = false;
		// 文档可能仍被预览持有，先解绑再释放其借用的模型。
		SetViewModel(nullptr);
		if (m_Document)
			m_Document->Hide();
	}

	void VansUIScreen::SetViewModel(std::shared_ptr<VansUIViewModel> viewModel)
	{
		if (m_Document)
			m_Document->SetDataContext(viewModel.get());
		m_ViewModel = std::move(viewModel);
	}

	bool VansUIScreen::IsVisible() const
	{
		return m_Document && m_Document->IsVisible();
	}

	VansUIElementHandle VansUIScreen::FindElement(const std::string& name)
	{
		return m_Document ? m_Document->FindElement(name) : VansUIElementHandle{};
	}
}
