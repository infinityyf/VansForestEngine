#pragma once

#include <string>
#include <vector>

namespace Vans
{
struct VansFileReadSnapshot;
	struct VansProjectPhysicsSettingsData;
	struct VansProjectRenderSettingsData;

	class VansProjectSettingsStorage
	{
	public:
		static bool LoadRenderSettings(
			const std::string& filePath,
			VansProjectRenderSettingsData& settings,
			std::vector<std::string>& warnings,
			std::string& error,
			VansFileReadSnapshot* snapshot = nullptr);

		static bool SaveRenderSettings(
			const std::string& filePath,
			const VansProjectRenderSettingsData& settings,
			std::string& error);

		static bool LoadPhysicsSettings(
			const std::string& filePath,
			VansProjectPhysicsSettingsData& settings,
			std::string& error,
			VansFileReadSnapshot* snapshot = nullptr);

		static bool SavePhysicsSettings(
			const std::string& filePath,
			const VansProjectPhysicsSettingsData& settings,
			std::string& error);

	};
}
