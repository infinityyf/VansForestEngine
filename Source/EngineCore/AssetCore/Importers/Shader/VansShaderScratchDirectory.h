#pragma once

#include "../../VansAssetGuid.h"

#include <filesystem>
#include <system_error>

namespace Vans
{
	class VansShaderScratchDirectory
	{
	public:
		explicit VansShaderScratchDirectory(const std::filesystem::path& parent, std::error_code& error)
		{
			std::filesystem::create_directories(parent, error);
			if (error) return;
			const auto root = std::filesystem::canonical(parent, error);
			if (error) return;
			auto path = root / (".shader-" + VansAssetGuid::New().ToString());
			if (!std::filesystem::create_directory(path, error))
			{
				if (!error) error = std::make_error_code(std::errc::file_exists);
				return;
			}
			m_Path = std::move(path);
		}

		~VansShaderScratchDirectory()
		{
			if (m_Path.empty()) return;
			std::error_code error;
			if (std::filesystem::canonical(m_Path, error) == m_Path && !error)
				std::filesystem::remove_all(m_Path, error);
		}

		VansShaderScratchDirectory(const VansShaderScratchDirectory&) = delete;
		VansShaderScratchDirectory& operator=(const VansShaderScratchDirectory&) = delete;

		const std::filesystem::path& Path() const { return m_Path; }

	private:
		std::filesystem::path m_Path;
	};
}

