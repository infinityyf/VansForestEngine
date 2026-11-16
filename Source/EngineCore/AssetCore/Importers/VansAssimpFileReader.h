#pragma once

#include <filesystem>
#include <memory>
#include <string>

struct aiScene;

namespace Vans
{
struct VansAssimpIOState;

class VansAssimpFileReader
{
public:
    VansAssimpFileReader();
    ~VansAssimpFileReader();
    VansAssimpFileReader(const VansAssimpFileReader&) = delete;
    VansAssimpFileReader& operator=(const VansAssimpFileReader&) = delete;

    const aiScene* ReadFile(const std::filesystem::path& path, unsigned flags);
    const aiScene* ApplyPostProcessing(unsigned flags);
    const std::string& GetErrorString() const { return m_Error; }

private:
    std::unique_ptr<VansAssimpIOState> m_IO;
    const aiScene* m_Scene = nullptr;
    std::string m_Error;
};
}
