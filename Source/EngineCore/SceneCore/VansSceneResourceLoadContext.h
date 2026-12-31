#pragma once

#include "VansSceneResourcePlan.h"
#include "../AssetCore/VansAssetResolver.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Vans
{
enum class VansSceneResourceLoadMode
{
	Editor,
	Packaged
};

struct VansResolvedSceneResourcePath
{
	std::filesystem::path sourcePath;
	std::filesystem::path artifactPath;
	VansReadFileLease artifactFile;
	VansReadFileLease sourceFile;
	bool cookedOnly = false;
	bool artifactAvailable = false;
	bool sourceAvailable = false;
	bool valid = false;
	std::string error;
};

class VansSceneResourceLoadContext
{
public:
	static VansSceneResourceLoadContext ForEditor(
		std::filesystem::path projectRoot,
		std::filesystem::path engineRoot,
		const std::vector<VansAssetRecord>& assetRecords,
		const std::filesystem::path& projectArtifactRoot = {},
		const std::filesystem::path& engineArtifactRoot = {});

	static VansSceneResourceLoadContext ForPackagedRuntime(
		const VansDirectoryMount& contentMount,
		std::filesystem::path engineRoot,
		const std::vector<VansAssetRecord>& assetRecords);

	VansSceneResourceLoadMode Mode() const { return m_Mode; }
	bool IsPackagedRuntime() const { return m_Mode == VansSceneResourceLoadMode::Packaged; }

	std::filesystem::path ResolveProjectPath(const std::string& path) const;
	std::filesystem::path ResolveEnginePath(const std::string& path) const;
	// probeGuid 省略时定位分区清单。定位不打开文件，读取固定在项目或包的 mount 内。
	VansIOError LocateReflectionProbeArtifact(VansAssetGuid sceneGuid, VansAssetGuid partitionGuid,
		std::optional<VansAssetGuid> probeGuid, VansContentLocator& locator) const;
	static VansIOError LocateReflectionProbeArtifact(const VansDirectoryMount& mount, VansAssetGuid sceneGuid,
		VansAssetGuid partitionGuid, std::optional<VansAssetGuid> probeGuid, VansContentLocator& locator);

	VansResolvedSceneResourcePath ResolveMesh(const VansSceneMeshResourceRequest& request) const;
	VansResolvedSceneResourcePath ResolveTexture(const VansSceneTextureResourceRequest& request) const;
	std::optional<VansLocatedCookedTexture> LocateCookedTexture(const std::string& assetGuid) const;
	VansResolvedSceneResourcePath ResolveShader(const VansSceneShaderResourceRequest& request) const;
	VansResolvedSceneResourcePath ResolveAudio(const VansSceneAudioResourceRequest& request) const;
	VansResolvedSceneResourcePath ResolveVideo(const VansSceneVideoResourceRequest& request) const;
	std::optional<VansContentLocator> LocateSparseVolume(const std::string& guid) const
	{
		return m_AssetResolver.LocateSparseVolume(guid);
	}

private:
	VansSceneResourceLoadContext(
		VansSceneResourceLoadMode mode,
		std::filesystem::path projectRoot,
		std::filesystem::path engineRoot,
		const std::vector<VansAssetRecord>& assetRecords,
		VansDirectoryMount projectContentMount,
		std::vector<VansDirectoryMount> contentMounts);

	VansResolvedSceneResourcePath ResolveIndexedPath(
		const std::string& assetGuid,
		const std::string& editorSourcePath,
		const std::string& artifactPath,
		VansAssetType expectedType) const;

	VansSceneResourceLoadMode m_Mode = VansSceneResourceLoadMode::Editor;
	std::filesystem::path m_ProjectRoot;
	std::filesystem::path m_EngineRoot;
	VansDirectoryMount m_ProjectContentMount;
	VansAssetResolver m_AssetResolver;
};
}
