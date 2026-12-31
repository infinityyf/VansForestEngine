#pragma once

#include "VansAssetDatabase.h"
#include "../IOCore/VansReadFile.h"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Vans
{
enum class VansAssetAccessMode
{
	Editor,
	Package
};

struct VansResolvedAsset
{
	VansAssetGuid guid;
	VansAssetType type = VansAssetType::Unknown;
	std::filesystem::path sourcePath;
	std::filesystem::path authoringPath;
	std::filesystem::path artifactPath;
	VansReadFileLease artifactFile;
	VansReadFileLease sourceFile;
	VansAssetArtifactFormat artifactFormat = VansAssetArtifactFormat::None;
	bool indexed = false;
	bool sourceAvailable = false;
	bool artifactAvailable = false;
	bool valid = false;
	std::string error;
};

struct VansLocatedCookedTexture
{
	VansContentLocator locator;
	std::filesystem::path artifactPath;
};

// 资源读取的统一边界：编辑器可从索引中的源文件导入，包运行时只允许读取索引中的缓存。
class VansAssetResolver
{
public:
	VansAssetResolver(VansAssetAccessMode mode, const std::vector<VansAssetRecord>& records,
		std::vector<VansDirectoryMount> contentMounts = {});

	VansAssetAccessMode Mode() const { return m_Mode; }
	VansResolvedAsset Resolve(const std::string& assetGuid, VansAssetType expectedType) const;
	// 仅定位索引发布的 cooked 纹理。此入口不访问作者文件，也不打开产物。
	std::optional<VansLocatedCookedTexture> LocateCookedTexture(const std::string& assetGuid) const;
	std::optional<VansContentLocator> LocateSparseVolume(const std::string& assetGuid) const;

private:
	const VansAssetRecord* FindIndexedAsset(const std::string& assetGuid, VansAssetType expectedType,
		VansResolvedAsset& resolved) const;
	VansAssetAccessMode m_Mode = VansAssetAccessMode::Editor;
	std::unordered_map<std::string, VansAssetRecord> m_RecordsByGuid;
	std::vector<VansDirectoryMount> m_ContentMounts;
};
}
