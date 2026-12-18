#include "VansEditorRuntimeHost.h"

#include "../EngineCore/AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../EngineCore/AssetCore/VansDerivedArtifactLayout.h"
#include "../EngineCore/ProjectSystem/VansEnginePaths.h"
#include "../EngineCore/RenderCore/VansShaderPrograms.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/Util/VansLog.h"

#include <cstdlib>

#include "../EngineCore/UICompiler/VansUIAuthoring.h"

int main()
{
    VansRuntime::InstallVansUIAuthoring();
	VANS_INIT_MAIN_THREAD();
	VANS_LOG("=== ForestEngine Starting ===");

	const bool cookOnly = std::getenv("FORESTENGINE_COOK_SHADERS_AND_EXIT") != nullptr;
	const char* cookedOutput = std::getenv("FORESTENGINE_COOKED_SHADER_OUTPUT");
	if (cookOnly || (cookedOutput && *cookedOutput))
	{
		std::string engineRoot, error;
		std::vector<Vans::VansShaderArtifactSelection> programs;
		auto& cache = Vans::VansShaderArtifactCache::Get();
		if (!Vans::VansEnginePaths::DiscoverEngineRoot(engineRoot, error) ||
			!VansGraphics::PrepareBuiltInShaderArtifacts(engineRoot,
				Vans::VansDerivedArtifactLayout::EngineShaderCache(engineRoot).path,
				VansGraphics::VansWindowsShaderTarget, programs, error) ||
			(cookedOutput && *cookedOutput && !cache.ExportCookedArtifacts(programs, cookedOutput, error)))
		{
			VANS_LOG_ERROR("[ShaderCook] " << error);
			return -1;
		}
		VANS_LOG("[ShaderCook] Prepared " << programs.size() << " Windows shader programs");
		if (cookOnly)
			return 0;
	}

	VansEngine::VansEditorRuntimeHost runtime;
	if (!runtime.Start())
		return -1;

	runtime.Run();
	const bool success = runtime.GetState() == Vans::VansRuntimeLifecycleState::Quiesced;
	runtime.Stop();

	VANS_LOG("=== ForestEngine Exited ===");
	return success && runtime.GetState() == Vans::VansRuntimeLifecycleState::Stopped ? 0 : -1;
}
