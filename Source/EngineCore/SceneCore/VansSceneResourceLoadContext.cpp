#include "VansSceneResourceLoadContext.h"
#include "../AssetCore/VansDerivedArtifactLayout.h"

namespace Vans
{
namespace
{
	std::filesystem::path NormalizeRoot(std::filesystem::path root)
	{
		return std::filesystem::absolute(std::move(root)).lexically_normal();
	}

	std::filesystem::path ResolveUnderRoot(
		const std::filesystem::path& root,
		const std::string& path)
	{
		std::filesystem::path fsPath(path);
		if (fsPath.empty())
			return {};
		if (fsPath.is_absolute())
			return fsPath.lexically_normal();
		return (root / fsPath).lexically_normal();
	}
}

VansSceneResourceLoadContext::VansSceneResourceLoadContext(
	VansSceneResourceLoadMode mode,
	std::filesystem::path projectRoot,
	std::filesystem::path engineRoot,
	const std::vector<VansAssetRecord>& assetRecords,
	VansDirectoryMount projectContentMount,
	std::vector<VansDirectoryMount> contentMounts)
	: m_Mode(mode)
	, m_ProjectRoot(NormalizeRoot(std::move(projectRoot)))
	, m_EngineRoot(NormalizeRoot(std::move(engineRoot)))
	, m_ProjectContentMount(std::move(projectContentMount))
	, m_AssetResolver(
		mode == VansSceneResourceLoadMode::Packaged
			? VansAssetAccessMode::Package
			: VansAssetAccessMode::Editor,
		assetRecords,
		std::move(contentMounts))
{
}

VansSceneResourceLoadContext VansSceneResourceLoadContext::ForEditor(
	std::filesystem::path projectRoot,
	std::filesystem::path engineRoot,
	const std::vector<VansAssetRecord>& assetRecords,
	const std::filesystem::path& projectArtifactRoot,
	const std::filesystem::path& engineArtifactRoot)
{
	std::vector<VansDirectoryMount> mounts;
	VansDirectoryMount projectMount;
	const auto addMount = [&](const std::filesystem::path& root, VansDirectoryMount* project = nullptr)
	{
		VansDirectoryMount mount;
		if (!root.empty() && !VansMountDirectory(root, mount))
		{
			if (project) *project = mount;
			mounts.emplace_back(std::move(mount));
		}
	};
	addMount(engineArtifactRoot);
	addMount(projectArtifactRoot);
	addMount(projectRoot, &projectMount);
	addMount(engineRoot);
	return VansSceneResourceLoadContext(
		VansSceneResourceLoadMode::Editor,
		std::move(projectRoot),
		std::move(engineRoot),
		assetRecords,
		std::move(projectMount),
		std::move(mounts));
}

VansSceneResourceLoadContext VansSceneResourceLoadContext::ForPackagedRuntime(
	const VansDirectoryMount& contentMount,
	std::filesystem::path engineRoot,
	const std::vector<VansAssetRecord>& assetRecords)
{
	return VansSceneResourceLoadContext(
		VansSceneResourceLoadMode::Packaged,
		contentMount.Root(),
		std::move(engineRoot),
		assetRecords,
		contentMount,
		{ contentMount });
}

std::filesystem::path VansSceneResourceLoadContext::ResolveProjectPath(const std::string& path) const
{
	return ResolveUnderRoot(m_ProjectRoot, path);
}

std::filesystem::path VansSceneResourceLoadContext::ResolveEnginePath(const std::string& path) const
{
	return ResolveUnderRoot(m_EngineRoot, path);
}

VansIOError VansSceneResourceLoadContext::LocateReflectionProbeArtifact(VansAssetGuid sceneGuid,
	VansAssetGuid partitionGuid, std::optional<VansAssetGuid> probeGuid, VansContentLocator& locator) const
{
	return LocateReflectionProbeArtifact(m_ProjectContentMount, sceneGuid, partitionGuid, probeGuid, locator);
}

VansIOError VansSceneResourceLoadContext::LocateReflectionProbeArtifact(const VansDirectoryMount& mount,
	VansAssetGuid sceneGuid, VansAssetGuid partitionGuid, std::optional<VansAssetGuid> probeGuid, VansContentLocator& locator)
{
	locator = {};
	const auto partition = VansDerivedArtifactLayout::ReflectionProbeAuthoringAssetSet("Assets", sceneGuid, partitionGuid);
	const auto file = probeGuid ? VansDerivedArtifactLayout::ReflectionProbeCubeName(*probeGuid)
		: std::filesystem::path(VansDerivedArtifactLayout::ReflectionProbeManifestName);
	if (!partition || file.empty()) return {VansIOErrorCode::InvalidPath};
	return mount.Locate(partition.path / file, locator);
}

VansResolvedSceneResourcePath VansSceneResourceLoadContext::ResolveIndexedPath(
	const std::string& assetGuid,
	const std::string& editorSourcePath,
	const std::string& artifactPath,
	VansAssetType expectedType) const
{
	VansResolvedSceneResourcePath resolved;
	const VansResolvedAsset indexed = m_AssetResolver.Resolve(assetGuid, expectedType);
	resolved.sourcePath = IsPackagedRuntime() ? indexed.artifactPath : indexed.sourcePath;
    resolved.sourceFile = IsPackagedRuntime() ? indexed.artifactFile : indexed.sourceFile;
	if (!IsPackagedRuntime() && !editorSourcePath.empty())
		resolved.sourcePath = ResolveProjectPath(editorSourcePath);
	resolved.artifactPath = indexed.artifactFormat == VansAssetArtifactFormat::Imported
		? indexed.artifactPath
		: std::filesystem::path{};
	if (!resolved.artifactPath.empty())
		resolved.artifactFile = indexed.artifactFile;
	if (!IsPackagedRuntime() && resolved.artifactPath.empty() && !artifactPath.empty())
		resolved.artifactPath = ResolveProjectPath(artifactPath);
	resolved.cookedOnly = IsPackagedRuntime() &&
		indexed.artifactFormat == VansAssetArtifactFormat::Imported;
	resolved.artifactAvailable = indexed.artifactAvailable;
	resolved.sourceAvailable = IsPackagedRuntime() ? indexed.valid : indexed.sourceAvailable;
	resolved.valid = indexed.valid;
	resolved.error = indexed.error;
	return resolved;
}

VansResolvedSceneResourcePath VansSceneResourceLoadContext::ResolveMesh(
	const VansSceneMeshResourceRequest& request) const
{
	return ResolveIndexedPath(request.assetGuid, {}, request.artifactPath, VansAssetType::Model);
}

VansResolvedSceneResourcePath VansSceneResourceLoadContext::ResolveTexture(
	const VansSceneTextureResourceRequest& request) const
{
	return ResolveIndexedPath(request.assetGuid, request.path, {}, VansAssetType::Texture);
}

std::optional<VansLocatedCookedTexture> VansSceneResourceLoadContext::LocateCookedTexture(const std::string& assetGuid) const
{
	return m_AssetResolver.LocateCookedTexture(assetGuid);
}

VansResolvedSceneResourcePath VansSceneResourceLoadContext::ResolveShader(
	const VansSceneShaderResourceRequest& request) const
{
	return ResolveIndexedPath(request.assetGuid, request.source, {}, VansAssetType::Shader);
}

VansResolvedSceneResourcePath VansSceneResourceLoadContext::ResolveAudio(
	const VansSceneAudioResourceRequest& request) const
{
	return ResolveIndexedPath(request.assetGuid, {}, {}, VansAssetType::Audio);
}

VansResolvedSceneResourcePath VansSceneResourceLoadContext::ResolveVideo(
	const VansSceneVideoResourceRequest& request) const
{
	return ResolveIndexedPath(request.assetGuid, {}, {}, VansAssetType::Video);
}
}
