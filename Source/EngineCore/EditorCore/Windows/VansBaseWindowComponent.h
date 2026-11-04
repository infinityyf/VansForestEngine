#pragma once

namespace Vans::EditorAPI
{
	class IEngineEditorAPI;
}

namespace VansGraphics
{
	class VansBaseWindowComponent
	{
	public:
		virtual ~VansBaseWindowComponent() = default;

		// 由窗口 registry 在所有绘制之前统一更新 Editor 自有模型。
		virtual void Update(Vans::EditorAPI::IEngineEditorAPI&)
		{
		}

		virtual void ShowWindow(Vans::EditorAPI::IEngineEditorAPI&)
		{
		}
	};
}

