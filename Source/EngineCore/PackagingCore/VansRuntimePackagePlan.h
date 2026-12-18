#pragma once

#include "../ProjectSystem/VansPackageSettings.h"
#include "../RenderCore/UpscalingCore/VansUpscalerTypes.h"
#include <filesystem>
#include <string>
#include <vector>
#include <set>

namespace Vans
{
struct VansPackagedResourcePlan;

// 打包私有值对象。只发布完整文件清单，文件复制和冻结由 Builder 负责。
struct VansRuntimePackagePlan
{
    struct File { std::filesystem::path source, destination; };
    std::string profile;
    std::vector<File> files;

    bool Resolve(VansRuntimeProfile selection, VansGraphics::VansUpscalerBackend backend,
        const VansPackagedResourcePlan& content, const std::filesystem::path& binarySource,
        std::string& error);
    bool ValidateImports(const std::filesystem::path& root, const std::filesystem::path& source,
        const std::string& project, std::string& error) const;

private:
    std::string manifest;
    std::set<std::string> excluded;
};
}
