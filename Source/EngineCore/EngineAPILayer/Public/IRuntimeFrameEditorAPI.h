#pragma once

namespace Vans::EditorAPI
{
	class IRuntimeFrameEditorAPI
	{
	public:
		virtual ~IRuntimeFrameEditorAPI() = default;
		virtual void RunRuntimeGameplayFrame(double deltaSeconds) = 0;
	};
}
