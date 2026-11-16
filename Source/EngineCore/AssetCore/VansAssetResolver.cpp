#include "VansAssetResolver.h"

#include <utility>

namespace Vans
{
namespace
{
bool CanReadSourceDirectory(const VansAssetRecord& record)
{
	return record.type == VansAssetType::Texture || record.type == VansAssetType::Shader;
}

bool IsDirectory(const std::filesystem::path& path)
{
	std::error_code error;
	return std::filesystem::is_directory(path, error);
}

std::filesystem::path MountedArtifactEntry(const std::filesystem::path& path, const VansDirectoryMount& mount)
{
	if (path.empty())
		return {};
	auto entry = path.is_absolute() ? path.lexically_relative(mount.Root()) : path;
	if (entry.empty() || *entry.begin() == "..")
		return {};
	return entry;
}

bool OpenArtifact(const VansAssetRecord& record,
	const std::vector<VansDirectoryMount>& mounts,
	VansAssetAccessMode mode,
	VansReadFileLease& file)
{
	if (record.artifactPath.empty())
		return false;
	const bool allowsDirectory = record.artifactFormat == VansAssetArtifactFormat::Source &&
		CanReadSourceDirectory(record);
	for (const auto& mount : mounts)
	{
		const auto entry = MountedArtifactEntry(record.artifactPath, mount);
		if (entry.empty())
			continue;
		if (!mount.OpenRead(entry, file))
			return true;
		std::filesystem::path directory;
		return allowsDirectory && !mount.ResolvePath(entry, directory) && IsDirectory(directory);
	}
	if (mode == VansAssetAccessMode::Package)
		return false;
	// 离线工具的显式输入和外部项目产物目录仍可使用索引授予的原生路径。
	return !VansOpenRead(record.artifactPath, file) ||
		(allowsDirectory && IsDirectory(record.artifactPath));
}
}

VansAssetResolver::VansAssetResolver(
	VansAssetAccessMode mode,
	const std::vector<VansAssetRecord>& records,
	std::vector<VansDirectoryMount> contentMounts)
	: m_Mode(mode)
	, m_ContentMounts(std::move(contentMounts))
{
	for (const VansAssetRecord& record : records)
		m_RecordsByGuid[record.guid.ToString()] = record;
}

const VansAssetRecord* VansAssetResolver::FindIndexedAsset(
	const std::string& assetGuid,
	VansAssetType expectedType,
	VansResolvedAsset& resolved) const
{
	if (assetGuid.empty())
	{
		resolved.error = "Resource request has no asset guid";
		return nullptr;
	}

	const auto found = m_RecordsByGuid.find(assetGuid);
	if (found == m_RecordsByGuid.end())
	{
		resolved.error = "Asset guid is not present in the resource index: " + assetGuid;
		return nullptr;
	}

	const VansAssetRecord& record = found->second;
	resolved.guid = record.guid;
	resolved.type = record.type;
	resolved.indexed = true;
	if (record.state == VansAssetState::Missing)
	{
		resolved.error = "Indexed asset is marked missing: " + assetGuid;
		return nullptr;
	}
	if (expectedType != VansAssetType::Unknown && record.type != expectedType)
	{
		resolved.error = "Indexed asset type does not match resource request: " + assetGuid;
		return nullptr;
	}

	resolved.sourcePath = record.sourcePath;
	resolved.authoringPath = record.authoringPath;
	resolved.artifactPath = record.artifactPath;
	resolved.artifactFormat = record.artifactFormat;
	return &record;
}

std::optional<VansLocatedCookedTexture> VansAssetResolver::LocateCookedTexture(const std::string& assetGuid) const
{
	VansResolvedAsset resolved;
	if (!FindIndexedAsset(assetGuid, VansAssetType::Texture, resolved) ||
		resolved.artifactFormat != VansAssetArtifactFormat::Imported ||
		resolved.artifactPath.extension() != ".vtex")
		return std::nullopt;

	for (const auto& mount : m_ContentMounts)
	{
		const auto entry = MountedArtifactEntry(resolved.artifactPath, mount);
		if (entry.empty())
			continue;

		VansContentLocator locator;
		if (mount.Locate(entry, locator))
			return std::nullopt;
		return VansLocatedCookedTexture{std::move(locator), std::move(resolved.artifactPath)};
	}
	return std::nullopt;
}

VansResolvedAsset VansAssetResolver::Resolve(const std::string& assetGuid, VansAssetType expectedType) const
{
	VansResolvedAsset resolved;
	const auto* indexed = FindIndexedAsset(assetGuid, expectedType, resolved);
	if (!indexed)
		return resolved;

	const auto& record = *indexed;
	resolved.artifactAvailable = OpenArtifact(record, m_ContentMounts, m_Mode, resolved.artifactFile);

	if (m_Mode == VansAssetAccessMode::Package)
	{
		if (!resolved.artifactAvailable)
		{
			resolved.error = "Packaged asset has no indexed cache artifact: " + assetGuid;
			return resolved;
		}
		resolved.readPath = resolved.artifactPath;
		resolved.valid = true;
		return resolved;
	}

	VansReadFileLease sourceFile;
	resolved.sourceAvailable = !record.sourcePath.empty() &&
		(!VansOpenRead(record.sourcePath, sourceFile) ||
			(CanReadSourceDirectory(record) && IsDirectory(record.sourcePath)));
	if (resolved.artifactAvailable)
		resolved.readPath = resolved.artifactPath;
	else if (resolved.sourceAvailable)
		resolved.readPath = resolved.sourcePath;
	else
		resolved.error = "Indexed editor asset has neither source nor cache: " + assetGuid;
	resolved.valid = !resolved.readPath.empty();
	return resolved;
}
}
