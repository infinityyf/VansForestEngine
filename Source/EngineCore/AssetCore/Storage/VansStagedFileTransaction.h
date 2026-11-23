#pragma once

#include "../../Util/VansFileFingerprint.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Vans
{
struct VansStagedFile
{
    std::filesystem::path targetPath;
    std::filesystem::path temporaryPath;
    bool requireAbsent = false;
    std::optional<VansFileFingerprint> expectedTarget;
};

class VansStagedFileTransaction
{
public:
    VansStagedFileTransaction();
    ~VansStagedFileTransaction();

    VansStagedFileTransaction(const VansStagedFileTransaction&) = delete;
    VansStagedFileTransaction& operator=(const VansStagedFileTransaction&) = delete;

    void Add(VansStagedFile file);
    bool Empty() const;
    bool Publish(std::string& error);
    bool PreparePublish(std::string& error);
    void Commit();

    // 仅成功恢复的文件会解除所有权。失败后可用同一事务继续恢复。
    bool Rollback(std::string& error);
    bool NeedsRecovery() const { return m_Phase == Phase::Recovery; }

private:
    struct FileState;
    std::vector<FileState> m_Files;
    enum class Phase { Staging, Prepared, Committed, Recovery, RolledBack };
    Phase m_Phase = Phase::Staging;
};
}
