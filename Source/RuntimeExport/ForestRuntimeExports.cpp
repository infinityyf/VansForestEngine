#include "ForestRuntimeCAPI.h"
#include "VansRuntimeHost.h"

struct ForestRuntimeHandle
{
	Vans::VansRuntimeHost m_Host;
	bool m_Faulted = false;
};

namespace
{
template<typename Method, typename... Args>
int Invoke(ForestRuntimeHandle* runtime, Method method, Args... args) noexcept
{
	if (!runtime || runtime->m_Faulted)
		return 0;
	try
	{
		return (runtime->m_Host.*method)(args...) ? 1 : 0;
	}
	catch (...)
	{
		// 未知异常只隔离当前句柄，不再驱动可能未完整提交的会话。
		runtime->m_Faulted = true;
		return 0;
	}
}
} // namespace

FOREST_RUNTIME_API int ForestRuntime_GetAbiVersion()
{
	return ForestRuntimeAbiVersion;
}

FOREST_RUNTIME_API ForestRuntimeHandle* ForestRuntime_Create()
{
	try
	{
		return new ForestRuntimeHandle();
	}
	catch (...)
	{
		return nullptr;
	}
}

FOREST_RUNTIME_API void ForestRuntime_Destroy(ForestRuntimeHandle* runtime)
{
	delete runtime;
}

FOREST_RUNTIME_API int ForestRuntime_LoadPackage(ForestRuntimeHandle* runtime, const char* manifestPath)
{
	return Invoke(runtime, &Vans::VansRuntimeHost::LoadPackage, manifestPath);
}

FOREST_RUNTIME_API int ForestRuntime_CreateWindow(ForestRuntimeHandle* runtime, int width, int height,
												  const char* title)
{
	return Invoke(runtime, &Vans::VansRuntimeHost::OpenWindow, width, height, title);
}

FOREST_RUNTIME_API int ForestRuntime_SetDisplay(ForestRuntimeHandle* runtime, const char* mode, int monitor, int width, int height, int refresh)
{
	return Invoke(runtime, &Vans::VansRuntimeHost::SetDisplay, mode, monitor, width, height, refresh);
}

FOREST_RUNTIME_API int ForestRuntime_SetGraphics(ForestRuntimeHandle* runtime, const char* backend, const char* quality,
	int width, int height, const char* present, int fps, int backgroundFps)
{
	return Invoke(runtime, &Vans::VansRuntimeHost::SetGraphics, backend, quality, width, height, present, fps, backgroundFps);
}

FOREST_RUNTIME_API int ForestRuntime_SaveSettings(ForestRuntimeHandle* runtime, int reset)
{
	return Invoke(runtime, &Vans::VansRuntimeHost::SaveSettings, reset != 0);
}

FOREST_RUNTIME_API int ForestRuntime_LoadCurrentScene(ForestRuntimeHandle* runtime)
{
	return Invoke(runtime, &Vans::VansRuntimeHost::LoadCurrentScene);
}

FOREST_RUNTIME_API int ForestRuntime_Tick(ForestRuntimeHandle* runtime)
{
	return Invoke(runtime, &Vans::VansRuntimeHost::Tick);
}

FOREST_RUNTIME_API int ForestRuntime_RenderFrame(ForestRuntimeHandle* runtime)
{
	return Invoke(runtime, &Vans::VansRuntimeHost::RenderFrame);
}

FOREST_RUNTIME_API int ForestRuntime_ShouldClose(ForestRuntimeHandle* runtime)
{
	return !runtime || runtime->m_Faulted || runtime->m_Host.ShouldClose() ? 1 : 0;
}

FOREST_RUNTIME_API void ForestRuntime_Shutdown(ForestRuntimeHandle* runtime)
{
	if (runtime)
		runtime->m_Host.Shutdown();
}

FOREST_RUNTIME_API const char* ForestRuntime_GetLastError(ForestRuntimeHandle* runtime)
{
	if (runtime && runtime->m_Faulted)
		return "Runtime exception; destroy this handle before restarting";
	return runtime ? runtime->m_Host.GetLastError().c_str() : "Runtime handle is null";
}

FOREST_RUNTIME_API const char* ForestRuntime_GetLoadedScene(ForestRuntimeHandle* runtime)
{
	return runtime ? runtime->m_Host.GetLoadedScene().c_str() : "";
}

FOREST_RUNTIME_API int ForestRuntime_IsProjectLoaded(ForestRuntimeHandle* runtime)
{
	return runtime && runtime->m_Host.IsProjectLoaded() ? 1 : 0;
}

FOREST_RUNTIME_API const char* ForestRuntime_GetProjectRoot(ForestRuntimeHandle* runtime)
{
	return runtime ? runtime->m_Host.GetProjectRoot().c_str() : "";
}

FOREST_RUNTIME_API const wchar_t* ForestRuntime_GetDiagnosticsDirectory(ForestRuntimeHandle* runtime)
{
	return runtime && !runtime->m_Faulted ? runtime->m_Host.DiagnosticsDirectory() : L"";
}
