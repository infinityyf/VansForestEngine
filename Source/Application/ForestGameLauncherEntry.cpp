#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <charconv>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>
#include <type_traits>

#include "../EngineCore/RuntimeCore/VansPackageReadLease.h"
#include "../EngineCore/VansWindowsModulePath.h"
#include "../RuntimeExport/ForestRuntimeCAPI.h"

#include <Windows.h>
#include <DbgHelp.h>

namespace fs = std::filesystem;

namespace
{
	struct LauncherOptions
	{
		bool noWindow = false;
		bool dump = false;
		bool save = false;
		bool reset = false;
		const char* mode = nullptr;
		int monitor = -1;
		int refresh = 0;
		int width = 0;
		int height = 0;
		int maxFrames = 0;
		const char* backend = nullptr;
		const char* quality = nullptr;
		const char* present = nullptr;
		int outputWidth = -1;
		int outputHeight = -1;
		int fps = -1;
		int backgroundFps = -1;
	};

	bool ParseLauncherOptions(int argc, char** argv, LauncherOptions& options)
	{
		const std::pair<std::string_view, int*> numbers[] = {
			{"--width", &options.width}, {"--height", &options.height}, {"--monitor", &options.monitor},
			{"--refresh", &options.refresh}, {"--max-frames", &options.maxFrames},
			{"--fps", &options.fps}, {"--background-fps", &options.backgroundFps},
			{"--output-width", &options.outputWidth}, {"--output-height", &options.outputHeight}
		};
		const std::pair<std::string_view, const char**> names[] = {
			{"--window-mode", &options.mode}, {"--present-mode", &options.present},
			{"--upscaler", &options.backend}, {"--quality", &options.quality}
		};
		for (int i = 1; i < argc; ++i)
		{
			const std::string_view arg = argv[i];
#ifdef FOREST_SHIPPING
			if (arg == "--no-window" || arg == "--max-frames" || arg == "--crash-dump")
			{
				std::cerr << "[ForestGameLauncher] Automation disabled in Shipping: " << arg << std::endl;
				return false;
			}
#else
			if (arg == "--no-window")
				options.noWindow = true;
			else if (arg == "--crash-dump")
				options.dump = true;
#endif
			if (arg == "--save-settings")
				options.save = true;
			else if (arg == "--reset-settings")
				options.reset = true;
			for (auto [name, field] : names)
			{
				if (arg != name) continue;
				if (++i == argc || std::string_view(argv[i]).substr(0, 2) == "--") return false;
				*field = argv[i];
				break;
			}
			for (auto [name, field] : numbers)
			{
				if (arg != name) continue;
				if (++i == argc) return false;
				const auto end = argv[i] + std::char_traits<char>::length(argv[i]);
				const auto parsed = std::from_chars(argv[i], end, *field);
				if (parsed.ec != std::errc{} || parsed.ptr != end || *field < 0) return false;
				break;
			}
		}
		return !options.save || !options.noWindow;
	}

	template<class T>
	T Resolve(HMODULE module, const char* name)
	{
		auto address = GetProcAddress(module, name);
		if (!address) throw std::system_error(GetLastError(), std::system_category(), name);
		return reinterpret_cast<T>(address);
	}

