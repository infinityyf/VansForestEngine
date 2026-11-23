#pragma once

#include <string>
#include <vector>

namespace VansGraphics
{
	class VansScene;
	class VansVKDevice;
	struct VansPreparedProjectShaderReplacement;
}

namespace Vans
{
	struct VansSceneResourceBuildPlan;
	struct VansSceneTextureResourceRequest;
	struct VansSerializedValue;
	class VansSceneResourceLoadContext;
	class VansProjectManager;
}

namespace VansGraphics
{
	class VansSceneResourceBatchExecutor
	{
	public:
		static bool Execute(VansScene& scene, const Vans::VansSceneResourceBuildPlan& resourcePlan,
			Vans::VansProjectManager& project, const Vans::VansSerializedValue& sceneDocument,
			std::vector<Vans::VansSceneTextureResourceRequest>* textureReadmissions = nullptr,
			std::vector<VansPreparedProjectShaderReplacement>* shaderReplacements = nullptr);
		static bool Execute(
			VansScene& scene,
			const Vans::VansSceneResourceBuildPlan& resourcePlan,
			const Vans::VansSceneResourceLoadContext& loadContext);

	private:
		struct EditorBatch
		{
			Vans::VansProjectManager& project;
			const Vans::VansSerializedValue& document;
			std::vector<Vans::VansSceneTextureResourceRequest>* textureReadmissions;
			std::vector<VansPreparedProjectShaderReplacement>* shaderReplacements;
		};

		static bool ExecuteBatch(VansScene& scene, const Vans::VansSceneResourceBuildPlan& resourcePlan,
			const Vans::VansSceneResourceLoadContext& loadContext, const EditorBatch* editor);
		static void FinalizeResourceBatch(VansScene& scene);
	};
}
