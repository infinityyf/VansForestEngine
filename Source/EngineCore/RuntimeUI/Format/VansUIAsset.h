#pragma once
#include "VansUIBlueprint.h"
#include <filesystem>
#include <memory>
#include <map>

namespace VansRuntime
{
    // 保留 UIXaml 的资产类型和 GUID。运行时仅使用已发布的蓝图与其引用的内存资源。
    struct VansUIXamlAsset
    {
        static constexpr std::uint32_t MaxBytes=256u<<20;
        using Bytes=std::shared_ptr<const std::vector<std::uint8_t>>;
        VansUIBlueprint blueprint;
        std::map<std::string,Bytes> images;
        std::map<std::string,Bytes> fonts;
        bool Encode(std::string& bytes,std::string& error) const;
        static bool Decode(std::string_view bytes,VansUIXamlAsset& result,std::string& error);
        using AuthoringLoader=bool (*)(const std::filesystem::path&,std::string_view,VansUIXamlAsset&,std::string&);
        static void InstallAuthoringLoader(AuthoringLoader loader);
        static bool Import(const std::filesystem::path& path,std::string_view bytes,VansUIXamlAsset& result,std::string& error);
    };
}
