#pragma once

#include <string>
#include <vector>

namespace VansGraphics
{
	class VansScene;
	class VansVKDevice;
}

namespace Vans
{
	struct VansSceneResourceBuildPlan;
	struct VansSceneTextureResourceRequest;
	struct VansSerializedValue;
	class VansSceneResourceLoadContext;
}

namespace VansGraphics
{
	class VansSceneResourceBatchExecutor
	{
	public:
		static bool Execute(VansScene& scene, const Vans::VansSceneResourceBuildPlan& resourcePlan,
			const Vans::VansSerializedValue& sceneDocument,
			std::vector<Vans::VansSceneTextureResourceRequest>* textureReadmissions = nullptr);
		static bool Execute(
			VansScene& scene,
			const Vans::VansSceneResourceBuildPlan& resourcePlan,
			const Vans::VansSceneResourceLoadContext& loadContext);

	private:
		static bool ExecuteBatch(VansScene& scene, const Vans::VansSceneResourceBuildPlan& resourcePlan,
			const Vans::VansSceneResourceLoadContext& loadContext, const Vans::VansSerializedValue* sceneDocument,
			std::vector<Vans::VansSceneTextureResourceRequest>* textureReadmissions);
		static void FinalizeResourceBatch(VansScene& scene);
	};
}
