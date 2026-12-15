#include "VansSceneResourceBatchExecutor.h"

#include "../VansScene.h"
#include "VansSceneProjectResourceBuilder.h"
#include "VansSceneResourceArtifactPrewarmer.h"
#include "VansSceneShaderPrograms.h"
#include "../VansShaderManager.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansTexture.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../SceneCore/VansSceneResourceLoadContext.h"
#include "../../SceneCore/VansSceneResourcePlan.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <vector>

namespace VansGraphics
{
namespace
{
	using SceneLoadClock = std::chrono::steady_clock;

	double SceneLoadMsSince(SceneLoadClock::time_point start)
	{
		return std::chrono::duration<double, std::milli>(SceneLoadClock::now() - start).count();
	}

	void LogSceneLoadPhase(const char* phase, SceneLoadClock::time_point start)
	{
		VANS_LOG("[SceneLoadProfile] " << phase << "=" << SceneLoadMsSince(start) << "ms");
	}

    void PrewarmEditorBatch(Vans::VansProjectManager& project, const Vans::VansSceneResourceBuildPlan& resources)
    {
        auto* database = project.GetAssetDatabase();
        auto* builtIn = project.GetBuiltInAssetDatabase();
        if (!database || !builtIn || (resources.meshes.empty() && resources.textures.empty()))
            return;
        const auto start = SceneLoadClock::now();
        const auto prewarm = VansSceneResourceArtifactPrewarmer::Prewarm(project.GetProjectRootPath(),
            *database, *builtIn, resources);
        LogSceneLoadPhase("resource.artifactPrewarm", start);
        if (!prewarm.Succeeded())
            VANS_LOG_WARN("[ResourceArtifactPrewarm] Some resources could not be cached; Editor source fallback remains enabled");
    }

	Vans::VansSceneResourceLoadContext EditorLoadContext(Vans::VansProjectManager& project)
	{
		const auto& engineRoot = project.GetPathResolver().GetEngineRoot();
		return Vans::VansSceneResourceLoadContext::ForEditor(
			project.IsProjectLoaded() ? project.GetProjectRootPath() : engineRoot,
			engineRoot, project.EnumerateAssetRecords(),
			project.GetAssetDatabase() ? project.GetAssetDatabase()->ArtifactRoot() : std::filesystem::path{},
			project.GetBuiltInAssetDatabase() ? project.GetBuiltInAssetDatabase()->ArtifactRoot() : std::filesystem::path{});
	}
}

void VansSceneResourceBatchExecutor::FinalizeResourceBatch(VansScene& scene)
{
	VANS_PROFILE_SCOPE("SceneLoad.FinalizeResourceBatch", Vans::ProfileCategory::RenderPrepare);
	scene.FinalizeProjectResourceBatch();
}

bool VansSceneResourceBatchExecutor::Execute(VansScene& scene, const Vans::VansSceneResourceBuildPlan& resourcePlan,
	Vans::VansProjectManager& project, const Vans::VansSerializedValue& sceneDocument,
	std::vector<Vans::VansSceneTextureResourceRequest>* textureReadmissions,
	std::vector<VansPreparedProjectShaderReplacement>* shaderReplacements)
{
    Vans::VansSceneResourceBuildPlan meshArtifacts;
    meshArtifacts.meshes = resourcePlan.meshes;
    PrewarmEditorBatch(project, meshArtifacts);
    const EditorBatch editor{project, sceneDocument, textureReadmissions, shaderReplacements};
    return ExecuteBatch(scene, resourcePlan, EditorLoadContext(project), &editor);
}

bool VansSceneResourceBatchExecutor::Execute(
	VansScene& scene,
	const Vans::VansSceneResourceBuildPlan& resourcePlan,
	const Vans::VansSceneResourceLoadContext& loadContext)
{
	return ExecuteBatch(scene, resourcePlan, loadContext, nullptr);
}

bool VansSceneResourceBatchExecutor::ExecuteBatch(VansScene& scene,
	const Vans::VansSceneResourceBuildPlan& resourcePlan, const Vans::VansSceneResourceLoadContext& loadContext,
	const EditorBatch* editor)
{
	VANS_PROFILE_SCOPE("SceneLoad.ResourceBatch", Vans::ProfileCategory::IO);
	const auto totalStart = SceneLoadClock::now();

	auto& shaderRegistry = VansShaderManager::Get();
	std::vector<VansShaderEntry> shaders;
	std::vector<VansShaderEntry> shaderChanges;
	auto* shaderReplacements = editor ? editor->shaderReplacements : nullptr;
	std::string shaderError;
	if (!PrepareSceneShaderPrograms(resourcePlan.shaders, loadContext, shaders, shaderError) ||
		!ValidateRegisteredSceneShaderPrograms(shaders, shaderRegistry, shaderError,
			shaderReplacements ? &shaderChanges : nullptr))
	{
		VANS_LOG_ERROR("[SceneResource] " << shaderError);
		return false;
	}

	VansVKDevice* vkDevice = scene.GetRuntimeResourceDevice();
	if (!vkDevice)
	{
		VANS_LOG_ERROR("[VansScene] Cannot load resources without a runtime Vulkan device");
		return false;
	}
	VkDevice nativeDevice = vkDevice->GetLogicDevice();

	auto phaseStart = SceneLoadClock::now();
	if (!VansSceneProjectResourceBuilder::LoadMeshes(scene, resourcePlan.meshes, loadContext, nativeDevice, vkDevice))
	{
		VANS_LOG_ERROR("[SceneResource] Required mesh batch failed; resource finalization aborted.");
		return false;
	}
	LogSceneLoadPhase("resource.meshes", phaseStart);

	const auto* textures = &resourcePlan.textures;
	Vans::VansSceneResourceBuildPlan importedTextures;
	std::optional<Vans::VansSceneResourceLoadContext> textureContext;
	auto* textureReadmissions = editor ? editor->textureReadmissions : nullptr;
	if (editor)
	{
		importedTextures.textures = *textures;
		std::string error;
		if (!VansSceneProjectResourceBuilder::IncludeImportedModelTextures(
			scene, editor->project, editor->document, importedTextures.textures, error))
		{
			VANS_LOG_ERROR("[SceneResource] Imported model texture planning failed: " << error);
			return false;
		}
		if (textureReadmissions)
		{
			auto& requests = importedTextures.textures;
			requests.erase(std::remove_if(requests.begin(), requests.end(), [&](const auto& entry)
			{
				const auto* existing = static_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(entry.assetGuid));
				if (!existing)
					return false;
				const bool allowsStreaming = entry.streamFallback != Vans::VansTextureStreamFallback::None;
				if (VansVKDevice::GetTextureStreamHandle(*existing))
					return allowsStreaming;
				if (allowsStreaming)
					textureReadmissions->push_back(entry);
				return true;
			}), requests.end());
		}
        if (!importedTextures.textures.empty())
        {
            PrewarmEditorBatch(editor->project, importedTextures);
            textureContext = EditorLoadContext(editor->project);
        }
		textures = &importedTextures.textures;
	}
	if (textureReadmissions && resourcePlan.meshes.empty() && textures->empty() &&
		resourcePlan.shaders.empty() && resourcePlan.audios.empty() && resourcePlan.videos.empty())
		return true;
	if (resourcePlan.includeDefaultTextureSet || !textures->empty())
	{
		phaseStart = SceneLoadClock::now();
		if (!VansSceneProjectResourceBuilder::LoadTextures(
			scene,
			*textures,
			textureContext ? *textureContext : loadContext,
			vkDevice,
			resourcePlan.includeDefaultTextureSet))
			return false;
		LogSceneLoadPhase("resource.textures", phaseStart);
	}

