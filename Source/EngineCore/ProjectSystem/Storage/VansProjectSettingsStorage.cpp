#include "VansProjectSettingsStorage.h"

#include "../Serialization/VansProjectSettingsJsonCodec.h"
#include "../../AssetCore/Storage/VansJsonFileStorage.h"

#include <nlohmann/json.hpp>
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../Util/VansLog.h"

namespace Vans
{
bool VansProjectSettingsStorage::LoadUserSettings(const std::filesystem::path& file, VansUserSettings& requests,
	VansFileReadSnapshot& snapshot, std::string& error)
{
	VansScopedIOContext io(VansIODomain::UserPreference, "Settings.Load");
	std::string bytes;
	if (VansFileStorage::ReadAllBytes(file, bytes, error, 4096, &snapshot))
	{
		if (VansProjectSettingsJsonCodec::DecodeUserSettings(bytes, requests, error)) return true;
		snapshot = {};
		return false;
	}
	if (snapshot.state != VansFileReadSnapshot::State::Missing) return false;

	// 中断时先读事务留下的唯一原件，不将备份的文件身份用于覆盖目标。
	std::filesystem::path backup;
	snapshot = {};
	if (!VansJsonFileStorage::PendingBackup(file, backup, error)) return false;
	const bool pending = !backup.empty();
	if (!pending) backup = file.wstring() + L".previous";
	VansFileReadSnapshot recovered;
	if (!VansFileStorage::ReadAllBytes(backup, bytes, error, 4096, &recovered))
	{
		if (pending || recovered.state != VansFileReadSnapshot::State::Missing) return false;
		requests = {};
		snapshot.state = VansFileReadSnapshot::State::Missing;
		error.clear();
		return true;
	}
	if (!VansProjectSettingsJsonCodec::DecodeUserSettings(bytes, requests, error)) return false;
	if (!pending) snapshot.state = VansFileReadSnapshot::State::Missing;
	VANS_LOG_WARN("[Preferences] Recovered from " << backup.u8string());
	return true;
}

bool VansProjectSettingsStorage::SaveUserSettings(const std::filesystem::path& file, const VansUserSettings& requests,
	VansFileReadSnapshot& snapshot, std::string& error)
{
	VansScopedIOContext io(VansIODomain::UserPreference, "Settings.Save");
	const auto value = VansProjectSettingsJsonCodec::EncodeUserSettings(requests);
	if (snapshot.state == VansFileReadSnapshot::State::Present)
	{
		// 先发布上一次有效内容，目标文件的快照冲突会使整批回滚。
		VansStagedFileTransaction transaction;
		VansStagedFile stage;
		std::string previous;
		if (!VansFileStorage::ReadAllBytes(file, previous, error, 4096) ||
			!VansFileStorage::StageWriteBytes(file.wstring() + L".previous", previous, stage, error)) return false;
		transaction.Add(std::move(stage));
		if (!VansJsonFileStorage::StageWrite(file, value, stage, error, &snapshot)) return false;
		transaction.Add(std::move(stage));
		if (!transaction.Publish(error)) return false;
	}
	else if (!VansJsonFileStorage::WriteAtomic(file, value, error, &snapshot)) return false;
	nlohmann::json confirmed;
	if (!VansJsonFileStorage::Read(file, confirmed, error, &snapshot, 4096) || confirmed != value)
	{
		snapshot = {};
		error = "Preferences changed during publication";
		return false;
	}
	VANS_LOG("[Preferences] Saved requests " << value.dump());
	return true;
}

bool VansProjectSettingsStorage::LoadRenderSettings(
	const std::string& filePath,
	VansProjectRenderSettingsData& settings,
	std::vector<std::string>& warnings,
	std::string& error,
	VansFileReadSnapshot* snapshot)
{
	nlohmann::json root;
	return VansJsonFileStorage::Read(filePath, root, error, snapshot) &&
		VansProjectSettingsJsonCodec::DecodeRenderSettings(root, settings, warnings, error);
}

bool VansProjectSettingsStorage::SaveRenderSettings(
	const std::string& filePath,
	const VansProjectRenderSettingsData& settings,
	std::string& error)
{
	return VansJsonFileStorage::WriteAtomic(filePath, VansProjectSettingsJsonCodec::EncodeRenderSettings(settings), error);
}

bool VansProjectSettingsStorage::LoadPhysicsSettings(
	const std::string& filePath,
	VansProjectPhysicsSettingsData& settings,
	std::string& error,
	VansFileReadSnapshot* snapshot)
{
	nlohmann::json root;
	return VansJsonFileStorage::Read(filePath, root, error, snapshot) &&
		VansProjectSettingsJsonCodec::DecodePhysicsSettings(root, settings, error);
}

bool VansProjectSettingsStorage::SavePhysicsSettings(
	const std::string& filePath,
	const VansProjectPhysicsSettingsData& settings,
	std::string& error)
{
	return VansJsonFileStorage::WriteAtomic(filePath, VansProjectSettingsJsonCodec::EncodePhysicsSettings(settings), error);
}

}