	constexpr char Owner[] = "ForestGameLauncher";
	bool OwnedReport(HANDLE file, bool dump)
	{
		BY_HANDLE_FILE_INFORMATION attributes{};
		if (!GetFileInformationByHandle(file, &attributes) || attributes.nNumberOfLinks != 1 ||
			(attributes.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
		DWORD bytes;
		if (dump)
		{
			MINIDUMP_HEADER header{};
			if (!ReadFile(file, &header, sizeof(header), &bytes, nullptr) || bytes != sizeof(header) ||
				header.Signature != MINIDUMP_SIGNATURE || header.NumberOfStreams > 64 ||
				SetFilePointer(file, header.StreamDirectoryRva, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER) return false;
			MINIDUMP_DIRECTORY entry{};
			for (ULONG i = 0; i < header.NumberOfStreams; ++i)
			{
				if (!ReadFile(file, &entry, sizeof(entry), &bytes, nullptr) || bytes != sizeof(entry)) return false;
				if (entry.StreamType == CommentStreamA) break;
			}
			if (entry.StreamType != CommentStreamA || entry.Location.DataSize != sizeof(Owner) ||
				SetFilePointer(file, entry.Location.Rva, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER) return false;
		}
		char name[sizeof(Owner)]{};
		return ReadFile(file, name, sizeof(name), &bytes, nullptr) && bytes == sizeof(name) &&
			!memcmp(name, Owner, sizeof(name)-1) && name[sizeof(name)-1] == (dump ? '\0' : ' ');
	}

	bool Publish(const fs::path& pending, const fs::path& target, bool dump)
	{
		const auto existing = CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
			FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (existing == INVALID_HANDLE_VALUE) return MoveFileW(pending.c_str(), target.c_str());
		const auto owned = OwnedReport(existing, dump);
		CloseHandle(existing);
		return owned && MoveFileExW(pending.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
	}

	// Only this EXE owns the process filter. The Runtime DLL never installs one.
	void EnableDiagnostics(const wchar_t* directory, bool dump)
	{
		std::error_code error;
		if (directory && *directory) fs::create_directories(directory, error);
		if (!directory || !*directory || error)
		{
			std::cerr << "[ForestGameLauncher] Local diagnostics unavailable\n";
			return;
		}
		static const auto report = fs::path(directory) / "LastCrash.txt";
		static const auto snapshot = fs::path(directory) / "LastCrash.dmp";
		static const auto pending = fs::path(directory) / "LastCrash.dmp.tmp";
		static const auto notice = fs::path(directory) / "LastCrash.txt.tmp";
		static MINIDUMP_EXCEPTION_INFORMATION fault{};
		static HANDLE request = nullptr, worker = nullptr;
		static LONG writing = 0;
		static const auto player = GetModuleHandleW(nullptr);
		static const auto runtime = GetModuleHandleW(L"ForestRuntime.dll");
		static HMODULE library = nullptr;
		if (dump)
		{
#ifndef FOREST_SHIPPING
			library = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
			static auto write = library ? reinterpret_cast<decltype(&MiniDumpWriteDump)>(
				GetProcAddress(library, "MiniDumpWriteDump")) : nullptr;
			if (write) request = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			if (request) worker = CreateThread(nullptr, 0, [](void*) -> DWORD {
				if (WaitForSingleObject(request, INFINITE) != WAIT_OBJECT_0 || !fault.ExceptionPointers) return 0;
				const auto file = CreateFileW(pending.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (file == INVALID_HANDLE_VALUE) return 1;
				const auto flags = MINIDUMP_TYPE(MiniDumpFilterMemory | MiniDumpFilterModulePaths | MiniDumpWithoutOptionalData);
				MINIDUMP_USER_STREAM comment{CommentStreamA, sizeof(Owner), const_cast<char*>(Owner)};
				MINIDUMP_USER_STREAM_INFORMATION streams{1, &comment};
				const bool ok = write(GetCurrentProcess(), GetCurrentProcessId(), file, flags, &fault, &streams, nullptr);
				CloseHandle(file);
				if (ok && Publish(pending, snapshot, true)) return 0;
				DeleteFileW(pending.c_str());
				return 1;
			}, nullptr, 0, nullptr);
			if (!worker) std::cerr << "[ForestGameLauncher] Local minidumps unavailable\n";
#endif
		}
		static const auto previous = SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* info) -> LONG {
			if (InterlockedCompareExchange(&writing, 1, 0)) return EXCEPTION_CONTINUE_SEARCH;
			fault = {GetCurrentThreadId(), info, FALSE};
			DWORD status = 1;
			if (worker && SetEvent(request) && WaitForSingleObject(worker, 5000) == WAIT_OBJECT_0)
				GetExitCodeThread(worker, &status);
			const auto file = CreateFileW(notice.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file != INVALID_HANDLE_VALUE)
			{
				MEMORY_BASIC_INFORMATION memory{};
				const auto address = info->ExceptionRecord->ExceptionAddress;
				VirtualQuery(address, &memory, sizeof(memory));
				const auto base = memory.AllocationBase;
				const auto module = base == player ? "player" : base == runtime ? "runtime" : "other";
				const auto offset = memory.Type == MEM_IMAGE ? ULONG(uintptr_t(address) - uintptr_t(base)) : 0;
				char text[144];
				const int size = wsprintfA(text, "%s exception=0x%08lX thread=%lu module=%s rva=0x%08lX newDump=%lu\r\n",
					Owner, info->ExceptionRecord->ExceptionCode, fault.ThreadId, module, offset, DWORD(status == 0));
				DWORD written;
				const bool ok = WriteFile(file, text, size, &written, nullptr) && written == DWORD(size);
				CloseHandle(file);
				if (!ok || !Publish(notice, report, false)) DeleteFileW(notice.c_str());
			}
			return EXCEPTION_EXECUTE_HANDLER;
		});
		std::atexit([] {
			SetUnhandledExceptionFilter(previous);
			if (request) SetEvent(request);
			if (worker)
			{
				WaitForSingleObject(worker, INFINITE);
				CloseHandle(worker);
			}
			if (request) CloseHandle(request);
			if (library) FreeLibrary(library);
		});
	}

	int Failure(int code, const std::string& reason)
	{
		std::cerr << "[ForestGameLauncher] " << reason << std::endl;
		return code;
	}
}

int RunPlayer(const LauncherOptions& options)
try
{
	const bool display = options.mode || options.monitor >= 0 || options.refresh;
	const bool graphics = options.backend || options.quality || options.present || options.outputWidth >= 0 ||
		options.outputHeight >= 0 || options.fps >= 0 || options.backgroundFps >= 0;
	if (options.reset && (options.save || display || graphics || options.width || options.height))
		return Failure(2, "Reset cannot be combined with preferences");
	wchar_t executable[32768];
	const DWORD length = GetModuleFileNameW(nullptr, executable, 32768);
	if (!length || length >= 32768)
		return Failure(3, "Cannot resolve executable, GetLastError=" + std::to_string(GetLastError()));
	// 超长进程映像路径在原生开窗时可能触发 Windows 快速失败。
	if (!options.noWindow && length >= MAX_PATH)
		return Failure(6, "Windowed launch requires a shorter installation path (EXE under 260 characters)");
	const fs::path image = length >= MAX_PATH ? Vans::VansWindowsModulePath(executable) : executable;
#ifdef FOREST_SHIPPING
	const auto packageRoot = image.parent_path();
	const auto binaryRoot = packageRoot / "Binaries" / "Windows";
#else
	const auto binaryRoot = image.parent_path();
	const auto packageRoot = binaryRoot.parent_path().parent_path();
#endif
	const auto manifestPath = packageRoot / "Content" / "ForestPackage.json";
	std::cout << "ForestGameLauncher" << std::endl;
	Vans::VansPackageReadLease packageLease;
	std::string packageLeaseError;
	if (!packageLease.Open(packageRoot, packageLeaseError)) return Failure(3, packageLeaseError);
	// 限定运行时及其间接依赖来源，避免开发机 PATH 掩盖漏打的 DLL。
	if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_USER_DIRS | LOAD_LIBRARY_SEARCH_SYSTEM32) ||
		!AddDllDirectory(Vans::VansWindowsModulePath(binaryRoot.native()).c_str()))
		return Failure(3, "Cannot configure DLL search directories, GetLastError=" + std::to_string(GetLastError()));
	const auto library = Vans::VansWindowsModulePath((binaryRoot / "ForestRuntime.dll").native());
	std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> dll(LoadLibraryExW(library.c_str(), nullptr,
		LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32), FreeLibrary);
	if (!dll) return Failure(3, "Cannot load runtime DLL: ForestRuntime.dll (GetLastError=" + std::to_string(GetLastError()) + ")");

	const auto getAbiVersion = Resolve<decltype(&ForestRuntime_GetAbiVersion)>(dll.get(), "ForestRuntime_GetAbiVersion");
	const auto create = Resolve<decltype(&ForestRuntime_Create)>(dll.get(), "ForestRuntime_Create");
	const auto destroy = Resolve<decltype(&ForestRuntime_Destroy)>(dll.get(), "ForestRuntime_Destroy");
	const auto loadPackage = Resolve<decltype(&ForestRuntime_LoadPackage)>(dll.get(), "ForestRuntime_LoadPackage");
	const auto openWindow = Resolve<decltype(&ForestRuntime_CreateWindow)>(dll.get(), "ForestRuntime_CreateWindow");
	const auto loadCurrentScene = Resolve<decltype(&ForestRuntime_LoadCurrentScene)>(dll.get(), "ForestRuntime_LoadCurrentScene");
	const auto tick = Resolve<decltype(&ForestRuntime_Tick)>(dll.get(), "ForestRuntime_Tick");
	const auto renderFrame = Resolve<decltype(&ForestRuntime_RenderFrame)>(dll.get(), "ForestRuntime_RenderFrame");
	const auto shouldClose = Resolve<decltype(&ForestRuntime_ShouldClose)>(dll.get(), "ForestRuntime_ShouldClose");
	const auto lastError = Resolve<decltype(&ForestRuntime_GetLastError)>(dll.get(), "ForestRuntime_GetLastError");
	const auto getLoadedScene = Resolve<decltype(&ForestRuntime_GetLoadedScene)>(dll.get(), "ForestRuntime_GetLoadedScene");
	const auto isProjectLoaded = Resolve<decltype(&ForestRuntime_IsProjectLoaded)>(dll.get(), "ForestRuntime_IsProjectLoaded");
	const auto getDiagnosticsDirectory = Resolve<decltype(&ForestRuntime_GetDiagnosticsDirectory)>(dll.get(), "ForestRuntime_GetDiagnosticsDirectory");
	const int abiVersion = getAbiVersion();
	if (abiVersion != ForestRuntimeAbiVersion)
		return Failure(4, "Unsupported ForestRuntime ABI version: " + std::to_string(abiVersion));

	// ABI 2 uses the process code page. The launcher opts into UTF-8.
	std::string manifest;
	try
	{
		manifest = manifestPath.string();
		if (fs::path(manifest) != manifestPath) manifest.clear();
	}
	catch (const std::system_error&)
	{
		manifest.clear();
	}
	if (manifest.empty())
		return Failure(6, "Package path requires UTF-8 process support");
	std::unique_ptr<ForestRuntimeHandle, decltype(destroy)> handle(create(), destroy);
	auto* runtime = handle.get();
	if (!runtime) return Failure(5, "Cannot create runtime handle");
	const auto fail = [&](int code, const char* phase) {
		return Failure(code, std::string("Runtime ") + phase + " failed: " + lastError(runtime));
	};
	if (!loadPackage(runtime, manifest.c_str())) return fail(6, "package load");
	EnableDiagnostics(getDiagnosticsDirectory(runtime), options.dump);
	const auto saveSettings = options.save || options.reset ?
		Resolve<decltype(&ForestRuntime_SaveSettings)>(dll.get(), "ForestRuntime_SaveSettings") : nullptr;
	if (options.reset && !saveSettings(runtime, true))
		return fail(11, "reset settings");
	if (graphics)
	{
		const auto setGraphics = Resolve<decltype(&ForestRuntime_SetGraphics)>(dll.get(), "ForestRuntime_SetGraphics");
		if (!setGraphics(runtime, options.backend, options.quality, options.outputWidth, options.outputHeight,
			options.present, options.fps, options.backgroundFps))
			return fail(7, "graphics settings");
	}
	if (!tick(runtime))
		return fail(7, "tick");

	std::cout << "Runtime ABI: " << abiVersion << std::endl;
	std::cout << "Runtime loaded scene: " << getLoadedScene(runtime) << std::endl;
	std::cout << "Runtime project loaded: " << (isProjectLoaded(runtime) ? "true" : "false") << std::endl;
	if (options.noWindow)
	{
		std::cout << "Runtime handoff reached packaged-project stage." << std::endl;
		return 0;
	}
	if (!openWindow(runtime, display ? 1280 : options.width, display ? 720 : options.height, nullptr))
		return fail(8, "window creation");
	if (display)
	{
		const auto setDisplay = Resolve<decltype(&ForestRuntime_SetDisplay)>(dll.get(), "ForestRuntime_SetDisplay");
		if (!setDisplay(runtime, options.mode ? options.mode : "windowed", options.monitor < 0 ? 0 : options.monitor,
			options.width, options.height, options.refresh))
		{
			if (options.save) return fail(11, "display settings");
			std::cerr << "[ForestGameLauncher] " << lastError(runtime) << ", retaining windowed mode" << std::endl;
		}
	}
	if (!loadCurrentScene(runtime))
		return fail(9, "scene load");

	std::cout << "Runtime handoff reached render-loop stage." << std::endl;
	int renderedFrames = 0;
	while (!shouldClose(runtime))
	{
		if (!tick(runtime)) return fail(10, "tick");
		if (shouldClose(runtime)) break;
		if (!renderFrame(runtime)) return fail(10, "frame");
		if (options.save && renderedFrames == 0 && !saveSettings(runtime, false))
			return fail(11, "save settings");
		++renderedFrames;
		if (options.maxFrames > 0 && renderedFrames >= options.maxFrames)
			break;
	}
	return 0;
}
catch (const std::exception& error)
{
	return Failure(3, error.what());
}

int main(int argc, char** argv)
{
	LauncherOptions options;
	const int code = ParseLauncherOptions(argc, argv, options) ? RunPlayer(options) : Failure(2, "Invalid launch options");
	DWORD console[2], mode;
	STARTUPINFOW startup{};
	GetStartupInfoW(&startup);
	const bool hidden = (startup.dwFlags & STARTF_USESHOWWINDOW) && startup.wShowWindow == SW_HIDE;
	const auto automation = std::any_of(argv + 1, argv + argc, [](std::string_view arg) {
		return arg == "--max-frames" || arg == "--no-window";
	});
	const auto err = GetStdHandle(STD_ERROR_HANDLE);
	const bool standalone = !err || err == INVALID_HANDLE_VALUE ||
		(GetConsoleProcessList(console, 2) == 1 && GetConsoleMode(err, &mode));
	if (code && !automation && !hidden && standalone)
	{
		const auto text = L"游戏无法继续运行。错误码 " + std::to_wstring(code) +
			(code == 8 || code == 10 ? L"。请检查显卡驱动并重新启动游戏。" : L"。请检查启动参数、安装目录和游戏文件完整性。");
		wchar_t caption[256]{};
		const int length = LoadStringW(GetModuleHandleW(nullptr), 1, caption, 256);
		MessageBoxW(nullptr, text.c_str(), length ? caption : L"ForestGame", MB_OK | MB_ICONERROR);
	}
	return code;
}
