#pragma once

#include <filesystem>
#include <memory>
#include <string>

namespace Vans
{
// Editor 与 CLI 共享同一套输出目录发布协议。
class VansPackagePublication final
{
public:
    static std::unique_ptr<VansPackagePublication> Begin(
        const std::filesystem::path& output, bool overwrite, std::string& error);
    ~VansPackagePublication();

    bool CreateStage(std::string& error);
    bool Publish(std::string& error);
    const std::filesystem::path& StagePath() const { return m_Stage; }

    VansPackagePublication(const VansPackagePublication&) = delete;
    VansPackagePublication& operator=(const VansPackagePublication&) = delete;

private:
    struct Lock;
    VansPackagePublication(std::filesystem::path output, std::filesystem::path workspace, bool overwrite);
    bool Recover(std::string& error);

    std::filesystem::path m_Output;
    std::filesystem::path m_Workspace;
    std::filesystem::path m_Stage;
    std::filesystem::path m_Backup;
    std::filesystem::path m_Journal;
    std::unique_ptr<Lock> m_Lock;
    bool m_Overwrite;
    bool m_StageCreated = false;
};
}
