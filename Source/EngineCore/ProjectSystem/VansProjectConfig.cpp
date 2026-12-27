#include "VansProjectConfig.h"

#include "Storage/VansProjectConfigStorage.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../Util/VansLog.h"
#include "../Util/VansFileFingerprint.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#include <ShlObj.h>
#pragma comment(lib, "Shell32.lib")
#endif

namespace fs = std::filesystem;

namespace
{
std::string NowISO8601()
{
	auto now = std::chrono::system_clock::now();
	std::time_t time = std::chrono::system_clock::to_time_t(now);
	std::tm localTime{};
#ifdef _WIN32
	localtime_s(&localTime, &time);
#else
	localtime_r(&time, &localTime);
#endif
	std::ostringstream stream;
	stream << std::put_time(&localTime, "%Y-%m-%dT%H:%M:%S");
	return stream.str();
}
}

namespace Vans
{
void VansProjectConfig::SetDefaults(const std::string& name)
{
	projectName = name;
	engineVersion = "0.1.0";
	createdAt = NowISO8601();
	defaultScene = "Scenes/MainScene.json";
	defaultWindowMode = "windowed";
	assetsRoot = "Assets";
	importedArtifactRoot = "Library/Artifacts";
	packaging = {};
	runtimeAssetBindings.clear();

	assetDirectories = {
		{ "models",    "Assets/Models" },
		{ "textures",  "Assets/Textures" },
		{ "materials", "Assets/Materials" },
		{ "scripts",   "Scripts" },
	};

	scriptSearchPaths = { "Scripts" };
	plugins.clear();
	renderSettings = "ProjectSettings/RenderSettings.json";
	physicsSettings = "ProjectSettings/PhysicsSettings.json";
	navigationSettings = "ProjectSettings/NavigationSettings.json";
	audioSettings = "ProjectSettings/AudioMix.json";
	collisionLayerSettings = "ProjectSettings/PhysicsLayers.json";
}

bool VansProjectConfig::LoadFromFile(const std::string& filePath)
{
	std::string error;
	if (!VansProjectConfigStorage::LoadProjectConfig(filePath, *this, error))
	{
		VANS_LOG_ERROR("[ProjectConfig] " << error);
		return false;
	}

	VANS_LOG("[ProjectConfig] Loaded: " << filePath);
	return true;
}

bool VansProjectConfig::SaveToFile(const std::string& filePath) const
{
	std::string error;
	if (!VansProjectConfigStorage::SaveProjectConfig(filePath, *this, error))
	{
		VANS_LOG_ERROR("[ProjectConfig] " << error);
		return false;
	}

	VANS_LOG("[ProjectConfig] Saved: " << filePath);
	return true;
}

std::string VansProjectConfig::UserKey() const
{
	const auto identity = projectName + '\0' + createdAt;
	return "Products/" + std::to_string(ComputeMemoryFnv1a64(identity.data(), identity.size()));
}

namespace RecentProjects
{
static std::vector<RecentProjectEntry> Refresh(const RecentProjectEntry* opened)
{
	VansScopedIOContext io(VansIODomain::UserPreference, "RecentProjects.Refresh");
	std::vector<RecentProjectEntry> entries;
#ifdef _WIN32
	wchar_t appData[MAX_PATH]{};
	if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData)) && *appData)
	{
		const auto file = fs::path(appData) / "ForestEngine" / "RecentProjects.json";
		std::string error;
		if (!VansProjectConfigStorage::RefreshRecentProjects(file, entries, error, opened))
			VANS_LOG_WARN("[ProjectConfig] Cannot refresh recent projects: " << error);
		return entries;
	}
#endif
	VANS_LOG_WARN("[ProjectConfig] Roaming profile unavailable");
	return entries;
}

std::vector<RecentProjectEntry> Load()
{
	return Refresh(nullptr);
}

void AddOrUpdate(const std::string& name, const std::string& projectPath, const std::string& engineVersion)
{
	const RecentProjectEntry opened{name, projectPath, NowISO8601(), engineVersion};
	Refresh(&opened);
}
}
} // namespace Vans
