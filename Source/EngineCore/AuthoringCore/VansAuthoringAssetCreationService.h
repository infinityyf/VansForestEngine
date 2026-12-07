#pragma once

#include "../AssetCore/Serialization/VansSerializedValue.h"
#include "../AssetCore/VansAssetDatabase.h"
#include "../AssetCore/VansAssetObjectRepository.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Vans
{
enum class VansAuthoringAssetPayloadKind
{
	SerializedJson,
	Bytes
};

struct VansAuthoringAssetCreateItem
{
	std::filesystem::path sourcePath;
	VansAssetGuid guid;
	VansAssetType type = VansAssetType::Unknown;
	VansAuthoringAssetPayloadKind payloadKind =
		VansAuthoringAssetPayloadKind::SerializedJson;
	VansSerializedValue serializedRoot;
	std::string bytes;
	std::optional<VansSerializedValue> metaSettings;
    // 属于此资产的私有内容文件，与主文档使用同一个创建事务，不单独登记 GUID。
    std::vector<std::pair<std::filesystem::path,std::string>> sidecars;
};

struct VansAuthoringAssetCreationResult
{
	bool success = false;
	std::string message;
	std::vector<VansAssetRecord> records;

	explicit operator bool() const { return success; }
};

struct VansNamedAuthoringAsset
{
	std::filesystem::path directory;
	std::filesystem::path allowedRoot;
	std::string name;
	VansAssetType type = VansAssetType::Unknown;
	bool numberConflicts = true;
};

class VansAuthoringAssetCreationService final
{
public:
	using FinalizeCallback = std::function<bool(std::string&)>;
	using EncodeSource = std::function<bool(const std::filesystem::path&, VansAssetGuid,
		VansSerializedValue&, std::string&)>;

	static VansAuthoringAssetCreationResult CreateNamed(
		VansAssetDatabase& database, VansAssetObjectRepository& repository,
		const VansNamedAuthoringAsset& request, const EncodeSource& encode);

	static VansAuthoringAssetCreationResult CreateBundle(
		VansAssetDatabase& database,
		VansAssetObjectRepository& repository,
		std::filesystem::path bundleDirectory,
		std::vector<VansAuthoringAssetCreateItem> items,
		std::string ioOperation,
		FinalizeCallback finalize = {},
		bool requireNewDirectory = true);
};
} // namespace Vans