	phaseStart = SceneLoadClock::now();
	std::vector<Vans::VansSceneAudioResourceRequest> resolvedAudios = resourcePlan.audios;
	for (auto& audio : resolvedAudios)
	{
		const Vans::VansResolvedSceneResourcePath resolved = loadContext.ResolveAudio(audio);
		if (!resolved.valid)
		{
			VANS_LOG_ERROR("[SceneResource] Audio '" << audio.name
				<< "' cannot be resolved from asset index: " << resolved.error);
			return false;
		}
		audio.path = resolved.sourcePath.string();
		audio.input = resolved.sourceFile;
	}
	if (!scene.LoadProjectAudioResources(resolvedAudios))
		return false;
	LogSceneLoadPhase("resource.audio", phaseStart);

	phaseStart = SceneLoadClock::now();
	std::vector<Vans::VansSceneVideoResourceRequest> resolvedVideos = resourcePlan.videos;
	for (auto& video : resolvedVideos)
	{
		const Vans::VansResolvedSceneResourcePath resolved = loadContext.ResolveVideo(video);
		if (!resolved.valid)
		{
			VANS_LOG_ERROR("[SceneResource] Video '" << video.name
				<< "' cannot be resolved from asset index: " << resolved.error);
			return false;
		}
		video.path = resolved.sourcePath.string();
		video.input = resolved.sourceFile;
	}
	if (!scene.LoadProjectVideoResources(resolvedVideos))
		return false;
	LogSceneLoadPhase("resource.video", phaseStart);

	if (!shaders.empty())
	{
		phaseStart = SceneLoadClock::now();
		// Live materials keep their current Shader until the scene has been unloaded.
		if (!shaderChanges.empty())
		{
			if (!shaderRegistry.PrepareProjectShaderReplacements(shaderChanges, nativeDevice,
				*shaderReplacements, shaderError))
			{
				VANS_LOG_ERROR("[SceneResource] " << shaderError);
				return false;
			}
			shaders.erase(std::remove_if(shaders.begin(), shaders.end(), [&](const auto& entry)
			{
				return std::any_of(shaderChanges.begin(), shaderChanges.end(),
					[&](const auto& change) { return change.assetGuid == entry.assetGuid; });
			}), shaders.end());
		}
		if (!shaderRegistry.InstallProjectShaderPrograms(shaders, nativeDevice,
			resourcePlan.loadRegisteredShaders, shaderError))
		{
			VANS_LOG_ERROR("[SceneResource] " << shaderError);
			return false;
		}
		LogSceneLoadPhase("resource.shaders", phaseStart);
	}

	phaseStart = SceneLoadClock::now();
	FinalizeResourceBatch(scene);
	LogSceneLoadPhase("resource.finalize", phaseStart);
	LogSceneLoadPhase("resource.total", totalStart);
	return true;
}

}
