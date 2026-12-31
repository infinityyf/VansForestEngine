#pragma once

#include "VansAssetDatabase.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Vans
{
struct VansBuiltInAssetEntry
{
	const char* runtimeAlias = nullptr;
	const char* guid = nullptr;
	const char* sourcePath = nullptr;
	VansAssetType type = VansAssetType::Unknown;
	bool requiresWater = false;
	bool requiresSkin = false;
	bool requiresWeather = false;
};

class VansBuiltInAssetCatalog
{
public:
    static constexpr const char* SkinShader = "80ceb9b3-efb1-59c7-b099-608e43febb30";
    static constexpr const char* ClothShader = "1b9ba067-791a-562d-9c14-5129a3b0f33e";
    static constexpr const char* HairShader = "7764c1f6-d0c8-537d-bc3b-18327fa6cdc1";
    static constexpr const char* SubsurfaceShader = "1f793a8c-e4be-509f-be5b-219e0ad72ec0";
    static constexpr const char* GlassShader = "67ae9e05-f588-5c38-adfe-d39618b45efe";
    static constexpr const char* EmissiveShader = "8615ca80-1022-5077-8a75-ad4ba6963036";
    static constexpr const char* PBREmissiveShader = "b1f770e9-f20c-5e2e-88b0-35181b29f752";
    static constexpr const char* GrassShader = "f1d08525-0847-546a-8acc-5230536903fb";
    static constexpr const char* DecalShader = "740e0715-dc98-5662-be39-08e7d51a8c65";
    static constexpr const char* LitShader = "174db234-e121-565f-9639-c976e9427e87";
    static constexpr const char* SimpleColorShader = "3a27d558-3a9a-5424-bd1b-823451d36e39";
	static constexpr std::string_view BaseThemeGuid =
		"18dcb044-c0d3-4bc6-a868-8b38785b82aa";
	static const std::vector<VansBuiltInAssetEntry>& Entries(bool waterEnabled = true, bool skinEnabled = true, bool weatherEnabled = true);
	static bool IsReservedRuntimeAlias(const std::string& alias);
	static bool RegisterAssets(
		VansAssetDatabase& database,
		const std::filesystem::path& engineRoot,
		const VansAssetOperationPolicy& policy,
		std::vector<std::string>& errors,
		bool waterEnabled = true, bool skinEnabled = true, bool weatherEnabled = true);
};
}
