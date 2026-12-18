#pragma once

#ifdef _WIN32
#ifdef FOREST_RUNTIME_EXPORTS
#define FOREST_RUNTIME_API extern "C" __declspec(dllexport)
#else
#define FOREST_RUNTIME_API extern "C" __declspec(dllimport)
#endif
#else
#define FOREST_RUNTIME_API extern "C" __attribute__((visibility("default")))
#endif

struct ForestRuntimeHandle;

inline constexpr int ForestRuntimeAbiVersion = 2;

FOREST_RUNTIME_API int ForestRuntime_GetAbiVersion();
FOREST_RUNTIME_API ForestRuntimeHandle* ForestRuntime_Create();
FOREST_RUNTIME_API void ForestRuntime_Destroy(ForestRuntimeHandle* runtime);
FOREST_RUNTIME_API int ForestRuntime_LoadPackage(ForestRuntimeHandle* runtime, const char* manifestPath);
FOREST_RUNTIME_API int ForestRuntime_CreateWindow(ForestRuntimeHandle* runtime, int width, int height, const char* title);
// Main thread, after CreateWindow. Monitor 0 is primary, width and height are a pair.
// windowed: 0x0 restores size. borderless: desktop. fullscreen: exact mode, 0x0 uses
// current resolution. Refresh is fullscreen only, 0 prefers current at native size.
FOREST_RUNTIME_API int ForestRuntime_SetDisplay(ForestRuntimeHandle* runtime, const char* mode, int monitor, int width, int height, int refresh);
// Main thread after LoadPackage, before CreateWindow or between frames. NULL/-1 keeps current.
// RenderSettings names, paired output (0x0 samples the framebuffer), fifo/mailbox/immediate,
// frame limits 0..1000 (0 removes that cap). Presentation changes apply on the next drawable frame.
FOREST_RUNTIME_API int ForestRuntime_SetGraphics(ForestRuntimeHandle* runtime, const char* backend, const char* quality,
	int width, int height, const char* present, int fps, int backgroundFps);
// Explicit write. Reset (nonzero) before CreateWindow, or save requests after a successful frame.
FOREST_RUNTIME_API int ForestRuntime_SaveSettings(ForestRuntimeHandle* runtime, int reset);
FOREST_RUNTIME_API int ForestRuntime_LoadCurrentScene(ForestRuntimeHandle* runtime);
// Advance simulation using the runtime's frame clock.
FOREST_RUNTIME_API int ForestRuntime_Tick(ForestRuntimeHandle* runtime);
FOREST_RUNTIME_API int ForestRuntime_RenderFrame(ForestRuntimeHandle* runtime);
FOREST_RUNTIME_API int ForestRuntime_ShouldClose(ForestRuntimeHandle* runtime);
FOREST_RUNTIME_API void ForestRuntime_Shutdown(ForestRuntimeHandle* runtime);
FOREST_RUNTIME_API const char* ForestRuntime_GetLastError(ForestRuntimeHandle* runtime);
FOREST_RUNTIME_API const char* ForestRuntime_GetLoadedScene(ForestRuntimeHandle* runtime);
FOREST_RUNTIME_API int ForestRuntime_IsProjectLoaded(ForestRuntimeHandle* runtime);
FOREST_RUNTIME_API const char* ForestRuntime_GetProjectRoot(ForestRuntimeHandle* runtime);
// Borrowed product diagnostics directory until Shutdown. Empty if unavailable.
FOREST_RUNTIME_API const wchar_t* ForestRuntime_GetDiagnosticsDirectory(ForestRuntimeHandle* runtime);
